#pragma once

#include "BaseMapper.h"

namespace GeraNES {

//MMC1
//SxROM
class Mapper001 : public BaseMapper
{
    friend class MapperDebugView;
private:

    int m_shiftCounter = 0;
    uint8_t m_shiftRegister = 0;
    uint8_t m_control = 0x0C;
    uint8_t m_chrBank0 = 0;
    uint8_t m_chrBank1 = 0;
    uint8_t m_prgBank = 0;

    uint8_t m_PRGMask = 0; //16k banks mask
    uint8_t m_CHRMask = 0; //4k banks maks

public:

    Mapper001(ICartridgeData& cd) : BaseMapper(cd)
    { 
        m_PRGMask = calculateMask(cd.numberOfPRGBanks<BankSize::B16K>());
        const int chrSize = cd.chrSize() > 0 ? cd.chrSize() : cd.chrRamSize();
        m_CHRMask = calculateMask(chrSize / static_cast<int>(BankSize::B4K));
    }

    GERANES_HOT void writePrg(int addr, uint8_t data) override
    {
        if(data&0x80)
        {
            m_shiftCounter = 0;
            m_shiftRegister = 0;
            m_control |= 0x0C;
        }
        else
        {
            m_shiftRegister |= (data&0x01) << m_shiftCounter ;
            m_shiftCounter++;

            if(m_shiftCounter == 5)
            {
                if(addr >= 0x0000 && addr < 0x2000)
                {
                    //control
                    m_control = m_shiftRegister&0x1F;
                }
                else if(addr >= 0x2000 && addr < 0x4000)
                {
                    //chrbank0
                    m_chrBank0 = m_shiftRegister&m_CHRMask;
                }
                else if(addr >= 0x4000 && addr < 0x6000)
                {
                    //chrbak1
                    m_chrBank1 = m_shiftRegister&m_CHRMask;
                }
                else if(addr >= 0x6000 && addr < 0x8000)
                {
                    //prgbank
                    m_prgBank = m_shiftRegister&m_PRGMask;
                }

                m_shiftCounter = 0;
                m_shiftRegister = 0;
            }
        }
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        switch( (m_control&0x0C)>>2 )
        {
        case 0: //switch 32 KB at $8000, ignoring low bit of bank number
        case 1:
            if(addr < 0x4000) return bankOffset<BankSize::B16K>(m_prgBank & 0x0E,addr);
            return bankOffset<BankSize::B16K>((m_prgBank & 0x0E) + 1,addr);
            break;

        case 2:  //fix first bank at $8000 and switch 16 KB bank at $C000
            if(addr < 0x4000) return bankOffset<BankSize::B16K>(0,addr);
            return bankOffset<BankSize::B16K>(m_prgBank&0x0F,addr);
            break;

        case 3: //fix last bank at $C000 and switch 16 KB bank at $8000
            if(addr < 0x4000) return bankOffset<BankSize::B16K>(m_prgBank&0x0F,addr);
            return bankOffset<BankSize::B16K>(cd().numberOfPRGBanks<BankSize::B16K>()-1,addr);
            break;
        }

        return -1;
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper001::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }


    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(!(m_control & 0x10)) //switch 8 KB at a time - low bit ignored in 8 KB mode
        {
            if(hasChrRam()) return {bankOffset<BankSize::B8K>(m_chrBank0 >> 1, addr), true};
            return {bankOffset<BankSize::B8K>(m_chrBank0 >> 1, addr), false};
        }

        // In 4 KB mode CHR-RAM uses the MMC1 address lines just like CHR-ROM.
        // SGROM games such as 720 Degrees rely on being able to map either 4 KB
        // half of their 8 KB RAM into either PPU pattern-table slot.
        if(addr < 0x1000)
        {
            if(hasChrRam()) return {bankOffset<BankSize::B4K>(m_chrBank0, addr), true};
            return {bankOffset<BankSize::B4K>(m_chrBank0, addr), false};
        }

        if(hasChrRam()) return {bankOffset<BankSize::B4K>(m_chrBank1, addr), true};
        return {bankOffset<BankSize::B4K>(m_chrBank1, addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper001::mapChr(addr));
    }

    GERANES_HOT void writeChr(int addr, uint8_t data) override
    {
        if(!hasChrRam()) return;

        if(!(m_control & 0x10))
        {
            writeChrRam<BankSize::B8K>(m_chrBank0 >> 1, addr, data);
        }
        else
        {
            if(addr < 0x1000)
            {
                writeChrRam<BankSize::B4K>(m_chrBank0, addr, data);
            }
            else
            {
                writeChrRam<BankSize::B4K>(m_chrBank1, addr, data);
            }
        }
    }

    GERANES_HOT MirroringType mirroringType() override
    {
        switch(m_control&0x03)
        {
        case 0: return MirroringType::SINGLE_SCREEN_A; break;
        case 1: return MirroringType::SINGLE_SCREEN_B; break;
        case 2: return MirroringType::VERTICAL; break;
        case 3: return MirroringType::HORIZONTAL; break;
        }

        return MirroringType::FOUR_SCREEN;
    }

    int32_t debugToAbsoluteChrAddress(uint16_t addr) override
    {
        if(hasChrRam()) {
            return -1;
        }

        if(!(m_control & 0x10)) {
            const int bank8k = (m_chrBank0 & m_CHRMask) >> 1;
            return (bank8k * 0x2000) + (addr & 0x1FFF);
        }

        if(addr < 0x1000) {
            return (static_cast<int>(m_chrBank0 & m_CHRMask) * 0x1000) + (addr & 0x0FFF);
        }
        return (static_cast<int>(m_chrBank1 & m_CHRMask) * 0x1000) + (addr & 0x0FFF);
    }

    void reset() override
    {
        m_shiftCounter = 0;
        m_shiftRegister = 0;
        m_control = 0x0C;
        m_chrBank0 = 0;
        m_chrBank1 = 0;
        m_prgBank = 0;
    }

    void serialization(SerializationBase &s) override
    {
        BaseMapper::serialization(s); 

        SERIALIZEDATA(s, m_shiftCounter);
        SERIALIZEDATA(s, m_shiftRegister);
        SERIALIZEDATA(s, m_control);
        SERIALIZEDATA(s, m_chrBank0);
        SERIALIZEDATA(s, m_chrBank1);
        SERIALIZEDATA(s, m_prgBank);
        SERIALIZEDATA(s, m_PRGMask);
        SERIALIZEDATA(s, m_CHRMask);
    }

};

} // namespace GeraNES
