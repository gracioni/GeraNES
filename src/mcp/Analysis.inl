    // Per-instruction history uses bus values, never re-reads the cartridge.
    struct Access {
        int address, value, previous;
        uint64_t source;
        uint32_t cycle;
        bool write=false;
        int prg=-1;
    };
    struct Instruction {
        uint64_t id;
        int pc, offset;
        uint32_t frame;
        std::array<uint8_t,3> bytes{};
        unsigned size=0;
        std::vector<Access> bus;
        unsigned readMask=0;
        std::array<uint64_t,5> inputs{};
    };
    bool analyzing=false;
    bool haveOpcode=false;
    uint64_t serial=0;
    std::deque<Instruction> executed, ramWriters;
    std::array<uint64_t,2048> lastWrite{};
#include "Provenance.inl"
    using Reference=std::tuple<int,int,int,int,int>; // PC, PRG offset, destination, kind, target PRG offset
    std::map<Reference,uint64_t> references;
    bool truncatedRefs=false;

    struct Condition {
        std::string field, op;
        int address, value, pc;
    };
    std::optional<Condition> condition;
    std::map<int,std::string> prgLabels;

    void clearAnalysis(bool reverse=true) {
        graphicsWrites.clear(); dmaAddress=-1; dmaTrigger=0;
        executed.clear();
        ramWriters.clear();
        references.clear();
        truncatedRefs=false;
        lastWrite.fill(0);
        registerWriters.fill(0);
        haveOpcode=false;
        if(reverse) clearReverse();
    }

    int analysisOffset(int address) {
        auto& cart=emu.getConsole().cartridge();
        if(address<32768 || !MapperDebugView::supports(cart.mapperId())) return -1;
        int offset=cart.mapper()->mapPrg(address-32768);
        return offset>=0 && offset<cart.prgSize()?offset:-1;
    }

    void addReference(int address,int kind) {
        const auto& ins=executed.back();
        Reference key{ins.pc,ins.offset,address,kind,kind==1?-1:analysisOffset(address)};
        if(references.size()>=65536 && !references.contains(key)) {
            truncatedRefs=true;
            return;
        }
        ++references[key];
    }

    static int canonical(int address) { return address<8192 ? address&2047 : address; }

    void observeRead(uint16_t address,CpuReadKind kind,uint8_t value) {
        if(replaying) return;
        if(kind==CpuReadKind::Dma && dmaTrigger) dmaAddress=address;
        if(kind==CpuReadKind::Opcode) {
            dmaAddress=-1; dmaTrigger=0;
            if(executed.size()==8192) executed.pop_front();
            int offset=analysisOffset(address);
            auto& ins=executed.emplace_back();
            ins.id=++serial;
            if(reverseLimit && !checkpoints.empty())
                checkpoints.back().ids[checkpoints.back().before.size()-1]=ins.id;
            ins.pc=address;
            ins.offset=offset;
            ins.frame=emu.frameCount();
            ins.bytes[ins.size++]=value;
            haveOpcode=true;
        } else if(haveOpcode) {
            auto& ins=executed.back();
            if(kind==CpuReadKind::Operand && ins.size<3) ins.bytes[ins.size++]=value;
            if(kind==CpuReadKind::Data) {
                addReference(canonical(address),0);
                ins.bus.push_back({address,value,-1,address<8192?lastWrite[address&2047]:0,
                                   cpu.debugState().cycleCounter,false,analysisOffset(address)});
            }
        }
    }

    void observeWrite(uint16_t address,uint8_t value) {
        if(replaying) return;
        if(!haveOpcode) {
            if(address<8192) lastWrite[address&2047]=0;
            return;
        }
        if(address==0x4014) dmaTrigger=executed.back().id;
        addReference(canonical(address),1);
        auto& ins=executed.back();
        int old=address<8192 ? int(emu.debugPeekCpuMemory(address)) : -1;
        ins.bus.push_back({address,value,old,0,cpu.debugState().cycleCounter,true});
        if(address<8192) lastWrite[address&2047]=ins.id;
    }

    void finishAnalysis() {
        if(!haveOpcode) {
            // Hardware interrupts and reset have no instruction fetch.
            registerWriters[3]=0;
            return;
        }
        haveOpcode=false;
        auto& ins=executed.back();
        trackRegisters(ins);
        if(std::any_of(ins.bus.begin(),ins.bus.end(),[](const Access& v){ return v.previous>=0; })) {
            if(ramWriters.size()==4096) ramWriters.pop_front();
            ramWriters.push_back(ins);
        }
    }

    static Json physical(int p) { return p<0?Json(nullptr):Json(p); }

    Json instructionInfo(const Instruction& ins) {
        auto line=CPU2A03Debug::disassembleAt(ins.pc,ins.pc,[&](uint16_t p){
            unsigned i=uint16_t(p-ins.pc);
            return i<ins.size ? ins.bytes[i] : uint8_t(0);
        });
        Json result={{"id",ins.id},{"pc",ins.pc},{"prgOffset",physical(ins.offset)},{"frame",ins.frame},
                     {"instruction",line.mnemonic},{"bytes",line.bytes},{"accesses",Json::array()}};
        for(size_t i=0;i<ins.inputs.size();++i) {
            if(!(ins.readMask&(1u<<i))) continue;
            result["registerSources"][registerNames[i]]=ins.inputs[i]?Json(ins.inputs[i]):Json(nullptr);
            if(ins.inputs[i] && !result.contains("registerSource")) result["registerSource"]=ins.inputs[i];
        }
        for(auto& v:ins.bus) {
            Json entry={{"address",v.address},{"value",v.value},{"cycle",v.cycle},{"write",v.write}};
            if(v.prg>=0) entry["prgOffset"]=v.prg;
            if(v.previous>=0) entry["previous"]=v.previous;
            if(v.source) entry["lastWriter"]=v.source;
            result["accesses"].push_back(entry);
        }
        return result;
    }

    bool matchesCondition(const CPU2A03::DebugState& state) {
        if(!condition) return false;
        const auto& c=*condition;
        if(c.pc>=0 && c.pc!=state.pc) return false;
        int actual=c.field=="ram"?emu.debugPeekCpuMemory(c.address):
            c.field=="a"?state.a:c.field=="x"?state.x:c.field=="y"?state.y:
            c.field=="sp"?state.sp:state.status;
        return c.op=="eq"?actual==c.value:c.op=="ne"?actual!=c.value:
            c.op=="lt"?actual<c.value:c.op=="le"?actual<=c.value:
            c.op=="gt"?actual>c.value:actual>=c.value;
    }

    void analysisTools() {
        Json flag={{"type","boolean"}}, addr=integer(0,65535), ram=integer(0,8191);
        add("set_condition","Replace the post-instruction stop condition. RAM requires address. Optional pc restricts the next instruction.",
            {{"field",{{"type","string"},{"enum",{"ram","a","x","y","sp","status"}}}},
             {"op",{{"type","string"},{"enum",{"eq","ne","lt","le","gt","ge"}}}},
             {"address",ram},{"pc",addr},{"value",integer(0,255)}},[&](const Json& a){
                std::string field=a.at("field");
                int address=field=="ram"?a.at("address").get<int>():-1;
                clauses.clear(); expression=nullptr; matchCount=0;
                condition=Condition{field,a.value("op","eq"),address,a.at("value"),a.value("pc",-1)};
                return a;
            },{"field","value"});
        add("clear_condition","Remove conditional stop",{},[&](auto&){ condition.reset(); clauses.clear(); expression=nullptr; matchCount=0; return true; });
        add("set_analysis","Collect RAM history, observed references, JSR edges and register transfers. Slower.",
            {{"enabled",flag},{"clear",flag}},[&](const Json& a){
                if(a.value("clear",false)) clearAnalysis(false);
                if(!analyzing && a.at("enabled").get<bool>()) {
                    registerWriters.fill(0);
                    lastWrite.fill(0);
                }
                analyzing=a.at("enabled");
                if(analyzing) emu.setCpuReadObserver([this](uint16_t p,CpuReadKind k,uint8_t v){ observeRead(p,k,v); });
                else emu.setCpuReadObserver({});
                configureGraphicsObservers();
                setMapperTracing(mapperTracing);
                return analyzing;
            },{"enabled"});
        add("get_write_history","Latest instructions writing internal RAM. Optional address matches mirrors too.",
            {{"address",ram},{"count",integer(1,256)}},[&](const Json& a){
                Json out=Json::array();
                for(auto it=ramWriters.rbegin();it!=ramWriters.rend() && int(out.size())<a.value("count",20);++it) {
                    for(auto& v:it->bus) if(v.previous>=0 && (!a.contains("address") ||
                        canonical(v.address)==canonical(a.at("address")))) {
                        out.push_back(instructionInfo(*it));
                        break;
                    }
                }
                return out;
            });
        add("trace_value","Follow recorded inputs from the latest observed RAM writer. Includes address dependencies.",
            {{"address",ram},{"limit",integer(1,128)}},[&](const Json& a)->Json{
                uint64_t id=lastWrite[canonical(a.at("address"))];
                return followInputs(id,a.value("limit",32));
            },{"address"});
        add("trace_register","Trace the last recorded source of A, X, Y, stack pointer or carry.",
            {{"register",{{"type","string"},{"enum",registerNames}}},{"limit",integer(1,128)}},
            [&](const Json& a){
                auto name=a.at("register").get<std::string>();
                auto it=std::find(registerNames.begin(),registerNames.end(),name);
                return followInputs(registerWriters.at(it-registerNames.begin()),a.value("limit",32));
            },{"register"});
        add("get_execution_history","Recent recorded instructions newest first. Filter by PC or physical PRG offset. Pass beforeId for older entries.",
            {{"pc",addr},{"offset",integer(0,0x7fffffff)},{"beforeId",integer(1,0x7fffffff)},{"count",integer(1,128)}},
            [&](const Json& a){
                Json out=Json::array();
                const int pc=a.value("pc",-1), offset=a.value("offset",-1);
                const uint64_t before=a.value("beforeId",uint64_t(0));
                for(auto it=executed.rbegin();it!=executed.rend() && int(out.size())<a.value("count",16);++it) {
                    if((before && it->id>=before) || (pc>=0 && it->pc!=pc) || (offset>=0 && it->offset!=offset)) continue;
                    out.push_back(instructionInfo(*it));
                }
                return out;
            });
        Json busArgs={{"first",addr},{"last",addr},{"value",integer(0,255)},{"mask",integer(0,255)},{"write",flag}};
        auto stopArgs=busArgs;
        stopArgs["frames"]=integer(1,3600);
        add("run_until_access","With analysis enabled, stop after a matching instruction data access. Inclusive first/last, optional write and masked value. Default 60 frames.",
            stopArgs,[&](const Json& a) {
                if(!analyzing) throw std::invalid_argument("Enable analysis first");
                BusFilter filter(a);
                return advance(a.value("frames",60),0,-1,-1,-1,-1,-1,{},&filter);
            });
        busArgs["count"]=integer(1,256);
        add("get_bus_history","Recent instruction data accesses newest first, including I/O writes. Match raw CPU addresses and optional masked value.",
            busArgs,[&](const Json& a){
                const BusFilter filter(a);
                const int count=a.value("count",32);
                Json out=Json::array();
                for(auto it=executed.rbegin();it!=executed.rend() && int(out.size())<count;++it) {
                    for(auto v=it->bus.rbegin();v!=it->bus.rend() && int(out.size())<count;++v) {
                        if(!filter.matches(v->address,v->value,v->write)) continue;
                        out.push_back({{"id",it->id},{"pc",it->pc},{"prgOffset",physical(it->offset)},
                            {"frame",it->frame},{"cycle",v->cycle},{"address",v->address},
                            {"write",v->write},{"value",v->value},{"previous",physical(v->previous)}});
                    }
                }
                return out;
            });
        add("get_execution_hotspots","Most frequent PC and physical PRG pairs in retained analysis history.",
            {{"count",integer(1,256)}},[&](const Json& a){
                std::map<std::pair<int,int>,int> counts;
                for(const auto& ins:executed) ++counts[{ins.pc,ins.offset}];
                std::vector<std::pair<int,std::pair<int,int>>> rows;
                for(auto& [key,n]:counts) rows.emplace_back(n,key);
                std::sort(rows.rbegin(),rows.rend());
                Json out=Json::array();
                for(auto& [n,key]:rows) {
                    if(int(out.size())==a.value("count",32)) break;
                    out.push_back({{"pc",key.first},{"prgOffset",physical(key.second)},{"count",n}});
                }
                return Json{{"entries",out},{"instructions",executed.size()}};
            });
        for(int query=0;query<3;++query) {
            const bool calls=query==1, byOffset=query==2;
            Json props={{"count",integer(1,512)}};
            if(byOffset) props["offset"]=integer(0,0x7fffffff);
            else if(!calls) props["address"]=addr;
            add(byOffset?"get_prg_xrefs":calls?"get_call_graph":"get_xrefs",byOffset?"Observed data reads and JSR calls to a physical PRG offset across CPU aliases":calls?"Observed JSR call sites and targets":"Observed CPU data reads, writes and calls targeting address",
                props,[&,calls,byOffset](const Json& a)->Json{
                    Json out=Json::array();
                    bool truncated=truncatedRefs;
                    for(auto& [key,count]:references) {
                        auto [pc,offset,dest,kind,targetOffset]=key;
                        if(byOffset ? targetOffset!=a.at("offset").get<int>() : calls ? kind!=2 : dest!=(kind==2?a.at("address").get<int>():canonical(a.at("address")))) continue;
                        if(int(out.size())>=a.value("count",128)) { truncated=true; break; }
                        out.push_back({{"pc",pc},{"prgOffset",physical(offset)},{"target",dest},{"targetPrgOffset",physical(targetOffset)},
                                       {"type",kind==2?"call":kind?"write":"read"},{"count",count}});
                    }
                    return {{"entries",out},{"truncated",truncated}};
                },calls?std::vector<std::string>{}:std::vector<std::string>{byOffset?"offset":"address"});
        }
    }
