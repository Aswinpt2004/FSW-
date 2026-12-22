// libFuzzer: frame sequences from arbitrary identities into the full decision engine.
// Input: repeated [ident:1][len:1][frame:len]. Checks engine invariants after every step.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "core/auth.hpp"
#include "core/engine.hpp"
#include "core/wire.hpp"

namespace {
class Null : public warden::AuditSink {
  public:
    void record(uint32_t, const char*, uint16_t, warden::Verdict, uint16_t, const float*, const char*) override {}
};
warden::Policy g_pol;
bool g_have = false;
Null g_null;
warden::Engine g_e;
const uint8_t KEY[32] = {7};

bool loadPolicy() {
    FILE* f = std::fopen(WARDEN_TEST_POLICY, "rb");
    if (!f) return false;
    static char buf[16384];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    char err[64];
    return warden::parsePolicy(buf, n, g_pol, err, sizeof(err));
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!g_have) {
        (void)warden::authInit();
        g_have = loadPolicy();
        if (!g_have) __builtin_trap();
    }
    warden::BootInfo b{true, false, false, 0};
    g_e.init(&g_pol, b, &g_null, KEY);
    warden::Output out;
    size_t i = 0;
    uint32_t tick = 0;
    while (i + 2 <= size) {
        const int ident = static_cast<int>(data[i]) % 5 - 1;  // -1..3 (3 = not in policy)
        const size_t len = data[i + 1];
        i += 2;
        if (i + len > size) break;
        const uint8_t* fr = data + i;
        i += len;
        wd_sensor_t s;
        wd_act_req_t a;
        wd_directive_t d;
        wd_end_tick_t e;
        if (warden::parseSensor(fr, len, s) == warden::ParseResult::OK) {
            s.h.tick = ++tick;
            g_e.beginTick(s);
        } else if (warden::parseActReq(fr, len, a) == warden::ParseResult::OK) {
            const warden::Decision dec = g_e.onRequest(ident, a);
            if (dec.v == warden::Verdict::ALLOW && (ident < 0 || ident >= g_pol.nids)) __builtin_trap();
        } else if (warden::parseDirective(fr, len, d) == warden::ParseResult::OK) {
            (void)g_e.onDirective(0, d);
        } else if (warden::parseEndTick(fr, len, e) == warden::ParseResult::OK) {
            g_e.onHeartbeat(ident, e.h.tick);
            g_e.endTick(out);
            // safety invariants of the outputs
            const bool app = g_e.mode() == warden::Mode::NOMINAL || g_e.mode() == warden::Mode::DEGRADED;
            for (int k = 0; k < out.n; k++) {
                const uint16_t c = out.cmds[k].cmd;
                if (c != WD_C_WHEEL_TORQUE && c != WD_C_MTQ_DIPOLE && c != WD_C_HEATER_POWER &&
                    c != WD_C_PAYLOAD_POWER && c != WD_C_THRUSTER_FIRE && c != WD_C_DEPLOY_RELEASE)
                    __builtin_trap();
                if (!warden::allFinite(out.cmds[k].args, 4)) __builtin_trap();
                if (c == WD_C_WHEEL_TORQUE)
                    for (int j = 0; j < 3; j++)
                        if (out.cmds[k].args[j] > 0.002f || out.cmds[k].args[j] < -0.002f) __builtin_trap();
                if (c == WD_C_PAYLOAD_POWER && !app && out.cmds[k].args[0] != 0.0f) __builtin_trap();
                // hazardous commands need a valid ground MAC, which the fuzzer cannot produce
                if (c == WD_C_THRUSTER_FIRE || c == WD_C_DEPLOY_RELEASE) __builtin_trap();
            }
        } else {
            g_e.onMalformed(ident);
        }
    }
    return 0;
}
