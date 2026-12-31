    static Patch decodePatch(std::string code) {
        for(auto& c:code) if(c>='a' && c<='z') c-=32;
        std::erase(code,'-');
        if(code.size()==7 && code[4]==':') {
            if(code.find_first_not_of("0123456789ABCDEF",5)!=std::string::npos ||
               code.substr(0,4).find_first_not_of("0123456789ABCDEF")!=std::string::npos)
                throw std::invalid_argument("Expected AAAA:DD hexadecimal");
            return {uint16_t(std::stoi(code.substr(0,4),nullptr,16)),
                    uint8_t(std::stoi(code.substr(5),nullptr,16)),-1};
        }
        if(code.size()!=6 && code.size()!=8) throw std::invalid_argument("Expected 6 or 8 Game Genie letters");
        constexpr std::string_view alphabet="APZLGITYEOXUKSVN";
        int n[8]={};
        for(size_t i=0;i<code.size();++i) {
            auto index=alphabet.find(code[i]);
            if(index==alphabet.npos) throw std::invalid_argument("Invalid Game Genie letter");
            n[i]=int(index);
        }
        // Game Genie moves the high bit of each nibble into another letter.
        auto nibble=[&](int low,int high){ return (n[low]&7)|(n[high]&8); };
        int address=0x8000|((n[3]&7)<<12)|(nibble(5,4)<<8)|(nibble(2,1)<<4)|nibble(4,3);
        int value=(nibble(1,0)<<4)|nibble(0,code.size()-1);
        int compare=code.size()==6 ? -1 : (nibble(7,6)<<4)|nibble(6,5);
        return {uint16_t(address),uint8_t(value),compare};
    }

// Included inside McpServer. All operations execute on the session thread.
    void debuggerTools() {
        const Json address = integer(0,65535);
        const Json label = {{"type","string"},{"maxLength",128}};
        const Json toggle = {{"type","boolean"}};
        add("get_cpu_status","2A03 registers and cycle count",{},[&](auto&){ return registers(cpu.debugState()); });
        add("write_cpu_register","Set one register. P bit 5 is set and bit 4 cleared.",
            {{"register",{{"type","string"},{"enum",{"pc","sp","a","x","y","status"}}}},{"value",address}},
            [&](const Json& a){
                auto s = cpu.debugState();
                int v = a.at("value");
                auto& key = a.at("register");
                if(key=="pc") s.pc = v;
                else if(v>255) throw std::invalid_argument("Expected byte");
                else if(key=="a") s.a = v;
                else if(key=="x") s.x = v;
                else if(key=="y") s.y = v;
                else if(key=="sp") s.sp = v;
                else s.status = v;
                cpu.debugSetRegisters(s);
                for(size_t i=0;i<registerNames.size();++i)
                    if(key==registerNames[i] || (key=="status" && i==4)) registerWriters[i]=0;
                return registers(cpu.debugState());
            },{"register","value"});
        add("get_call_stack","Scan stack for candidate JSR return addresses in current mapping, innermost first",
            {},[&](auto&){
                Json stack = Json::array();
                auto read = [&](int p){ return emu.debugPeekCpuMemory(uint16_t(p)); };
                for(int i=cpu.debugState().sp+257;i<511;++i) {
                    uint16_t ret = read(i) | (read(i+1)<<8);
                    if(ret<0x8002 || read(ret-2)!=0x20) continue;
                    stack.push_back({{"stackAddress",i},{"call",ret-2},{"return",uint16_t(ret+1)},
                                     {"target",read(ret-1)|(read(ret)<<8)}});
                    ++i;
                }
                return stack;
            });
        add("get_ppu_registers","PPU address latches, rendering and sprite registers",{},[&](auto&) -> Json {
            auto r = ppu.debugRegisters();
            return {{"v",r.v},{"t",r.t},{"fineX",r.x},{"writeToggle",r.w},{"oamAddress",r.oamAddress},
                    {"vblank",r.vblank},{"overflow",r.overflow},{"nmiEnabled",r.nmiEnabled},
                    {"backgroundEnabled",r.backgroundEnabled},{"spriteHeight",r.spriteHeight},
                    {"spriteTable",r.spriteTable},{"backgroundTable",ppu.debugBackgroundPatternTableAddress()},
                    {"increment",r.increment}};
        });
        add("get_apu_status","Live pulse, triangle, noise, DMC and sequencer state, active mask, IRQ and mixer settings",{},[&](auto&) -> Json {
            auto& apu = emu.getConsole().apu();
            return {{"hardware",ApuDebugView::describe(apu)},{"activeMask",apu.getActiveChannelMask()},{"irq",apu.getInterruptFlag()},
                    {"channels",Json::parse(audio.getAudioChannelsJson())},{"capture",audio.enabled}};
        });
        add("get_sprite_image","Decode OAM sprite using current CHR mapping and palette",
            {{"index",integer(0,63)}},[&](const Json& a){
                int base = 4*a.at("index").get<int>();
                int tile = ppu.debugPeekPrimaryOam(base+1);
                int attr = ppu.debugPeekPrimaryOam(base+2);
                auto r = ppu.debugRegisters();
                int table = r.spriteHeight==16 ? (tile&1)*4096 : r.spriteTable;
                if(r.spriteHeight==16) tile &= ~1;
                std::vector<uint8_t> rgb;
                for(int y=0;y<r.spriteHeight;++y) {
                    int row = attr&128 ? r.spriteHeight-1-y : y;
                    int p = table+16*(tile+row/8)+row%8;
                    int lo = peekPattern(p), hi = peekPattern(p+8);
                    for(int x=0;x<8;++x) {
                        int shift = attr&64 ? x : 7-x;
                        int index = ((lo>>shift)&1) | (((hi>>shift)&1)<<1);
                        int entry = index ? 0x3F10+(attr&3)*4+index : 0x3F00;
                        auto color = ppu.colorPalette()[ppu.debugPeekPpuMemory(entry)&63];
                        for(int bit : {0,8,16}) rgb.push_back(color>>bit);
                    }
                }
                return image(rgb,8,r.spriteHeight);
            },{"index"});

        add("toggle_irq_breakpoints","Enable or disable CPU IRQ and NMI acceptance stops",
            {{"enabled",toggle}},[&](const Json& a){
                for(auto key : {"irq","nmi"}) {
                    if(a.at("enabled").get<bool>()) events[key]=0;
                    else events.erase(key);
                }
                configure();
                return events;
            },{"enabled"});
        for(bool enable : {true,false}) {
            add(enable?"set_breakpoint_range":"remove_breakpoint_range","Inclusive CPU address range",
                {{"type",{{"type","string"},{"enum",{"execute","read","write"}}}},{"first",address},{"last",address}},
                [&,enable](const Json& a){
                    uint16_t lo = a.at("first"), hi = a.at("last");
                    if(hi<lo) throw std::invalid_argument("Reversed range");
                    if(a.at("type")=="execute") {
                        if(enable) pcRanges.emplace(lo,hi);
                        else pcRanges.erase({lo,hi});
                    } else {
                        bool write = a.at("type")=="write";
                        std::erase_if(ranges,[&](auto r){return r.write==write && r.first==lo && r.last==hi;});
                        if(enable) ranges.push_back({lo,hi,write});
                        configure();
                    }
                    return handlers.at("list_breakpoints")(Json::object());
                },{"type","first","last"});
        }
        add("lookup_symbol_by_name","Find matching CPU addresses",{{"name",label}},[&](const Json& a){
            Json out = Json::array();
            for(auto& [p,name] : symbols) if(name==a.at("name")) out.push_back(p);
            return out;
        },{"name"});
        add("lookup_symbol_at_address","Find CPU label",{{"address",address}},[&](const Json& a) -> Json {
            int p = a.at("address");
            return symbols.contains(p) ? Json(symbols.at(p)) : Json(nullptr);
        },{"address"});
        for(bool code : {false,true}) {
            std::string kind = code ? "disassembler" : "memory";
            add("add_"+kind+"_bookmark","Bookmark CPU address",{{"address",address},{"name",label}},
                [&,code](const Json& a){ return (code?codeMarks:memoryMarks)[a.at("address")] = a.at("name").get<std::string>(); },
                {"address","name"});
            add("remove_"+kind+"_bookmark","Delete bookmark",{{"address",address}},
                [&,code](const Json& a){ return (code?codeMarks:memoryMarks).erase(a.at("address")); },{"address"});
            add("list_"+kind+"_bookmarks","Address/name pairs",{},[&,code](auto&){ return code?codeMarks:memoryMarks; });
        }
        add("select_memory_range","Select internal RAM bytes",{{"address",integer(0,2047)},{"length",integer(1,2048)}},
            [&](const Json& a){
                int p=a.at("address"), n=a.at("length");
                if(p+n>2048) throw std::invalid_argument("Outside RAM");
                selection=p;
                selectionLength=n;
                return n;
            },{"address","length"});
        add("get_memory_selection","Current RAM selection",{},[&](auto&) -> Json {
            return {{"address",selection},{"length",selectionLength},
                    {"data",handlers.at("read_memory")({{"address",selection},{"length",selectionLength}})}};
        });
        add("set_memory_selection_value","Fill selected RAM bytes",{{"value",integer(0,255)}},[&](const Json& a){
            for(int i=0;i<selectionLength;++i) { emu.debugWriteCpuMemory(selection+i,a.at("value")); lastWrite[selection+i]=0; }
            return selectionLength;
        },{"value"});
        auto patches=[&](const Json&){
            Json result=Json::array();
            for(auto& [address,patch]:cheats)
                result.push_back({{"address",address},{"value",patch.value},{"compare",patch.compare}});
            return result;
        };
        add("list_cheats","Read overrides, compare -1 means unconditional",{},patches);
        add("add_cheat","Supply address and value, or a Game Genie / AAAA:DD code. One per address.",
            {{"address",address},{"value",integer(0,255)},{"code",label},{"compare",integer(0,255)}},
            [&,patches](const Json& a){
                Patch patch;
                if(a.contains("code")) patch=decodePatch(a.at("code"));
                else patch={a.at("address").get<uint16_t>(),a.at("value").get<uint8_t>(),a.value("compare",-1)};
                if(patch.address>=8192 && patch.address<32768)
                    throw std::invalid_argument("I/O and cartridge RAM excluded");
                if(cheats.size()>=256 && !cheats.contains(patch.address)) throw std::runtime_error("Cheat limit reached");
                clearReverse();
                cheats[patch.address]=patch;
                configure();
                return patches(a);
            });
        add("remove_cheat","Remove CPU read override",{{"address",address}},[&,patches](const Json& a){
            if(cheats.erase(a.at("address"))) clearReverse();
            configure();
            return patches(a);
        },{"address"});
    }
