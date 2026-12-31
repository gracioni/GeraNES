#pragma once

#include "GeraNES/APU/APU.h"
#include <nlohmann/json.hpp>

namespace GeraNES {

// Inspect live counters without a CPU read of $4015, which acknowledges frame IRQ.
struct ApuDebugView {
    using Json=nlohmann::json;

    static Json describe(APU& apu) {
        const double clock=apu.m_settings.CPUClockHz();
        auto pulse=[clock](PulseChannel& p)->Json {
            return {{"enabled",p.m_enabled},{"period",p.m_period},{"duty",p.m_duty},
                    {"timerHz",clock/(16.0*(p.m_period+1))},{"length",p.m_lengthCounter},
                    {"volume",p.getVolume()},{"constant",p.m_constantVolumeMode},
                    {"envelope",p.m_envelopVolume},{"envelopeDivider",p.m_envelopCounter},
                    {"loop",p.m_loop},{"sweepEnabled",p.m_sweepEnabled},{"sweepShift",p.m_sweepShift},
                    {"sweepNegative",p.m_sweepNegative},{"sweepPeriod",p.m_sweepPeriod}};
        };
        auto& t=apu.m_triangle;
        auto& n=apu.m_noise;
        auto& d=apu.m_sample;
        return {
            {"clockHz",clock},{"pulse1",pulse(apu.m_pulse1)},{"pulse2",pulse(apu.m_pulse2)},
            {"triangle",{{"enabled",t.m_enabled},{"period",t.m_period},{"timerHz",clock/(32.0*(t.m_period+1))},
                         {"volume",t.getVolume()},{"length",t.m_lengthCounter},{"linear",t.m_linearCounter},
                         {"linearLoad",t.m_linearLoad},{"reload",t.m_linearReloadFlag}}},
            {"noise",{{"enabled",n.m_enabled},{"period",n.m_period},{"shortMode",n.m_mode},
                      {"volume",n.getVolume()},{"length",n.m_lengthCounter},{"constant",n.m_constantVolumeMode},
                      {"envelope",n.m_envelopVolume},{"loop",n.m_loop}}},
            {"dmc",{{"enabled",d.m_enabled},{"period",d.getPeriod()},{"rateIndex",d.m_periodIndex},
                    {"loop",d.loopEnabled()},{"irqEnabled",d.irqEnabled()},{"irq",d.m_interruptFlag},
                    {"sampleAddress",d.m_sampleAddr},{"sampleLength",d.m_sampleLength},
                    {"currentAddress",d.m_currentAddr},{"bytesRemaining",d.m_bytesRemaining},
                    {"bitsRemaining",d.m_bitsRemaining},{"bufferFull",d.m_readBufferFilled},
                    {"silence",d.m_silenceFlag},{"dac",d.m_deltaCounter}}},
            {"sequencer",{{"fiveStep",apu.m_mode},{"step",apu.m_frameStep},{"nextDelay",apu.m_nextDelay},
                          {"irq",apu.frameInterruptFlag()},{"irqInhibited",apu.m_interruptInhibitFlag}}}
        };
    }
};

} // namespace GeraNES
