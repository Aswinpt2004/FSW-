/*
 * WARDEN wire protocol. Shared by guard (C++), safe_controller (C99), F' app (C++).
 * Mirrored in sim/warden_sim/wire.py. Fixed-size, little-endian frames over SOCK_SEQPACKET.
 * Host assumption: little-endian, IEEE-754 (checked by static asserts in wire.cpp).
 * Requirement trace: REQ-IPC-001..004.
 */
#ifndef WARDEN_WIRE_H
#define WARDEN_WIRE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WD_MAGIC 0x5744u
#define WD_VERSION 1u
#define WD_TAG_LEN 14u
#define WD_UPLINK_MAX 112u
#define WD_MAX_FRAME 160u

/* Frame types */
enum wd_type {
    WD_T_SENSOR = 1,
    WD_T_ACT_REQ = 2,
    WD_T_END_TICK = 3,
    WD_T_VERDICT = 4,
    WD_T_DIRECTIVE = 5,
    WD_T_STATUS = 6,
    WD_T_UPLINK = 7,
    WD_T_HELLO = 8,
    WD_T_TYPE_MAX = 8
};

/* Header flags */
#define WD_F_ARM 0x0001u

/* Commands (ACT_REQ.cmd) */
enum wd_cmd {
    WD_C_NONE = 0,
    WD_C_WHEEL_TORQUE = 1,   /* args[0..2] N*m body axes */
    WD_C_MTQ_DIPOLE = 2,     /* args[0..2] A*m^2 */
    WD_C_HEATER_POWER = 3,   /* args[0] W */
    WD_C_PAYLOAD_POWER = 4,  /* args[0] 0/1 */
    WD_C_THRUSTER_FIRE = 5,  /* args[0] seconds (hazardous) */
    WD_C_DEPLOY_RELEASE = 6, /* no args (hazardous, irreversible) */
    WD_C_PARAM_SET = 7,      /* args[0] param id, args[1] value */
    WD_C_MODE_REQUEST = 8,   /* args[0] requested mode */
    WD_C_DOWNLINK_PRIO = 9,  /* args[0] frame id, args[1] priority 0..7 (WARDEN-AI) */
    WD_C_FRAME_LOWVAL = 10,  /* args[0] frame id (WARDEN-AI) */
    WD_C_CMD_MAX = 10
};

/* Verdicts */
enum wd_verdict { WD_V_ALLOW = 0, WD_V_CLAMP = 1, WD_V_REJECT = 2, WD_V_ESCALATE = 3, WD_V_ARMED = 4, WD_V_EXECUTED = 5 };

/* Modes */
enum wd_mode { WD_M_BOOT = 0, WD_M_NOMINAL = 1, WD_M_DEGRADED = 2, WD_M_SAFE = 3, WD_M_RECOVERY = 4 };

/* Ground directives */
enum wd_directive { WD_D_CONFIRM = 1, WD_D_AUTH_NOMINAL = 2, WD_D_ENTER_SAFE = 3, WD_D_RECOVER = 4, WD_D_PROMOTE = 5, WD_D_MAX = 5 };

/* HELLO roles */
enum wd_role { WD_R_SENSOR_SUB = 1, WD_R_BUS_CLIENT = 2, WD_R_APP = 3, WD_R_SAFE = 4 };

#pragma pack(push, 1)
typedef struct {
    uint16_t magic;
    uint8_t version;
    uint8_t type;
    uint16_t length;
    uint16_t flags;
    uint32_t seq;
    uint32_t tick;
} wd_hdr_t; /* 16 bytes */

typedef struct {
    wd_hdr_t h;
    double t_sim;          /* s */
    float gyro[3];         /* rad/s body */
    float mag[3];          /* T body */
    float sun[3];          /* unit vector body (valid if sun_valid) */
    float wheel_speed[3];  /* rad/s */
    float soc;             /* 0..1 */
    float batt_v;          /* V */
    float batt_temp;       /* degC */
    float bus_power;       /* W load */
    float prop_kg;         /* propellant */
    uint8_t sun_valid;
    uint8_t eclipse;
    uint8_t payload_on;
    uint8_t deployed;
    uint8_t heater_on;
    uint8_t pad[3];
} wd_sensor_t;

typedef struct {
    wd_hdr_t h;
    uint16_t cmd;
    char tag[WD_TAG_LEN];
    float args[4];
    uint32_t ref;
} wd_act_req_t;

typedef struct {
    wd_hdr_t h;
    uint32_t status;
    char tag[WD_TAG_LEN];
    uint16_t pad;
} wd_end_tick_t;

typedef struct {
    wd_hdr_t h;
    uint32_t ref;
    uint16_t cmd;
    uint16_t rule;
    uint8_t verdict;
    uint8_t mode;
    uint16_t pad;
    uint32_t nonce;
    float applied[4];
} wd_verdict_t;

typedef struct {
    wd_hdr_t h;
    uint32_t counter;
    uint8_t directive;
    uint8_t pad[3];
    uint32_t arg;
    uint8_t mac[16];
} wd_directive_t;

typedef struct {
    wd_hdr_t h;
    uint8_t mode;
    uint8_t last_verdict;
    uint16_t last_rule;
    uint32_t violations;
    uint32_t armed_nonce;
    uint32_t armed_cmd;
    uint32_t audit_seq;
    uint8_t audit_hash[8];
    uint32_t last_counter;
    uint8_t mac[16];
} wd_status_t;

typedef struct {
    wd_hdr_t h;
    uint16_t len;
    uint8_t data[WD_UPLINK_MAX];
} wd_uplink_t;

typedef struct {
    wd_hdr_t h;
    char tag[WD_TAG_LEN];
    uint8_t role;
    uint8_t pad;
} wd_hello_t;
#pragma pack(pop)

#ifdef __cplusplus
}
#endif
#endif /* WARDEN_WIRE_H */
