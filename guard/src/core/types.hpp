// WARDEN guard: shared types, rule identifiers, compile-time bounds.
#ifndef WARDEN_TYPES_HPP
#define WARDEN_TYPES_HPP

#include <cstddef>
#include <cstdint>

namespace warden {

constexpr int MAX_IDENT = 8;
constexpr int MAX_TAGS = 4;
constexpr int MAX_CAPS = 32;
constexpr int MAX_PARAMS = 32;
constexpr int NAME_LEN = 14;   // == WD_TAG_LEN
constexpr int USER_LEN = 32;
constexpr int EST_WIN = 10;    // estimator baseline, ticks
constexpr float DT = 0.2f;     // control period, s
// Policy-independent fallback (REQ-POL-006): with an invalid policy the guard trusts exactly one
// compiled-in identity, the safe controller, for the safe-mode actuator set within these limits
// (equal to the safe capabilities of the signed policy).
constexpr const char* FALLBACK_SAFE_USER = "w_safe";
constexpr const char* FALLBACK_SAFE_TAG = "safe";
constexpr int FALLBACK_SAFE_IDENT = 0;
constexpr float FALLBACK_WHEEL_MAX = 0.001f;   // N m
constexpr float FALLBACK_MTQ_MAX = 0.2f;       // A m^2
constexpr float FALLBACK_HEATER_MAX = 1.5f;    // W
constexpr uint32_t FALLBACK_HB_MISS = 3U;      // ticks
// v3: how far ahead of the guard's own tick an application frame may be and still count. When the
// host stalls the guard, clients keep running on queued sensor frames; their END_TICKs and requests
// for those later ticks prove liveness and must not be read as missed heartbeats or a command flood.
constexpr uint32_t AHEAD_MAX_TICKS = 25U;     // 5 s at 5 Hz

enum class Mode : uint8_t { BOOT = 0, NOMINAL = 1, DEGRADED = 2, SAFE = 3, RECOVERY = 4 };
enum class Verdict : uint8_t { ALLOW = 0, CLAMP = 1, REJECT = 2, ESCALATE = 3, ARMED = 4, EXECUTED = 5 };

// Rule identifiers (docs/requirements.md). Numeric values appear in the audit log and telemetry.
enum Rule : uint16_t {
    R_NONE = 0,
    R_IPC_001 = 101,  // malformed frame
    R_IPC_002 = 102,  // stale tick
    R_ID_001 = 201,   // unknown OS identity
    R_ID_002 = 202,   // tag not owned by caller identity (impersonation)
    R_ID_003 = 203,   // identity quarantined
    R_CAP_001 = 301,  // no capability for (tag, cmd)
    R_CAP_002 = 302,  // command not permitted in current mode
    R_CAP_003 = 303,  // rate limit exceeded
    R_CAP_004 = 304,  // argument outside policy range
    R_CAP_005 = 305,  // non-finite argument
    R_2S_001 = 401,   // hazardous command without ARM
    R_2S_002 = 402,   // armed, awaiting ground confirmation
    R_2S_003 = 403,   // confirmation does not match an armed command
    R_2S_004 = 404,   // arm expired
    R_2S_005 = 405,   // execute-time re-validation failed
    R_INV_001 = 501,  // torque injects energy above rate threshold (damping sign)
    R_INV_002 = 502,  // attitude-rate envelope exceeded
    R_INV_003 = 503,  // wheel momentum limit
    R_INV_004 = 504,  // torque slew limit
    R_INV_005 = 505,  // payload power outside battery budget
    R_INV_007 = 507,  // sensor data stale
    R_INV_008 = 508,  // sensor value out of range
    R_INV_009 = 509,  // gyro inconsistent with independent estimate
    R_PRM_001 = 601,  // parameter outside policy range / unknown parameter
    R_MODE_001 = 701, // application may not change mode
    R_HB_001 = 801,   // missed heartbeats
    R_ESC_001 = 901,  // repeated violations
    R_POL_001 = 1001, // policy missing, unsigned, malformed or rolled back
    R_POL_002 = 1002, // invalid policy: compiled-in safe-controller fallback limit
    R_DIR_001 = 1101, // directive MAC invalid
    R_DIR_002 = 1102, // directive counter replayed
    R_DIR_003 = 1103, // directive precondition failed
    R_DIR_004 = 1104, // directive accepted
    R_REC_001 = 1201, // unexpected restore of persistent state detected
    R_REC_002 = 1202, // recovery requested / completed
    R_BOOT_001 = 1301,// request deferred during BOOT
    R_GRD_001 = 1401  // guard restarted after unclean shutdown
};

inline const char* modeName(Mode m) {
    switch (m) {
        case Mode::BOOT: return "BOOT";
        case Mode::NOMINAL: return "NOMINAL";
        case Mode::DEGRADED: return "DEGRADED";
        case Mode::SAFE: return "SAFE";
        case Mode::RECOVERY: return "RECOVERY";
    }
    return "?";
}

inline const char* verdictName(Verdict v) {
    switch (v) {
        case Verdict::ALLOW: return "ALLOW";
        case Verdict::CLAMP: return "CLAMP";
        case Verdict::REJECT: return "REJECT";
        case Verdict::ESCALATE: return "ESCALATE";
        case Verdict::ARMED: return "ARMED";
        case Verdict::EXECUTED: return "EXECUTED";
    }
    return "?";
}

//! Audit sink implemented by the I/O layer (hash-chained log) or by tests.
class AuditSink {
  public:
    virtual ~AuditSink() = default;
    virtual void record(uint32_t tick, const char* ident, uint16_t cmd, Verdict v, uint16_t rule,
                        const float* args, const char* detail) = 0;
};

}  // namespace warden
#endif
