    struct GraphicsWrite {
        uint64_t id,sourceId;
        int address,value,pc,offset,source,sourceOffset;
        uint32_t frame;
    };
    std::map<std::pair<bool,int>,GraphicsWrite> graphicsWrites;
    int dmaAddress=-1;
    uint64_t dmaTrigger=0;

    void graphicsWrite(bool oam,int address,int value) {
        if(!analyzing || replaying) return;
        const bool dma=oam && dmaAddress>=0 && dmaTrigger;
        int source=dma?dmaAddress:-1;
        if(oam) dmaAddress=-1;
        if(!dma && !haveOpcode) return;
        int key=address;
        if(!oam && address<8192) {
            auto view=mapperView();
            if(view.region(false,address)!="chrRam") return;
            int offset=view.offset(false,address);
            if(offset<0) return;
            key=16384+offset;
        }
        uint64_t id=dma?dmaTrigger:executed.back().id;
        auto& ins=executed.back();
        uint64_t dataId=dma?(source<8192?lastWrite[source&2047]:0):id;
        graphicsWrites[{oam,key}]={id,dataId,address,value,ins.id==id?ins.pc:-1,ins.id==id?ins.offset:-1,
            source,analysisOffset(source),emu.frameCount()};
    }

    void configureGraphicsObservers() {
        ppu.setOamWriteObserver({});
        if(analyzing) ppu.setOamWriteObserver([this](uint8_t address,uint8_t value){
            graphicsWrite(true,address,value);
        });
        if(!ppuFilter && !analyzing) { ppu.setMemoryObserver({}); return; }
        ppu.setMemoryObserver([this](uint16_t address,bool write,uint8_t value){
            if(replaying) return;
            if(write) graphicsWrite(false,address,value);
            if(!ppuFilter || !ppuFilter->matches(address,value,write)) return;
            if(transfers.size()==4096) transfers.pop_front();
            transfers.push_back({emu.frameCount(),ppu.scanline(),ppu.cycle(),ppuPc,address,value,write});
            if(stopPpu && ppuHit.is_null()) ppuHit=transferInfo(transfers.back());
        });
    }

    void graphicsHistoryTools() {
        add("trace_graphics","Resolve the latest observed PPU or OAM write, DMA source and recorded dependencies. CHR ROM resolves to its physical byte.",
            {{"area",{{"type","string"},{"enum",{"ppu","oam"}}}},{"address",integer(0,16383)},{"limit",integer(1,128)}},
            [&](const Json& a)->Json {
                bool oam=a.value("area","ppu")=="oam";
                int address=a.at("address"),key=address;
                if(oam && address>255) throw std::invalid_argument("Outside OAM");
                Json out={{"address",address},{"writer",nullptr}};
                if(!oam && address<8192) {
                    auto view=mapperView();
                    out["mapping"]=view.translate(false,address);
                    if(view.region(false,address)=="chr") return out;
                    key=16384+view.offset(false,address);
                }
                auto it=graphicsWrites.find({oam,key});
                if(it==graphicsWrites.end()) return out;
                const auto& w=it->second;
                out["writer"]={{"id",w.id},{"pc",physical(w.pc)},{"prgOffset",physical(w.offset)},
                    {"frame",w.frame},{"value",w.value},{"address",w.address},
                    {"dmaAddress",physical(w.source)},{"dmaPrgOffset",physical(w.sourceOffset)}};
                out["dependencies"]=followInputs(w.sourceId,a.value("limit",32));
                return out;
            },{"address"});
    }
