#pragma once

#include "BaseMapper.h"

namespace GeraNES {

class Mapper011 : public BaseMapper
{
    friend class MapperDebugView;
private:

    uint8_t m_PRGMask = 0;
    uint8_t m_CHRMask = 0;

    uint8_t m_PRGBank = 0;
    uint8_t m_CHRBank = 0;

public:

    Mapper011(ICartridgeData& cd) : BaseMapper(cd)
    {
        m_PRGMask = calculateMask(cd.numberOfPRGBanks<BankSize::B32K>());
        m_CHRMask = calculateMask(cd.numberOfCHRBanks<BankSize::B8K>());
    }

    GERANES_HOT void writePrg(int /*addr*/, uint8_t data) override
    {
        m_PRGBank = (data&0x03)&m_PRGMask;
        m_CHRBank = ((data&0xF0)>>4)&m_CHRMask;
    };

    GERANES_INLINE int mapPrg(int addr) override
    {
        addr &= 0x7FFF;
        return bankOffset<BankSize::B32K>(m_PRGBank, addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper011::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::mapChr(addr);

        addr &= 0x1FFF;
        return {bankOffset<BankSize::B8K>(m_CHRBank,addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper011::mapChr(addr));
    }

    void reset() override
    {
        m_PRGBank = 0;
        m_CHRBank = 0;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);

        SERIALIZEDATA(s, m_PRGMask);
        SERIALIZEDATA(s, m_CHRMask);
        SERIALIZEDATA(s, m_PRGBank);
        SERIALIZEDATA(s, m_CHRBank);
    }
};

} // namespace GeraNES
