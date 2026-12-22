#include "Components/Power/Power.hpp"

#include <warden/wire.h>

namespace Warden {

Power::Power(const char* const compName) : PowerComponentBase(compName), m_s(), m_have(false), m_payloadOn(false) {}

Power::~Power() {}

void Power::sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) {
    (void)portNum;
    this->m_s = data;
    this->m_have = true;
}

void Power::schedIn_handler(FwIndexType portNum, U32 context) {
    (void)portNum;
    (void)context;
    if (!this->m_have) {
        return;
    }
    Fw::ParamValid valid;
    const F32 shed = this->paramGet_SOC_SHED(valid);
    const F32 resume = this->paramGet_SOC_RESUME(valid);
    const F32 eclMin = this->paramGet_SOC_ECL_MIN(valid);
    const F32 soc = 100.0f * this->m_s.get_soc();
    bool want = false;
    if (this->m_s.get_eclipse()) {
        want = soc > eclMin;
    } else {
        want = this->m_payloadOn ? (soc > shed) : (soc > resume);
    }
    if (want != this->m_payloadOn) {
        this->m_payloadOn = want;
        this->log_ACTIVITY_HI_PayloadSwitched(want, soc);
    }
    // level-triggered: the state is re-asserted every tick (bus watchdog turns the payload off otherwise)
    (void)this->actOut_out(0, WD_C_PAYLOAD_POWER, want ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f, 0U);
    if ((this->m_s.get_tick() % 5U) == 0U) {
        this->tlmWrite_SocPct(soc);
        this->tlmWrite_PayloadCmd(want);
    }
}

void Power::parameterUpdated(FwPrmIdType id) {
    Fw::ParamValid valid;
    F32 v = 0.0f;
    U32 wireId = 0U;
    switch (id) {
        case PARAMID_SOC_SHED: v = this->paramGet_SOC_SHED(valid); wireId = 11U; break;
        case PARAMID_SOC_RESUME: v = this->paramGet_SOC_RESUME(valid); wireId = 12U; break;
        case PARAMID_SOC_ECL_MIN: v = this->paramGet_SOC_ECL_MIN(valid); wireId = 13U; break;
        default: return;
    }
    (void)this->actOut_out(0, WD_C_PARAM_SET, static_cast<F32>(wireId), v, 0.0f, 0.0f, 0U);
}

}  // namespace Warden
