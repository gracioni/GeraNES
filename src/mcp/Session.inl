    std::filesystem::path localFile(const std::string& name,const std::string& extension,bool create=false) {
        namespace fs = std::filesystem;
        fs::path leaf(name);
        if(leaf.has_parent_path() || leaf.has_root_path() || leaf.extension()!=extension ||
           name.find_first_of("/\\:")!=std::string::npos || name.find(char(0))!=std::string::npos)
            throw std::invalid_argument("Expected local filename ending in "+extension);
        auto file = directory/leaf;
        auto info = fs::symlink_status(file);
        if(create ? fs::exists(info) : !fs::is_regular_file(info))
            throw std::runtime_error(create?"Choose an unused filename":"Expected regular file");
        return file;
    }

    Json button(const Json& a,bool stopOnNewCode=false,const std::function<bool()>& onFrame={}) {
        auto run=[&](int frames){
            return advance(frames,0,-1,-1,-1,stopOnNewCode?0:-1,int(cdl.prg.size())-1,onFrame);
        };
        static const std::vector<std::string> keys={"a","b","select","start","up","down","left","right"};
        int& mask=pad[a.value("player",1)-1];
        auto action=a.at("action");
        if(action=="wait") return run(a.value("frames",1));
        if(action=="masks") {
            const int one=a.at("p1"), two=a.at("p2");
            pad[0]=one;
            pad[1]=two;
            return run(a.value("frames",1));
        }
        auto it=std::find(keys.begin(),keys.end(),a.at("button").get<std::string>());
        if(it==keys.end()) throw std::invalid_argument("Unknown button");
        int bit=1<<std::distance(keys.begin(),it);
        if(action=="release") mask &= ~bit;
        else mask |= bit;
        if(action=="tap" || action=="press_and_release") {
            auto result=run(a.value("frames",2));
            mask &= ~bit;
            result["pads"]=pad;
            return result;
        }
        return status();
    }

    void sessionTools() {
        Json flag={{"type","boolean"}};
        Json file={{"filename",{{"type","string"},{"maxLength",128}}}};
        Json cmd={{"player",integer(1,2)},{"frames",integer(1,3600)},
                  {"button",{{"type","string"},{"enum",{"a","b","select","start","up","down","left","right"}}}},
                  {"action",{{"type","string"},{"enum",{"press","release","tap","press_and_release","wait"}}}}};
        add("controller_button","Hold, release, tap (default two frames), or wait. Button required except wait.",
            cmd,[&](const Json& a){ return button(a); },{"action"});
        cmd["action"]["enum"].push_back("masks");
        cmd["p1"]=integer(0,255);
        cmd["p2"]=integer(0,255);
        Json command={{"type","object"},{"properties",cmd},{"required",{"action"}},{"additionalProperties",false}};
        add("controller_macro","Run up to 3600 frames. Action masks holds p1 and p2 together. sampleRam records command values. trackRamChanges logs changed frames. stopOnRamChange stops on the first. stopOnNewCode requires CDL.",
            {{"commands",{{"type","array"},{"items",command},{"minItems",1},{"maxItems",256}}},
             {"sampleRam",{{"type","array"},{"items",integer(0,2047)},{"minItems",1},{"maxItems",32}}},
             {"trackRamChanges",flag},{"stopOnRamChange",flag},{"stopOnNewCode",flag}},
            [&](const Json& a){
                const bool novel=a.value("stopOnNewCode",false);
                if(novel && !cdl.enabled) throw std::invalid_argument("Enable CDL first");
                const auto addresses=a.value("sampleRam",std::vector<int>{});
                const bool stopOnChange=a.value("stopOnRamChange",false);
                const bool track=stopOnChange || a.value("trackRamChanges",false);
                if(track && addresses.empty()) throw std::invalid_argument("RAM monitoring requires sampleRam");
                int total=0;
                // Validate the whole sequence before changing either pad.
                for(const auto& item:a.at("commands")) {
                    const auto& action=item.at("action");
                    if(action=="masks") {
                        if(!item.contains("p1") || !item.contains("p2"))
                            throw std::invalid_argument("masks requires p1 and p2");
                    } else if(action!="wait" && !item.contains("button"))
                        throw std::invalid_argument("Missing button");
                    if(action=="wait" || action=="masks") total+=item.value("frames",1);
                    if(action=="tap" || action=="press_and_release") total+=item.value("frames",2);
                }
                if(total>3600) throw std::invalid_argument("Macro exceeds frame budget");
                Json result, samples=Json::array();
                int index=0, advanced=0;
                auto readValues=[&](){
                    std::vector<uint8_t> values;
                    values.reserve(addresses.size());
                    for(int address:addresses) values.push_back(emu.debugPeekCpuMemory(address));
                    return values;
                };
                Json changes=Json::array();
                int changedFrames=0;
                std::function<bool()> onFrame;
                std::vector<uint8_t> initial;
                if(track) {
                    initial=readValues();
                    onFrame=[&,previous=initial]() mutable {
                        auto current=readValues();
                        if(previous==current) return false;
                        ++changedFrames;
                        if(changes.size()<256)
                            changes.push_back({{"frame",emu.frameCount()},{"commandIndex",index},
                                               {"pc",cpu.debugState().pc},{"values",current}});
                        previous=std::move(current);
                        return stopOnChange;
                    };
                }
                for(const auto& item:a.at("commands")) {
                    result=button(item,novel,onFrame);
                    advanced+=result.value("framesAdvanced",0);
                    result["commandIndex"]=index++;
                    if(!addresses.empty()) {
                        samples.push_back({{"frame",emu.frameCount()},{"pc",result.at("pc")},{"values",readValues()}});
                    }
                    if(result.value("reason","limit")!="limit") break;
                }
                if(track) {
                    result["initialValues"]=initial;
                    result["changedFrames"]=changedFrames;
                    result["changesTruncated"]=size_t(changedFrames)>changes.size();
                    result["changes"]=std::move(changes);
                }
                result["totalFramesAdvanced"]=advanced;
                result["completed"]=result.value("reason","limit")=="limit";
                if(!addresses.empty()) result["samples"]=std::move(samples);
                return result;
            },{"commands"});
        add("get_input_state","Held masks for players one and two",{},[&](auto&) -> Json { return {pad[0],pad[1]}; });
        add("debug_pause","Return the paused state between synchronous calls",{},[&](auto&){ return status(); });
        add("set_fast_forward_speed","Set default debug_continue frame budget. Execution is unthrottled.",
            {{"frames",integer(1,3600)}},[&](const Json& a){ return batch=a.at("frames"); },{"frames"});
        add("toggle_fast_forward","Select single-frame or multi-frame default continue budget",
            {{"enabled",flag}},[&](const Json& a){ return batch=a.at("enabled").get<bool>()?60:1; },{"enabled"});
        add("list_save_state_slots","Occupied slots and selected slot",{},[&](auto&) -> Json {
            Json used=Json::array();
            for(auto& entry:slots) used.push_back(entry.first);
            return {{"occupied",used},{"selected",currentSlot}};
        });
        add("select_save_state_slot","Default slot for save and restore",{{"slot",integer(0,9)}},
            [&](const Json& a){ return currentSlot=a.at("slot"); },{"slot"});
        add("set_rewind","Keep this many recent frame snapshots. Zero disables capture.",
            {{"frames",integer(0,300)}},[&](const Json& a){
                history.clear();
                return historyLimit=a.at("frames");
            },{"frames"});
        add("get_rewind_status","History capacity and available snapshots",{},[&](auto&) -> Json {
            return {{"capacity",historyLimit},{"available",history.size()}};
        });
        add("rewind_seek","Restore an earlier snapshot, dropping the future",{{"frames",integer(1,300)}},
            [&](const Json& a){
                size_t n=a.at("frames");
                if(n>history.size()) throw std::invalid_argument("Insufficient history");
                auto it=history.end()-n;
                emu.loadStateFromMemory(*it);
                history.erase(it,history.end());
                if(!history.empty()) lastSavedFrame=emu.frameCount()-1;
                trace.clear(); transfers.clear(); activeRoutines.clear(); clearMapperTrace(); clearAnalysis();
                configure();
                return status();
            },{"frames"});
        add("save_state_file","Export a new .gnstate file beside the ROM",file,[&](const Json& a){
            auto path=localFile(a.at("filename"),".gnstate",true);
            auto state=captureDebugState();
            auto bytes=reinterpret_cast<const char*>(state.data());
            uint32_t crc=Crc32::calc(bytes,state.size());
            std::ofstream out(path,std::ios::binary);
            out.write(bytes,state.size());
            out.write(reinterpret_cast<const char*>(&crc),sizeof(crc));
            out.close();
            if(!out) throw std::runtime_error("State write failed");
            return state.size();
        },{"filename"});
        add("load_state_file","Restore trusted .gnstate from this ROM and build",file,[&](const Json& a){
            auto path=localFile(a.at("filename"),".gnstate");
            auto length=std::filesystem::file_size(path);
            if(length<16 || length>16777216) throw std::runtime_error("Invalid size");
            std::vector<uint8_t> state(length-4);
            auto bytes=reinterpret_cast<char*>(state.data());
            uint32_t crc=0;
            std::ifstream in(path,std::ios::binary);
            in.read(bytes,state.size());
            in.read(reinterpret_cast<char*>(&crc),4);
            auto current=captureDebugState();
            if(!in || crc!=Crc32::calc(bytes,state.size()) || current.size()<12 ||
               !std::equal(state.begin(),state.begin()+12,current.begin()))
                throw std::runtime_error("Incompatible or corrupt state");
            emu.loadStateFromMemory(state);
            history.clear();
            trace.clear(); transfers.clear(); activeRoutines.clear(); clearMapperTrace(); clearAnalysis();
            configure();
            return status();
        },{"filename"});
        add("load_symbols","Import .sym lines as hexadecimal address and label",file,[&](const Json& a){
            auto path=localFile(a.at("filename"),".sym");
            if(std::filesystem::file_size(path)>1048576) throw std::runtime_error("File too large");
            std::ifstream in(path);
            std::map<int,std::string> imported;
            std::string line;
            while(std::getline(in,line)) {
                if(line.empty() || line[0]==';' || line[0]=='#') continue;
                std::istringstream row(line);
                int p;
                std::string name;
                if(!(row>>std::hex>>p>>name) || p<0 || p>65535 || name.size()>128)
                    throw std::runtime_error("Expected 8000 Label");
                imported[p]=name;
            }
            for(auto& [p,name]:imported) symbols[p]=name;
            return imported.size();
        },{"filename"});
        add("list_recent_media","Recent ROM filenames in this session",{},[&](auto&){ return recent; });
        add("load_media","Switch to a .nes in the initial directory, clearing debugger state",file,[&](const Json& a){
            if(video.active()) throw std::runtime_error("Stop video first");
            auto path=localFile(a.at("filename"),".nes");
            auto replacement=create(path.string());
            replacement->recent=recent;
            replacement->recent.push_front(path.filename().string());
            if(replacement->recent.size()>10) replacement->recent.pop_back();
            pending=std::move(replacement);
            return pending->status();
        },{"filename"});
        add("set_audio_capture","Enable device-free mono mixing before advancing",{{"enabled",flag}},
            [&](const Json& a){
                audio.clearAudioBuffers();
                return audio.enabled=a.at("enabled");
            },{"enabled"});
        add("get_audio_stats","Mono capture levels in signed PCM units. Use duration_ms or resume at afterSample=lastSample. Reading never drains audio.",
            {{"duration_ms",integer(1,2000)},{"afterSample",integer(0,0x7fffffff)}},[&](const Json& a)->Json{
                const auto end=audio.sampleCount;
                const auto oldest=end-audio.pcm.size();
                uint64_t cursor=a.value("afterSample",oldest);
                if(cursor>end || (a.contains("afterSample") && a.contains("duration_ms")))
                    throw std::invalid_argument("Invalid audio cursor or conflicting duration");
                const uint64_t count=a.contains("afterSample")?end-std::max(oldest,cursor):
                    std::min<uint64_t>(audio.pcm.size(),a.value("duration_ms",250)*44100/1000);
                int peak=0, clipped=0;
                double squares=0;
                for(auto it=audio.pcm.end()-count;it!=audio.pcm.end();++it) {
                    int sample=*it;
                    peak=std::max(peak,std::abs(sample));
                    squares+=double(sample)*sample;
                    clipped+=sample==32767 || sample==-32768;
                }
                return {{"enabled",audio.enabled},{"sampleRate",44100},{"samples",count},{"lastSample",end},
                        {"generation",audio.generation},{"truncated",cursor<oldest},{"peak",peak},
                        {"rms",count?std::sqrt(squares/count):0.0},{"clipped",clipped},{"silent",peak==0}};
            });
        add("get_audio_samples","Recent 44.1 kHz mono WAV, default 250 ms",{{"duration_ms",integer(1,2000)}},
            [&](const Json& a) -> Json {
                auto data=audio.wav(a.value("duration_ms",250));
                return {{"type","audio"},{"mimeType","audio/wav"},{"data",base64(data.data(),data.size())}};
            });
        add("start_video_recording","Create silent .y4m beside ROM. Automatically stops at 1800 frames.",
            file,[&](const Json& a){
                video.start(localFile(a.at("filename"),".y4m",true),emu.getRegionFPS());
                return video.active();
            },{"filename"});
        add("stop_video_recording","Close video and return frame count",{},[&](auto&){
            video.stop();
            return video.frames;
        });
    }
