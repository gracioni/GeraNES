    struct BackgroundTile {
        int address, attributeAddress, tile, palette, pattern;
    };

    BackgroundTile backgroundTile(int table,int x,int y) {
        int base=0x2000+table*1024;
        int address=base+y*32+x;
        int attribute=base+960+(y/4)*8+x/4;
        int shift=(y&2)*2+(x&2);
        int tile=peekPattern(address);
        int palette=(peekPattern(attribute)>>shift)&3;
        return {address,attribute,tile,palette,ppu.debugBackgroundPatternTableAddress()+16*tile};
    }

    int paletteIndex(int palette,int pixel) {
        return peekPattern(0x3f00+(pixel?palette*4+pixel:0))&63;
    }

    void drawTile(std::vector<uint8_t>& rgb,int width,int x,int y,int pattern,int palette) {
        for(int row=0;row<8;++row) {
            int low=peekPattern(pattern+row), high=peekPattern(pattern+row+8);
            for(int column=0;column<8;++column) {
                int bit=7-column;
                int pixel=((low>>bit)&1)|(((high>>bit)&1)<<1);
                auto color=ppu.colorPalette()[paletteIndex(palette,pixel)];
                int p=((y*8+row)*width+x*8+column)*3;
                for(int shift:{0,8,16}) rgb[p++]=uint8_t(color>>shift);
            }
        }
    }

    struct MemorySample {
        std::string area;
        int address;
        std::vector<uint8_t> data;
    };
    std::map<int,MemorySample> memorySamples;

    uint8_t sampleByte(const std::string& area,int address) {
        if(area=="ram") return emu.debugPeekCpuMemory(address);
        if(area=="oam") return ppu.debugPeekPrimaryOam(address);
        return peekPattern(address);
    }

    void inspectionExtensions() {
        Json table=integer(0,3), slot=integer(0,7);
        add("get_cpu_vectors","Current NMI, reset and IRQ/BRK vector bytes and mapped targets",{},[&](auto&){
            Json out;
            int address=0xfffa;
            for(auto name:{"nmi","reset","irq"}) {
                int target=emu.debugPeekCpuMemory(address)|(emu.debugPeekCpuMemory(address+1)<<8);
                out[name]={{"address",address},{"prgOffset",physical(analysisOffset(address))},
                           {"target",target},{"targetPrgOffset",physical(analysisOffset(target))}};
                address+=2;
            }
            return out;
        });
        add("get_ppu_palettes","Background and sprite palettes in NES color indices. Sprite pixel zero is transparent.",{},[&](auto&){
            Json out;
            for(int i=0;i<8;++i) {
                Json colors=Json::array();
                for(int j=0;j<4;++j)
                    colors.push_back(i>=4 && !j ? Json(nullptr) : Json(paletteIndex(i,j)));
                out[i<4?"background":"sprites"].push_back(colors);
            }
            return out;
        });
        add("get_background_tile","Resolve a nametable tile, attribute quadrant, palette and physical CHR mapping. Coordinates are tiles.",
            {{"table",table},{"x",integer(0,31)},{"y",integer(0,29)}},[&](const Json& a)->Json{
                auto t=backgroundTile(a.value("table",0),a.at("x"),a.at("y"));
                auto view=mapperView();
                const int offset=view.offset(false,t.pattern);
                return {{"address",t.address},{"attributeAddress",t.attributeAddress},{"tile",t.tile},
                        {"palette",t.palette},{"patternAddress",t.pattern},{"offset",physical(offset)},
                        {"region",offset<0?Json(nullptr):Json(view.region(false,t.pattern))}};
            },{"x","y"});
        add("get_nametable_image","Render a logical nametable as a 256x240 PNG using current CHR and palettes. Excludes sprites and scrolling.",
            {{"table",table}},[&](const Json& a){
                std::vector<uint8_t> rgb(256*240*3);
                int index=a.value("table",0);
                for(int y=0;y<30;++y) for(int x=0;x<32;++x) {
                    auto t=backgroundTile(index,x,y);
                    drawTile(rgb,256,x,y,t.pattern,t.palette);
                }
                return image(rgb,256,240);
            });
        add("get_pattern_table_image","Render 256 mapped tiles as a 128x128 PNG. Palette 0-3 background or 4-7 sprite.",
            {{"table",integer(0,1)},{"palette",integer(0,7)}},[&](const Json& a){
                int base=a.value("table",0)*4096, palette=a.value("palette",0);
                std::vector<uint8_t> rgb(128*128*3);
                for(int i=0;i<256;++i) drawTile(rgb,128,i%16,i/16,base+16*i,palette);
                return image(rgb,128,128);
            });
        add("capture_memory_range","Store RAM, PPU or OAM bytes in a comparison slot. Defaults to the entire selected area.",
            {{"area",{{"type","string"},{"enum",{"ram","ppu","oam"}}}},{"address",integer(0,16383)},
             {"length",integer(1,16384)},{"slot",slot}},[&](const Json& a){
                const std::string area=a.value("area","ram");
                int size=area=="ram"?2048:area=="ppu"?16384:256;
                int address=a.value("address",0), length=a.value("length",size-address);
                if(length<=0 || address+length>size) throw std::invalid_argument("Outside memory area");
                MemorySample sample{area,address,{}};
                sample.data.reserve(length);
                for(int i=0;i<length;++i) sample.data.push_back(sampleByte(area,address+i));
                memorySamples[a.value("slot",0)]=std::move(sample);
                return length;
            });
        add("compare_memory_range","Compare a capture with live bytes or another matching capture. Resume at nextAddress.",
            {{"slot",slot},{"currentSlot",slot},{"address",integer(0,16383)},{"limit",integer(1,512)},
             {"mask",integer(1,255)}},[&](const Json& a)->Json{
                auto get=[&](int slot)->const MemorySample& {
                    if(!memorySamples.contains(slot)) throw std::invalid_argument("Empty comparison slot");
                    return memorySamples.at(slot);
                };
                const auto& base=get(a.value("slot",0));
                const auto* current=a.contains("currentSlot")?&get(a.at("currentSlot")):nullptr;
                if(current && (current->area!=base.area || current->address!=base.address ||
                   current->data.size()!=base.data.size())) throw std::invalid_argument("Mismatched ranges");
                int address=a.value("address",base.address), end=base.address+int(base.data.size());
                if(address<base.address || address>=end) throw std::invalid_argument("Outside captured range");
                const int limit=a.value("limit",128), mask=a.value("mask",255);
                Json changes=Json::array();
                for(;address<end && int(changes.size())<limit;++address) {
                    int i=address-base.address, before=base.data[i];
                    int after=current?current->data[i]:sampleByte(base.area,address);
                    if((before^after)&mask)
                        changes.push_back({{"address",address},{"before",before},{"after",after},{"xor",before^after}});
                }
                return {{"area",base.area},{"changes",changes},{"nextAddress",address<end?Json(address):Json(nullptr)}};
            });
    }
