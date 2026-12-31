#pragma once

#include "BaseMapper.h"

namespace GeraNES {

//UxROM
class Mapper002 : public BaseMapper
{
    friend class MapperDebugView;
private:

    int m_selectedBank = 0;
    bool m_hasBusConflicts = false;

public:

    Mapper002(ICartridgeData& cd) : BaseMapper(cd)
    {
        // NES 2.0 Mapper 2:
        // submapper 1 = no bus conflicts, submapper 2 = bus conflicts.
        m_hasBusConflicts = (cd.subMapperId() == 2);
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        if(addr < 0x4000) return bankOffset<BankSize::B16K>(m_selectedBank,addr);
        return bankOffset<BankSize::B16K>(cd().numberOfPRGBanks<BankSize::B16K>()-1,addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper002::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_HOT void writePrg(int addr, uint8_t data) override
    {
        if(m_hasBusConflicts) {
            // Effective write value is CPU data AND ROM data currently on bus.
            data &= readPrg(addr);
        }

        m_selectedBank = data;
    };

    void reset() override
    {
        m_selectedBank = 0;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);
        SERIALIZEDATA(s, m_selectedBank);
    }

};

} // namespace GeraNES
