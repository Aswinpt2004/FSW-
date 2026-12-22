#include "wire.hpp"

#include <cmath>
#include <cstring>

static_assert(sizeof(wd_hdr_t) == 16, "header layout");
static_assert(sizeof(wd_sensor_t) == 100, "sensor layout");
static_assert(sizeof(wd_act_req_t) == 52, "act_req layout");
static_assert(sizeof(wd_end_tick_t) == 36, "end_tick layout");
static_assert(sizeof(wd_verdict_t) == 48, "verdict layout");
static_assert(sizeof(wd_directive_t) == 44, "directive layout");
static_assert(sizeof(wd_status_t) == 64, "status layout");
static_assert(sizeof(wd_uplink_t) == 130, "uplink layout");
static_assert(sizeof(wd_hello_t) == 32, "hello layout");
static_assert(sizeof(float) == 4 && sizeof(double) == 8, "IEEE-754 sizes");
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "WARDEN wire protocol assumes a little-endian host"
#endif

namespace warden {

size_t frameSize(uint8_t type) {
    switch (type) {
        case WD_T_SENSOR: return sizeof(wd_sensor_t);
        case WD_T_ACT_REQ: return sizeof(wd_act_req_t);
        case WD_T_END_TICK: return sizeof(wd_end_tick_t);
        case WD_T_VERDICT: return sizeof(wd_verdict_t);
        case WD_T_DIRECTIVE: return sizeof(wd_directive_t);
        case WD_T_STATUS: return sizeof(wd_status_t);
        case WD_T_UPLINK: return sizeof(wd_uplink_t);
        case WD_T_HELLO: return sizeof(wd_hello_t);
        default: return 0U;
    }
}

bool allFinite(const float* p, int n) {
    for (int i = 0; i < n; i++) {
        if (!std::isfinite(p[i])) {
            return false;
        }
    }
    return true;
}

ParseResult parseHeader(const uint8_t* buf, size_t len, wd_hdr_t& hdr) {
    if (buf == nullptr || len < sizeof(wd_hdr_t)) {
        return ParseResult::SHORT;
    }
    std::memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != WD_MAGIC) {
        return ParseResult::BAD_MAGIC;
    }
    if (hdr.version != WD_VERSION) {
        return ParseResult::BAD_VERSION;
    }
    const size_t want = frameSize(hdr.type);
    if (want == 0U) {
        return ParseResult::BAD_TYPE;
    }
    if (hdr.length != want || len != want) {
        return ParseResult::BAD_LENGTH;
    }
    return ParseResult::OK;
}

namespace {
template <typename T>
ParseResult typed(const uint8_t* buf, size_t len, uint8_t type, T& out) {
    wd_hdr_t h;
    const ParseResult r = parseHeader(buf, len, h);
    if (r != ParseResult::OK) {
        return r;
    }
    if (h.type != type) {
        return ParseResult::BAD_TYPE;
    }
    std::memcpy(&out, buf, sizeof(T));
    return ParseResult::OK;
}

bool tagOk(const char* tag) {
    // must be NUL-terminated within the field and consist of [a-z0-9_]
    bool term = false;
    for (unsigned i = 0; i < WD_TAG_LEN; i++) {
        const char c = tag[i];
        if (c == '\0') {
            term = true;
            break;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return term && tag[0] != '\0';
}
}  // namespace

ParseResult parseActReq(const uint8_t* buf, size_t len, wd_act_req_t& out) {
    const ParseResult r = typed(buf, len, WD_T_ACT_REQ, out);
    if (r != ParseResult::OK) {
        return r;
    }
    if (out.cmd == WD_C_NONE || out.cmd > WD_C_CMD_MAX || !tagOk(out.tag) || (out.h.flags & ~WD_F_ARM) != 0U) {
        return ParseResult::BAD_FIELD;
    }
    return ParseResult::OK;  // finiteness is a policy rule (R_CAP_005), checked by the engine
}

ParseResult parseSensor(const uint8_t* buf, size_t len, wd_sensor_t& out) {
    const ParseResult r = typed(buf, len, WD_T_SENSOR, out);
    if (r != ParseResult::OK) {
        return r;
    }
    if (!std::isfinite(out.t_sim) || !allFinite(out.gyro, 3) || !allFinite(out.mag, 3) || !allFinite(out.sun, 3) ||
        !allFinite(out.wheel_speed, 3) || !std::isfinite(out.soc) || !std::isfinite(out.batt_temp)) {
        return ParseResult::BAD_FIELD;
    }
    return ParseResult::OK;
}

ParseResult parseDirective(const uint8_t* buf, size_t len, wd_directive_t& out) {
    const ParseResult r = typed(buf, len, WD_T_DIRECTIVE, out);
    if (r != ParseResult::OK) {
        return r;
    }
    if (out.directive == 0U || out.directive > WD_D_MAX) {
        return ParseResult::BAD_FIELD;
    }
    return ParseResult::OK;
}

ParseResult parseEndTick(const uint8_t* buf, size_t len, wd_end_tick_t& out) {
    const ParseResult r = typed(buf, len, WD_T_END_TICK, out);
    if (r != ParseResult::OK) {
        return r;
    }
    return tagOk(out.tag) ? ParseResult::OK : ParseResult::BAD_FIELD;
}

ParseResult parseHello(const uint8_t* buf, size_t len, wd_hello_t& out) {
    const ParseResult r = typed(buf, len, WD_T_HELLO, out);
    if (r != ParseResult::OK) {
        return r;
    }
    if (out.role < WD_R_SENSOR_SUB || out.role > WD_R_SAFE) {
        return ParseResult::BAD_FIELD;
    }
    return ParseResult::OK;  // the tag in HELLO is informational only; identity comes from SO_PEERCRED
}

}  // namespace warden
