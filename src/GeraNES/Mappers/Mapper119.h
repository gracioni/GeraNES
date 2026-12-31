#pragma once

#include "Mapper004.h"

namespace GeraNES {

class Mapper119 : public Mapper004 {

private:

    const uint8_t CHRRAM_BIT_MASK = 0x40; //bit 6
    uint8_t m_chrRamMask = 0;

public:

    Mapper119(ICartridgeData& cd) : Mapper004(cd)
    {
        // Mapper 119 (TQROM) has CHR-ROM and CHR-RAM at the same time.
        // Mapper004's constructor picks a single mask path, so fix both masks here.
        m_chrMask = calculateMask(cd.numberOfCHRBanks<BankSize::B1K>());

        int chrRamSize = cd.chrRamSize();
        if(cd.chrRamSize() == 0) {
            chrRamSize = static_cast<int>(BankSize::B8K);
            allocateChrRam(chrRamSize);
        }

        m_chrRamMask = calculateMask(chrRamSize / static_cast<int>(BankSize::B1K));
    }

    template<BankSize bs>
    GERANES_INLINE uint8_t readChrRam(int bank, int addr)
    {        
        addr = (bank << log2(bs)) + (addr&(static_cast<int>(bs)-1));
        addr = addr&(static_cast<int>(BankSize::B8K)-1);
        return chrRam()[addr];
    }

    template<BankSize bs>
    GERANES_INLINE void writeChrRam(int bank, int addr, uint8_t data)
    {
        addr = (bank << log2(bs)) + (addr&(static_cast<int>(bs)-1));
        addr = addr&(static_cast<int>(BankSize::B8K)-1);
        chrRam()[addr] = data;
    }

    GERANES_INLINE ChrMapping mapChr(int addr) override
    {

        if(!m_chrMode)
        {
            switch(addr>>10) {
            case 0:
            case 1: if(m_chrReg[0]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B2K>((m_chrReg[0]&m_chrRamMask)>>1,addr) & 0x1fff, true}; break;
            case 2:
            case 3: if(m_chrReg[1]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B2K>((m_chrReg[1]&m_chrRamMask)>>1,addr) & 0x1fff, true}; break;
            case 4: if(m_chrReg[2]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[2]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 5: if(m_chrReg[3]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[3]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 6: if(m_chrReg[4]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[4]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 7: if(m_chrReg[5]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[5]&m_chrRamMask,addr) & 0x1fff, true}; break;
            }

        }
        else
        {
            switch(addr>>10) {
            case 0: if(m_chrReg[2]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[2]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 1: if(m_chrReg[3]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[3]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 2: if(m_chrReg[4]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[4]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 3: if(m_chrReg[5]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B1K>(m_chrReg[5]&m_chrRamMask,addr) & 0x1fff, true}; break;
            case 4:
            case 5: if(m_chrReg[0]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B2K>((m_chrReg[0]&m_chrRamMask)>>1,addr) & 0x1fff, true}; break;
            case 6:
            case 7: if(m_chrReg[1]&CHRRAM_BIT_MASK) return {bankOffset<BankSize::B2K>((m_chrReg[1]&m_chrRamMask)>>1,addr) & 0x1fff, true}; break;
            }
        }

        if(!m_chrMode)
        {
            switch(addr >> 10) { // addr/1k
            case 0:
            case 1: return {bankOffset<BankSize::B2K>((m_chrReg[0]&m_chrMask)>>1,addr), false};
            case 2:
            case 3: return {bankOffset<BankSize::B2K>((m_chrReg[1]&m_chrMask)>>1,addr), false};
            case 4: return {bankOffset<BankSize::B1K>(m_chrReg[2]&m_chrMask,addr), false};
            case 5: return {bankOffset<BankSize::B1K>(m_chrReg[3]&m_chrMask,addr), false};
            case 6: return {bankOffset<BankSize::B1K>(m_chrReg[4]&m_chrMask,addr), false};
            case 7: return {bankOffset<BankSize::B1K>(m_chrReg[5]&m_chrMask,addr), false};
            }
        }
        else
        {
            switch(addr>>10) {
            case 0: return {bankOffset<BankSize::B1K>(m_chrReg[2]&m_chrMask,addr), false};
            case 1: return {bankOffset<BankSize::B1K>(m_chrReg[3]&m_chrMask,addr), false};
            case 2: return {bankOffset<BankSize::B1K>(m_chrReg[4]&m_chrMask,addr), false};
            case 3: return {bankOffset<BankSize::B1K>(m_chrReg[5]&m_chrMask,addr), false};
            case 4:
            case 5: return {bankOffset<BankSize::B2K>((m_chrReg[0]&m_chrMask)>>1,addr), false};
            case 6:
            case 7: return {bankOffset<BankSize::B2K>((m_chrReg[1]&m_chrMask)>>1,addr), false};
            }

        }

        return {};
    }

    GERANES_HOT uint8_t readChr(int addr) override
    {
        return readMappedChr(Mapper119::mapChr(addr));
    }

    GERANES_HOT void writeChr(int addr, uint8_t data) override
    {
        if(!m_chrMode)
        {
            switch(addr>>10) {
            case 0:
            case 1: if(m_chrReg[0]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B2K>((m_chrReg[0]&m_chrRamMask)>>1,addr,data); break;
            case 2:
            case 3: if(m_chrReg[1]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B2K>((m_chrReg[1]&m_chrRamMask)>>1,addr,data); break;
            case 4: if(m_chrReg[2]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[2]&m_chrRamMask,addr,data); break;
            case 5: if(m_chrReg[3]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[3]&m_chrRamMask,addr,data); break;
            case 6: if(m_chrReg[4]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[4]&m_chrRamMask,addr,data); break;
            case 7: if(m_chrReg[5]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[5]&m_chrRamMask,addr,data); break;
            }
        }
        else
        {
            switch(addr>>10) {
            case 0: if(m_chrReg[2]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[2]&m_chrRamMask,addr,data); break;
            case 1: if(m_chrReg[3]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[3]&m_chrRamMask,addr,data); break;
            case 2: if(m_chrReg[4]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[4]&m_chrRamMask,addr,data); break;
            case 3: if(m_chrReg[5]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B1K>(m_chrReg[5]&m_chrRamMask,addr,data); break;
            case 4:
            case 5: if(m_chrReg[0]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B2K>((m_chrReg[0]&m_chrRamMask)>>1,addr,data); break;
            case 6:
            case 7: if(m_chrReg[1]&CHRRAM_BIT_MASK) writeChrRam<BankSize::B2K>((m_chrReg[1]&m_chrRamMask)>>1,addr,data); break;
            }
        }
    }

    void serialization(SerializationBase& s) override
    {
        Mapper004::serialization(s);
        SERIALIZEDATA(s, m_chrRamMask);
    }

};

} // namespace GeraNES
