#include "Components/Thermal/Thermal.hpp"

#include <warden/wire.h>

namespace Warden {

Thermal::Thermal(const char* const compName) : ThermalComponentBase(compName), m_s(), m_have(false), m_on(false) {}

Thermal::~Thermal() {}

void Thermal::sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) {
    (void)portNum;
    this->m_s = data;
    this->m_have = true;
}

void Thermal::schedIn_handler(FwIndexType portNum, U32 context) {
    (void)portNum;
    (void)context;
    if (!this->m_have) {
        return;
    }
    Fw::ParamValid valid;
    const F32 tOn = this->paramGet_T_ON(valid);
    const F32 tOff = this->paramGet_T_OFF(valid);
    const F32 pw = this->paramGet_HEATER_W(valid);
    const F32 t = this->m_s.get_battTemp();
    if (t < tOn) {
        this->m_on = true;
    } else if (t > tOff) {
        this->m_on = false;
    }
    const F32 cmd = this->m_on ? pw : 0.0f;
    (void)this->actOut_out(0, WD_C_HEATER_POWER, cmd, 0.0f, 0.0f, 0.0f, 0U);
    if ((this->m_s.get_tick() % 5U) == 0U) {
        this->tlmWrite_BattTemp(t);
        this->tlmWrite_HeaterCmd(cmd);
    }
}

void Thermal::parameterUpdated(FwPrmIdType id) {
    Fw::ParamValid valid;
    F32 v = 0.0f;
    U32 wireId = 0U;
    switch (id) {
        case PARAMID_HEATER_W: v = this->paramGet_HEATER_W(valid); wireId = 21U; break;
        case PARAMID_T_ON: v = this->paramGet_T_ON(valid); wireId = 22U; break;
        case PARAMID_T_OFF: v = this->paramGet_T_OFF(valid); wireId = 23U; break;
        default: return;
    }
    (void)this->actOut_out(0, WD_C_PARAM_SET, static_cast<F32>(wireId), v, 0.0f, 0.0f, 0U);
}

}  // namespace Warden
