    // MCP only captures between instructions, outside the emulation loop.
    // Unlike frame-normalized netplay snapshots, keep pending frame-start
    // input latching, hardware actions and fractional timing intact.
    size_t snapshotHint=0;
    std::vector<uint8_t> captureDebugState() {
        Serialize state;
        if(snapshotHint) state.reserve(snapshotHint);
        emu.serialization(state);
        auto bytes=state.takeData();
        snapshotHint=bytes.size();
        return bytes;
    }

    // A checkpoint never spans an input frame or a client command. Replay
    // therefore needs only the masks stored with that checkpoint.
    struct Boundary {
        uint32_t frame,cycles;
        int scanline,dot;
        uint16_t pc;
        uint8_t a,x,y,sp,status;
        bool operator==(const Boundary&) const = default;
    };
    static constexpr size_t checkpointSpan=128;
    struct Checkpoint {
        std::vector<uint8_t> state;
        int one,two;
        std::vector<Boundary> before;
        std::array<uint64_t,checkpointSpan> ids{};
    };
    static constexpr size_t checkpointBudget=64*1024*1024;
    std::deque<Checkpoint> checkpoints;
    size_t checkpointBytes=0, retainedSteps=0, availableSteps=0, reverseLimit=0;
    bool replaying=false;

    Boundary boundary() {
        auto s=cpu.debugState();
        return {emu.frameCount(),s.cycleCounter,ppu.scanline(),ppu.cycle(),s.pc,s.a,s.x,s.y,s.sp,s.status};
    }

    void clearReverse() {
        checkpoints.clear();
        availableSteps=retainedSteps=checkpointBytes=0;
    }

    size_t reversibleSteps() const { return availableSteps; }

    void recordBoundary(bool newSegment) {
        if(newSegment || checkpoints.empty() || checkpoints.back().before.size()>=checkpointSpan) {
            auto state=captureDebugState();
            if(state.size()>checkpointBudget) throw std::runtime_error("Snapshot exceeds reverse memory budget");
            checkpointBytes+=state.size();
            checkpoints.push_back({std::move(state),pad[0],pad[1],{}});
        }
        auto& current=checkpoints.back();
        current.ids[current.before.size()]=0;
        current.before.push_back(boundary());
        ++retainedSteps;
        while(checkpoints.size()>1 && (checkpointBytes>checkpointBudget ||
              retainedSteps-checkpoints.front().before.size()>=reverseLimit)) {
            checkpointBytes-=checkpoints.front().state.size();
            retainedSteps-=checkpoints.front().before.size();
            checkpoints.pop_front();
        }
        availableSteps=std::min({availableSteps+1,reverseLimit,retainedSteps});
    }

    void setReplayMode(bool active) {
        replaying=active;
        if(active) {
            GeraNESEmu::DebugBreakpointConfig config;
            for(auto& entry:cheats) config.readOverrides.push_back(entry.second);
            config.enabled=!cheats.empty();
            emu.setDebugBreakpointConfig(config);
            emu.setDebugBreakpointsArmed(config.enabled);
            emu.clearDebugBreakpointHit();
        } else {
            configure();
            cdl.dirty=true;
        }
    }

    Json reverseSteps(size_t count) {
        if(count>reversibleSteps()) throw std::invalid_argument("Insufficient instruction history");
        size_t index=checkpoints.size()-1;
        size_t remaining=count;
        while(remaining>checkpoints[index].before.size()) remaining-=checkpoints[index--].before.size();
        const auto& checkpoint=checkpoints[index];
        size_t replay=checkpoint.before.size()-remaining;
        const auto original=captureDebugState();
        int oldOne=pad[0], oldTwo=pad[1];
        bool profile=emu.cpuProfilerEnabled(),ppuTrace=emu.ppuEventTraceEnabled();
        auto restoreSettings=[&]{
            setReplayMode(false);
            emu.setCpuProfilerEnabled(profile);
            emu.enablePpuEventTrace(ppuTrace);
            emu.setPaused(true);
        };
        try {
            setReplayMode(true);
            emu.setCpuProfilerEnabled(false);
            emu.enablePpuEventTrace(false);
            emu.loadStateFromMemory(checkpoint.state);
            pad[0]=checkpoint.one;
            pad[1]=checkpoint.two;
            queueInput();
            for(size_t i=0;i<=replay;++i) {
                if(boundary()!=checkpoint.before[i]) throw std::runtime_error("Reverse replay diverged");
                if(i<replay && !emu.debugStepInstruction(false)) throw std::runtime_error("Reverse replay halted");
            }
        } catch(...) {
            emu.loadStateFromMemory(original);
            pad[0]=oldOne;
            pad[1]=oldTwo;
            restoreSettings();
            throw;
        }
        restoreSettings();
        retainedSteps-=count;
        availableSteps-=count;
        size_t keep=index+(replay!=0);
        while(checkpoints.size()>keep) {
            checkpointBytes-=checkpoints.back().state.size();
            checkpoints.pop_back();
        }
        if(replay) checkpoints.back().before.resize(replay);
        clearAnalysis(false);
        history.clear();
        trace.clear(); transfers.clear(); activeRoutines.clear();
        clearMapperTrace();
        return status();
    }

    void reverseTools() {
        add("set_reverse_steps","Keep up to 8192 instruction boundaries with periodic checkpoints. Zero disables.",
            {{"capacity",integer(0,8192)}},[&](const Json& a){
                clearReverse();
                return reverseLimit=a.at("capacity").get<size_t>();
            },{"capacity"});
        add("get_reverse_status","Available steps, checkpoint count and serialized bytes",{},[&](auto&)->Json{
            return {{"capacity",reverseLimit},{"available",reversibleSteps()},{"checkpoints",checkpoints.size()},
                    {"snapshotBytes",checkpointBytes},{"maxReplay",checkpointSpan-1}};
        });
        add("reverse_to_instruction","Restore immediately before a recorded analysis id or the previous occurrence of a CPU pc. Requires retained reverse history. Optional occurrence counts backwards.",
            {{"id",integer(1,0x7fffffff)},{"pc",integer(0,65535)},{"occurrence",integer(1,8192)}},
            [&](const Json& a)->Json{
                if(a.contains("pc")==a.contains("id")) throw std::invalid_argument("Specify either pc or id");
                const int pc=a.value("pc",-1);
                const auto id=a.value("id",uint64_t(0));
                int occurrence=a.value("occurrence",1);
                size_t steps=0;
                for(auto cp=checkpoints.rbegin();cp!=checkpoints.rend();++cp) {
                    for(size_t i=cp->before.size();i>0 && steps<reversibleSteps();--i) {
                        ++steps;
                        if((id ? cp->ids[i-1]==id : cp->before[i-1].pc==pc) && --occurrence==0) {
                            auto result=reverseSteps(steps);
                            result["stepsBack"]=steps;
                            return result;
                        }
                    }
                }
                throw std::invalid_argument("No matching boundary in reverse history");
            });
        add("reverse_step","Restore an earlier instruction boundary and discard future history",
            {{"count",integer(1,8192)}},[&](const Json& a){ return reverseSteps(a.value("count",1)); });
    }
