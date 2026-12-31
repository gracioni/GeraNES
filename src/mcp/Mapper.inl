    std::deque<Json> mapperTrace;
    std::deque<Json> mapperIrqTrace;
    bool mapperIrqBefore = false;
    bool mapperTracing = false;

    void clearMapperTrace() {
        mapperTrace.clear();
        mapperIrqTrace.clear();
    }

    int mapperFirst = 0x8000, mapperLast = 0xffff;
    uint16_t mapperPc = 0;
    Json mapperEntry;
    int prgStop = -1;

    MapperDebugView mapperView() { return MapperDebugView(emu.getConsole().cartridge()); }

    uint8_t peekCpu(uint16_t address) {
        // A PRG read can latch a different bank on mapper 234.
        if(address>=0xff80 && emu.getConsole().cartridge().mapperId()==234) {
            auto view=mapperView();
            return view.read("prg",view.offset(true,address));
        }
        return emu.debugPeekCpuMemory(address);
    }

    uint8_t peekPattern(int address) {
        auto id=emu.getConsole().cartridge().mapperId();
        // These boards can advance latches, consume a blocked read or change
        // the PRG bank on a CHR fetch. Inspect the selected storage directly.
        if(address<8192 && (id==5 || id==9 || id==10 || id==165 ||
                            id==181 || id==185 || id==245)) {
            auto view=mapperView();
            const int offset=view.offset(false,address);
            if(offset<0 && (id==181 || id==185)) return 0xff;
            return view.read(view.region(false,address),offset);
        }
        return ppu.debugPeekPpuMemory(address);
    }

    void setMapperTracing(bool enabled) {
        mapperTracing=enabled;
        mapperEntry=nullptr;
        if(!enabled && !analyzing) {
            emu.clearExternalCpuIoHandlers();
            return;
        }
        // The existing hook runs before the native write. Never consume it.
        emu.setExternalCpuIoHandlers([this](uint16_t address,uint8_t value){
            if(replaying) return false;
            if(analyzing) observeWrite(address,value);
            if(!mapperTracing || address<mapperFirst || address>mapperLast) return false;
            if(mapperEntry.is_null()) {
                auto view=mapperView();
                int offset=view.offset(true,mapperPc);
                mapperEntry={{"frame",emu.frameCount()},{"pc",mapperPc},
                             {"prgOffset",offset<0?Json(nullptr):Json(offset)},{"before",view.banks()}};
            }
            mapperEntry["writes"].push_back({{"address",address},{"value",value},
                {"cycle",cpu.debugState().cycleCounter},{"scanline",ppu.scanline()},{"dot",ppu.cycle()}});
            return false;
        },{});
    }

    void finishMapperInstruction() {
        // Sample independently of the register write filter. A counter can
        // assert IRQ during an instruction that never touches the cartridge.
        const bool irq=emu.getConsole().cartridge().getInterruptFlag();
        if(irq!=mapperIrqBefore) {
            const auto state=cpu.debugState();
            if(mapperIrqTrace.size()==1024) mapperIrqTrace.pop_front();
            mapperIrqTrace.push_back({{"asserted",irq},{"pc",mapperPc},{"nextPc",state.pc},
                {"frame",emu.frameCount()},{"cycle",state.cycleCounter},
                {"scanline",ppu.scanline()},{"dot",ppu.cycle()}});
        }
        if(mapperEntry.is_null()) return;
        mapperEntry["after"]=mapperView().banks();
        mapperEntry["banksChanged"]=mapperEntry["after"]!=mapperEntry["before"];
        if(mapperTrace.size()==1024) mapperTrace.pop_front();
        mapperTrace.push_back(std::move(mapperEntry));
        mapperEntry=nullptr;
    }

    void mapperTools() {
        Json flag={{"type","boolean"}};
        Json physical=integer(0,0x7fffffff);
        Json region={{"type","string"},{"enum",{"prg","chr","chrRam"}}};
        add("get_mapper_status","Mapper registers, IRQ, mirroring, PRG slots from $8000 and CHR slots from $0000",
            {},[&](auto&){ return mapperView().status(); });
        add("translate_mapper_address","Resolve a CPU $8000-$FFFF or PPU $0000-$1FFF address to a bank and byte offset",
            {{"bus",{{"type","string"},{"enum",{"cpu","ppu"}}}},{"address",integer(0,65535)}},
            [&](const Json& a){ return mapperView().translate(a.at("bus")=="cpu",a.at("address")); },{"bus","address"});
        add("find_mapped_addresses","Find all current CPU or PPU aliases of a physical cartridge byte, including mirrors.",
            {{"region",region},{"offset",physical}},[&](const Json& a)->Json{
                auto& cart=emu.getConsole().cartridge();
                if(!MapperDebugView::supports(cart))
                    throw std::invalid_argument("Unsupported mapper");
                const auto view=mapperView();
                const std::string area=a.at("region");
                const int offset=a.at("offset");
                if(offset>=view.size(area)) throw std::invalid_argument("Outside cartridge region");
                const bool prg=area=="prg";
                const MapperDebugView::Mapping target{offset,area=="chrRam"};
                Json addresses=Json::array();
                for(int addr=prg?32768:0;addr<(prg?65536:8192);++addr)
                    if(MapperDebugView::mappingAt(cart,addr)==target) addresses.push_back(addr);
                return {{"bus",prg?"cpu":"ppu"},{"addresses",addresses}};
            },{"region","offset"});
        Json pattern={{"type","array"},{"items",integer(-1,255)},{"minItems",1},{"maxItems",128}};
        add("search_cartridge","Find overlapping physical byte patterns across banks. Use -1 for wildcard bytes. Resume with offset=nextOffset until null.",
            {{"region",region},{"pattern",pattern},{"offset",physical},{"count",integer(1,256)}},
            [&](const Json& a)->Json{
                const auto view=mapperView();
                const std::string area=a.at("region");
                const auto bytes=a.at("pattern").get<std::vector<int>>();
                const int start=a.value("offset",0), limit=a.value("count",32);
                const int size=view.size(area), length=int(bytes.size());
                if(start>=size) throw std::invalid_argument("Outside cartridge region");
                if(std::all_of(bytes.begin(),bytes.end(),[](int v){return v<0;}))
                    throw std::invalid_argument("Specify at least one literal byte");
                // Bound work per request and read the overlap beyond the page
                // so matches spanning a page boundary are returned exactly once.
                const int candidates=std::max(0,size-length+1-start);
                const int page=std::min(candidates,65536);
                std::vector<uint8_t> data;
                if(page) {
                    data.reserve(page+length-1);
                    for(int i=0;i<page+length-1;++i) data.push_back(view.read(area,start+i));
                }
                Json hits=Json::array();
                int i=0;
                for(;i<page && int(hits.size())<limit;++i) {
                    if(std::equal(bytes.begin(),bytes.end(),data.begin()+i,
                       [](int expected,uint8_t actual){return expected<0 || expected==actual;}))
                        hits.push_back(start+i);
                }
                return {{"offsets",hits},{"nextOffset",i<candidates?Json(start+i):Json(nullptr)}};
            },{"region","pattern"});
        add("find_prg_references","Scan all PRG banks for encoded CPU operands. Candidates include data. Filter by kind or CDL opcode coverage. Resume at nextOffset.",
            {{"address",integer(0,65535)},{"offset",physical},{"count",integer(1,256)},
             {"executedOnly",flag},{"kind",{{"type","string"},{"enum",{"all","call","jump","pointer","data","indexed"}}}}},
            [&](const Json& a){return prgReferences(a);},{"address"});
        add("run_until_bank_change","Stop after the mapping changes at a CPU PRG ($8000-$FFFF) or PPU CHR ($0000-$1FFF) address. Default 60 frames.",
            {{"address",integer(0,65535)},{"frames",integer(1,3600)}},[&](const Json& a){
                int address=a.at("address");
                if(address>=0x2000 && address<0x8000)
                    throw std::invalid_argument("Expected a PRG or CHR address");
                if(!MapperDebugView::supports(emu.getConsole().cartridge()))
                    throw std::invalid_argument("Unknown mapper mapping");
                return advance(a.value("frames",60),0,-1,-1,address);
            },{"address"});
        add("read_cartridge","Read physical bytes without switching banks. Offset relative to selected region.",
            {{"region",region},{"offset",physical},{"length",integer(1,4096)}},[&](const Json& a){
                auto view=mapperView();
                std::string area=a.at("region");
                int p=a.at("offset"), n=a.at("length");
                if(p>view.size(area)-n) throw std::invalid_argument("Outside cartridge region");
                Json bytes=Json::array();
                for(int i=0;i<n;++i) bytes.push_back(view.read(area,p+i));
                return bytes;
            },{"region","offset","length"});
        add("disassemble_prg","Decode physical PRG bytes, including unmapped banks. Supply the intended CPU address for relative branches.",
            {{"offset",physical},{"address",integer(32768,65535)},{"count",integer(1,256)}},[&](const Json& a){
                auto view=mapperView();
                int p=a.at("offset"), start=a.at("address");
                if(p>=view.size("prg")) throw std::invalid_argument("Outside PRG");
                Json out=Json::array();
                for(int i=0;i<a.value("count",16) && start<=65535 && p<view.size("prg");++i) {
                    auto line=CPU2A03Debug::disassembleAround(start,0,0,[&](uint16_t addr){
                        int delta=uint16_t(addr-start);
                        return delta<view.size("prg")-p?view.read("prg",p+delta):uint8_t(0);
                    }).front();
                    if(line.size>view.size("prg")-p || start+line.size>65536) break;
                    out.push_back({{"offset",p},{"address",start},{"label",prgLabels.contains(p)?prgLabels.at(p):""},{"bytes",line.bytes},{"instruction",line.mnemonic}});
                    p+=line.size;
                    start+=line.size;
                }
                return out;
            },{"offset","address"});
        add("set_mapper_trace","Trace mapper IRQ transitions and CPU writes grouped by instruction. Defaults to $8000-$FFFF. Include expansion registers with first=16416.",
            {{"enabled",flag},{"first",integer(0x4020,65535)},{"last",integer(0x4020,65535)},{"clear",flag}},
            [&](const Json& a){
                int lo=a.value("first",32768), hi=a.value("last",65535);
                if(hi<lo) throw std::invalid_argument("Reversed range");
                mapperFirst=lo;
                mapperLast=hi;
                if(a.value("clear",false)) clearMapperTrace();
                setMapperTracing(a.at("enabled"));
                return mapperTracing;
            },{"enabled"});
        add("get_mapper_irq_trace","Recent mapper IRQ transitions sampled after instructions, oldest first. Enable with set_mapper_trace.",
            {{"count",integer(1,256)},{"asserted",flag}},[&](const Json& a){
                std::deque<Json> result;
                const int count=a.value("count",16);
                for(auto it=mapperIrqTrace.rbegin();it!=mapperIrqTrace.rend() && int(result.size())<count;++it)
                    if(!a.contains("asserted") || it->at("asserted")==a.at("asserted")) result.push_front(*it);
                return result;
            });
        add("get_mapper_trace","Recent writes, CPU PC and bank maps before and after each instruction, oldest first",
            {{"count",integer(1,256)},{"changesOnly",flag}},[&](const Json& a){
                std::deque<Json> result;
                for(auto it=mapperTrace.rbegin();it!=mapperTrace.rend() && int(result.size())<a.value("count",16);++it)
                    if(!a.value("changesOnly",false) || it->at("banksChanged")==true) result.push_front(*it);
                return result;
            });
        add("set_prg_breakpoint","Stop at a physical PRG byte regardless of mapped CPU slot. Disable with enabled=false.",
            {{"offset",physical},{"enabled",flag}},[&](const Json& a){
                if(!a.value("enabled",true)) return prgStop=-1;
                auto view=mapperView();
                int p=a.at("offset");
                if(p>=view.size("prg") || !view.banks().at("supported").get<bool>())
                    throw std::invalid_argument("Unknown PRG mapping or invalid offset");
                return prgStop=p;
            });
    }

    Json prgReferences(const Json& args) {
        const auto view=mapperView();
        const int size=view.size("prg"), first=args.value("offset",0);
        if(first>=size) throw std::invalid_argument("Outside PRG");
        const int target=args.at("address"), limit=args.value("count",32);
        const auto filter=args.value("kind","all");
        const bool executedOnly=args.value("executedOnly",false);
        if(executedOnly && cdl.prg.empty()) throw std::invalid_argument("Collect or load CDL first");
        const int end=first+std::min(65536,size-first);
        std::vector<uint8_t> bytes;
        const int n=end-first+std::min(2,size-end);
        bytes.reserve(n);
        for(int i=0;i<n;++i) bytes.push_back(view.read("prg",first+i));
        Json hits=Json::array();
        int p=first;
        for(;p<end && int(hits.size())<limit;++p) {
            const bool observed=size_t(p)<cdl.prg.size() && (cdl.prg[p]&Op);
            if(executedOnly && !observed) continue;
            const int i=p-first;
            if(i+1>=n || bytes[i+1]!=(target&255)) continue;
            const uint8_t op=bytes[i];
            const char* kind;
            bool wide=false;
            switch(addrMode[op]) {
                case AddrMode::Abs:
                    wide=true;
                    kind=op==0x20?"call":op==0x4c?"jump":"data";
                    break;
                case AddrMode::AbsX: case AddrMode::AbsXW:
                case AddrMode::AbsY: case AddrMode::AbsYW:
                    wide=true;
                    kind="indexed";
                    break;
                case AddrMode::Ind: wide=true; kind="pointer"; break;
                case AddrMode::IndX: case AddrMode::IndY: case AddrMode::IndYW:
                    kind="pointer";
                    break;
                case AddrMode::Zero: kind="data"; break;
                case AddrMode::ZeroX: case AddrMode::ZeroY: kind="indexed"; break;
                default: continue; // Immediate values and relative displacements are not addresses.
            }
            if(filter!="all" && filter!=kind) continue;
            if(wide ? (i+2>=n || bytes[i+2]!=(target>>8)) : target>255) continue;
            auto line=CPU2A03Debug::disassembleAt(0,0,[&](uint16_t pos){return i+pos<n ? bytes[i+pos] : uint8_t(0);});
            hits.push_back({{"offset",p},{"bank8k",p/8192},{"kind",kind},{"bytes",line.bytes},
                            {"instruction",line.mnemonic},{"opcodeObserved",observed}});
        }
        return {{"entries",hits},{"nextOffset",p<size?Json(p):Json(nullptr)}};
    }
