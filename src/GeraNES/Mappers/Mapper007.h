#pragma once

#include "BaseMapper.h"

namespace GeraNES {

//NROM
class Mapper007 : public BaseMapper
{
    friend class MapperDebugView;
private:

    uint8_t m_PRGReg = 0;
    uint8_t m_PRGRegMask = 0;

    bool m_mirroring = false;

public:

    Mapper007(ICartridgeData& cd) : BaseMapper(cd)
    {
        m_PRGRegMask = calculateMask(cd.numberOfPRGBanks<BankSize::B32K>());    
    }

    GERANES_HOT void writePrg(int /*addr*/, uint8_t data) override
    {
        m_mirroring = data&0x10;
        m_PRGReg = data&m_PRGRegMask;
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        return bankOffset<BankSize::B32K>(m_PRGReg,addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper007::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_HOT MirroringType mirroringType() override
    {
        if(!m_mirroring) return MirroringType::SINGLE_SCREEN_A;
        return MirroringType::SINGLE_SCREEN_B;
    }

    void reset() override
    {
        m_PRGReg = 0;
        m_mirroring = false;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);

        SERIALIZEDATA(s, m_PRGReg);
        SERIALIZEDATA(s, m_PRGRegMask);
        SERIALIZEDATA(s, m_mirroring);
    }

};

} // namespace GeraNES
