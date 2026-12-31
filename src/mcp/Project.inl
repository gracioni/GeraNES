    std::map<std::pair<int,std::string>,Json> annotations;

    std::unique_ptr<McpServer> analysisCopy() {
        auto& original=emu.getConsole().cartridge();
        auto copy=create(original.romFile().fullPath(),true);
        auto& loaded=copy->emu.getConsole().cartridge();
        if(loaded.romFile().fileCrc32()!=original.romFile().fileCrc32())
            throw std::runtime_error("ROM changed since opening");
        return copy;
    }

    Json conditionInfo() const {
        if(!condition) return expression;
        auto& c=*condition;
        Json row={{"field",c.field},{"op",c.op},{"value",c.value}};
        if(c.pc>=0) row["pc"]=c.pc;
        if(c.address>=0) row["address"]=c.address;
        return row;
    }

    Json projectSettings() {
        Json records=Json::array();
        auto put=[&](const std::string& kind,Json args){ records.push_back({{"kind",kind},{"args",args}}); };
        for(auto& [key,row]:annotations) put("set_annotation",row);
        for(auto& [address,name]:symbols) put("add_symbol",{{"address",address},{"name",name}});
        for(auto& [offset,name]:prgLabels) put("set_prg_symbol",{{"offset",offset},{"name",name}});
        for(auto& [address,name]:memoryMarks) put("add_memory_bookmark",{{"address",address},{"name",name}});
        for(auto& [address,name]:codeMarks) put("add_disassembler_bookmark",{{"address",address},{"name",name}});
        for(int address:watches) put("add_memory_watch",{{"address",address}});
        for(int address:stops) put("set_breakpoint",{{"type","execute"},{"address",address}});
        for(auto& [type,p]:events) {
            if(type=="ppu") put("set_ppu_breakpoint",{{"scanline",p/341},{"dot",p%341}});
            else put("set_breakpoint",{{"type",type},{"address",p}});
        }
        for(auto& r:ranges) put("set_breakpoint_range",{{"type",r.write?"write":"read"},{"first",r.first},{"last",r.last}});
        for(auto [first,last]:pcRanges) put("set_breakpoint_range",{{"type","execute"},{"first",first},{"last",last}});
        if(prgStop>=0) put("set_prg_breakpoint",{{"offset",prgStop}});
        if(!ppuConfig.is_null()) put("set_ppu_access_breakpoint",ppuConfig);
        if(condition || !clauses.empty()) put(condition?"set_condition":"set_compound_condition",conditionInfo());
        return records;
    }

    void importSettings(const Json& records) {
        // Only these validated metadata setters can be used by a project.
        static const std::set<std::string> allowed={"set_annotation","add_symbol","set_prg_symbol",
            "add_memory_bookmark","add_disassembler_bookmark","add_memory_watch","set_breakpoint",
            "set_ppu_breakpoint","set_breakpoint_range","set_prg_breakpoint","set_ppu_access_breakpoint",
            "set_condition","set_compound_condition"};
        if(!records.is_array() || records.size()>8192) throw std::invalid_argument("Invalid project records");
        for(const auto& record:records) {
            auto kind=record.at("kind").get<std::string>();
            if(!allowed.contains(kind)) throw std::invalid_argument("Unsupported project record");
            handlers.at(kind)(record.at("args"));
        }
    }

    void projectTools() {
        Json offset=integer(0,0x7fffffff);
        Json kind={{"type","string"},{"enum",{"function","comment","code","data","table"}}};
        add("set_annotation","Record a function, comment, code, data or table at a physical PRG offset. Omit text to remove.",
            {{"offset",offset},{"kind",kind},{"length",integer(1,0x7fffffff)},{"text",{{"type","string"},{"maxLength",128}}}},
            [&](const Json& a){
                int p=a.at("offset");
                if(p>mapperView().size("prg")-a.value("length",1)) throw std::invalid_argument("Invalid PRG region");
                auto key=std::make_pair(p,a.at("kind").get<std::string>());
                if(a.contains("text")) annotations[key]=a;
                else annotations.erase(key);
                return annotations.size();
            },{"offset","kind"});
        add("list_annotations","Physical PRG annotations ordered by offset. Filter by kind or minimum offset.",
            {{"offset",offset},{"kind",kind},{"count",integer(1,512)}},[&](const Json& a){
                Json rows=Json::array();
                for(auto& [key,row]:annotations) {
                    if(key.first<a.value("offset",0) || (a.contains("kind") && a.at("kind")!=key.second)) continue;
                    rows.push_back(row);
                    if(int(rows.size())==a.value("count",128)) break;
                }
                return rows;
            });
        Json file={{"filename",{{"type","string"},{"maxLength",128}}}};
        add("save_project","Save debugger metadata and current CDL to a new local .gnproject for this ROM.",file,
            [&](const Json& a){
                Json records=projectSettings();
                Json header={{"format",1},{"rom",emu.getConsole().cartridge().romFile().fileCrc32()},
                             {"coverage",!cdl.prg.empty()},{"records",records}};
                auto data=header.dump();
                if(data.size()>4194304 || records.size()>8192) throw std::runtime_error("Project metadata too large");
                data.push_back(char(10));
                for(auto bytes:{&cdl.prg,&cdl.chr})
                    if(!bytes->empty()) data.append(reinterpret_cast<const char*>(bytes->data()),bytes->size());
                auto crc=Crc32::calc(data.data(),data.size());
                std::ofstream out(localFile(a.at("filename"),".gnproject",true),std::ios::binary);
                out.write(data.data(),data.size());
                for(int shift=0;shift<32;shift+=8) out.put(char(crc>>shift));
                out.close();
                if(!out) throw std::runtime_error("Project write failed");
                return records.size();
            },{"filename"});
        add("load_project","Replace annotations, labels, bookmarks, watches, stops and coverage from a matching local .gnproject. Execution state stays in place.",file,
            [&](const Json& a){
                auto path=localFile(a.at("filename"),".gnproject");
                auto& cart=emu.getConsole().cartridge();
                auto n=std::filesystem::file_size(path);
                if(n<6 || n>4194309ull+cart.prgSize()+cart.chrSize()) throw std::runtime_error("Invalid project size");
                std::ifstream in(path,std::ios::binary);
                std::string data(n-4,0);
                in.read(data.data(),data.size());
                uint32_t crc=0;
                for(int shift=0;shift<32;shift+=8) crc|=uint32_t(in.get())<<shift;
                auto end=data.find(char(10));
                if(!in || crc!=Crc32::calc(data.data(),data.size()) || end>4194304)
                    throw std::runtime_error("Damaged project");
                Json h=Json::parse(data.begin(),data.begin()+end);
                if(h.at("format")!=1 || h.at("rom")!=cart.romFile().fileCrc32())
                    throw std::runtime_error("Project ROM or version mismatch");
                auto stage=analysisCopy();
                stage->importSettings(h.at("records"));
                if(h.at("coverage").get<bool>() || cdl.enabled) stage->prepareCdl();
                size_t at=end+1;
                if(h.at("coverage").get<bool>()) {
                    for(auto bytes:{&stage->cdl.prg,&stage->cdl.chr}) {
                        for(auto& byte:*bytes) {
                            byte=uint8_t(data.at(at++));
                            if(byte & ~(bytes==&stage->cdl.prg?31:32)) throw std::runtime_error("Invalid coverage");
                        }
                    }
                }
                if(at!=data.size()) throw std::runtime_error("Invalid project length");
                annotations.swap(stage->annotations);
                symbols.swap(stage->symbols);
                prgLabels.swap(stage->prgLabels);
                codeMarks.swap(stage->codeMarks);
                memoryMarks.swap(stage->memoryMarks);
                watches.swap(stage->watches);
                stops.swap(stage->stops);
                events.swap(stage->events);
                ranges.swap(stage->ranges);
                pcRanges.swap(stage->pcRanges);
                prgStop=stage->prgStop;
                condition=stage->condition;
                clauses.swap(stage->clauses);
                expression=stage->expression;
                stopEvery=stage->stopEvery;
                requireAll=stage->requireAll;
                matchCount=0;
                ppuConfig=stage->ppuConfig;
                ppuFilter=stage->ppuFilter;
                stopPpu=stage->stopPpu;
                transfers.clear();
                configureGraphicsObservers();
                bool enabled=cdl.enabled;
                cdl=std::move(stage->cdl);
                setCdl(enabled);
                configure();
                return h.at("records").size();
            },{"filename"});
    }
