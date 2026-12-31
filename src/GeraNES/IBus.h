#pragma once

#include "defines.h"
#include "DebugEvents.h"

namespace GeraNES {

enum class CpuReadKind : uint8_t { Data, Opcode, Operand, Dummy, Dma, Vector };

class Ibus
{
public:

#ifdef GERANES_MCP
    virtual uint8_t read(int addr, CpuReadKind kind = CpuReadKind::Data) = 0;
#else
    virtual uint8_t read(int addr) = 0;
    uint8_t read(int addr, CpuReadKind) { return read(addr); }
#endif
    virtual void write(int addr, uint8_t data) = 0;
    virtual uint8_t getOpenBus() const = 0;
    virtual void setOpenBus(uint8_t data) = 0;
    virtual void onCpuBusAccessEnd(int addr, bool write) = 0;
    virtual void onCpuGetToPutTransition() = 0;
    virtual void onDebugEvent(DebugEvent event, uint16_t address = 0, uint8_t value = 0) = 0;
    virtual ~Ibus(){}
};

} // namespace GeraNES
