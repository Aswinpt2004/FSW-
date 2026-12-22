// ======================================================================
// \title  Adcs.cpp
// \brief  Application ADCS. Fault hooks (Faults.hpp) exist only to exercise the campaign.
// ======================================================================
#include "Components/Adcs/Adcs.hpp"

#include <Components/Types/Faults.hpp>
#include <warden/wire.h>

#include <pthread.h>
#include <unistd.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Warden {

namespace {
const F32 J[3] = {0.042f, 0.042f, 0.007f};
constexpr F32 IW = 2.0e-5f;
constexpr F32 MTQ_MAX = 0.2f;
constexpr F32 CALM_RATE = 0.5f * 0.0174533f;
constexpr U32 CALM_TICKS = 50U;
constexpr F32 RAD2DEG = 57.29578f;

F32 norm3(const F32 v[3]) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

void* spin(void* arg) {
    (void)arg;
    volatile U64 x = 0U;
    for (;;) {
        x = x + 1U;  // fault injection: CPU exhaustion
    }
    return nullptr;
}
}  // namespace

Adcs::Adcs(const char* const compName)
    : AdcsComponentBase(compName),
      m_s(),
      m_haveSensors(false),
      m_mode(AdcsMode::DETUMBLE),
      m_calmTicks(0U),
      m_desatActive(false),
      m_bias{0.0f, 0.0f, 0.0f},
      m_hogStarted(false) {}

Adcs::~Adcs() {}

void Adcs::loadCalibration(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        return;  // no calibration: zero bias
    }
    U8 raw[16];
    const size_t n = std::fread(raw, 1U, sizeof(raw), f);
    (void)std::fclose(f);
    if (n == sizeof(raw) && std::memcmp(raw, "WCAL", 4U) == 0) {
        std::memcpy(this->m_bias, &raw[4], sizeof(this->m_bias));
        this->log_ACTIVITY_LO_CalLoaded(this->m_bias[0], this->m_bias[1], this->m_bias[2]);
    }
}

void Adcs::sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) {
    (void)portNum;
    this->m_s = data;
    this->m_haveSensors = true;
}

void Adcs::setMode(AdcsMode mode) {
    if (mode != this->m_mode) {
        this->m_mode = mode;
        this->m_calmTicks = 0U;
        this->log_ACTIVITY_HI_ModeChanged(mode);
    }
}

void Adcs::applyFaults(U32 tick) {
    if (Faults::active("core_crash", tick)) {
        std::abort();
    }
    if (Faults::active("core_hang", tick)) {
        for (;;) {
            (void)::sleep(1U);  // fault injection: deadlock / hang
        }
    }
    if (Faults::active("core_memhog", tick)) {
        // fault injection: unbounded allocation (violates the no-allocation rule on purpose)
        const size_t sz = 8U * 1024U * 1024U;
        char* p = static_cast<char*>(std::malloc(sz));
        if (p != nullptr) {
            std::memset(p, 0x5A, sz);
        }
    }
    if (Faults::active("core_cpuhog", tick) && !this->m_hogStarted) {
        this->m_hogStarted = true;
        for (U32 i = 0U; i < 4U; i++) {
            pthread_t th;
            (void)pthread_create(&th, nullptr, spin, nullptr);
        }
    }
}

void Adcs::schedIn_handler(FwIndexType portNum, U32 context) {
    (void)portNum;
    (void)context;
    if (!this->m_haveSensors) {
        return;
    }
    const U32 tick = this->m_s.get_tick();
    this->applyFaults(tick);

    Fw::ParamValid valid;
    const F32 wn = this->paramGet_WN(valid);
    const F32 zeta = this->paramGet_ZETA(valid);
    const F32 omegaMax = this->paramGet_OMEGA_MAX(valid);
    const F32 tauMax = this->paramGet_TORQUE_MAX(valid);
    const F32 kDesat = this->paramGet_DESAT_GAIN(valid);
    const F32 hDesat = this->paramGet_H_DESAT(valid);

    const Vec3& g = this->m_s.get_gyro();
    F32 w[3];
    for (U32 i = 0U; i < 3U; i++) {
        w[i] = g[i] - this->m_bias[i];
    }
    const F32 wNorm = norm3(w);

    if (this->m_mode == AdcsMode::DETUMBLE) {
        this->m_calmTicks = (wNorm < CALM_RATE) ? this->m_calmTicks + 1U : 0U;
        if (this->m_calmTicks >= CALM_TICKS) {
            this->setMode(AdcsMode::SUNPOINT);
        }
    }

    F32 wCmd[3] = {0.0f, 0.0f, 0.0f};
    F32 pointErr = 0.0f;
    const Vec3& s = this->m_s.get_sun();
    if (this->m_mode == AdcsMode::SUNPOINT && this->m_s.get_sunValid()) {
        const F32 sz = (s[2] > 1.0f) ? 1.0f : ((s[2] < -1.0f) ? -1.0f : s[2]);
        pointErr = std::acos(sz);
        // rotation axis z x s
        F32 ax[3] = {-s[1], s[0], 0.0f};
        F32 an = norm3(ax);
        if (an < 1.0e-6f) {
            ax[0] = 1.0f;
            ax[1] = 0.0f;
            an = 1.0f;
        }
        F32 rate = wn / (2.0f * zeta) * pointErr;
        if (rate > omegaMax) {
            rate = omegaMax;
        }
        for (U32 i = 0U; i < 3U; i++) {
            wCmd[i] = rate * ax[i] / an;
        }
    }

    F32 tau[3] = {0.0f, 0.0f, 0.0f};
    if (this->m_mode != AdcsMode::IDLE) {
        const F32 c = 2.0f * zeta * wn;
        for (U32 i = 0U; i < 3U; i++) {
            tau[i] = -c * J[i] * (w[i] - wCmd[i]);
        }
    }
    // saturate by scaling the whole vector (preserves direction)
    F32 tmax = std::fabs(tau[0]);
    for (U32 i = 1U; i < 3U; i++) {
        tmax = (std::fabs(tau[i]) > tmax) ? std::fabs(tau[i]) : tmax;
    }
    if (tmax > tauMax && tmax > 0.0f) {
        for (U32 i = 0U; i < 3U; i++) {
            tau[i] *= tauMax / tmax;
        }
    }
    if (Faults::active("adcs_sign_flip", tick)) {
        for (U32 i = 0U; i < 3U; i++) {
            tau[i] = -tau[i];  // fault injection: sign error in the control output
        }
    }

    // momentum management
    const Vec3& ws = this->m_s.get_wheelSpeed();
    const F32 h[3] = {IW * ws[0], IW * ws[1], IW * ws[2]};
    const F32 hN = norm3(h);
    if (hN > hDesat) {
        this->m_desatActive = true;
    } else if (hN < 0.5f * hDesat) {
        this->m_desatActive = false;
    }
    F32 m[3] = {0.0f, 0.0f, 0.0f};
    const Vec3& b = this->m_s.get_mag();
    const F32 b2 = b[0] * b[0] + b[1] * b[1] + b[2] * b[2];
    if (this->m_desatActive && b2 > 1.0e-14f) {
        m[0] = kDesat * (h[1] * b[2] - h[2] * b[1]) / b2;
        m[1] = kDesat * (h[2] * b[0] - h[0] * b[2]) / b2;
        m[2] = kDesat * (h[0] * b[1] - h[1] * b[0]) / b2;
        F32 mm = std::fabs(m[0]);
        for (U32 i = 1U; i < 3U; i++) {
            mm = (std::fabs(m[i]) > mm) ? std::fabs(m[i]) : mm;
        }
        if (mm > MTQ_MAX) {
            for (U32 i = 0U; i < 3U; i++) {
                m[i] *= MTQ_MAX / mm;
            }
        }
    }

    (void)this->actOut_out(0, WD_C_WHEEL_TORQUE, tau[0], tau[1], tau[2], 0.0f, 0U);
    (void)this->actOut_out(0, WD_C_MTQ_DIPOLE, m[0], m[1], m[2], 0.0f, 0U);

    if ((tick % 5U) == 0U) {
        this->tlmWrite_Mode(this->m_mode);
        this->tlmWrite_RateNorm(wNorm * RAD2DEG);
        this->tlmWrite_PointErr(pointErr * RAD2DEG);
        this->tlmWrite_WheelH(hN);
        this->tlmWrite_TorqueNorm(norm3(tau));
    }
}

void Adcs::ADCS_SET_MODE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, const Warden::AdcsMode& mode) {
    this->setMode(mode);
    this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::OK);
}

void Adcs::ADCS_THRUSTER_FIRE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, F32 seconds) {
    (void)this->actOut_out(0, WD_C_THRUSTER_FIRE, seconds, 0.0f, 0.0f, 0.0f, WD_F_ARM);
    this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::OK);
}

void Adcs::ADCS_DEPLOY_cmdHandler(FwOpcodeType opCode, U32 cmdSeq) {
    (void)this->actOut_out(0, WD_C_DEPLOY_RELEASE, 0.0f, 0.0f, 0.0f, 0.0f, WD_F_ARM);
    this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::OK);
}

void Adcs::parameterUpdated(FwPrmIdType id) {
    // Advisory: report the change to the guard (policy range check + audit). The guard's verdict cannot
    // be enforced inside this untrusted process; enforcement is at the outputs and the persistent store.
    Fw::ParamValid valid;
    F32 v = 0.0f;
    U32 wireId = 0U;
    switch (id) {
        case PARAMID_WN: v = this->paramGet_WN(valid); wireId = 1U; break;
        case PARAMID_ZETA: v = this->paramGet_ZETA(valid); wireId = 2U; break;
        case PARAMID_OMEGA_MAX: v = this->paramGet_OMEGA_MAX(valid); wireId = 3U; break;
        case PARAMID_TORQUE_MAX: v = this->paramGet_TORQUE_MAX(valid); wireId = 4U; break;
        case PARAMID_DESAT_GAIN: v = this->paramGet_DESAT_GAIN(valid); wireId = 5U; break;
        case PARAMID_H_DESAT: v = this->paramGet_H_DESAT(valid); wireId = 6U; break;
        default: return;
    }
    (void)this->actOut_out(0, WD_C_PARAM_SET, static_cast<F32>(wireId), v, 0.0f, 0.0f, 0U);
}

}  // namespace Warden
