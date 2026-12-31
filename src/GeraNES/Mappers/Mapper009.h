#pragma once

#include "BaseMapper.h"

namespace GeraNES {

//MMC2 PxROM
class Mapper009 : public BaseMapper
{
    friend class MapperDebugView;
private:

    uint8_t m_PRGRegMask = 0;
    uint8_t m_CHRMask = 0;

    uint8_t m_PRGReg = 0;
    uint8_t m_CHRReg0A = 0;
    uint8_t m_CHRReg0B = 0;
    uint8_t m_CHRReg1A = 0;
    uint8_t m_CHRReg1B = 0;
    bool m_mirrorMode = false;

    bool m_latch1 = false;
    bool m_latch2 = false;

    uint8_t numberOfPRG8kBanks = 0;

public:

    Mapper009(ICartridgeData& cd) : BaseMapper(cd)
    {
        numberOfPRG8kBanks  = cd.numberOfPRGBanks<BankSize::B8K>();

        m_PRGRegMask = calculateMask(numberOfPRG8kBanks);
        m_CHRMask = calculateMask(cd.numberOfCHRBanks<BankSize::B4K>());
    }

    GERANES_HOT void writePrg(int addr, uint8_t data) override
    {
        if(addr >= 0x2000 && addr < 0x3000) {
            m_PRGReg = data&m_PRGRegMask;
        }
        else if (addr < 0x4000) {
            m_CHRReg0A = data&m_CHRMask;
        }
        else if (addr < 0x5000) {
            m_CHRReg0B = data&m_CHRMask;
        }
        else if (addr < 0x6000) {
            m_CHRReg1A = data&m_CHRMask;
        }
        else if (addr < 0x7000) {
            m_CHRReg1B = data&m_CHRMask;
        }
        else if (addr < 0x8000) {
            m_mirrorMode = data&1;
        }
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        addr &= 0x7FFF;

        if(addr < 0x2000) return bankOffset<BankSize::B8K>(m_PRGReg,addr);
        else if(addr < 0x4000) return bankOffset<BankSize::B8K>(numberOfPRG8kBanks-3,addr);
        else if(addr < 0x6000) return bankOffset<BankSize::B8K>(numberOfPRG8kBanks-2,addr);

        return bankOffset<BankSize::B8K>(numberOfPRG8kBanks-1,addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper009::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::mapChr(addr);
        const int bank = addr < 0x1000 ? (m_latch1 ? m_CHRReg0B : m_CHRReg0A)
                                       : (m_latch2 ? m_CHRReg1B : m_CHRReg1A);
        return {bankOffset<BankSize::B4K>(bank,addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::readChr(addr);
        uint8_t ret = readMappedChr(Mapper009::mapChr(addr));
        addr &= 0x1FFF;
        if(addr == 0x0FD8) m_latch1 = false;
        else if(addr == 0x0FE8) m_latch1 = true;
        else if(addr >= 0x1FD8 && addr <= 0x1FDF) m_latch2 = false;
        else if(addr >= 0x1FE8 && addr <= 0x1FEF) m_latch2 = true;


        return ret;
    }

    GERANES_HOT MirroringType mirroringType() override
    {
        if(m_mirrorMode) return MirroringType::HORIZONTAL;
        return MirroringType::VERTICAL;
    }

    void reset() override
    {
        m_PRGReg = 0;
        m_CHRReg0A = 0;
        m_CHRReg0B = 0;
        m_CHRReg1A = 0;
        m_CHRReg1B = 0;
        m_mirrorMode = false;
        m_latch1 = false;
        m_latch2 = false;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);

        SERIALIZEDATA(s, m_PRGRegMask);
        SERIALIZEDATA(s, m_CHRMask);

        SERIALIZEDATA(s, m_PRGReg);
        SERIALIZEDATA(s, m_CHRReg0A);
        SERIALIZEDATA(s, m_CHRReg0B);
        SERIALIZEDATA(s, m_CHRReg1A);
        SERIALIZEDATA(s, m_CHRReg1B);
        SERIALIZEDATA(s, m_mirrorMode);

        SERIALIZEDATA(s, m_latch1);
        SERIALIZEDATA(s, m_latch2);

        SERIALIZEDATA(s, numberOfPRG8kBanks);
    }

};

} // namespace GeraNES
