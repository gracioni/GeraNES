#pragma once

#include "BaseMapper.h"

namespace GeraNES {

//NROM
class Mapper000 : public BaseMapper
{

public:

    Mapper000(ICartridgeData& cd) : BaseMapper(cd)
    {
    }

    virtual ~Mapper000()
    {
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        if(addr < 0x4000) return bankOffset<BankSize::B16K>(0,addr);
        return bankOffset<BankSize::B16K>(cd().numberOfPRGBanks<BankSize::B16K>()-1,addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper000::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::mapChr(addr);

        return {bankOffset<BankSize::B8K>(0,addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper000::mapChr(addr));
    }   

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);       
    }

};

} // namespace GeraNES
