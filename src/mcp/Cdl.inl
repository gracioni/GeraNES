    // One bit per observed use. A byte can be both executable and data.
    enum CdlFlag : uint8_t { Op=1, Arg=2, Data=4, Dma=8, Vector=16, Pattern=32 };
    struct Coverage {
        bool enabled=false;
        bool latched=false;
        bool dynamicChr=false;
        bool dirty=true;
        std::array<int,4> prgPages{};
        std::array<int,8> chrPages{};
        std::vector<uint8_t> prg,chr;
    } cdl;

    void refreshCdlPages() {
        auto view=mapperView();
        for(int i=0;i<4;++i) cdl.prgPages[i]=view.offset(true,32768+i*8192);
        for(int i=0;i<8;++i) cdl.chrPages[i]=view.region(false,i*1024)=="chr" ? view.offset(false,i*1024) : -1;
        cdl.dirty=false;
    }

    void prepareCdl() {
        if(!cdl.prg.empty()) return;
        auto& cart=emu.getConsole().cartridge();
        auto view=mapperView();
        if(!view.banks().at("supported").get<bool>() || cart.prgSize()<=0)
            throw std::runtime_error("CDL requires a supported physical bank map");
        cdl.dynamicChr=cart.mapperId()==5;
        cdl.latched=cart.mapperId()==9 || cart.mapperId()==10;
        cdl.prg.resize(cart.prgSize());
        if(cart.chrSize()>0) cdl.chr.resize(cart.chrSize());
    }

    void setCdl(bool enabled) {
        cdl.enabled=enabled;
        cdl.dirty=true;
        setMapperTracing(mapperTracing);
        emu.setPrgReadObserver({});
        ppu.setChrReadObserver({});
        if(!enabled) return;
        emu.setPrgReadObserver([this](uint16_t address,CpuReadKind kind){
            if(replaying) return;
            uint8_t flag;
            switch(kind) {
            case CpuReadKind::Opcode: flag=Op; break;
            case CpuReadKind::Operand: flag=Arg; break;
            case CpuReadKind::Data: flag=Data; break;
            case CpuReadKind::Dma: flag=Dma; break;
            case CpuReadKind::Vector: flag=Vector; break;
            case CpuReadKind::Dummy: return;
            default: return;
            }
            if(cdl.dirty) refreshCdlPages();
            int page=cdl.prgPages[(address-32768)/8192];
            if(page>=0 && size_t(page+address%8192)<cdl.prg.size())
                cdl.prg[page+address%8192]|=flag;
        });
        if(!cdl.chr.empty()) ppu.setChrReadObserver([this](uint16_t address){
            if(cdl.dirty) refreshCdlPages();
            if(replaying) return;
            if(cdl.dynamicChr) {
                auto source=emu.getConsole().cartridge().mapper()->mapChr(address);
                if(!source.ram && source.offset>=0 && size_t(source.offset)<cdl.chr.size())
                    cdl.chr[source.offset]|=Pattern;
                return;
            }
            int page=cdl.chrPages[address/1024];
            if(page>=0 && size_t(page+address%1024)<cdl.chr.size())
                cdl.chr[page+address%1024]|=Pattern;
            // This fetch uses the old page. The next one may use another.
            if(cdl.latched && ((address&0x0ff8)==0x0fd8 || (address&0x0ff8)==0x0fe8))
                cdl.dirty=true;
        });
    }

    static Json cdlCounts(const std::vector<uint8_t>& bytes,size_t first,size_t end) {
        size_t op=0,arg=0,code=0,data=0,dma=0,vector=0,pattern=0,mixed=0,unknown=0;
        for(size_t i=first;i<end;++i) {
            auto v=bytes[i];
            op+=bool(v&Op);
            arg+=bool(v&Arg);
            code+=bool(v&(Op|Arg));
            data+=bool(v&Data);
            dma+=bool(v&Dma);
            vector+=bool(v&Vector);
            pattern+=bool(v&Pattern);
            mixed+=bool(v&(Op|Arg)) && bool(v&(Data|Dma|Vector));
            unknown+=v==0;
        }
        return {{"bytes",end-first},{"covered",end-first-unknown},{"unknown",unknown},
                {"opcode",op},{"operand",arg},{"code",code},{"data",data},
                {"dma",dma},{"vector",vector},{"pattern",pattern},{"mixed",mixed}};
    }

    Json cdlStatus() {
        prepareCdl();
        return {{"enabled",cdl.enabled},{"prg",cdlCounts(cdl.prg,0,cdl.prg.size())},
                {"chr",cdlCounts(cdl.chr,0,cdl.chr.size())}};
    }

    const std::vector<uint8_t>& cdlBytes(const Json& args) {
        prepareCdl();
        if(args.value("region","prg")=="prg") return cdl.prg;
        if(cdl.chr.empty()) throw std::invalid_argument("No mapped CHR ROM");
        return cdl.chr;
    }

    std::string cdlHeader() {
        auto& cart=emu.getConsole().cartridge();
        return "GeraNES-CDL-1 "+cart.prgChrCrc32String()+" "+std::to_string(cart.mapperId())+" "+
            std::to_string(cart.subMapperId())+" "+std::to_string(cdl.prg.size())+" "+
            std::to_string(cdl.chr.size())+"\n";
    }

    std::vector<uint8_t> readCoverageFile(const Json& a) {
        prepareCdl();
        auto path=localFile(a.at("filename"),".gncdl");
        auto header=cdlHeader();
        if(std::filesystem::file_size(path)!=header.size()+cdl.prg.size()+cdl.chr.size())
            throw std::runtime_error("Incompatible coverage size");
        std::ifstream file(path,std::ios::binary);
        std::string actual(header.size(),' ');
        file.read(actual.data(),actual.size());
        if(actual!=header) throw std::runtime_error("Coverage ROM or version mismatch");
        std::vector<uint8_t> data(cdl.prg.size()+cdl.chr.size());
        file.read(reinterpret_cast<char*>(data.data()),data.size());
        if(!file) throw std::runtime_error("Failed to read coverage");
        for(size_t i=0;i<data.size();++i)
            if(data[i] & ~(i<cdl.prg.size()?31:32)) throw std::runtime_error("Invalid coverage flags");
        return data;
    }

    void cdlTools() {
        Json flag={{"type","boolean"}};
        Json region={{"type","string"},{"enum",{"prg","chr"}}};
        Json offset=integer(0,0x7fffffff);
        add("set_cdl","Start or pause physical ROM coverage. Optional clear resets all accumulated flags.",
            {{"enabled",flag},{"clear",flag}},[&](const Json& a){
                prepareCdl();
                if(a.value("clear",false)) {
                    std::fill(cdl.prg.begin(),cdl.prg.end(),0);
                    std::fill(cdl.chr.begin(),cdl.chr.end(),0);
                }
                setCdl(a.at("enabled"));
                return cdlStatus();
            },{"enabled"});
        add("run_until_new_code","Stop before fetching a PRG opcode absent from live CDL. Requires enabled CDL. Optional first/last physical offsets inclusive. Default 60 frames.",
            {{"frames",integer(1,3600)},{"first",offset},{"last",offset}},[&](const Json& a){
                if(!cdl.enabled) throw std::invalid_argument("Enable CDL first");
                const int first=a.value("first",0), last=a.value("last",int(cdl.prg.size())-1);
                if(first>last || last>=int(cdl.prg.size())) throw std::invalid_argument("Invalid PRG range");
                return advance(a.value("frames",60),0,-1,-1,-1,first,last);
            });
        add("get_cdl_status","Unique byte counts across all observed paths. Categories can overlap.",
            {},[&](auto&){ return cdlStatus(); });
        add("get_cdl_banks","Per-page coverage. PRG pages are 8192 bytes, CHR pages 1024.",
            {{"region",region},{"first",offset},{"count",integer(1,128)}},[&](const Json& a){
                auto& bytes=cdlBytes(a);
                size_t page=a.value("region","prg")=="prg"?8192:1024;
                size_t bank=a.value("first",0);
                if(bank>(bytes.size()-1)/page) throw std::invalid_argument("Invalid bank");
                Json result=Json::array();
                for(int n=0;n<a.value("count",32) && bank*page<bytes.size();++n,++bank) {
                    auto row=cdlCounts(bytes,bank*page,std::min(bytes.size(),(bank+1)*page));
                    row["bank"]=bank;
                    result.push_back(row);
                }
                return result;
            });
        add("read_cdl","Physical byte masks. Opcode=1 operand=2 data=4 DMA=8 vector=16 CHR fetch=32 unseen=0.",
            {{"region",region},{"offset",offset},{"length",integer(1,4096)}},[&](const Json& a){
                auto& bytes=cdlBytes(a);
                size_t p=a.at("offset"), n=a.at("length");
                if(p+n>bytes.size()) throw std::invalid_argument("Outside coverage map");
                return std::vector<uint8_t>(bytes.begin()+p,bytes.begin()+p+n);
            },{"offset","length"});
        Json filter={{"type","string"},{"enum",{"unknown","covered","code","opcode","operand","data","dma","vector","mixed","pattern"}}};
        add("get_cdl_ranges","Find contiguous physical ranges by classification. Resume at nextOffset.",
            {{"region",region},{"kind",filter},{"offset",offset},{"limit",integer(1,256)}},[&](const Json& a)->Json{
                auto& bytes=cdlBytes(a);
                size_t p=a.value("offset",0);
                if(p>bytes.size()) throw std::invalid_argument("Outside coverage map");
                static const std::map<std::string,int> masks={{"opcode",Op},{"operand",Arg},{"code",Op|Arg},
                    {"data",Data},{"dma",Dma},{"vector",Vector},{"pattern",Pattern},{"covered",255},
                    {"unknown",0},{"mixed",-1}};
                int mask=masks.at(a.at("kind").get<std::string>());
                auto matches=[mask](int v){
                    if(mask==0) return v==0;
                    if(mask<0) return (v&(Op|Arg)) && (v&(Data|Dma|Vector));
                    return (v&mask)!=0;
                };
                Json ranges=Json::array();
                while(p<bytes.size() && int(ranges.size())<a.value("limit",64)) {
                    if(!matches(bytes[p])) { ++p; continue; }
                    size_t first=p++;
                    while(p<bytes.size() && matches(bytes[p])) ++p;
                    ranges.push_back({{"offset",first},{"length",p-first}});
                }
                return {{"ranges",ranges},{"nextOffset",p==bytes.size()?Json(nullptr):Json(p)}};
            },{"kind"});
        Json filename={{"type","string"},{"maxLength",128}};
        add("save_cdl","Export a new .gncdl coverage file beside the ROM",{{"filename",filename}},
            [&](const Json& a){
                prepareCdl();
                std::ofstream file(localFile(a.at("filename"),".gncdl",true),std::ios::binary);
                file<<cdlHeader();
                for(auto bytes:{&cdl.prg,&cdl.chr})
                    if(!bytes->empty()) file.write(reinterpret_cast<const char*>(bytes->data()),bytes->size());
                file.close();
                if(!file) throw std::runtime_error("Failed to save coverage");
                return cdl.prg.size()+cdl.chr.size();
            },{"filename"});
        add("compare_cdl","Compare live coverage against a saved .gncdl without merging. Return ranges with identical before/after masks. Resume at nextOffset.",
            {{"filename",filename},{"region",region},{"offset",offset},{"limit",integer(1,256)},
             {"change",{{"type","string"},{"enum",{"any","added","removed","new"}}}},
             {"mask",integer(1,63)}},[&](const Json& a)->Json{
                const auto& live=cdlBytes(a);
                const bool prg=a.value("region","prg")=="prg";
                size_t p=a.value("offset",0);
                if(p>live.size()) throw std::invalid_argument("Outside coverage map");
                const int mask=a.value("mask",prg?31:32);
                if(mask & ~(prg?31:32)) throw std::invalid_argument("Invalid mask for coverage region");
                const auto saved=readCoverageFile(a);
                const auto* base=saved.data()+(prg?0:cdl.prg.size());
                const auto mode=a.value("change","any");
                const int limit=a.value("limit",64);
                auto matches=[&](int before,int after){
                    if(mode=="new") return before==0 && (after&mask)!=0;
                    if(mode=="added") return (after & ~before & mask)!=0;
                    if(mode=="removed") return (before & ~after & mask)!=0;
                    return ((before^after)&mask)!=0;
                };
                Json ranges=Json::array();
                while(p<live.size() && int(ranges.size())<limit) {
                    const int before=base[p], after=live[p];
                    const size_t first=p++;
                    if(!matches(before,after)) continue;
                    while(p<live.size() && base[p]==before && live[p]==after) ++p;
                    ranges.push_back({{"offset",first},{"length",p-first},{"before",before},{"after",after},
                                      {"added",after & ~before},{"removed",before & ~after}});
                }
                return {{"ranges",ranges},{"nextOffset",p==live.size()?Json(nullptr):Json(p)}};
            },{"filename"});
        add("load_cdl","Merge .gncdl for this ROM, or replace with merge=false. Does not change emulation state.",
            {{"filename",filename},{"merge",flag}},[&](const Json& a){
                const auto data=readCoverageFile(a);
                bool merge=a.value("merge",true);
                size_t i=0;
                for(auto bytes:{&cdl.prg,&cdl.chr})
                    for(auto& v:*bytes) v=(merge?v:0)|data[i++];
                return cdlStatus();
            },{"filename"});
    }
