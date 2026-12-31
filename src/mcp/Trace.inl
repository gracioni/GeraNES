    struct TraceRow {
        CPU2A03::DebugState cpu;
        uint64_t sequence;
        uint32_t frame;
        int offset,scanline,dot;
        bool fetch;
    };
    std::deque<TraceRow> trace;
    uint64_t logged=0;
    size_t traceCapacity=4096;
    int traceFirst=0, traceLast=65535, traceBank=-1;
    std::string traceKind="all";
    bool tracing=false;

    struct TraceFile {
        std::ofstream stream;
        std::string filename, state="idle";
        uint64_t bytes=0, rows=0, limit=0;

        Json status() const {
            return {{"filename",filename},{"state",state},{"bytes",bytes},{"rows",rows},{"maxBytes",limit}};
        }
        void finish(const char* reason) {
            if(!stream.is_open()) return;
            stream.close();
            state=stream ? reason : "error";
        }
        void flush() {
            if(stream.is_open() && !stream.flush()) finish("error");
        }
        void append(const Json& row) {
            std::string line=row.dump();
            line.push_back(char(10));
            if(line.size()>limit-bytes) {
                finish("limit");
                return;
            }
            if(!(stream<<line)) {
                finish("error");
                return;
            }
            bytes+=line.size();
            ++rows;
        }
    } traceFile;

    void recordTrace(const CPU2A03::DebugState& s,int offset,bool fetch) {
        if(s.pc<traceFirst || s.pc>traceLast || (traceBank>=0 && (offset<0 || offset/8192!=traceBank))) return;
        if((traceKind=="instructions" && !fetch) || (traceKind=="exceptions" && fetch)) return;
        if(trace.size()==traceCapacity) trace.pop_front();
        trace.push_back({s,++logged,emu.frameCount(),offset,ppu.scanline(),ppu.cycle(),fetch});
        if(traceFile.stream.is_open()) traceFile.append(traceRow(trace.back()));
    }

    Json traceRow(const TraceRow& row) {
        auto result=registers(row.cpu);
        result.update({{"sequence",row.sequence},{"frame",row.frame},{"scanline",row.scanline},
                       {"dot",row.dot},{"prgOffset",physical(row.offset)},{"opcodeFetch",row.fetch}});
        return result;
    }

    std::optional<BusFilter> ppuFilter;
    Json ppuConfig=nullptr, ppuHit=nullptr;
    bool stopPpu=false;
    int ppuPc=0;
    struct PpuAccess {
        uint32_t frame;
        int scanline,dot,pc,address,value;
        bool write;
    };
    std::deque<PpuAccess> transfers;

    static Json transferInfo(const PpuAccess& t) {
        return {{"frame",t.frame},{"scanline",t.scanline},{"dot",t.dot},{"pc",t.pc},
                {"address",t.address},{"value",t.value},{"write",t.write}};
    }

    void traceTools() {
        Json flag={{"type","boolean"}}, address=integer(0,65535);
        add("set_trace_log","Record pre-step CPU states. Optional PC, PRG bank and step filters. Enabling replaces filters.",
            {{"enabled",flag},{"clear",flag},{"capacity",integer(1,1000000)},{"first",address},{"last",address},
             {"bank8k",integer(0,262143)},{"kind",{{"type","string"},{"enum",{"all","instructions","exceptions"}}}}},
            [&](const Json& a){
                int first=a.value("first",0), last=a.value("last",65535);
                if(first>last) throw std::invalid_argument("Reversed PC range");
                if(a.value("clear",false)) trace.clear();
                traceCapacity=a.value("capacity",traceCapacity);
                while(trace.size()>traceCapacity) trace.pop_front();
                tracing=a.at("enabled");
                if(!tracing) traceFile.finish("stopped");
                if(tracing) {
                    traceFirst=first;
                    traceLast=last;
                    traceBank=a.value("bank8k",-1);
                    traceKind=a.value("kind","all");
                }
                return tracing;
            },{"enabled"});
        add("get_trace_log","Latest CPU states oldest first. Supply after to page forward by absolute sequence.",
            {{"count",integer(1,4096)},{"after",integer(0,0x7fffffff)}},[&](const Json& a){
                size_t count=a.value("count",32);
                auto it=trace.end()-std::min(count,trace.size());
                if(a.contains("after")) {
                    uint64_t seq=a.at("after");
                    it=std::upper_bound(trace.begin(),trace.end(),seq,[](uint64_t n,const TraceRow& r){return n<r.sequence;});
                }
                Json out=Json::array();
                while(it!=trace.end() && out.size()<count) out.push_back(traceRow(*it++));
                return out;
            });
        add("get_trace_status","Retention, sequence limits and active trace filters",{},[&](auto&)->Json{
            return {{"file",traceFile.status()},{"enabled",tracing},{"capacity",traceCapacity},{"retained",trace.size()},{"totalLogged",logged},
                    {"oldest",trace.empty()?Json(nullptr):Json(trace.front().sequence)},
                    {"newest",trace.empty()?Json(nullptr):Json(trace.back().sequence)},
                    {"first",traceFirst},{"last",traceLast},{"bank8k",physical(traceBank)},{"kind",traceKind}};
        });
        add("start_trace_file","Stream future filtered trace rows to a new .jsonl beside the ROM. Requires set_trace_log enabled. Default limit 64 MiB.",
            {{"filename",{{"type","string"},{"maxLength",128}}},{"maxBytes",integer(1,1073741824)}},
            [&](const Json& a){
                if(!tracing) throw std::invalid_argument("Enable CPU tracing first");
                if(traceFile.stream.is_open()) throw std::invalid_argument("Trace file already open");
                TraceFile next;
                next.filename=a.at("filename");
                next.limit=a.value("maxBytes",64*1024*1024);
                next.stream.open(localFile(next.filename,".jsonl",true),std::ios::binary);
                if(!next.stream) throw std::runtime_error("Cannot create trace file");
                next.state="recording";
                traceFile=std::move(next);
                return traceFile.status();
            },{"filename"});
        add("stop_trace_file","Close the continuous trace file and return counts. Memory tracing stays enabled.",{},[&](auto&){
            traceFile.finish("stopped");
            return traceFile.status();
        });
        add("export_trace","Write retained rows oldest first to a new .jsonl file beside the ROM.",
            {{"filename",{{"type","string"},{"maxLength",128}}}},[&](const Json& a){
                std::ofstream out(localFile(a.at("filename"),".jsonl",true),std::ios::binary);
                for(auto& row:trace) out<<traceRow(row).dump()<<'\n';
                out.close();
                if(!out) throw std::runtime_error("Trace export failed");
                return trace.size();
            },{"filename"});
        add("set_ppu_access_breakpoint","Observe logical PPU memory transfers. Break after the CPU step by default. Use stop=false to log only.",
            {{"enabled",flag},{"clear",flag},{"stop",flag},{"first",integer(0,16383)},{"last",integer(0,16383)},
             {"write",flag},{"value",integer(0,255)},{"mask",integer(0,255)}},[&](const Json& a){
                BusFilter filter(a);
                if(a.value("clear",false)) transfers.clear();
                if(!a.at("enabled").get<bool>()) {
                    ppuFilter.reset();
                    configureGraphicsObservers();
                    ppuConfig=nullptr;
                    return false;
                }
                ppuConfig=a;
                ppuFilter=filter;
                stopPpu=a.value("stop",true);
                configureGraphicsObservers();
                return true;
            },{"enabled"});
        add("get_ppu_access_history","Latest matching PPU transfers, oldest first. Retains 4096 entries.",
            {{"count",integer(1,4096)}},[&](const Json& a){
                Json out=Json::array();
                for(auto it=transfers.end()-std::min<int>(transfers.size(),a.value("count",32));it!=transfers.end();++it)
                    out.push_back(transferInfo(*it));
                return out;
            });
    }
