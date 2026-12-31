#pragma once

#include "BaseMapper.h"

namespace GeraNES {

// iNES Mapper 87 (Jaleco JF-xx)
// - PRG is fixed
// - CHR 8KB bank selected by writes in $6000-$7FFF
// - bank select uses swapped low bits: [b1 b0] -> [b0 b1]
class Mapper087 : public BaseMapper
{
private:
    uint8_t m_chrReg = 0;
    uint8_t m_chrMask = 0; // 8KB CHR bank mask

    GERANES_INLINE uint8_t decodeChrBank(uint8_t data) const
    {
        const uint8_t b0 = static_cast<uint8_t>((data >> 0) & 0x01);
        const uint8_t b1 = static_cast<uint8_t>((data >> 1) & 0x01);
        return static_cast<uint8_t>((b0 << 1) | b1);
    }

public:
    Mapper087(ICartridgeData& cd) : BaseMapper(cd)
    {
        m_chrMask = calculateMask(cd.numberOfCHRBanks<BankSize::B8K>());
    }

    GERANES_INLINE int mapPrg(int addr) override
    {
        // Fixed PRG mapping.
        if(cd().numberOfPRGBanks<BankSize::B16K>() == 1) {
            return bankOffset<BankSize::B16K>(0, addr);
        }
        return bankOffset<BankSize::B32K>(0, addr);
    }

    GERANES_HOT uint8_t readPrg(int addr) override
    {
        const int offset = Mapper087::mapPrg(addr);
        return offset < 0 ? 0 : cd().readPrg(offset);
    }

    GERANES_HOT void writeSaveRam(int /*addr*/, uint8_t data) override
    {
        m_chrReg = decodeChrBank(data) & m_chrMask;
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {
        if(hasChrRam()) return BaseMapper::mapChr(addr);
        return {bankOffset<BankSize::B8K>(m_chrReg, addr), false};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper087::mapChr(addr));
    }

    void reset() override
    {
        m_chrReg = 0;
    }

    void serialization(SerializationBase& s) override
    {
        BaseMapper::serialization(s);
        SERIALIZEDATA(s, m_chrReg);
        SERIALIZEDATA(s, m_chrMask);
    }
};

} // namespace GeraNES
