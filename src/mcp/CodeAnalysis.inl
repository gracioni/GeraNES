    struct Clause {
        std::string field,op;
        int address,mask,value;
    };
    Json expression=nullptr;
    std::vector<Clause> clauses;
    int matchCount=0, stopEvery=1;
    bool requireAll=true;

    bool matchesExpression(const CPU2A03::DebugState& s) {
        auto test=[&](const Clause& c){
            int v=c.field=="pc"?s.pc:c.field=="a"?s.a:c.field=="x"?s.x:c.field=="y"?s.y:
                c.field=="sp"?s.sp:c.field=="status"?s.status:c.field=="offset"?analysisOffset(s.pc):
                c.field=="scanline"?ppu.scanline():emu.debugPeekCpuMemory(c.address);
            if(v<0) return false;
            v&=c.mask;
            return c.op=="eq"?v==c.value:c.op=="ne"?v!=c.value:c.op=="lt"?v<c.value:
                c.op=="le"?v<=c.value:c.op=="ge"?v>=c.value:v>c.value;
        };
        bool matched=requireAll?std::all_of(clauses.begin(),clauses.end(),test):
                                std::any_of(clauses.begin(),clauses.end(),test);
        if(!matched || ++matchCount<stopEvery) return false;
        matchCount=0;
        return true;
    }

    Json flowGraph(const Json& a) {
        auto view=mapperView();
        int base=a.at("address"), offset=a.at("offset"), length=a.at("length");
        int entry=a.value("entry",base),limit=a.value("limit",256);
        if(length>65536-base || offset>view.size("prg")-length || entry<base || entry>=base+length)
            throw std::invalid_argument("Invalid PRG window or entry");
        std::set<int> todo{entry},seen;
        Json nodes=Json::array(),edges=Json::array(),partial=Json::array();
        while(!todo.empty() && int(seen.size())<limit) {
            int pc=*todo.begin();
            todo.erase(todo.begin());
            if(!seen.insert(pc).second) continue;
            int p=offset+pc-base;
            auto read=[&](uint16_t addr)->uint8_t {
                int delta=uint16_t(addr-pc);
                return pc+delta<base+length?view.read("prg",p+delta):0;
            };
            auto line=CPU2A03Debug::disassembleAt(pc,pc,read);
            if(pc+line.size>base+length) { partial.push_back(pc); continue; }
            nodes.push_back({{"address",pc},{"offset",p},{"instruction",line.mnemonic},{"bytes",line.bytes}});
            auto edge=[&](const char* kind,int dest){
                bool inside=dest>=base && dest<base+length;
                edges.push_back({{"from",pc},{"to",physical(dest)},{"kind",kind},{"internal",inside}});
                if(inside && !seen.contains(dest)) todo.insert(dest);
            };
            const int op=read(pc),next=uint16_t(pc+line.size);
            if(op==0x00 || op==0x40 || op==0x60 || line.mnemonic=="KIL") continue;
            if(op==0x6c) { edge("indirect",-1); continue; }
            if(op==0x20 || op==0x4c) {
                edge(op==0x20?"call":"jump",read(pc+1)|(read(pc+2)<<8));
                if(op==0x4c) continue;
            }
            if(addrMode[op]==AddrMode::Rel) edge("branch",uint16_t(next+int8_t(read(pc+1))));
            edge("next",next);
        }
        return {{"nodes",nodes},{"edges",edges},{"partial",partial},{"truncated",!todo.empty()}};
    }

    void codeAnalysisTools() {
        Json addr=integer(0,65535),off=integer(0,0x7fffffff);
        Json fields={{"field",{{"type","string"},{"enum",{"pc","a","x","y","sp","status","ram","offset","scanline"}}}},
                     {"address",integer(0,8191)},{"op",{{"type","string"},{"enum",{"eq","ne","lt","le","gt","ge"}}}},
                     {"mask",off},{"value",off}};
        Json clause={{"type","object"},{"properties",fields},{"required",{"field","value"}},{"additionalProperties",false}};
        add("set_compound_condition","Replace the post-step condition. Compare (field & mask) to value. Stop every N matching boundaries.",
            {{"clauses",{{"type","array"},{"items",clause},{"minItems",1},{"maxItems",16}}},
             {"mode",{{"type","string"},{"enum",{"all","any"}}}},{"every",integer(1,1000000000)}},
            [&](const Json& a){
                std::vector<Clause> next;
                for(const auto& row:a.at("clauses")) {
                    std::string field=row.at("field");
                    int max=field=="pc"?65535:field=="offset"?0x7fffffff:field=="scanline"?511:255;
                    if((field=="ram")!=row.contains("address") || row.at("value")>max || row.value("mask",max)>max)
                        throw std::invalid_argument("Invalid condition operand");
                    next.push_back({field,row.value("op","eq"),row.value("address",0),row.value("mask",max),row.at("value")});
                }
                clauses=std::move(next);
                requireAll=a.value("mode","all")=="all";
                matchCount=0;
                stopEvery=a.value("every",1);
                expression=a;
                condition.reset();
                return expression;
            },{"clauses"});
        add("get_control_flow","Static instruction graph in a contiguous PRG window with CPU origin. Optional entry defaults to address.",
            {{"offset",off},{"address",integer(32768,65535)},{"length",integer(1,32768)},
             {"entry",addr},{"limit",integer(1,1024)}},[&](const Json& a){return flowGraph(a);},{"offset","address","length"});
        add("find_pointer_tables","Candidate runs of little-endian CPU pointers in PRG. Scans both alignments. Verify targets against bank context.",
            {{"offset",off},{"length",integer(2,65536)},{"minimum",integer(2,256)},{"first",addr},{"last",addr},
             {"limit",integer(1,128)}},[&](const Json& a)->Json{
                int offset=a.at("offset"),length=a.at("length"),lo=a.value("first",32768),hi=a.value("last",65535);
                auto view=mapperView();
                if(offset>view.size("prg")-length || hi<lo) throw std::invalid_argument("Invalid search window");
                Json out=Json::array();
                for(int align=0;align<2;++align) {
                    int begin=offset+align,previous=-1;
                    bool varied=false;
                    Json sample=Json::array();
                    for(int p=begin;p<=offset+length+1;p+=2) {
                        int target=p+1<offset+length?view.read("prg",p)|(view.read("prg",p+1)<<8):-1;
                        if(target>=lo && target<=hi) {
                            if(previous>=0 && previous!=target) varied=true;
                            previous=target;
                            if(sample.size()<16) sample.push_back(target);
                            continue;
                        }
                        int count=(p-begin)/2;
                        if(varied && count>=a.value("minimum",4)) {
                            if(int(out.size())>=a.value("limit",32)) return {{"entries",out},{"truncated",true}};
                            out.push_back({{"offset",begin},{"count",count},{"targets",sample}});
                        }
                        begin=p+2; previous=-1; varied=false; sample.clear();
                    }
                }
                return {{"entries",out},{"truncated",false}};
            },{"offset","length"});
    }
