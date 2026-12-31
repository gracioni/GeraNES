    // Dependencies are instruction-level. A single operation can consume
    // several registers, a pointer and a RAM value, and produce several outputs.
    enum RegisterBit : unsigned { A=1, X=2, Y=4, SP=8, Carry=16 };
    static constexpr std::array<const char*,5> registerNames={"a","x","y","sp","carry"};
    std::array<uint64_t,5> registerWriters{};

    void trackRegisters(Instruction& ins) {
        const unsigned op=ins.bytes[0];
        unsigned reads=0,writes=0;
        switch(op) {
        case 0x20: addReference(cpu.debugState().pc,2); reads=writes=SP; break;
        case 0x00: case 0x08: reads=SP|Carry; writes=SP; break;
        case 0x28: case 0x40: reads=SP; writes=SP|Carry; break;
        case 0x60: reads=writes=SP; break;
        case 0x48: reads=A|SP; writes=SP; break;
        case 0x68: reads=SP; writes=A|SP; break;
        case 0x18: case 0x38: writes=Carry; break;
        case 0xaa: reads=A; writes=X; break;
        case 0xa8: reads=A; writes=Y; break;
        case 0x8a: reads=X; writes=A; break;
        case 0x98: reads=Y; writes=A; break;
        case 0x9a: reads=X; writes=SP; break;
        case 0xba: reads=SP; writes=X; break;
        case 0xe8: case 0xca: reads=writes=X; break;
        case 0xc8: case 0x88: reads=writes=Y; break;
        case 0x0a: case 0x4a: reads=A; writes=A|Carry; break;
        case 0x2a: case 0x6a: reads=writes=A|Carry; break;
        case 0x06: case 0x16: case 0x0e: case 0x1e:
        case 0x46: case 0x56: case 0x4e: case 0x5e: writes=Carry; break;
        case 0x26: case 0x36: case 0x2e: case 0x3e:
        case 0x66: case 0x76: case 0x6e: case 0x7e: reads=writes=Carry; break;
        case 0xa2: case 0xa6: case 0xb6: case 0xae: case 0xbe: writes=X; break;
        case 0xa0: case 0xa4: case 0xb4: case 0xac: case 0xbc: writes=Y; break;
        case 0x86: case 0x96: case 0x8e: case 0x9e: reads=X; break;
        case 0x84: case 0x94: case 0x8c: case 0x9c: reads=Y; break;
        case 0xe0: case 0xe4: case 0xec: reads=X; writes=Carry; break;
        case 0xc0: case 0xc4: case 0xcc: reads=Y; writes=Carry; break;
        // Unofficial immediate and store operations.
        case 0x0b: case 0x2b: case 0x4b: reads=A; writes=A|Carry; break;
        case 0x6b: case 0xeb: reads=writes=A|Carry; break;
        case 0x8b: reads=A|X; writes=A; break;
        case 0xab: writes=A|X; break;
        case 0xcb: reads=A|X; writes=X|Carry; break;
        case 0xbb: reads=SP; writes=A|X|SP; break;
        case 0x9b: reads=A|X; writes=SP; break;
        case 0x89: break; // immediate NOP
        default:
            // 6502 cc=01 and cc=11 opcode columns, excluding the specials above.
            if((op&3)==1) {
                switch(op>>5) {
                case 0: case 1: case 2: reads=writes=A; break; // ORA, AND, EOR
                case 3: case 7: reads=writes=A|Carry; break; // ADC, SBC
                case 4: reads=A; break;
                case 5: writes=A; break;
                case 6: reads=A; writes=Carry; break;
                }
            } else if((op&3)==3) {
                switch(op>>5) {
                case 0: case 2: reads=A; writes=A|Carry; break; // SLO, SRE
                case 1: case 3: case 7: reads=writes=A|Carry; break; // RLA, RRA, ISB
                case 4: reads=A|X; break; // SAX, AHX
                case 5: writes=A|X; break; // LAX
                case 6: reads=A; writes=Carry; break; // DCP
                }
            }
        }
        switch(addrMode[op]) {
        case AddrMode::ZeroX: case AddrMode::IndX: case AddrMode::AbsX: case AddrMode::AbsXW:
            reads|=X; break;
        case AddrMode::ZeroY: case AddrMode::IndY: case AddrMode::IndYW: case AddrMode::AbsY: case AddrMode::AbsYW:
            reads|=Y; break;
        default: break;
        }
        ins.readMask=reads;
        for(size_t i=0;i<registerWriters.size();++i) {
            if(reads&(1u<<i)) ins.inputs[i]=registerWriters[i];
            if(writes&(1u<<i)) registerWriters[i]=ins.id;
        }
    }

    Json followInputs(uint64_t id,int limit) {
        std::set<uint64_t> pending;
        if(id) pending.insert(id);
        Json out=Json::array();
        bool missing=!id;
        for(auto it=executed.rbegin();it!=executed.rend() && !pending.empty() && int(out.size())<limit;++it) {
            if(!pending.erase(it->id)) continue;
            out.push_back(instructionInfo(*it));
            for(size_t i=0;i<it->inputs.size();++i) {
                if(it->inputs[i]) pending.insert(it->inputs[i]);
                else if(it->readMask&(1u<<i)) missing=true;
            }
            for(auto& v:it->bus) {
                if(v.source) pending.insert(v.source);
                else if(v.previous<0 && v.address<8192) missing=true;
            }
        }
        return {{"instructions",out},{"truncated",!pending.empty()},{"unknownInput",missing}};
    }
