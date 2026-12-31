#pragma once

#include "BaseMapper.h"

namespace GeraNES {

class Mapper066 : public BaseMapper
{
    friend class MapperDebugView;
private:

    uint8_t m_PRGREG = 0;
    uint8_t m_PRGREGMask = 0;
    uint8_t m_CHRREG = 0;
    uint8_t m_CHRREGMask = 0;

public:

    Mapper066(ICartridgeData& cd) : BaseMapper(cd)
    {
        m_PRGREGMask = calculateMask(cd.numberOfPRGBanks<BankSize::B32K>());
        m_CHRREGMask = calculateMask(cd.numberOfCHRBanks<BankSize::B8K>());
    }

    GERANES_HOT void writePrg(int /*addr*/, uint8_t data) override
    {
        m_PRGREG = ((data&0xF0)>>4)&m_PRGREGMask;
        m_CHRREG = (data&0x0F)&m_CHRREGMask;
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        return bankOffset<BankSize::B32K>(m_PRGREG,addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper066::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::mapChr(addr);

        return {bankOffset<BankSize::B8K>(m_CHRREG,addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper066::mapChr(addr));
    }

    void reset() override
    {
        m_PRGREG = 0;
        m_CHRREG = 0;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);

        SERIALIZEDATA(s, m_PRGREG);
        SERIALIZEDATA(s, m_PRGREGMask);
        SERIALIZEDATA(s, m_CHRREG);
        SERIALIZEDATA(s, m_CHRREGMask);
    }

};

} // namespace GeraNES
