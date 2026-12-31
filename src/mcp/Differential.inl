    // Both paths start at the same paused boundary. Compare by step ordinal,
    // then let each finish its own frame budget after control flow diverges.
    struct Experiment {
        std::unique_ptr<McpServer> machine;
        std::vector<int> writes;
        std::set<std::pair<int,int>> calls;
        unsigned frames=0,steps=0;
        bool inputDue=true;
        int pc=-1,offset=-1,opcode=-1;

        void initialize(McpServer& origin,const std::vector<uint8_t>& state,int one,int two) {
            machine=origin.analysisCopy();
            auto& m=*machine;
            m.emu.loadStateFromMemory(state);
            m.cheats=origin.cheats;
            m.configure();
            m.pad[0]=one;
            m.pad[1]=two;
            m.prepareCdl();
            m.setCdl(true);
            m.emu.setExternalCpuIoHandlers([this](uint16_t address,uint8_t){
                if(address<8192) writes.push_back(address&2047);
                if(address>=0x4020) machine->cdl.dirty=true;
                return false;
            },{});
            m.emu.setPaused(false);
        }
        void step() {
            auto& m=*machine;
            writes.clear();
            if(inputDue) m.queueInput();
            auto frame=m.emu.frameCount();
            pc=m.cpu.debugState().pc;
            offset=m.analysisOffset(pc);
            bool fetch=m.cpu.debugOpcodeFetchPending();
            if(!m.emu.debugStepInstruction(false)) throw std::runtime_error("Experiment halted");
            auto s=m.cpu.debugState();
            opcode=fetch?s.opcode:-1;
            if(opcode==0x20) calls.emplace(s.pc,m.analysisOffset(s.pc));
            inputDue=frame!=m.emu.frameCount();
            frames+=inputDue;
            ++steps;
        }
        Json point() {
            return {{"pc",pc},{"offset",physical(offset)},{"opcode",physical(opcode)},
                    {"after",machine->status()}};
        }
    };

    Json comparePaths(const Json& a) {
        const unsigned frames=a.value("frames",1);
        const int limit=a.value("limit",32);
        auto state=captureDebugState();
        Experiment left,right;
        left.initialize(*this,state,a.at("left"),a.value("leftP2",pad[1]));
        right.initialize(*this,state,a.at("right"),a.value("rightP2",pad[1]));
        Json cpuDiff=nullptr,flow=nullptr,ramDiff=nullptr;
        auto& l=*left.machine;
        auto& r=*right.machine;
        for(unsigned step=1;left.frames<frames || right.frames<frames;++step) {
            if(step>2500000) throw std::runtime_error("Experiment step budget exceeded");
            const bool runL=left.frames<frames, runR=right.frames<frames;
            if(runL) left.step();
            if(runR) right.step();
            if(runL && runR) {
                if(flow.is_null() && (left.pc!=right.pc || left.offset!=right.offset || left.opcode!=right.opcode))
                    flow={{"step",step},{"left",left.point()},{"right",right.point()}};
                if(cpuDiff.is_null() && l.boundary()!=r.boundary())
                    cpuDiff={{"step",step},{"left",left.point()},{"right",right.point()}};
                if(ramDiff.is_null()) {
                    for(const auto* writes:{&left.writes,&right.writes}) {
                        for(int address:*writes) {
                            int x=l.emu.debugPeekCpuMemory(address), y=r.emu.debugPeekCpuMemory(address);
                            if(x!=y) {
                                ramDiff={{"step",step},{"address",address},{"left",x},{"right",y},
                                         {"leftPc",left.pc},{"rightPc",right.pc}};
                                break;
                            }
                        }
                        if(!ramDiff.is_null()) break;
                    }
                }
            }
        }
        auto exclusive=[&](Experiment& x,Experiment& y){
            Json calls=Json::array(),code=Json::array();
            int callCount=0,bytes=0;
            for(auto key:x.calls) if(!y.calls.contains(key)) {
                if(callCount++<limit) calls.push_back({{"pc",key.first},{"offset",physical(key.second)}});
            }
            const auto& prg=x.machine->cdl.prg;
            for(size_t i=0;i<prg.size();++i) if((prg[i]&Op) && !(y.machine->cdl.prg[i]&Op)) {
                if(bytes++<limit) code.push_back(i);
            }
            return Json{{"steps",x.steps},{"uniqueCalls",calls},{"uniqueCallCount",callCount},
                        {"uniqueOpcodes",code},{"uniqueOpcodeCount",bytes}};
        };
        auto differences=[&](const std::string& area,int size){
            Json entries=Json::array();
            int total=0;
            for(int i=0;i<size;++i) {
                int x=l.sampleByte(area,i),y=r.sampleByte(area,i);
                if(x!=y && total++<limit) entries.push_back({{"address",i},{"left",x},{"right",y}});
            }
            return Json{{"entries",entries},{"count",total}};
        };
        return {{"frames",frames},{"firstCpu",cpuDiff},{"firstFlow",flow},{"firstRam",ramDiff},
                {"left",exclusive(left,right)},{"right",exclusive(right,left)},
                {"ram",differences("ram",2048)},{"oam",differences("oam",256)},{"ppu",differences("ppu",16384)}};
    }

    void differentialTools() {
        Json mask=integer(0,255);
        add("compare_input_paths","Compare two held player-one masks from the paused state on isolated machines. First divergent step, physical opcode and JSR differences, final RAM, PPU and OAM.",
            {{"left",mask},{"right",mask},{"leftP2",mask},{"rightP2",mask},{"frames",integer(1,120)},{"limit",integer(1,256)}},
            [&](const Json& a){return comparePaths(a);},{"left","right"});
    }
