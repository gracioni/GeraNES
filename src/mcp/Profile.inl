    // Keep MCP attribution local: an address can be reused by many physical banks.
    using Routine=std::pair<int,int>;
    struct RoutineStats {
        uint64_t calls=0, completed=0, inclusive=0, exclusive=0, returnedCycles=0, minimum=0, maximum=0;
    };
    struct ActiveRoutine { Routine key; uint64_t start; };
    std::map<Routine,RoutineStats> routines;
    std::vector<ActiveRoutine> activeRoutines;
    uint64_t profileCycles=0, profileFrames=0;
    bool profiling=false, profileTruncated=false;

    void enterRoutine(int pc,int offset) {
        if(activeRoutines.size()>=256 || (routines.size()>=65536 && !routines.contains({pc,offset}))) {
            profileTruncated=true;
            profiling=false;
            activeRoutines.clear();
            return;
        }
        activeRoutines.push_back({{pc,offset},profileCycles});
        ++routines[{pc,offset}].calls;
    }

    void recordProfile(const CPU2A03::DebugState& before,int offset,bool fetch,bool frameEnded) {
        auto after=cpu.debugState();
        const uint32_t cycles=after.cycleCounter-before.cycleCounter;
        if(!cycles) return;
        if(activeRoutines.empty()) enterRoutine(before.pc,offset);
        if(!profiling) return;
        profileCycles+=cycles;
        profileFrames+=frameEnded;
        for(const auto& entry:activeRoutines) routines.at(entry.key).inclusive+=cycles;
        auto& current=routines.at(activeRoutines.back().key);
        current.exclusive+=cycles;
        if(!fetch || after.opcode==0 || after.opcode==0x20) {
            enterRoutine(after.pc,analysisOffset(after.pc));
        } else if(after.opcode==0x60 || after.opcode==0x40) {
            auto spent=profileCycles-activeRoutines.back().start;
            if(!current.completed || spent<current.minimum) current.minimum=spent;
            current.maximum=std::max(current.maximum,spent);
            current.returnedCycles+=spent;
            ++current.completed;
            activeRoutines.pop_back();
        }
    }

    void profileTools() {
        Json flag={{"type","boolean"}};
        add("set_profiler","Collect bank-aware CPU routine costs. Clear to start a new measurement.",
            {{"enabled",flag},{"clear",flag}},[&](const Json& a){
                if(a.value("clear",false)) {
                    routines.clear();
                    activeRoutines.clear();
                    profileCycles=profileFrames=0;
                    profileTruncated=false;
                }
                if(!a.at("enabled").get<bool>()) activeRoutines.clear();
                return profiling=a.at("enabled").get<bool>();
            },{"enabled"});
        add("get_profiler_data","Routine cycles by CPU address and entry PRG offset. Use summary=true for totals and rows.",
            {{"sort",{{"type","string"},{"enum",{"exclusive","inclusive","calls","average","max","min"}}}},
             {"summary",flag},{"count",integer(1,1024)},{"bank8k",integer(0,262143)}},[&](const Json& a)->Json{
                const auto sort=a.value("sort","exclusive");
                const int bank=a.value("bank8k",-1);
                auto average=[](const RoutineStats& s){return s.completed?double(s.returnedCycles)/s.completed:0.;};
                auto metric=[&](const RoutineStats& s)->double {
                    if(sort=="average") return average(s);
                    if(sort=="calls") return s.calls;
                    if(sort=="inclusive") return s.inclusive;
                    if(sort=="min") return s.minimum;
                    if(sort=="max") return s.maximum;
                    return s.exclusive;
                };
                std::vector<Routine> keys;
                for(auto& [key,stats]:routines)
                    if(bank<0 || (key.second>=0 && key.second/8192==bank)) keys.push_back(key);
                std::stable_sort(keys.begin(),keys.end(),[&](auto x,auto y){return metric(routines.at(x))>metric(routines.at(y));});
                auto percent=[&](uint64_t cycles){return profileCycles?100.*cycles/profileCycles:0.;};
                Json rows=Json::array();
                for(auto [pc,p]:keys) {
                    if(int(rows.size())>=a.value("count",100)) break;
                    auto& s=routines.at({pc,p});
                    std::string label=prgLabels.contains(p)?prgLabels.at(p):symbols.contains(pc)?symbols.at(pc):"";
                    rows.push_back({{"address",pc},{"prgOffset",physical(p)},{"bank8k",p<0?Json(nullptr):Json(p/8192)},
                        {"symbol",label},{"calls",s.calls},{"completed",s.completed},{"inclusive",s.inclusive},
                        {"exclusive",s.exclusive},{"inclusivePercent",percent(s.inclusive)},{"exclusivePercent",percent(s.exclusive)},
                        {"min",s.completed?Json(s.minimum):Json(nullptr)},{"max",s.completed?Json(s.maximum):Json(nullptr)},
                        {"average",s.completed?Json(average(s)):Json(nullptr)}});
                }
                if(!a.value("summary",false)) return rows;
                return {{"entries",rows},{"totalCycles",profileCycles},{"frames",profileFrames},{"collecting",profiling},
                        {"functionCount",routines.size()},{"truncated",profileTruncated}};
            });
    }
