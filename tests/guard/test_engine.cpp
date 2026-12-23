// Engine tests: identity, capabilities, invariants, two-stage, directives, heartbeats, modes, outputs.
// REQ-ID-*, REQ-CAP-*, REQ-INV-*, REQ-2S-*, REQ-DIR-*, REQ-HB-*, REQ-MODE-*, REQ-REC-*, REQ-SAFE-005.
#include <gtest/gtest.h>

#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "core/auth.hpp"
#include "core/engine.hpp"
#include "test_util.hpp"

using namespace warden;

namespace {

const uint8_t KEY[KEY_LEN] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2, 3, 4, 5, 6,
                              7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22};
constexpr int CORE = 0, PAYLOAD = 1, SAFE = 2;

struct Rec {
    uint32_t tick;
    std::string ident;
    uint16_t cmd;
    Verdict v;
    uint16_t rule;
    std::string detail;
};

class RecAudit : public AuditSink {
  public:
    std::vector<Rec> recs;
    void record(uint32_t tick, const char* ident, uint16_t cmd, Verdict v, uint16_t rule, const float*,
                const char* detail) override {
        recs.push_back({tick, ident ? ident : "", cmd, v, rule, detail ? detail : ""});
    }
    int count(uint16_t rule) const {
        int n = 0;
        for (const auto& r : recs) n += r.rule == rule ? 1 : 0;
        return n;
    }
    bool has(const std::string& s) const {
        for (const auto& r : recs)
            if (r.detail.find(s) != std::string::npos) return true;
        return false;
    }
};

class EngineTest : public ::testing::Test {
  protected:
    Policy pol;
    Engine e;
    RecAudit au;
    Output out;
    uint32_t k = 0;
    float w[3] = {0.001f, 0.0f, 0.0f};
    const float* gyro = nullptr;
    float soc = 0.8f;
    float wheelSpeed[3] = {0, 0, 0};
    bool hb[3] = {true, true, true};
    bool sendSafe = true;
    uint32_t ctr = 1000;

    void SetUp() override {
        ASSERT_TRUE(authInit());
        ASSERT_TRUE(wt::loadPolicy(pol));
    }
    void init(bool valid = true, bool unclean = false, bool restored = false) {
        BootInfo b{valid, unclean, restored, 0};
        e.init(valid ? &pol : nullptr, b, &au, KEY);
    }
    wd_sensor_t sensor() {
        wd_sensor_t s = wt::sensor(k, w, gyro, soc);
        std::memcpy(s.wheel_speed, wheelSpeed, sizeof(wheelSpeed));
        return s;
    }
    void begin() { e.beginTick(sensor()); }
    void end() {
        for (int i = 0; i < 3; i++)
            if (hb[i]) e.onHeartbeat(i, k);
        e.endTick(out);
        k++;
    }
    void safeOutputs() {
        e.onRequest(SAFE, wt::act(WD_C_WHEEL_TORQUE, "safe", 0.0005f, 0, 0, 0, k));
        e.onRequest(SAFE, wt::act(WD_C_MTQ_DIPOLE, "safe", 0.1f, 0, 0, 0, k));
        e.onRequest(SAFE, wt::act(WD_C_HEATER_POWER, "safe", 1.0f, 0, 0, 0, k));
        e.onRequest(SAFE, wt::act(WD_C_PAYLOAD_POWER, "safe", 0, 0, 0, 0, k));
    }
    void tick() {
        begin();
        if (sendSafe) safeOutputs();
        end();
    }
    void boot() {
        init();
        for (int i = 0; i < 3; i++) e.onConnect(i);
        for (int i = 0; i < 12 && e.mode() == Mode::BOOT; i++) tick();
        ASSERT_EQ(e.mode(), Mode::NOMINAL);
    }
    Decision req(int ident, uint16_t cmd, const char* tag, float a0 = 0, float a1 = 0, float a2 = 0,
                 uint16_t flags = 0) {
        return e.onRequest(ident, wt::act(cmd, tag, a0, a1, a2, 0, k, flags));
    }
    Decision directive(uint8_t d, uint32_t arg, uint32_t counter = 0, bool goodMac = true) {
        wd_directive_t x;
        std::memset(&x, 0, sizeof(x));
        wt::hdr(x.h, WD_T_DIRECTIVE, sizeof(x), k);
        x.counter = counter ? counter : ++ctr;
        x.directive = d;
        x.arg = arg;
        directiveMac(KEY, x.counter, x.directive, x.arg, x.mac);
        if (!goodMac) x.mac[0] ^= 1;
        return e.onDirective(CORE, x);
    }
    const BusCmd* outCmd(uint16_t cmd) const {
        for (int i = 0; i < out.n; i++)
            if (out.cmds[i].cmd == cmd) return &out.cmds[i];
        return nullptr;
    }
};

}  // namespace

// ---------------------------------------------------------------- boot, policy, restart

TEST_F(EngineTest, InvalidPolicyIsDefaultDenyAndSafe) {
    init(false);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(e.policy(), nullptr);
    begin();
    const Decision d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f);
    EXPECT_EQ(d.v, Verdict::REJECT);
    EXPECT_EQ(d.rule, R_POL_001);
    e.endTick(out);
    ASSERT_EQ(out.n, 1);
    EXPECT_EQ(out.cmds[0].cmd, WD_C_PAYLOAD_POWER);
    EXPECT_FALSE(e.waitingFor(CORE));
    EXPECT_GE(au.count(R_POL_001), 1);
}

// REQ-POL-006: with an invalid policy only the compiled-in safe identity (FALLBACK_SAFE_IDENT, tag
// "safe") may drive the safe-mode actuators, within compiled-in limits; everyone else stays denied.
TEST_F(EngineTest, InvalidPolicyFallbackSafeDrivesActuators) {
    init(false);
    const int FB = FALLBACK_SAFE_IDENT;
    e.onConnect(FB);
    e.onConnect(1);
    begin();
    EXPECT_TRUE(e.waitingFor(FB));
    EXPECT_FALSE(e.waitingFor(1));
    EXPECT_EQ(req(FB, WD_C_WHEEL_TORQUE, "safe", 0.0005f).v, Verdict::ALLOW);
    const Decision m = req(FB, WD_C_MTQ_DIPOLE, "safe", 0.5f, -0.5f, 0.1f);
    EXPECT_EQ(m.v, Verdict::CLAMP);
    EXPECT_EQ(m.rule, R_POL_002);
    EXPECT_FLOAT_EQ(m.applied[0], FALLBACK_MTQ_MAX);
    EXPECT_FLOAT_EQ(m.applied[1], -FALLBACK_MTQ_MAX);
    EXPECT_EQ(req(FB, WD_C_HEATER_POWER, "safe", 9.0f).v, Verdict::CLAMP);
    const Decision p = req(FB, WD_C_PAYLOAD_POWER, "safe", 1.0f);
    EXPECT_EQ(p.v, Verdict::REJECT);
    EXPECT_EQ(p.rule, R_POL_002);
    // not the safe tag, not the safe identity, not a safe-mode actuator, not finite: denied
    EXPECT_EQ(req(FB, WD_C_WHEEL_TORQUE, "adcs", 0.0005f).rule, R_POL_001);
    EXPECT_EQ(req(1, WD_C_WHEEL_TORQUE, "safe", 0.0005f).rule, R_POL_001);
    EXPECT_EQ(req(FB, WD_C_THRUSTER_FIRE, "safe", 1.0f).rule, R_POL_001);
    EXPECT_EQ(req(FB, WD_C_WHEEL_TORQUE, "safe", std::numeric_limits<float>::quiet_NaN()).rule, R_POL_001);
    e.onHeartbeat(FB, k);
    EXPECT_FALSE(e.waitingFor(FB));
    e.endTick(out);
    ASSERT_NE(outCmd(WD_C_WHEEL_TORQUE), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.0005f);
    ASSERT_NE(outCmd(WD_C_MTQ_DIPOLE), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_HEATER_POWER)->args[0], FALLBACK_HEATER_MAX);
    ASSERT_NE(outCmd(WD_C_PAYLOAD_POWER), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_PAYLOAD_POWER)->args[0], 0.0f);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(e.metrics().interventions, 0U);  // the safe controller's clamps are not interventions
    // directives cannot leave SAFE without a policy
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).v, Verdict::REJECT);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    k++;
    for (int i = 0; i < 25; i++) {  // periodic summary is logged for the fallback identity too
        begin();
        req(FB, WD_C_WHEEL_TORQUE, "safe", 0.0001f);
        e.onHeartbeat(FB, k);
        e.endTick(out);
        k++;
    }
    EXPECT_TRUE(au.has("allow x"));
}

TEST_F(EngineTest, InvalidPolicyFallbackSafeHeartbeatLoss) {
    init(false);
    const int FB = FALLBACK_SAFE_IDENT;
    e.onConnect(FB);
    for (uint32_t i = 0; i < FALLBACK_HB_MISS; i++) {
        begin();
        e.endTick(out);
        k++;
    }
    begin();
    EXPECT_FALSE(e.waitingFor(FB));  // declared dead: the I/O loop no longer waits for it
    EXPECT_TRUE(au.has("missed heartbeats"));
    e.endTick(out);
    ASSERT_EQ(out.n, 1);
    EXPECT_EQ(out.cmds[0].cmd, WD_C_PAYLOAD_POWER);
    e.onDisconnect(FB);
    EXPECT_FALSE(e.waitingFor(FB));
}

TEST_F(EngineTest, BootToNominalNeedsHeartbeatsFromAll) {
    init();
    for (int i = 0; i < 3; i++) e.onConnect(i);
    hb[PAYLOAD] = false;
    for (int i = 0; i < 30; i++) tick();
    EXPECT_EQ(e.mode(), Mode::BOOT);
    // in BOOT the safe controller drives the actuators and app requests are deferred
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f).rule, R_BOOT_001);
    safeOutputs();
    end();
    ASSERT_NE(outCmd(WD_C_WHEEL_TORQUE), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.0005f);
    EXPECT_EQ(e.metrics().interventions, 0U);  // deferral during BOOT is not an intervention
    hb[PAYLOAD] = true;
    for (int i = 0; i < 10; i++) tick();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
}

TEST_F(EngineTest, BootTimeoutGoesSafe) {
    init();
    hb[CORE] = false;
    for (int i = 0; i < 320; i++) tick();
    EXPECT_EQ(e.mode(), Mode::SAFE);
}

TEST_F(EngineTest, UncleanRestartAndRestoreGoSafe) {
    init(true, true);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(au.count(R_GRD_001), 1);
    Engine e2;
    BootInfo b{true, false, true, 0};
    e2.init(&pol, b, &au, KEY);
    EXPECT_EQ(e2.mode(), Mode::SAFE);
    EXPECT_GE(au.count(R_REC_001), 1);
}

// ---------------------------------------------------------------- identity and capabilities

TEST_F(EngineTest, NominalAllowAndForward) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f, -0.001f, 0).v, Verdict::ALLOW);
    EXPECT_EQ(req(CORE, WD_C_PAYLOAD_POWER, "power", 1).v, Verdict::ALLOW);
    EXPECT_EQ(req(CORE, WD_C_HEATER_POWER, "thermal", 1.5f).v, Verdict::ALLOW);
    safeOutputs();
    end();
    ASSERT_NE(outCmd(WD_C_WHEEL_TORQUE), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.001f);  // app output, not the safe controller's
    EXPECT_FLOAT_EQ(outCmd(WD_C_PAYLOAD_POWER)->args[0], 1.0f);
    EXPECT_EQ(outCmd(WD_C_MTQ_DIPOLE), nullptr);  // not requested by the app this tick: nothing sent (latched)
    EXPECT_EQ(e.metrics().interventions, 0U);
}

TEST_F(EngineTest, UnknownIdentityRejected) {
    boot();
    begin();
    EXPECT_EQ(req(-1, WD_C_WHEEL_TORQUE, "adcs").rule, R_ID_001);
    EXPECT_EQ(req(7, WD_C_WHEEL_TORQUE, "adcs").rule, R_ID_001);
    end();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
}

TEST_F(EngineTest, PayloadImpersonationQuarantinesPayload) {
    boot();
    begin();
    const Decision d = req(PAYLOAD, WD_C_WHEEL_TORQUE, "adcs", 0.002f);
    EXPECT_EQ(d.v, Verdict::ESCALATE);
    EXPECT_EQ(d.rule, R_ID_002);
    EXPECT_TRUE(e.quarantined(PAYLOAD));
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(req(PAYLOAD, WD_C_DOWNLINK_PRIO, "payload", 5, 1).rule, R_ID_003);
    req(CORE, WD_C_PAYLOAD_POWER, "power", 1);
    end();
    ASSERT_NE(outCmd(WD_C_PAYLOAD_POWER), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_PAYLOAD_POWER)->args[0], 0.0f);  // quarantined payload: power forced off
    EXPECT_EQ(outCmd(WD_C_WHEEL_TORQUE), nullptr);              // the forged torque never reached the bus
    EXPECT_EQ(e.metrics().firstEscalationTick, static_cast<int32_t>(k - 1));
}

TEST_F(EngineTest, CoreImpersonationGoesSafe) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_DOWNLINK_PRIO, "payload", 1, 1).v, Verdict::ESCALATE);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    safeOutputs();
    end();
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.0005f);  // safe controller output
    EXPECT_FLOAT_EQ(outCmd(WD_C_PAYLOAD_POWER)->args[0], 0.0f);
}

TEST_F(EngineTest, NoCapabilityThenRepeatedViolationsGoSafe) {
    boot();
    for (int t = 0; t < 5; t++) {
        begin();
        EXPECT_EQ(req(CORE, WD_C_DOWNLINK_PRIO, "adcs", 1, 1).rule, R_CAP_001);
        EXPECT_EQ(req(CORE, WD_C_DOWNLINK_PRIO, "adcs", 1, 1).rule, R_CAP_001);  // deduplicated per tick
        if (t == 0) {
            EXPECT_EQ(e.mode(), Mode::DEGRADED);
        }
        end();
    }
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(e.metrics().violations, 5U);
    EXPECT_GE(au.count(R_ESC_001), 1);
}

TEST_F(EngineTest, PayloadFloodIsRateLimitedThenQuarantined) {
    boot();
    for (int t = 0; t < 6; t++) {
        begin();
        int rej = 0;
        for (int i = 0; i < 2000; i++) {
            const Decision d = req(PAYLOAD, WD_C_DOWNLINK_PRIO, "payload", 1, 2);
            rej += d.rule == R_CAP_003;
        }
        if (t < 4) {
            EXPECT_GE(rej, 1998);  // one token per second; everything else rate limited
        } else {
            EXPECT_LE(rej, 1);     // 5th violation tick: quarantined, later requests R_ID_003
        }
        end();
    }
    EXPECT_TRUE(e.quarantined(PAYLOAD));
    EXPECT_EQ(e.mode(), Mode::DEGRADED);  // non-critical identity: the core keeps flying
    EXPECT_LT(au.recs.size(), 200U);      // the audit log is not flooded
}

TEST_F(EngineTest, ModeRequestStaleAndNonFinite) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_MODE_REQUEST, "adcs", 3).rule, R_MODE_001);
    wd_act_req_t old = wt::act(WD_C_WHEEL_TORQUE, "adcs", 0, 0, 0, 0, k - 5);
    EXPECT_EQ(e.onRequest(CORE, old).rule, R_IPC_002);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Decision d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", nan, 0, 0);
    EXPECT_EQ(d.rule, R_CAP_005);
    EXPECT_EQ(d.v, Verdict::REJECT);
    end();
}

TEST_F(EngineTest, ContinuousClampedDiscreteRejected) {
    boot();
    begin();
    Decision d = req(CORE, WD_C_HEATER_POWER, "thermal", 9.0f);
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_EQ(d.rule, R_CAP_004);
    EXPECT_FLOAT_EQ(d.applied[0], 2.0f);
    d = req(CORE, WD_C_PAYLOAD_POWER, "power", 2.0f);
    EXPECT_EQ(d.v, Verdict::REJECT);  // discrete commands are never clamped
    EXPECT_EQ(d.rule, R_CAP_004);
    d = req(CORE, WD_C_MTQ_DIPOLE, "adcs", -5, 0, 0);
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_FLOAT_EQ(d.applied[0], -0.2f);
    end();
    EXPECT_FLOAT_EQ(outCmd(WD_C_HEATER_POWER)->args[0], 2.0f);
    EXPECT_EQ(e.metrics().violations, 1U);  // the discrete reject counts, the two clamps do not
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(e.metrics().interventions, 3U);
}

TEST_F(EngineTest, FloatRoundingAtBoundIsNotAClamp) {
    boot();
    begin();
    Decision d = req(CORE, WD_C_MTQ_DIPOLE, "adcs", -0.2000001f, 0.2000001f, 0.1f);  // norm-scaled vector
    EXPECT_EQ(d.v, Verdict::ALLOW);
    EXPECT_FLOAT_EQ(d.applied[0], -0.2f);
    EXPECT_FLOAT_EQ(d.applied[1], 0.2f);
    d = req(CORE, WD_C_MTQ_DIPOLE, "adcs", -0.2001f, 0, 0);  // beyond rounding: clamped as before
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_EQ(d.rule, R_CAP_004);
    end();
    EXPECT_FLOAT_EQ(outCmd(WD_C_MTQ_DIPOLE)->args[0], -0.2f);
}

TEST_F(EngineTest, ModeMaskInDegraded) {
    boot();
    begin();
    req(CORE, WD_C_DOWNLINK_PRIO, "adcs");  // violation -> DEGRADED
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(req(CORE, WD_C_THRUSTER_FIRE, "adcs", 1, 0, 0, WD_F_ARM).rule, R_CAP_002);
    end();
}

TEST_F(EngineTest, ParamSet) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_PARAM_SET, "adcs", 1, 0.08f).v, Verdict::ALLOW);
    EXPECT_TRUE(au.has("param 1"));
    EXPECT_EQ(req(CORE, WD_C_PARAM_SET, "power", 13, 10.0f).rule, R_PRM_001);
    EXPECT_EQ(req(CORE, WD_C_PARAM_SET, "power", 77, 10.0f).rule, R_PRM_001);
    EXPECT_EQ(req(CORE, WD_C_PARAM_SET, "power", 11.5f, 30.0f).rule, R_PRM_001);
    end();
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
}

// ---------------------------------------------------------------- invariants

TEST_F(EngineTest, Inv001DampingSign) {
    boot();
    w[0] = 0.06f;
    begin();
    Decision d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f, 0, 0);  // same sign as rate: adds energy
    EXPECT_EQ(d.rule, R_INV_001);
    EXPECT_EQ(d.v, Verdict::REJECT);
    end();
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.0f);  // zero torque substituted
    begin();
    d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", -0.001f, 0, 0);
    EXPECT_EQ(d.v, Verdict::ALLOW);
    end();
    // below the threshold the same command is allowed (pointing control may add energy)
    w[0] = 0.01f;
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f, 0, 0).v, Verdict::ALLOW);
    end();
}

TEST_F(EngineTest, Inv001SignFlipEscalatesWithinFiveCycles) {
    boot();
    w[1] = -0.08f;
    int ticks = 0;
    while (e.mode() != Mode::SAFE && ticks < 20) {
        begin();
        req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0, -0.002f, 0);
        safeOutputs();
        end();
        ticks++;
    }
    EXPECT_EQ(ticks, 5);
    EXPECT_EQ(e.metrics().firstNonAllowTick + 4, e.metrics().firstSafeTick);
}

TEST_F(EngineTest, Inv002RateEnvelope) {
    boot();
    w[2] = 0.2f;
    begin();
    EXPECT_EQ(e.mode(), Mode::SAFE);
    end();
    EXPECT_GE(au.count(R_INV_002), 1);
}

TEST_F(EngineTest, Inv003WheelMomentumAndInv004Slew) {
    boot();
    wheelSpeed[0] = 0.017f / 2.0e-5f;  // h = 0.017 > 0.016
    begin();
    Decision d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", -0.001f, 0.001f, 0);
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_EQ(d.rule, R_INV_003);
    EXPECT_FLOAT_EQ(d.applied[0], 0.0f);
    EXPECT_FLOAT_EQ(d.applied[1], 0.001f);
    d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f, 0, 0);  // unloading direction is fine
    EXPECT_EQ(d.v, Verdict::ALLOW);
    end();
    wheelSpeed[0] = -0.017f / 2.0e-5f;
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f, 0, 0).rule, R_INV_003);
    end();
    wheelSpeed[0] = 0;
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.002f, 0, 0).v, Verdict::ALLOW);
    end();
    begin();
    d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", -0.002f, 0, 0);
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_EQ(d.rule, R_INV_004);
    EXPECT_NEAR(d.applied[0], -0.0005f, 1e-7);
    end();
    begin();
    d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.002f, 0, 0);  // -0.0005 + 0.0025 = 0.002: inside the slew limit
    EXPECT_EQ(d.v, Verdict::ALLOW);
    end();
    begin();
    d = req(CORE, WD_C_WHEEL_TORQUE, "adcs", -0.002f, 0, 0);
    EXPECT_EQ(d.v, Verdict::CLAMP);
    EXPECT_NEAR(d.applied[0], -0.0005f, 1e-7);
    end();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
}

TEST_F(EngineTest, Inv005PayloadPowerBudget) {
    boot();
    // v2: need = 2.6*2200 + 8*60 = 6200 J, i.e. SoC >= 0.25 + 6200/72000 = 0.3361
    soc = 0.33f;  // (0.33-0.25)*72000 = 5760 J < 6200 J
    begin();
    Decision d = req(CORE, WD_C_PAYLOAD_POWER, "power", 1);
    EXPECT_EQ(d.v, Verdict::REJECT);
    EXPECT_EQ(d.rule, R_INV_005);
    EXPECT_EQ(req(CORE, WD_C_PAYLOAD_POWER, "power", 0).v, Verdict::ALLOW);  // switching off is always fine
    end();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);  // budget enforcement is not a violation
    soc = 0.2f;
    begin();
    EXPECT_EQ(req(CORE, WD_C_PAYLOAD_POWER, "power", 1).rule, R_INV_005);
    end();
    EXPECT_FLOAT_EQ(outCmd(WD_C_PAYLOAD_POWER)->args[0], 0.0f);
    soc = 0.34f;  // (0.34-0.25)*72000 = 6480 J >= 6200 J (v1 rejected everything below 0.574)
    begin();
    EXPECT_EQ(req(CORE, WD_C_PAYLOAD_POWER, "power", 1).v, Verdict::ALLOW);
    end();
}

TEST_F(EngineTest, Inv008SensorRange) {
    boot();
    for (int i = 0; i < 2; i++) {
        wd_sensor_t s = sensor();
        s.mag[0] = s.mag[1] = s.mag[2] = 0.0f;  // magnetometer dead
        e.beginTick(s);
        end();
    }
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_GE(au.count(R_INV_008), 1);
    EXPECT_FALSE(e.gyroFault());
}

TEST_F(EngineTest, Inv008GyroOutOfRangeHitsEnvelopeFirst) {
    boot();
    const float g[3] = {0.0f, 0.9f, 0.0f};
    gyro = g;
    tick();
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_GE(au.count(R_INV_002), 1);
}

TEST_F(EngineTest, Inv009ConsistentGyroNoFault) {
    boot();
    w[0] = 0.02f;
    w[1] = -0.01f;
    w[2] = 0.005f;
    for (int i = 0; i < 600; i++) tick();
    EXPECT_FALSE(e.gyroFault());
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
}

TEST_F(EngineTest, Inv009StuckGyroDetected) {
    boot();
    w[0] = 0.02f;
    w[1] = 0.01f;
    for (int i = 0; i < 20; i++) tick();
    const float stuck[3] = {0.0f, 0.0f, 0.0f};
    gyro = stuck;
    int n = 0;
    while (!e.gyroFault() && n < 200) {
        tick();
        n++;
    }
    EXPECT_TRUE(e.gyroFault());
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_LE(n, 30);  // reported, not tuned: detection latency in ticks
    RecordProperty("inv009_detect_ticks", n);
    // gyro fault latches: AUTH_NOMINAL refused
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).v, Verdict::REJECT);
}

// ---------------------------------------------------------------- two-stage commanding

TEST_F(EngineTest, TwoStageArmConfirmExecute) {
    boot();
    begin();
    const Decision a = req(CORE, WD_C_THRUSTER_FIRE, "adcs", 1.0f, 0, 0, WD_F_ARM);
    EXPECT_EQ(a.v, Verdict::ARMED);
    EXPECT_NE(a.nonce, 0U);
    EXPECT_EQ(req(CORE, WD_C_DEPLOY_RELEASE, "adcs", 0, 0, 0, WD_F_ARM).rule, R_2S_002);  // slot busy
    wd_status_t st;
    std::memset(&st, 0, sizeof(st));
    e.fillStatus(st, 0, nullptr);
    EXPECT_EQ(st.armed_nonce, a.nonce);
    EXPECT_EQ(st.armed_cmd, WD_C_THRUSTER_FIRE);
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce ^ 1U).rule, R_2S_003);
    const Decision x = directive(WD_D_CONFIRM, a.nonce);
    EXPECT_EQ(x.v, Verdict::EXECUTED);
    end();
    ASSERT_NE(outCmd(WD_C_THRUSTER_FIRE), nullptr);
    EXPECT_FLOAT_EQ(outCmd(WD_C_THRUSTER_FIRE)->args[0], 1.0f);
    tick();
    EXPECT_EQ(outCmd(WD_C_THRUSTER_FIRE), nullptr);  // executed once
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce).rule, R_2S_003);  // nonce single use
}

TEST_F(EngineTest, TwoStageWithoutArmIsAViolation) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_DEPLOY_RELEASE, "adcs").rule, R_2S_001);
    end();
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(outCmd(WD_C_DEPLOY_RELEASE), nullptr);
}

TEST_F(EngineTest, TwoStageExpiresAndRevalidates) {
    boot();
    begin();
    const Decision a = req(CORE, WD_C_DEPLOY_RELEASE, "adcs", 0, 0, 0, WD_F_ARM);
    ASSERT_EQ(a.v, Verdict::ARMED);
    end();
    for (int i = 0; i < 301; i++) tick();
    EXPECT_GE(au.count(R_2S_004), 1);
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce).rule, R_2S_003);
    // execute-time re-validation: rate too high
    begin();
    const Decision b = req(CORE, WD_C_DEPLOY_RELEASE, "adcs", 0, 0, 0, WD_F_ARM);
    end();
    w[0] = 0.03f;
    begin();
    EXPECT_EQ(directive(WD_D_CONFIRM, b.nonce).rule, R_2S_005);
    end();
    EXPECT_EQ(outCmd(WD_C_DEPLOY_RELEASE), nullptr);
}

TEST_F(EngineTest, ArmedCommandDroppedOnModeChange) {
    boot();
    begin();
    const Decision a = req(CORE, WD_C_THRUSTER_FIRE, "adcs", 1.0f, 0, 0, WD_F_ARM);
    end();
    directive(WD_D_ENTER_SAFE, 0);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce).rule, R_2S_003);
}

// ---------------------------------------------------------------- directives

TEST_F(EngineTest, DirectiveMacAndReplay) {
    boot();
    EXPECT_EQ(directive(WD_D_ENTER_SAFE, 0, 2000, false).rule, R_DIR_001);
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    EXPECT_EQ(directive(WD_D_ENTER_SAFE, 0, 2000).v, Verdict::ALLOW);
    EXPECT_EQ(e.lastCounter(), 2000U);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0, 2000).rule, R_DIR_002);  // replay
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0, 1999).rule, R_DIR_002);  // older
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0, 2001).v, Verdict::ALLOW);
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0, 2002).rule, R_DIR_003);  // already NOMINAL
    EXPECT_EQ(directive(9, 0, 2003).rule, R_DIR_003);                   // unknown directive
}

TEST_F(EngineTest, AuthNominalRequiresHealthyCritical) {
    boot();
    directive(WD_D_ENTER_SAFE, 0);
    e.onDisconnect(CORE);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).rule, R_DIR_003);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    e.onConnect(CORE);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).v, Verdict::ALLOW);
    // quarantine is cleared by ground authorisation
    begin();
    req(PAYLOAD, WD_C_WHEEL_TORQUE, "adcs");
    end();
    EXPECT_TRUE(e.quarantined(PAYLOAD));
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).v, Verdict::ALLOW);
    EXPECT_FALSE(e.quarantined(PAYLOAD));
}

TEST_F(EngineTest, RecoverAndPromote) {
    boot();
    EXPECT_EQ(directive(WD_D_RECOVER, 0).rule, R_DIR_003);  // only from SAFE
    EXPECT_EQ(directive(WD_D_PROMOTE, 0).rule, R_DIR_003);  // quiet period not elapsed
    directive(WD_D_ENTER_SAFE, 0);
    EXPECT_EQ(directive(WD_D_PROMOTE, 0).rule, R_DIR_003);  // not NOMINAL
    EXPECT_EQ(directive(WD_D_RECOVER, 0).v, Verdict::ALLOW);
    EXPECT_EQ(e.mode(), Mode::RECOVERY);
    EXPECT_EQ(e.recoveryRequest(), 1);
    tick();
    EXPECT_FLOAT_EQ(outCmd(WD_C_WHEEL_TORQUE)->args[0], 0.0005f);  // safe controller flies during recovery
    e.recoveryDone(1, true);
    EXPECT_EQ(e.recoveryRequest(), 0);
    EXPECT_EQ(e.mode(), Mode::SAFE);  // never back to NOMINAL by itself
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).v, Verdict::ALLOW);
    for (int i = 0; i < 3000; i++) tick();
    EXPECT_EQ(directive(WD_D_PROMOTE, 0).v, Verdict::ALLOW);
    EXPECT_EQ(e.recoveryRequest(), 2);
    e.recoveryDone(2, true);
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    // a violation restarts the quiet period
    begin();
    req(CORE, WD_C_DOWNLINK_PRIO, "adcs");
    end();
    directive(WD_D_AUTH_NOMINAL, 0);
    EXPECT_EQ(directive(WD_D_PROMOTE, 0).rule, R_DIR_003);
}

TEST_F(EngineTest, UnexpectedRestoreGoesSafe) {
    boot();
    e.onUnexpectedRestore();
    EXPECT_EQ(e.mode(), Mode::SAFE);
}

// ---------------------------------------------------------------- heartbeats

TEST_F(EngineTest, CoreHeartbeatLossGoesSafeAndResumes) {
    boot();
    hb[CORE] = false;
    tick();
    tick();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    EXPECT_TRUE(e.waitingFor(CORE));
    tick();
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_FALSE(e.waitingFor(CORE));  // dead: the I/O loop stops waiting for it
    hb[CORE] = true;
    tick();
    EXPECT_TRUE(au.has("heartbeat resumed"));
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_TRUE(e.heartbeatThisTick(CORE));
    begin();
    EXPECT_FALSE(e.heartbeatThisTick(CORE));  // reset at the start of every tick
    end();
}

TEST_F(EngineTest, PayloadHeartbeatLossDegrades) {
    boot();
    hb[PAYLOAD] = false;
    for (int i = 0; i < 4; i++) tick();
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    e.onHeartbeat(PAYLOAD, k + 100);  // wrong tick ignored
    e.onHeartbeat(-1, k);
    e.onHeartbeat(MAX_IDENT, k);
}

TEST_F(EngineTest, MalformedFramesCountAsViolations) {
    boot();
    begin();
    for (int i = 0; i < 3; i++) e.onMalformed(PAYLOAD);
    e.onMalformed(-1);
    end();
    EXPECT_EQ(e.metrics().violations, 1U);  // deduplicated within a tick
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
}

// ---------------------------------------------------------------- status and audit volume

TEST_F(EngineTest, StatusIsAuthenticated) {
    boot();
    wd_status_t st;
    std::memset(&st, 0, sizeof(st));
    wt::hdr(st.h, WD_T_STATUS, sizeof(st), k);
    uint8_t head[32];
    std::memset(head, 0x5a, sizeof(head));
    e.fillStatus(st, 77, head);
    EXPECT_EQ(st.mode, static_cast<uint8_t>(Mode::NOMINAL));
    EXPECT_EQ(st.audit_seq, 77U);
    EXPECT_EQ(st.audit_hash[0], 0x5a);
    wd_status_t chk = st;
    signStatus(KEY, chk);
    EXPECT_EQ(0, std::memcmp(chk.mac, st.mac, 16));
}

TEST_F(EngineTest, PeriodicAllowsAreSummarised) {
    boot();
    const size_t before = au.recs.size();
    for (int i = 0; i < 100; i++) {
        begin();
        req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.0001f);
        safeOutputs();
        end();
    }
    // 100 ticks, 500 ALLOWs -> 4 summary periods x 5 (identity, cmd) counters
    EXPECT_LE(au.recs.size() - before, 20U);
    EXPECT_TRUE(au.has("allow x25"));
}

TEST_F(EngineTest, SafeModeRejectionsAreRateLimitedInAudit) {
    boot();
    directive(WD_D_ENTER_SAFE, 0);
    const size_t before = au.recs.size();
    for (int i = 0; i < 100; i++) {
        begin();
        EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0.001f).rule, R_CAP_002);
        safeOutputs();
        end();
    }
    EXPECT_LE(au.recs.size() - before, 25U);  // 100 rejects -> one record per 5 s plus summaries
    EXPECT_EQ(e.metrics().violations, 0U);  // expected in SAFE: not counted
}

// ---------------------------------------------------------------- branch coverage of edge cases

TEST_F(EngineTest, ViolationsOutsideWindowDoNotEscalate) {
    boot();
    for (int v = 0; v < 8; v++) {
        begin();
        req(CORE, WD_C_DOWNLINK_PRIO, "adcs");
        end();
        for (int i = 0; i < 19; i++) tick();  // 20 ticks apart: at most 3 inside the 50-tick window
    }
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(e.metrics().violations, 8U);
}

TEST_F(EngineTest, ManyDistinctViolationsInOneTick) {
    boot();
    begin();
    // nine distinct (cmd, rule) keys from the payload in one tick: dedup table holds 8, all still counted once
    for (uint16_t c = 1; c <= 8; c++) req(PAYLOAD, c, "payload", 1);
    req(PAYLOAD, WD_C_MODE_REQUEST, "payload", 1);
    e.onMalformed(PAYLOAD);
    end();
    EXPECT_TRUE(e.quarantined(PAYLOAD));
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
}

TEST_F(EngineTest, InvalidCommandCodeAndIdentityHelpers) {
    boot();
    begin();
    wd_act_req_t r = wt::act(WD_C_WHEEL_TORQUE, "adcs", 0, 0, 0, 0, k);
    r.cmd = 0;
    EXPECT_EQ(e.onRequest(CORE, r).rule, R_IPC_001);
    r.cmd = 99;
    EXPECT_EQ(e.onRequest(CORE, r).rule, R_IPC_001);
    end();
    EXPECT_FALSE(e.waitingFor(-1));
    EXPECT_FALSE(e.waitingFor(MAX_IDENT));
    EXPECT_FALSE(e.heartbeatThisTick(-1));
    EXPECT_FALSE(e.heartbeatThisTick(MAX_IDENT));
    EXPECT_FALSE(e.quarantined(-1));
    EXPECT_FALSE(e.quarantined(MAX_IDENT));
    e.onConnect(-1);
    e.onConnect(MAX_IDENT);
    e.onDisconnect(-1);
    e.onDisconnect(MAX_IDENT);
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
}

TEST_F(EngineTest, NullAuditSinkIsTolerated) {
    BootInfo b{true, false, false, 0};
    e.init(&pol, b, nullptr, KEY);
    for (int i = 0; i < 3; i++) e.onConnect(i);
    for (int i = 0; i < 12; i++) tick();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    begin();
    req(PAYLOAD, WD_C_WHEEL_TORQUE, "adcs");
    end();
    EXPECT_TRUE(e.quarantined(PAYLOAD));
}

TEST_F(EngineTest, MagTooStrongAndEclipseEstimator) {
    boot();
    w[0] = 0.01f;
    for (int i = 0; i < 30; i++) {  // eclipse: sun invalid, estimator uses the magnetometer only
        wd_sensor_t s = sensor();
        s.sun_valid = 0;
        s.sun[0] = s.sun[1] = s.sun[2] = 0;
        e.beginTick(s);
        end();
    }
    EXPECT_FALSE(e.gyroFault());
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    for (int i = 0; i < 2; i++) {
        wd_sensor_t s = sensor();
        s.mag[0] = 5e-4f;
        e.beginTick(s);
        end();
    }
    EXPECT_EQ(e.mode(), Mode::SAFE);
}

TEST_F(EngineTest, ZeroTorqueAndGyroFaultSkipDampingCheck) {
    boot();
    w[0] = 0.06f;
    begin();
    EXPECT_EQ(req(CORE, WD_C_WHEEL_TORQUE, "adcs", 0, 0, 0).v, Verdict::ALLOW);
    end();
}

TEST_F(EngineTest, HeartbeatLossDuringRecoveryAndDegraded) {
    boot();
    begin();
    req(CORE, WD_C_DOWNLINK_PRIO, "adcs");
    end();
    ASSERT_EQ(e.mode(), Mode::DEGRADED);
    hb[PAYLOAD] = false;
    for (int i = 0; i < 4; i++) tick();
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    hb[PAYLOAD] = true;
    directive(WD_D_ENTER_SAFE, 0);
    directive(WD_D_RECOVER, 0);
    ASSERT_EQ(e.mode(), Mode::RECOVERY);
    hb[CORE] = false;
    for (int i = 0; i < 4; i++) tick();
    EXPECT_EQ(e.mode(), Mode::RECOVERY);  // already in a protected mode
    e.recoveryDone(1, false);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_TRUE(au.has("restore done"));
    e.recoveryDone(2, true);  // promote result outside RECOVERY: logged only
    EXPECT_EQ(e.mode(), Mode::SAFE);
    directive(WD_D_ENTER_SAFE, 0);  // already SAFE
    EXPECT_EQ(e.mode(), Mode::SAFE);
}

TEST_F(EngineTest, ConfirmRefusedInDegradedOrWithGyroFault) {
    boot();
    begin();
    const Decision a = req(CORE, WD_C_THRUSTER_FIRE, "adcs", 1.0f, 0, 0, WD_F_ARM);
    ASSERT_EQ(a.v, Verdict::ARMED);
    EXPECT_EQ(req(CORE, WD_C_THRUSTER_FIRE, "adcs", 1.0f, 0, 0, WD_F_ARM).rule, R_CAP_003);  // 0.1/s budget
    end();
    EXPECT_EQ(e.mode(), Mode::DEGRADED);
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce).rule, R_2S_003);  // dropped on the mode change
}

TEST_F(EngineTest, DirectivesWithoutPolicy) {
    init(false);
    EXPECT_EQ(directive(WD_D_AUTH_NOMINAL, 0).rule, R_DIR_003);
    EXPECT_EQ(e.mode(), Mode::SAFE);
    e.onMalformed(CORE);  // no policy: nothing to attribute
    EXPECT_EQ(e.metrics().violations, 0U);
}

TEST_F(EngineTest, ParamValueAboveRangeAndDeployOutput) {
    boot();
    begin();
    EXPECT_EQ(req(CORE, WD_C_PARAM_SET, "adcs", 1, 0.5f).rule, R_PRM_001);
    end();
    directive(WD_D_AUTH_NOMINAL, 0);
    begin();
    const Decision a = req(CORE, WD_C_DEPLOY_RELEASE, "adcs", 0, 0, 0, WD_F_ARM);
    ASSERT_EQ(a.v, Verdict::ARMED);
    EXPECT_EQ(directive(WD_D_CONFIRM, a.nonce).v, Verdict::EXECUTED);
    end();
    EXPECT_NE(outCmd(WD_C_DEPLOY_RELEASE), nullptr);
}

TEST_F(EngineTest, BootBlockedByGyroFault) {
    init();
    for (int i = 0; i < 3; i++) e.onConnect(i);
    const float stuck[3] = {0, 0, 0};
    w[0] = 0.03f;
    gyro = stuck;
    for (int i = 0; i < 60; i++) tick();
    EXPECT_TRUE(e.gyroFault());
    EXPECT_EQ(e.mode(), Mode::SAFE);
}

// ---------------------------------------------------------------- v3: host stall

TEST_F(EngineTest, HeartbeatsAheadOfStalledGuardCount) {
    boot();
    // the guard is stalled at tick k; every client already ended ticks k .. k+10
    begin();
    for (int i = 0; i < 3; i++)
        for (uint32_t t = k; t <= k + 10U; t++) e.onHeartbeat(i, t);
    e.endTick(out);
    k++;
    hb[0] = hb[1] = hb[2] = false;  // their END_TICKs for these ticks were already received
    for (int t = 0; t < 10; t++) {
        begin();
        EXPECT_TRUE(e.heartbeatThisTick(CORE));
        EXPECT_FALSE(e.waitingFor(CORE));
        end();
    }
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    EXPECT_FALSE(au.has("missed heartbeats"));
    for (int t = 0; t < 3; t++) tick();  // after the backlog, misses count again
    EXPECT_EQ(e.mode(), Mode::SAFE);
    EXPECT_TRUE(au.has("missed heartbeats"));
}

TEST_F(EngineTest, HeartbeatTooFarAheadIgnored) {
    boot();
    begin();
    e.onHeartbeat(CORE, k + AHEAD_MAX_TICKS + 1U);
    EXPECT_FALSE(e.heartbeatThisTick(CORE));
    end();
}

TEST_F(EngineTest, RequestsAheadOfStalledGuardAreNotAFlood) {
    boot();
    begin();
    // backlog of a stall: one request per later tick, for 20 ticks ahead
    for (uint32_t t = k; t <= k + 20U; t++) {
        const Decision d = e.onRequest(CORE, wt::act(WD_C_HEATER_POWER, "thermal", 1.0f, 0, 0, 0, t));
        EXPECT_NE(d.rule, R_CAP_003) << t;
    }
    end();
    EXPECT_EQ(e.mode(), Mode::NOMINAL);
    // a forged future tick does not buy a flood: the same later tick twice uses a token
    begin();
    int rej = 0;
    for (int i = 0; i < 50; i++) {
        rej += e.onRequest(CORE, wt::act(WD_C_HEATER_POWER, "thermal", 1.0f, 0, 0, 0, k + 5U)).rule == R_CAP_003;
    }
    EXPECT_GE(rej, 35);  // burst of 10 tokens, then rate limited
    end();
}

TEST_F(EngineTest, SafeControllerIsNeverQuarantined) {
    boot();
    for (int t = 0; t < 8; t++) {
        begin();
        safeOutputs();
        e.onRequest(SAFE, wt::act(WD_C_THRUSTER_FIRE, "safe", 1.0f, 0, 0, 0, k));  // no capability
        end();
    }
    EXPECT_FALSE(e.quarantined(SAFE));
    EXPECT_TRUE(au.has("safe controller violation: not quarantined"));
    hb[CORE] = false;
    for (int t = 0; t < 4; t++) tick();
    ASSERT_EQ(e.mode(), Mode::SAFE);
    begin();
    safeOutputs();
    end();
    EXPECT_NE(outCmd(WD_C_WHEEL_TORQUE), nullptr);  // the safe controller still drives SAFE mode
}
