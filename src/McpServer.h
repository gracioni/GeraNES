#pragma once

#include <algorithm>
#include <deque>
#include <filesystem>
#include <mutex>
#include <fstream>
#include <ixwebsocket/IXHttpServer.h>
#include <ixwebsocket/IXNetSystem.h>
#include <functional>
#include <memory>
#include <vector>
#include <iostream>
#include <iomanip>
#include <tuple>
#include <map>
#include <set>
#include <nlohmann/json.hpp>
#include "GeraNES/GeraNESEmu.h"
#include "GeraNES/CPU2A03Debug.h"
#include "mcp/Capture.h"
#include "mcp/ApuDebugView.h"
#include "mcp/MapperDebugView.h"

extern "C" {
    void* tdefl_write_image_to_png_file_in_memory(const void*, int, int, int, size_t*);
    void mz_free(void*);
}

namespace GeraNES {

class McpServer {
    using Json = nlohmann::json;
    using Handler = std::function<Json(const Json&)>;
    std::unique_ptr<McpServer> pending;
    bool routed = false;
    McpAudio audio;
    McpVideo video;
    GeraNESEmu emu{audio};
    std::filesystem::path directory;
    int currentSlot = 0;
    uint32_t lastSavedFrame = 0;
    int historyLimit = 0;
    std::deque<std::vector<uint8_t>> history;
    std::vector<GeraNESEmu::DebugBreakpointConfig::CpuRange> ranges;
    std::set<std::pair<int,int>> pcRanges;
    std::map<int,std::string> memoryMarks, codeMarks;
    int selection = 0, selectionLength = 1;
    using Patch = GeraNESEmu::DebugBreakpointConfig::ReadOverride;
    std::map<int,Patch> cheats;
    std::deque<std::string> recent;
    int batch = 60;
    PPU& ppu = emu.getConsole().ppu();
    CPU2A03& cpu = emu.getConsole().cpu();
    Json tools = Json::array();
    std::map<std::string, Handler> handlers;
    std::map<int, std::vector<uint8_t>> slots;
    std::map<int, std::string> symbols;
    std::set<int> stops;
    std::set<int> watches;
    std::map<std::string, int> events;
    int pad[2] = {};


    static Json integer(int min, int max) {
        return {{"type","integer"},{"minimum",min},{"maximum",max}};
    }

    static void validate(const Json& schema, const Json& value) {
        const auto& type = schema.at("type");
        if(type == "integer" && value.is_number_integer() &&
           value >= schema.at("minimum") && value <= schema.at("maximum")) return;
        if(type == "boolean" && value.is_boolean()) return;
        if(type == "string" && value.is_string()) {
            if(schema.contains("enum")) {
                for(auto& v : schema.at("enum")) if(value == v) return;
            } else if(!value.get_ref<const std::string&>().empty() &&
                      value.get_ref<const std::string&>().size() <= 128) return;
        }
        if(type == "object" && value.is_object()) {
            for(auto& key : schema.at("required"))
                if(!value.contains(key.get<std::string>())) throw std::invalid_argument("Missing field");
            for(auto& [key,v] : value.items()) validate(schema.at("properties").at(key),v);
            return;
        }
        if(type == "array" && value.is_array() && !value.empty() && value.size() <= schema.value("maxItems",4096u)) {
            for(auto& v : value) validate(schema.at("items"), v);
            return;
        }
        throw std::invalid_argument("Invalid argument type, length or range");
    }

    void add(std::string name, std::string description, Json props, Handler fn,
             std::vector<std::string> required = {}) {
        if(props.is_null()) props = Json::object();
        Json schema = {{"type","object"},{"properties",props},{"additionalProperties",false},
                       {"required",required}};
        tools.push_back({{"name",name},{"description",description},{"inputSchema",schema}});
        handlers[name] = [props,required,fn](const Json& args) {
            if(!args.is_object()) throw std::invalid_argument("Expected object");
            for(auto& key : required)
                if(!args.contains(key)) throw std::invalid_argument("Missing " + key);
            for(auto& [key,v] : args.items()) validate(props.at(key),v);
            return fn(args);
        };
    }

    static Json registers(const CPU2A03::DebugState& s) {
        return {{"pc",s.pc},{"a",s.a},{"x",s.x},{"y",s.y},{"sp",s.sp},{"status",s.status},
                {"flags",CPU2A03Debug::formatStatus(s.status)},{"cycles",s.cycleCounter}};
    }

    Json status() {
        auto result = registers(cpu.debugState());
        result.update({{"frame",emu.frameCount()},{"scanline",ppu.scanline()},{"dot",ppu.cycle()},
                       {"mapper",emu.getConsole().cartridge().mapperId()},{"fps",emu.getRegionFPS()},
                       {"paused",true},{"pads",pad}});
        return result;
    }

    void configure() {
        GeraNESEmu::DebugBreakpointConfig c;
        c.cpuRanges = ranges;
        for(auto& [addr,patch] : cheats) c.readOverrides.push_back(patch);
        c.enabled = !events.empty() || !ranges.empty() || !cheats.empty();
        if(events.contains("ppu")) {
            c.breakOnPpuPosition=true;
            c.ppuPositionScanline=events.at("ppu")/341;
            c.ppuPositionCycle=events.at("ppu")%341;
        }
        c.breakOnExactCpuRead = events.contains("read");
        c.breakOnExactCpuWrite = events.contains("write");
        if(c.breakOnExactCpuRead) c.exactCpuReadAddress = events.at("read");
        if(c.breakOnExactCpuWrite) c.exactCpuWriteAddress = events.at("write");
        c.breakOnCpuNmiAccepted = events.contains("nmi");
        c.breakOnCpuIrqAccepted = events.contains("irq");
        c.breakOnMapperIrqStart = events.contains("mapper_irq");
        c.breakOnMapperIrqEnd = events.contains("mapper_irq_end");
        c.breakOnVBlankStart = events.contains("vblank");
        c.breakOnSpriteZeroHit = events.contains("sprite0");
        emu.setDebugBreakpointConfig(c);
        emu.setDebugBreakpointsArmed(c.enabled);
    }

    void queueInput() {
        auto input = emu.createInputFrame(emu.frameCount());
        for(int i = 0; i < 2; ++i) {
            int m = pad[i];
            input.state.setPortButtons(i+1, {bool(m&1),bool(m&2),bool(m&4),bool(m&8),
                                             bool(m&16),bool(m&32),bool(m&64),bool(m&128)});
        }
        emu.setPlaybackInputFrame(input);
    }

    struct BusFilter {
        int first,last,value,mask,write;
        explicit BusFilter(const Json& a) :
            first(a.value("first",0)), last(a.value("last",65535)),
            value(a.value("value",-1)), mask(a.value("mask",255)),
            write(a.contains("write")?int(a.at("write").get<bool>()):-1) {
            if(last<first || (a.contains("mask") && value<0)) throw std::invalid_argument("Invalid bus filter");
        }
        bool matches(int address,int data,bool writing) const {
            return address>=first && address<=last && (value<0 || !((data^value)&mask)) &&
                   (write<0 || write==int(writing));
        }
    };

    Json advance(int frames, int instructions = 0, int target = -1, int returnSp = -1, int watchAddress = -1,
                 int unseenFirst = -1, int unseenLast = -1,
                 const std::function<bool()>& onFrame = {}, const BusFilter* busStop=nullptr) {
        cdl.dirty=true; // Reset or restore may have changed the mapper between calls.
        emu.clearDebugBreakpointHit();
        emu.setPaused(false);
        const auto start = emu.frameCount();
        auto& cart=emu.getConsole().cartridge();
        const bool watching=watchAddress>=0;
        const auto original=watching ? MapperDebugView::mappingAt(cart,watchAddress)
                                     : MapperDebugView::Mapping{-1,false};
        uint16_t watchedPc=0;
        int unseenOffset=-1;
        ppuHit=nullptr;
        const bool fast = !profiling && !ppuFilter && unseenFirst<0 && !watching && !analyzing && !condition && clauses.empty() && !reverseLimit && !instructions && !tracing && !mapperTracing && prgStop<0 && stops.empty() && pcRanges.empty() && target < 0 && returnSp < 0;
        std::string reason = "limit";
        int steps = 0;
        bool needsInput = true;
        while(emu.frameCount()-start < unsigned(frames)) {
            if(unseenFirst>=0 && cpu.debugOpcodeFetchPending()) {
                const auto pc=cpu.debugState().pc;
                if(pc>=0x8000) {
                    const int p=MapperDebugView::mappingAt(cart,pc).offset;
                    if(p>=unseenFirst && p<=unseenLast && !(cdl.prg[p]&Op)) {
                        unseenOffset=p;
                        reason="new_code";
                        break;
                    }
                }
            }
            if(needsInput) {
                queueInput();
                if(historyLimit && (history.empty() || lastSavedFrame != emu.frameCount())) {
                    history.push_back(captureDebugState());
                    lastSavedFrame = emu.frameCount();
                    if(int(history.size()) > historyLimit) history.pop_front();
                }
            }
            const auto frame = emu.frameCount();
            bool ok;
            if(fast) {
                emu.updateUntilFrame(1000 / emu.getRegionFPS(), audio.enabled);
                ok = frame != emu.frameCount();
            } else {
                if(watching) watchedPc=cpu.debugState().pc;
                if(reverseLimit) recordBoundary(needsInput);
                CPU2A03::DebugState before;
                int offset=-1;
                bool fetch=false;
                if(tracing || profiling) {
                    before=cpu.debugState();
                    offset=analysisOffset(before.pc);
                    fetch=cpu.debugOpcodeFetchPending();
                    if(tracing) recordTrace(before,offset,fetch);
                }
                if(ppuFilter) ppuPc=cpu.debugState().pc;
                if(mapperTracing) {
                    mapperPc=cpu.debugState().pc;
                    mapperIrqBefore=emu.getConsole().cartridge().getInterruptFlag();
                }
                const auto previousId=serial;
                ok = emu.debugStepInstruction(audio.enabled);
                if(profiling) recordProfile(before,offset,fetch,frame!=emu.frameCount());
                if(analyzing) finishAnalysis();
                if(mapperTracing) finishMapperInstruction();
                ++steps;
                if(busStop && previousId!=serial) {
                    for(const auto& v:executed.back().bus)
                        if(busStop->matches(v.address,v.value,v.write)) { reason="bus_access"; break; }
                }
            }
            if(video.active() && frame != emu.frameCount()) video.append(emu.getFramebuffer());
            const bool frameStop = frame != emu.frameCount() && onFrame && onFrame();
            if(emu.debugBreakpointHit().valid) { reason = "event"; break; }
            if(!ok) { reason = "halted"; break; }
            if(stopPpu && !ppuHit.is_null()) { reason="ppu_access"; break; }
            if(reason=="bus_access") break;
            needsInput = frame != emu.frameCount();
            if(!fast) {
                auto s = cpu.debugState();
                if(watching && MapperDebugView::mappingAt(cart,watchAddress)!=original) {
                    reason="bank_change";
                    break;
                }
                if(matchesCondition(s) || (!clauses.empty() && matchesExpression(s))) { reason="condition"; break; }
                if(prgStop>=0 && s.pc>=0x8000 && (s.pc&8191)==(prgStop&8191) &&
                   mapperView().offset(true,s.pc)==prgStop) { reason="prg_breakpoint"; break; }
                if(stops.contains(s.pc) || std::any_of(pcRanges.begin(),pcRanges.end(),
                    [&](auto r){ return s.pc>=r.first && s.pc<=r.second; })) { reason = "breakpoint"; break; }
                if((target >= 0 || returnSp >= 0) && (target < 0 || s.pc == target) &&
                   (returnSp < 0 || s.sp == returnSp)) { reason = "target"; break; }
                if(steps == instructions) break;
            }
            if(frameStop) { reason="ram_change"; break; }
        }
        emu.setPaused(true);
        traceFile.flush();
        auto result = status();
        if(traceFile.state=="error" || traceFile.state=="limit") result["traceFile"]=traceFile.status();
        result["reason"] = reason;
        result["framesAdvanced"] = emu.frameCount()-start;
        if(!ppuHit.is_null()) result["ppuAccess"]=ppuHit;
        if(reason=="bus_access") result["instruction"]=instructionInfo(executed.back());
        if(unseenFirst>=0 || busStop) result["instructionsAdvanced"]=steps;
        if(unseenOffset>=0) {
            result["prgOffset"]=unseenOffset;
            result["bank8k"]=unseenOffset/8192;
            result["cdlMask"]=cdl.prg[unseenOffset];
        }
        if(watching) {
            auto describe=[&](MapperDebugView::Mapping mapping)->Json {
                if(mapping.offset<0) return nullptr;
                const bool prg=watchAddress>=0x8000;
                return {{"region",prg?"prg":mapping.ram?"chrRam":"chr"},
                        {"offset",mapping.offset},{"bank",mapping.offset/(prg?8192:1024)}};
            };
            result["address"]=watchAddress;
            result["before"]=describe(original);
            result["after"]=describe(MapperDebugView::mappingAt(cart,watchAddress));
            result["instructionsAdvanced"]=steps;
            if(reason=="bank_change") result["previousPc"]=watchedPc;
        }
        const auto& h = emu.debugBreakpointHit();
        if(h.valid) result["hit"] = {{"reason",h.reason},{"address",h.address},{"value",h.value},
                                     {"scanline",h.ppuScanline},{"dot",h.ppuCycle},{"cycle",h.cpuCycle}};
        return result;
    }

    void executionTools() {
        add("debug_get_status","CPU registers, PPU position, controller masks and cartridge mapper",{},
            [&](auto&){ return status(); });
        add("debug_reset","Reset console",{},[&](auto&){ emu.reset(); history.clear(); trace.clear(); transfers.clear(); activeRoutines.clear(); clearMapperTrace(); clearAnalysis(); return status(); });
        Json frames = {{"frames",integer(1,3600)}};
        add("debug_step_frame","Run unthrottled for up to frames (default 1), stopping on breakpoints",frames,
            [&](auto& a){ return advance(a.value("frames",1)); });
        add("debug_continue","Run until breakpoint or frame budget (default 60)",frames,
            [&](auto& a){ return advance(a.value("frames",batch)); });
        add("debug_step_into","Step CPU instructions (default 1)",{{"count",integer(1,1000000)}},
            [&](auto& a){ return advance(3600,a.value("count",1)); });
        frames["address"] = integer(0,65535);
        add("debug_run_to_cursor","Run to next occurrence of PC within frames (default 60)",frames,
            [&](auto& a){ return advance(a.value("frames",60),0,a.at("address")); },{"address"});
        add("debug_step_over","Step over JSR or execute one instruction (60 frame limit)",{},[&](auto&){
            auto s = cpu.debugState();
            return emu.debugPeekCpuMemory(s.pc) == 0x20 ? advance(60,0,uint16_t(s.pc+3),s.sp) : advance(1,1);
        });
        add("debug_step_out","Run until stack pointer rises by two (RTS heuristic, 60 frame limit)",{},
            [&](auto&){ return advance(60,0,-1,uint8_t(cpu.debugState().sp+2)); });
        add("set_controller","Hold mask at next input latch. Bits 0..7 A B Select Start Up Down Left Right. Zero releases.",
            {{"port",integer(1,2)},{"mask",integer(0,255)}},[&](auto& a){
                pad[a.value("port",1)-1] = a.at("mask");
                return status();
            },{"mask"});
        auto list = [&](const Json&) -> Json {
            Json bus = Json::array();
            for(auto r : ranges) bus.push_back({{"type",r.write?"write":"read"},{"first",r.first},{"last",r.last}});
            return {{"condition",conditionInfo()},{"matches",matchCount},{"execute",stops},{"ppuAccess",ppuConfig},{"prgOffset",prgStop},{"events",events},{"busRanges",bus},{"executeRanges",pcRanges}};
        };
        add("set_ppu_breakpoint","Stop at a PPU scanline and dot, or disable with enabled=false",
            {{"scanline",integer(0,311)},{"dot",integer(0,340)},{"enabled",{{"type","boolean"}}}},
            [&,list](const Json& a){
                if(a.value("enabled",true)) {
                    int line=a.at("scanline"), dot=a.at("dot");
                    if(emu.getRegionFPS()==60 && line>261) throw std::invalid_argument("Outside NTSC frame");
                    events["ppu"]=341*line+dot;
                } else events.erase("ppu");
                configure();
                return list(a);
            });
        add("list_breakpoints","Execution addresses and hardware events",{},list);
        for(bool enable : {true,false}) {
            Json type = {{"type","string"},{"enum",{"execute","read","write","irq","nmi","mapper_irq","mapper_irq_end","vblank","sprite0"}}};
            add(enable ? "set_breakpoint" : "remove_breakpoint",
                "Address required for execute and setting read/write. One slot per non-execute type.",
                {{"type",type},{"address",integer(0,65535)}},[&,enable,list](const Json& a){
                    std::string t = a.at("type");
                    if(t == "execute") {
                        int addr = a.at("address");
                        if(enable) stops.insert(addr);
                        else stops.erase(addr);
                    } else if(enable) {
                        int addr = (t=="read" || t=="write") ? a.at("address").get<int>() : 0;
                        events[t] = addr;
                    } else events.erase(t);
                    configure();
                    return list(a);
                },{"type"});
        }
    }

    void memoryTools() {
        Json addr = integer(0,65535);
        Json bytes = {{"type","array"},{"items",integer(0,255)},{"minItems",1},{"maxItems",4096}};
        Json range = {{"address",addr},{"area",{{"type","string"},{"enum",{"cpu","ppu","oam"}}}}};
        for(bool write : {false,true}) {
            auto props = range;
            props[write ? "data" : "length"] = write ? bytes : integer(1,4096);
            add(write ? "write_memory" : "read_memory",
                "CPU (default), PPU or primary OAM. Writes limited to CPU RAM mirrors and PPU nametables/palette/OAM.",
                props,[&,write](const Json& a){
                    auto area = a.value("area","cpu");
                    int start = a.at("address");
                    int n = write ? int(a.at("data").size()) : a.at("length").get<int>();
                    int limit = area=="cpu" ? (write ? 8192 : 65536) : area=="ppu" ? 16384 : 256;
                    if(start+n > limit || (write && area=="ppu" && start<8192))
                        throw std::invalid_argument("Range outside accessible memory");
                    Json data = Json::array();
                    for(int i=0; i<n; ++i) {
                        int p = start+i;
                        if(write) {
                            uint8_t v = a.at("data")[i];
                            if(area=="cpu") { emu.debugWriteCpuMemory(p,v); lastWrite[p&2047]=0; }
                            else if(area=="ppu") ppu.debugWritePpuMemory(p,v);
                            else ppu.debugWritePrimaryOam(p,v);
                        }
                        data.push_back(area=="cpu" ? emu.debugPeekCpuMemory(p) :
                            area=="ppu" ? peekPattern(p) : ppu.debugPeekPrimaryOam(p));
                    }
                    return data;
                },{"address",write ? "data" : "length"});
        }
        add("list_memory_areas","Readable address spaces and writable ranges",{},[](auto&) -> Json {
            return {{"cpu",{{"size",65536},{"writable",{0,8191}}}},
                    {"ppu",{{"size",16384},{"writable",{8192,16383}}}},
                    {"oam",{{"size",256},{"writable",{0,255}}}}};
        });
        add("add_memory_watch","Watch a CPU byte",{{"address",addr}},[&](auto& a){
            if(watches.size()>=256) throw std::runtime_error("Watch list full");
            return watches.insert(int(a.at("address"))).second;
        },{"address"});
        add("remove_memory_watch","Remove a CPU watch",{{"address",addr}},[&](auto& a){
            return watches.erase(a.at("address"));
        },{"address"});
        add("list_memory_watches","Sample watched CPU bytes now",{},[&](auto&){
            Json out = Json::array();
            for(int p : watches) out.push_back({{"address",p},{"value",emu.debugPeekCpuMemory(p)}});
            return out;
        });
        add("memory_search_capture","Snapshot 2 KiB internal RAM into one of eight slots",
            {{"slot",integer(0,7)}},[&](const Json& a){
            auto& baseline=captures[a.value("slot",0)];
            baseline.resize(2048);
            for(int i=0;i<2048;++i) baseline[i] = emu.debugPeekCpuMemory(i);
            return baseline.size();
        });
        add("memory_search","Compare 8/16-bit little-endian internal RAM to value, referenceAddress or baseline slot. Signed optional. Refine intersects previous addresses.",
            {{"op",{{"type","string"},{"enum",{"eq","ne","lt","le","gt","ge"}}}},{"value",integer(-32768,65535)},
             {"bits",{{"type","integer"},{"minimum",8},{"maximum",16},{"enum",{8,16}}}},
             {"signed",{{"type","boolean"}}},{"referenceAddress",integer(0,2047)},
             {"slot",integer(0,7)},{"currentSlot",integer(0,7)},{"refine",{{"type","boolean"}}}},
            [&](const Json& a){
                const auto& baseline=captures[a.value("slot",0)];
                int current=a.value("currentSlot",-1), bits=a.value("bits",8);
                if(bits!=8 && bits!=16) throw std::invalid_argument("Expected 8 or 16 bits");
                bool sign=a.value("signed",false), refine=a.value("refine",false);
                if(current>=0 && captures[current].empty()) throw std::invalid_argument("Empty current slot");
                if(refine && !filtering) throw std::invalid_argument("Run an initial search first");
                int refAddr=a.value("referenceAddress",-1), end=bits==8?2048:2047;
                if(refAddr>=end || (refAddr>=0 && (a.contains("value") || a.contains("slot"))))
                    throw std::invalid_argument("Invalid reference address or conflicting comparison");
                if(!a.contains("value") && refAddr<0 && baseline.empty()) throw std::runtime_error("Capture RAM first");
                int range=1<<bits, minimum=sign?-range/2:0, value=a.value("value",0);
                if(value<minimum || value>=minimum+range) throw std::invalid_argument("Value outside selected format");
                auto read=[&](int slot,int address){
                    auto byte=[&](int p){return slot<0?emu.debugPeekCpuMemory(p):captures[slot][p];};
                    int v=byte(address);
                    if(bits==16) v|=byte(address+1)<<8;
                    return sign && v>=range/2?v-range:v;
                };
                if(refAddr>=0) value=read(current,refAddr);
                int from=a.value("slot",0);
                auto op=a.at("op").get<std::string>();
                std::set<int> next;
                Json hits=Json::array();
                for(int i=0;i<end;++i) {
                    if(refine && !candidates.contains(i)) continue;
                    int v=read(current,i);
                    int ref=refAddr>=0 || a.contains("value")?value:read(from,i);
                    if(op=="eq"?v==ref:op=="ne"?v!=ref:op=="lt"?v<ref:op=="le"?v<=ref:op=="ge"?v>=ref:v>ref) {
                        next.insert(i);
                        hits.push_back({{"address",i},{"value",v},{"reference",ref}});
                    }
                }
                candidates=std::move(next);
                filtering=true;
                return hits;
            },{"op"});
        add("memory_find","First 256 byte or text matches in mapped CPU, PPU, OAM or physical PRG/CHR. ASCII case folding optional.",
            {{"data",bytes},{"text",{{"type","string"},{"maxLength",128}}},{"caseSensitive",{{"type","boolean"}}},
             {"area",{{"type","string"},{"enum",{"cpu","ppu","oam","prg","chr","chrRam"}}}},
             {"offset",integer(0,0x7fffffff)}},[&](const Json& a){
                if(a.contains("text")==a.contains("data") || (a.contains("caseSensitive") && !a.contains("text")))
                    throw std::invalid_argument("Choose text or data");
                std::vector<uint8_t> pattern;
                if(a.contains("text")) {
                    const auto text=a.at("text").get<std::string>();
                    pattern.assign(text.begin(),text.end());
                } else pattern=a.at("data").get<std::vector<uint8_t>>();
                bool fold=!a.value("caseSensitive",true);
                auto normalize=[fold](uint8_t b){return uint8_t(fold && b>='A' && b<='Z'?b+32:b);};
                for(auto& b:pattern) b=normalize(b);
                auto view=mapperView();
                const auto area=a.value("area","cpu");
                int size=area=="cpu"?65536:area=="ppu"?16384:area=="oam"?256:view.size(area);
                int start=a.value("offset",0);
                if(start>=size) throw std::invalid_argument("Outside memory area");
                // Prefix lengths allow overlapping matches with bounded memory on large ROMs.
                std::vector<size_t> prefix(pattern.size());
                for(size_t i=1,j=0;i<pattern.size();++i) {
                    while(j && pattern[i]!=pattern[j]) j=prefix[j-1];
                    if(pattern[i]==pattern[j]) ++j;
                    prefix[i]=j;
                }
                Json hits=Json::array();
                size_t matched=0;
                for(int i=start;i<size && hits.size()<256;++i) {
                    uint8_t b=normalize(area=="cpu"?emu.debugPeekCpuMemory(i):
                        area=="ppu"?peekPattern(i):area=="oam"?ppu.debugPeekPrimaryOam(i):view.read(area,i));
                    while(matched && pattern[matched]!=b) matched=prefix[matched-1];
                    if(pattern[matched]==b) ++matched;
                    if(matched==pattern.size()) {
                        hits.push_back(i+1-int(matched));
                        matched=prefix[matched-1];
                    }
                }
                return hits;
            });
        add("add_symbol","Label CPU address in session",{{"address",addr},{"name",{{"type","string"},{"maxLength",128}}}},
            [&](const Json& a){ return symbols[a.at("address")] = a.at("name").get<std::string>(); },{"address","name"});
        add("remove_symbol","Delete label",{{"address",addr}},[&](auto& a){ return symbols.erase(a.at("address")); },{"address"});
        add("list_symbols","Address/name pairs",{},[&](auto&){ return symbols; });
        add("get_disassembly","Decode from CPU address (default PC)",{{"address",addr},{"count",integer(1,256)}},
            [&](const Json& a){
                auto view=mapperView();
                auto lines = CPU2A03Debug::disassembleAround(a.value("address",int(cpu.debugState().pc)),0,
                    a.value("count",16)-1,[&](uint16_t p){ return emu.debugPeekCpuMemory(p); },
                    [&](uint16_t p){ int off=view.offset(true,p); return prgLabels.contains(off)?prgLabels.at(off):symbols.contains(p) ? symbols.at(p) : ""; });
                Json out = Json::array();
                for(auto& l : lines) out.push_back({{"address",l.address},{"prgOffset",physical(view.offset(true,l.address))},{"bytes",l.bytes},
                    {"instruction",l.mnemonic},{"label",l.label},{"operandSymbol",l.operandSymbol}});
                return out;
            });
    }

    Json screenshot() {
        std::vector<uint8_t> rgb;
        const auto* pixels = emu.getFramebuffer();
        for(int i=0;i<PPU::SCREEN_WIDTH*PPU::SCREEN_HEIGHT;++i)
            for(int shift : {0,8,16}) rgb.push_back(pixels[i] >> shift);
        return image(rgb,PPU::SCREEN_WIDTH,PPU::SCREEN_HEIGHT);
    }

    static Json image(const std::vector<uint8_t>& rgb,int width,int height) {
        size_t size = 0;
        std::unique_ptr<void,decltype(&mz_free)> png(tdefl_write_image_to_png_file_in_memory(
            rgb.data(),width,height,3,&size),mz_free);
        if(!png) throw std::runtime_error("PNG encoding failed");
        return {{"type","image"},{"mimeType","image/png"},{"data",base64(static_cast<uint8_t*>(png.get()),size)}};
    }

    static std::string base64(const uint8_t* data,size_t size) {
        const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string encoded;
        for(size_t i=0;i<size;i+=3) {
            unsigned bits = data[i]<<16;
            if(i+1<size) bits |= data[i+1]<<8;
            if(i+2<size) bits |= data[i+2];
            for(int j=0;j<4;++j)
                encoded += i+j>size ? '=' : alphabet[(bits>>(18-6*j))&63];
        }
        return encoded;
    }

    void inspectionTools() {
        add("get_media_info","Cartridge and region information",{},[&](auto&) -> Json {
            auto& cart = emu.getConsole().cartridge();
            return {{"mapper",cart.mapperId()},{"submapper",cart.subMapperId()},
                    {"prgSize",cart.prgSize()},{"chrSize",cart.chrSize()},
                    {"chrRamSize",cart.chrRamSize()},{"crc32",cart.prgChrCrc32String()},
                    {"fps",emu.getRegionFPS()}};
        });
        add("get_ppu_status","PPU position, scroll, sprite and interrupt lines",{},[&](auto&) -> Json {
            return {{"scanline",ppu.scanline()},{"dot",ppu.cycle()},{"scrollX",ppu.getRawScrollX()},
                    {"scrollY",ppu.getRawScrollY()},{"sprite0Hit",ppu.sprite0Hit()},
                    {"spritesEnabled",ppu.debugSpritesEnabled()},{"nmi",ppu.nmiLineActive()},
                    {"apuIrq",emu.getConsole().apu().getInterruptFlag()},
                    {"mapperIrq",emu.getConsole().cartridge().getInterruptFlag()}};
        });
        add("set_ppu_trace","Record CPU access to PPU registers for current frame",
            {{"enabled",{{"type","boolean"}}}},[&](auto& a){
                emu.enablePpuEventTrace(a.at("enabled"));
                return emu.ppuEventTraceEnabled();
            },{"enabled"});
        add("get_ppu_trace","Most recent PPU accesses in current frame",{{"count",integer(1,1024)}},
            [&](auto& a){
                Json out = Json::array();
                auto& entries = emu.ppuRegisterAccessEvents();
                auto count = std::min<int>(entries.size(),a.value("count",64));
                for(auto it=entries.end()-count;it!=entries.end();++it)
                    out.push_back({{"address",it->address},{"value",it->value},{"write",it->isWrite},
                                   {"frame",it->frame},{"scanline",it->scanline},{"dot",it->cycle}});
                return out;
            });
        add("get_screenshot","Capture current framebuffer as PNG",{},[&](auto&){ return screenshot(); });
        add("list_sprites","Primary OAM in hardware order, raw Y, tile, attributes and X",{},[&](auto&){
            Json out = Json::array();
            for(int i=0;i<256;i+=4) out.push_back({{"y",ppu.debugPeekPrimaryOam(i)},
                {"tile",ppu.debugPeekPrimaryOam(i+1)},{"attributes",ppu.debugPeekPrimaryOam(i+2)},
                {"x",ppu.debugPeekPrimaryOam(i+3)}});
            return out;
        });
        for(bool save : {true,false})
            add(save ? "save_state" : "load_state","Session-only snapshot (slot 0 by default)",
                {{"slot",integer(0,9)}},[&,save](auto& a){
                    int slot = a.value("slot",currentSlot);
                    if(save) slots[slot] = captureDebugState();
                    else {
                        emu.loadStateFromMemory(slots.at(slot));
                        history.clear();
                        configure();
                        trace.clear(); transfers.clear(); activeRoutines.clear();
                        clearMapperTrace(); clearAnalysis();
                    }
                    return status();
                });
    }

#include "mcp/Trace.inl"
#include "mcp/Profile.inl"
#include "mcp/Workspace.inl"
#include "mcp/Inspection.inl"
#include "mcp/Reverse.inl"
#include "mcp/Analysis.inl"
#include "mcp/Mapper.inl"
#include "mcp/Cdl.inl"
#include "mcp/Debugger.inl"
#include "mcp/Session.inl"

#include "mcp/GraphicsHistory.inl"
#include "mcp/CodeAnalysis.inl"
#include "mcp/Project.inl"
#include "mcp/Differential.inl"

    Json request(const Json& msg) {
        Json reply = {{"jsonrpc","2.0"},{"id",msg.is_object() ? msg.value("id",Json(nullptr)) : Json(nullptr)}};
        if(!msg.is_object() || !msg.contains("method") || !msg.at("method").is_string() ||
           !msg.contains("jsonrpc") || msg.at("jsonrpc")!="2.0") {
            reply["error"] = {{"code",-32600},{"message","Invalid request"}};
            return reply;
        }
        if(!msg.contains("id")) return nullptr;
        auto& method = msg.at("method");
        if(method=="initialize") {
            reply["result"] = {{"protocolVersion","2025-06-18"},{"capabilities",{{"tools",Json::object()}}},
                               {"serverInfo",{{"name","GeraNES"},{"version",GERANES_VERSION}}}};
        } else if(method=="ping") reply["result"] = Json::object();
        else if(method=="tools/list") {
            Json visible=Json::array();
            for(auto& tool:tools)
                if(!routed || direct(tool.at("name"))) visible.push_back(tool);
            reply["result"]={{"tools",visible}};
        }
        else if(method=="tools/call") {
            try {
                auto& params = msg.at("params");
                auto name = params.at("name").get<std::string>();
                Json args=params.value("arguments",Json::object());
                if(name=="execute_tool") {
                    name=args.at("name").get<std::string>();
                    auto nested=args.value("arguments",Json::object());
                    args=std::move(nested);
                }
                auto result = handlers.at(name)(args);
                const bool media=result.is_object() && result.contains("mimeType") && result.contains("data") &&
                    (result.value("type","")=="image" || result.value("type","")=="audio");
                if(!media) result = {{"type","text"},{"text",result.dump()}};
                reply["result"] = {{"content",Json::array({result})}};
            } catch(const std::exception& e) {
                reply["result"] = {{"isError",true},{"content",Json::array({Json{{"type","text"},{"text",e.what()}}})}};
            }
        } else reply["error"] = {{"code",-32601},{"message","Unknown method"}};
        return reply;
    }

    static std::unique_ptr<McpServer> create(const std::string& path,bool speculative=false) {
        auto server = std::make_unique<McpServer>();
        if(!server->emu.openRom(path)) {
            throw std::runtime_error("Cannot open ROM");
        }
        if(speculative) server->emu.getConsole().cartridge().mapper()->disableBatteryPersistence();
        server->emu.setPaused(true);
        server->directory = std::filesystem::canonical(path).parent_path();
        server->recent.push_front(std::filesystem::path(path).filename().string());
        server->executionTools();
        server->memoryTools();
        server->inspectionTools();
        server->traceTools();
        server->profileTools();
        server->inspectionExtensions();
        server->debuggerTools();
        server->mapperTools();
        server->analysisTools();
        server->reverseTools();
        server->workspaceTools();
        server->graphicsHistoryTools();
        server->codeAnalysisTools();
        server->projectTools();
        server->differentialTools();
        server->cdlTools();
        server->sessionTools();
        return server;
    }

#include "mcp/Transport.inl"
};
} // namespace GeraNES
