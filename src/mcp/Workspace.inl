    std::array<std::vector<uint8_t>,8> captures;
    std::set<int> candidates;
    bool filtering=false;

    void workspaceTools() {
        Json physicalOffset=integer(0,0x7fffffff);
        add("set_prg_symbol","Label a physical PRG offset. Omit name to remove.",
            {{"offset",physicalOffset},{"name",{{"type","string"},{"maxLength",128}}}},
            [&](const Json& a){
                int p=a.at("offset");
                if(p>=emu.getConsole().cartridge().prgSize()) throw std::invalid_argument("Outside PRG");
                if(a.contains("name")) {
                    std::string label=a.at("name");
                    if(label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=std::string::npos ||
                       (label.front()>='0' && label.front()<='9')) throw std::invalid_argument("Expected identifier");
                    prgLabels[p]=label;
                } else prgLabels.erase(p);
                return prgLabels.size();
            },{"offset"});
        add("list_prg_symbols","Physical PRG offset/name pairs",{},[&](auto&){ return prgLabels; });
        add("export_disassembly","Export a CDL-guided .asm listing. Offset and length are physical, address is the logical origin.",
            {{"filename",{{"type","string"},{"maxLength",128}}},{"offset",physicalOffset},
             {"address",integer(32768,65535)},{"length",integer(1,32768)}},[&](const Json& a){
                prepareCdl();
                int offset=a.at("offset"),pc=a.at("address"),length=a.at("length");
                auto view=mapperView();
                if(pc+length>65536 || offset>view.size("prg")-length || view.fileOffset("prg",offset)<0)
                    throw std::invalid_argument("Range exceeds PRG or CPU address space");
                std::ostringstream text;
                text<<std::hex<<std::uppercase<<std::setfill('0')<<"; GeraNES PRG listing\n.org $"<<std::setw(4)<<pc<<"\n";
                int lines=0;
                for(int i=0;i<length;) {
                    int p=offset+i;
                    if(prgLabels.contains(p)) text<<prgLabels.at(p)<<":\n";
                    auto line=CPU2A03Debug::disassembleAt(pc+i,pc+i,[&](uint16_t address){
                        int delta=uint16_t(address-(pc+i));
                        return delta<length-i?view.read("prg",p+delta):uint8_t(0);
                    });
                    bool instruction=(cdl.prg[p]&Op) && i+line.size<=length;
                    for(int j=1;instruction && j<line.size;++j)
                        instruction=(cdl.prg[p+j]&Arg) && !(cdl.prg[p+j]&Op) && !prgLabels.contains(p+j);
                    text<<"    ";
                    if(instruction) text<<line.mnemonic;
                    else text<<".byte $"<<std::setw(2)<<int(view.read("prg",p));
                    text<<"  ; PRG $"<<std::setw(6)<<p<<" CPU $"<<std::setw(4)<<pc+i
                        <<" CDL $"<<std::setw(2)<<int(cdl.prg[p])<<"\n";
                    i+=instruction?line.size:1;
                    ++lines;
                }
                std::ofstream file(localFile(a.at("filename"),".asm",true));
                file<<text.str();
                file.close();
                if(!file) throw std::runtime_error("Listing write failed");
                return lines;
            },{"filename","address","offset","length"});
    }
