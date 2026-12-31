#pragma once

#include "GeraNES/defines.h"
#include "ICartridgeData.h"

#define INES_HEADER_SIZE 16

#include <fstream>
#include <string>
#include <vector>
#include <string>
#include <cstring>
#include <array>

#include "logger/logger.h"

namespace GeraNES {

class _INesFormat : public ICartridgeData
{
private:

    size_t m_PRGStartIndex;
    size_t m_CHRStartIndex;

    bool m_isValid;
    std::string m_error;

public:

    bool isNes20() const
    {
        return (m_romFile.data(7) & 0x0C) == 0x08;
    }

    static int decodeNes20RamSize(uint8_t shiftCount)
    {
        if(shiftCount == 0) return 0;
        return 64 << shiftCount;
    }

    _INesFormat(RomFile& romFile) : ICartridgeData(romFile)
    {
        m_isValid = false;
        m_error = "";

        if(m_romFile.size() < INES_HEADER_SIZE) {
            m_error = "invalid iNES header";
            return;
        }

        static constexpr std::array<char, 4> iNesBytes = {'N', 'E', 'S', '\x1A'};
        const size_t size = iNesBytes.size();

        char aux[4];
        for(size_t i = 0; i < size; ++i) aux[i] = static_cast<char>(m_romFile.data(static_cast<int>(i)));

        if(std::strncmp(aux, iNesBytes.data(), size) != 0) {
            m_error = "invalid iNES signature";
            return;
        }

        m_PRGStartIndex = INES_HEADER_SIZE + (hasTrainer()?512:0);
        m_CHRStartIndex = INES_HEADER_SIZE + (hasTrainer()?512:0) + prgSize();

        const size_t expectedFileSize = m_CHRStartIndex + chrSize();
        if(m_romFile.size() != expectedFileSize) {
            m_error = "file length does not match header information";
            return;
        }

        m_isValid = true;

        log("(iNES)");
    }

    bool valid() override {
        return m_isValid;
    }

    const std::string& error() const {
        return m_error;
    }

    int prgSize() override
    {
        if(isNes20()) {
            const int lsb = m_romFile.data(4);
            const int msb = m_romFile.data(9) & 0x0F;
            if(msb != 0x0F) {
                return ((msb << 8) | lsb) * 0x4000;
            }
        }
        return m_romFile.data(4) * 0x4000;
    }

    int chrSize() override
    {
        if(isNes20()) {
            const int lsb = m_romFile.data(5);
            const int msb = (m_romFile.data(9) >> 4) & 0x0F;
            if(msb != 0x0F) {
                return ((msb << 8) | lsb) * 0x2000;
            }
        }
        return m_romFile.data(5) * 0x2000;
    }

    GERANES_HOT MirroringType mirroringType() override
    {
        /*
        Byte 6
        Bit 0 - Indicates the type of mirroring used by the game
        where 0 indicates horizontal mirroring, 1 indicates
        vertical mirroring.
        */
        return static_cast<MirroringType>(m_romFile.data(6) & 0x01);
    }

    bool hasBattery() override
    {
        /*
        Byte 6
        Bit 1 - Indicates the presence of battery-backed RAM at
        memory locations $6000-$7FFF.
        */
        return m_romFile.data(6) & 0x02;
    }

    bool hasTrainer() override
    {
        /*
        Byte 6
        Bit 2 - Indicates the presence of a 512-uint8_t trainer at
        memory locations $7000-$71FF.
        */
        return m_romFile.data(6) & 0x04;
    }

    GERANES_HOT bool useFourScreenMirroring() override
    {
        /*
        Byte 6
        Bit 3 - If this bit is set it overrides bit 0 to indicate four-
        screen mirroring should be used.
        */
        return m_romFile.data(6) & 0x08;
    }

    int mapperId() override
    {
        if(isNes20()) {
            return ((m_romFile.data(6)&0xF0) >> 4) | (m_romFile.data(7)&0xF0) | ((m_romFile.data(8) & 0x0F) << 8);
        }
        return ((m_romFile.data(6)&0xF0) >> 4) | (m_romFile.data(7)&0xF0);
    }

    int subMapperId() override
    {
        if(isNes20()) {
            return (m_romFile.data(8) >> 4) & 0x0F;
        }
        return 0;
    }

    /*
    Byte 8
    Number of 8 KB RAM banks. For compatibility with previous
    versions of the iNES format, assume 1 page of RAM when
    this is 0.
    */
    int ramSize() override
    {
        if(isNes20()) {
            return decodeNes20RamSize(m_romFile.data(10) & 0x0F);
        }
        int n = m_romFile.data(8);
        if(n == 0) n = 1;
        return n * 0x2000;
    }

    int chrRamSize() override
    {
        if(isNes20()) {
            return decodeNes20RamSize(m_romFile.data(11) & 0x0F);
        }
        return chrSize() == 0 ? 0x2000 : 0; //default 8k        
    }

    GERANES_HOT uint8_t readTrainer(int addr) override
    {
        if(hasTrainer()) return m_romFile.data(INES_HEADER_SIZE + addr);
        return 0;
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
#ifdef GERANES_MCP
        if(MapperProbe::active) return MapperProbe::active->record(MapperProbe::Source::Prg, addr);
#endif
        return m_romFile.data(m_PRGStartIndex + addr);
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
#ifdef GERANES_MCP
        if(MapperProbe::active) return MapperProbe::active->record(MapperProbe::Source::Chr, addr);
#endif
        return m_romFile.data(m_CHRStartIndex + addr);
    }

    int saveRamSize() override {
        if(isNes20()) {
            return decodeNes20RamSize((m_romFile.data(10) >> 4) & 0x0F);
        }
        return 0x2000; //default 8k
    }

    std::string chip() override {
        return "";
    }

    GameDatabase::System sistem() override {

        if(isNes20()) {
            // NES 2.0 byte 12 bits 0-1 identify the CPU/PPU timing mode.
            switch(m_romFile.data(12) & 0x03) {
                case 0x01:
                    return GameDatabase::System::NesPal;
                case 0x03:
                    return GameDatabase::System::Dendy;
                case 0x00:
                    return GameDatabase::System::NesNtsc;
                case 0x02:
                default:
                    // Multiple-region ROMs retain the legacy filename hint,
                    // then default to NTSC when no hint is available.
                    break;
            }
        }

        if(m_romFile.fileName().find("(E)") != std::string::npos)
            return GameDatabase::System::NesPal;

        return GameDatabase::System::NesNtsc;
    }

    GameDatabase::InputType inputType() override {
        return GameDatabase::InputType::Unspecified;
    }

    GameDatabase::PpuModel vsPpuModel() override {
        return GameDatabase::PpuModel::Ppu2C02;
    }

};

} // namespace GeraNES
