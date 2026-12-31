#pragma once

#include "GeraNES/Cartridge.h"
#include <array>
#include <nlohmann/json.hpp>

namespace GeraNES {

// Snapshot only. Reading a mapped PPU byte can change MMC2/MMC4 latches.
// Keep debugger reads independent of the emulation bus and mapper hooks.
class MapperDebugView {
    using Json = nlohmann::json;
    Cartridge& cart;
    BaseMapper& mapper;
    std::array<bool,8> chrRam{};
    std::array<int,4> prg{};
    std::array<int,8> chr{};
    bool known = true;
    Json regs = Json::object();

    template<class M>
    void latched(const M& m) {
        regs={{"prg",m.m_PRGReg},{"chr",{m.m_CHRReg0A,m.m_CHRReg0B,m.m_CHRReg1A,m.m_CHRReg1B}},
              {"latches",{m.m_latch1,m.m_latch2}}};
    }

    void decodeRegisters() {
        switch(cart.mapperId()) {
        case 1: {
            auto& m=static_cast<const Mapper001&>(mapper);
            regs={{"control",m.m_control},{"shift",m.m_shiftRegister},{"bitsWritten",m.m_shiftCounter},
                  {"prg",m.m_prgBank},{"chr",{m.m_chrBank0,m.m_chrBank1}}};
            break;
        }
        case 2: {
            auto& m=static_cast<const Mapper002&>(mapper);
            regs={{"prg",m.m_selectedBank},{"busConflicts",m.m_hasBusConflicts}};
            break;
        }
        case 3: {
            auto& m=static_cast<const Mapper003&>(mapper);
            regs={{"chr",m.m_CHRREG},{"busConflicts",m.m_hasBusConflicts}};
            break;
        }
        case 4: case 118: case 119: {
            auto& m=static_cast<const Mapper004&>(mapper);
            regs={{"select",m.m_addrReg},{"prgMode",m.m_prgMode},{"chrMode",m.m_chrMode},
                  {"prg",{m.m_prgReg0,m.m_prgReg1}},{"chr",m.m_chrReg},
                  {"irqEnabled",m.m_enableInterrupt},{"irqCounter",m.m_irqCounter},
                  {"irqLatch",m.m_reloadValue},{"reloadPending",m.m_irqClearFlag},
                  {"a12",m.m_a12LastState},{"mmc6",m.m_isMMC6}};
            break;
        }
        case 5: {
            auto& m=static_cast<const Mapper005&>(mapper);
            regs={{"prgMode",m.m_prgMode},{"chrMode",m.m_chrMode},{"prg",m.m_prgRegs},
                  {"exRamMode",m.m_exRamMode},{"irqEnabled",m.m_irqEnable},{"irqPending",m.m_irqPending},
                  {"irqScanline",m.m_irqScanline},{"irqCounter",m.m_irqCounter},{"spriteFetch",m.m_isSpriteFetch}};
            break;
        }
        case 7: regs={{"prg",static_cast<const Mapper007&>(mapper).m_PRGReg}}; break;
        case 9: latched(static_cast<const Mapper009&>(mapper)); break;
        case 10: latched(static_cast<const Mapper010&>(mapper)); break;
        case 11: {
            auto& m=static_cast<const Mapper011&>(mapper);
            regs={{"prg",m.m_PRGBank},{"chr",m.m_CHRBank}};
            break;
        }
        case 66: {
            auto& m=static_cast<const Mapper066&>(mapper);
            regs={{"prg",m.m_PRGREG},{"chr",m.m_CHRREG}};
            break;
        }
        }
    }

public:
    static bool supports(Cartridge& cart) {
        const int id=cart.mapperId();
        // A legacy placeholder has no decoder. FDS and NSF are not ROM boards.
        return id>=0 && id<=255 && id!=20 && !dynamic_cast<DeadEndMapper*>(cart.mapper());
    }

    // Derived boards may replace reads without inheriting the parent's map.
    static bool directMap(int id) {
        switch(id) {
        case 0: case 1: case 2: case 3: case 4: case 5: case 7: case 9: case 10:
        case 11: case 16: case 19: case 21: case 22: case 23: case 24: case 25:
        case 26: case 34: case 38: case 64: case 66: case 69: case 71: case 79:
        case 85: case 87: case 118: case 119: return true;
        default: return false;
        }
    }

    // Hot path for a single watched byte. Use the same read-only mapper
    // translations as the full view, without building twelve slots per step.
    struct Mapping {
        int offset;
        bool ram;
        bool operator==(const Mapping&) const = default;
    };

    static Mapping mappingAt(Cartridge& cart,int address) {
        auto& mapper=*cart.mapper();
        const bool cpu=address>=0x8000;
        Mapping result{-1,false};
        if(directMap(cart.mapperId())) {
            if(cpu) result.offset=mapper.mapPrg(address-0x8000);
            else {
                auto source=mapper.mapChr(address);
                result={source.offset,source.ram};
            }
        } else if(supports(cart)) {
            // Follow the actual board decoder, including inherited overrides.
            // A RAM window, disabled chip or synthetic vector has no ROM offset.
            MapperProbe probe;
            if(cpu) cart.readPrg(address-0x8000);
            else cart.readChr(address);
            if(probe.source==(cpu?MapperProbe::Source::Prg:MapperProbe::Source::Chr))
                result.offset=probe.offset;
            else if(!cpu && probe.source==MapperProbe::Source::Ram)
                result={probe.offset,true};
        }
        int size=cpu?cart.prgSize():result.ram?mapper.debugChrRamSize():cart.chrSize();
        if(result.offset<0 || result.offset>=size) result.offset=-1;
        return result;
    }

    explicit MapperDebugView(Cartridge& c):cart(c),mapper(*c.mapper()) {
        known=supports(c);
        if(!known) return;
        for(int i=0;i<4;++i) {
            int offset=mappingAt(cart,32768+i*8192).offset;
            prg[i]=offset<0 ? -1 : offset/8192;
        }
        for(int i=0;i<8;++i) {
            auto source=mappingAt(cart,i*1024);
            chr[i]=source.offset<0 ? -1 : source.offset/1024;
            chrRam[i]=source.ram;
        }
    }

    int size(const std::string& area) const {
        if(area=="prg") return cart.prgSize();
        if(area=="chr") return cart.chrSize();
        if(area=="chrRam") return mapper.debugChrRamSize();
        throw std::invalid_argument("Unknown cartridge region");
    }
    std::string region(bool cpu,int addr=0) const {
        return cpu?"prg":mappingAt(cart,addr).ram?"chrRam":"chr";
    }
    int fileOffset(const std::string& area,int offset) const {
        const auto& file=cart.romFile();
        if(area=="chrRam" || file.size()<16 || file.data(0)!='N' || file.data(1)!='E' ||
           file.data(2)!='S' || file.data(3)!=26) return -1;
        size_t start=16+((file.data(6)&4)?512:0);
        if(start+cart.prgSize()+cart.chrSize()!=file.size()) return -1;
        return int(start)+(area=="chr"?cart.prgSize():0)+offset;
    }
    uint8_t read(const std::string& area,int offset) const {
        if(offset<0 || offset>=size(area)) throw std::out_of_range("Outside cartridge region");
        if(area=="chrRam") return mapper.debugChrRam()[offset];
        int pos=fileOffset(area,offset);
        if(pos<0) throw std::invalid_argument("Physical ROM reads require matching iNES or NES 2.0 layout");
        return cart.romFile().data(pos);
    }
    int offset(bool cpu,int addr) const {
        if(!known || (cpu ? addr<32768 || addr>65535 : addr<0 || addr>=8192)) return -1;
        return mappingAt(cart,addr).offset;
    }
    Json translate(bool cpu,int addr) const {
        int n=offset(cpu,addr);
        if(n<0) throw std::invalid_argument("Unsupported mapper, address or unmapped bank");
        auto area=region(cpu,addr);
        int file=fileOffset(area,n);
        return {{"address",addr},{"region",area},{"offset",n},{"bank",n/(cpu?8192:1024)},
                {"bankSize",cpu?8192:1024},{"fileOffset",file<0?Json(nullptr):Json(file)}};
    }
    Json banks() const {
        Json result={{"supported",known}};
        if(known) {
            result["prg8k"]=prg;
            result["chr1k"]=chr;
            result["chrRegion"]=region(false);
            for(int i=0;i<8;++i) {
                result["chrRegions"].push_back(region(false,i*1024));
                if(chrRam[i]!=chrRam[0]) result["chrRegion"]="mixed";
            }
            for(int i=0;i<4;++i) if(offset(true,32768+i*8192)<0) result["prg8k"][i]=nullptr;
            for(int i=0;i<8;++i) if(offset(false,i*1024)<0) result["chr1k"][i]=nullptr;
        }
        return result;
    }
    Json status() {
        decodeRegisters();
        if(regs.empty() && known) {
            struct Fields final : SerializationBase {
                Json values=Json::object();
                Mode mode() const override { return Mode::Write; }
                void single(uint8_t*,size_t) override {}
                void byteRegisters(const char* name,const uint8_t* bytes,size_t count) override {
                    if(name[0]=='m' && name[1]=='_' && count<=16)
                        values[name+2]=std::vector<uint8_t>(bytes,bytes+count);
                }
                void scalar(const char* name,uint64_t value) override {
                    if(name[0]=='m' && name[1]=='_' && values.size()<128)
                        values[name+2]=value;
                }
            } fields;
            mapper.serialization(fields);
            regs=std::move(fields.values);
        }
        static constexpr const char* names[]={"horizontal","vertical","singleA","singleB","fourScreen","custom"};
        auto result=banks();
        if(!known) result["mappingNote"]=dynamic_cast<DeadEndMapper*>(&mapper)
            ? "Placeholder mapper without a cartridge decoder" : "Not a cartridge ROM board";
        if(cart.mapperId()==101) result["mappingNote"]="Core implements CHR selection only";
        result.update({{"mapper",cart.mapperId()},{"submapper",cart.subMapperId()},
            {"name",getMapperName(cart.mapperId())},{"chip",cart.chip()},
            {"prgBytes",cart.prgSize()},{"chrBytes",cart.chrSize()},{"chrRamBytes",mapper.debugChrRamSize()},
            {"mirroring",names[int(cart.getMirroringType())]},{"irq",cart.getInterruptFlag()},
            {"registers",regs}});
        return result;
    }
};

} // namespace GeraNES
