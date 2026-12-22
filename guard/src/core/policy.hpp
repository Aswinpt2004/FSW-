// WARDEN policy: strict parser for the compiled line format (tools/policy_compile.py). REQ-POL-001..005.
#ifndef WARDEN_POLICY_HPP
#define WARDEN_POLICY_HPP

#include "types.hpp"

namespace warden {

struct Identity {
    char name[NAME_LEN];
    char user[USER_LEN];
    char tags[MAX_TAGS][NAME_LEN];
    int ntags;
    bool heartbeat;
    bool critical;
};

struct Capability {
    int ident;              // owning identity index
    char tag[NAME_LEN];
    uint16_t cmd;
    uint8_t modeMask;       // bit per Mode
    float rate;             // tokens per second
    bool continuous;        // continuous commands may be clamped; discrete never
    bool twoStage;
    float lo[4];
    float hi[4];
};

struct ParamRange {
    uint16_t id;
    float lo;
    float hi;
};

struct Limits {
    float rate_damping_threshold;
    float rate_envelope;
    float wheel_h_limit;
    float wheel_inertia;
    float torque_slew;
    float soc_floor;
    float eclipse_reserve_s;
    float battery_wh;
    float bus_base_w;
    float payload_w;
    float gyro_consistency;
    float gyro_consistency_ticks;
    float gyro_range;
    float mag_min;
    float mag_max;
    float sensor_stale_ticks;
    float heartbeat_miss_ticks;
    float violations_to_safe;
    float violation_window_ticks;
    float arm_timeout_s;
    float promote_quiet_ticks;
    float boot_ticks;
};

struct Policy {
    uint32_t version;
    Identity ids[MAX_IDENT];
    int nids;
    Capability caps[MAX_CAPS];
    int ncaps;
    ParamRange params[MAX_PARAMS];
    int nparams;
    Limits lim;
};

//! Parse a compiled policy. Returns false (and a reason) on any deviation. Never allocates.
bool parsePolicy(const char* text, size_t len, Policy& out, char* err, size_t errLen);

//! Command name <-> code
uint16_t cmdFromName(const char* name);
const char* cmdName(uint16_t cmd);

//! Lookups
int findIdentityByUser(const Policy& p, const char* user);
bool identityOwnsTag(const Policy& p, int ident, const char* tag);
const Capability* findCap(const Policy& p, const char* tag, uint16_t cmd);
const ParamRange* findParam(const Policy& p, uint16_t id);

}  // namespace warden
#endif
