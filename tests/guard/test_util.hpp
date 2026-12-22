// Shared helpers for guard unit tests.
#ifndef WARDEN_TEST_UTIL_HPP
#define WARDEN_TEST_UTIL_HPP

#include <warden/wire.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/policy.hpp"
#include "core/types.hpp"

namespace wt {

inline std::string readPolicyText() {
    std::string s;
    FILE* f = std::fopen(WARDEN_TEST_POLICY, "rb");
    if (f == nullptr) return s;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    std::fclose(f);
    return s;
}

inline bool loadPolicy(warden::Policy& p) {
    const std::string t = readPolicyText();
    char err[128];
    return warden::parsePolicy(t.data(), t.size(), p, err, sizeof(err));
}

inline void hdr(wd_hdr_t& h, uint8_t type, size_t len, uint32_t tick, uint16_t flags = 0) {
    h.magic = WD_MAGIC;
    h.version = WD_VERSION;
    h.type = type;
    h.length = static_cast<uint16_t>(len);
    h.flags = flags;
    h.seq = 1;
    h.tick = tick;
}

inline wd_act_req_t act(uint16_t cmd, const char* tag, float a0 = 0, float a1 = 0, float a2 = 0, float a3 = 0,
                        uint32_t tick = 0, uint16_t flags = 0) {
    wd_act_req_t r;
    std::memset(&r, 0, sizeof(r));
    hdr(r.h, WD_T_ACT_REQ, sizeof(r), tick, flags);
    r.cmd = cmd;
    std::strncpy(r.tag, tag, WD_TAG_LEN - 1);
    r.args[0] = a0;
    r.args[1] = a1;
    r.args[2] = a2;
    r.args[3] = a3;
    r.ref = 7;
    return r;
}

//! Rotate v by angle |w|*t about w (Rodrigues), with sign s.
inline void rot(const float* v, const float* w, float t, float* o) {
    const float wn = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    if (wn < 1e-12f) {
        std::memcpy(o, v, 3 * sizeof(float));
        return;
    }
    const float k[3] = {w[0] / wn, w[1] / wn, w[2] / wn};
    const float th = wn * t;
    const float c = std::cos(th), s = std::sin(th);
    const float kv = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    const float kxv[3] = {k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
    for (int i = 0; i < 3; i++) o[i] = v[i] * c + kxv[i] * s + k[i] * kv * (1 - c);
}

//! Sensor frame for a body spinning at constant rate w (rad/s): body vectors = inertial vectors rotated by -w t.
inline wd_sensor_t sensor(uint32_t tick, const float* w, const float* gyro = nullptr, float soc = 0.8f) {
    wd_sensor_t s;
    std::memset(&s, 0, sizeof(s));
    hdr(s.h, WD_T_SENSOR, sizeof(s), tick);
    const float t = static_cast<float>(tick) * warden::DT;
    const float B[3] = {2.0e-5f, -1.0e-5f, 2.5e-5f};
    const float S[3] = {0.6f, 0.0f, 0.8f};
    const float nw[3] = {-w[0], -w[1], -w[2]};
    rot(B, nw, t, s.mag);
    rot(S, nw, t, s.sun);
    s.sun_valid = 1;
    for (int i = 0; i < 3; i++) s.gyro[i] = gyro ? gyro[i] : w[i];
    s.soc = soc;
    s.batt_temp = 15.0f;
    s.t_sim = static_cast<double>(t);
    return s;
}

}  // namespace wt
#endif
