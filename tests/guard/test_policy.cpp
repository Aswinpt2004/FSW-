// REQ-POL-001..005: strict, default-deny policy loader.
#include <gtest/gtest.h>

#include <string>

#include "core/policy.hpp"
#include "test_util.hpp"

using namespace warden;

namespace {
bool parse(const std::string& t, Policy& p, std::string* why = nullptr) {
    char err[128] = {0};
    const bool ok = parsePolicy(t.data(), t.size(), p, err, sizeof(err));
    if (why) *why = err;
    return ok;
}

std::string replaceLine(std::string t, const std::string& prefix, const std::string& with) {
    const size_t a = t.find(prefix);
    if (a == std::string::npos) return t;
    const size_t b = t.find('\n', a);
    return t.substr(0, a) + with + t.substr(b);
}

std::string insertBeforeEnd(std::string t, const std::string& line) {
    const size_t a = t.rfind("end\n");
    return t.substr(0, a) + line + "\n" + t.substr(a);
}
}  // namespace

TEST(Policy, GoldenParses) {
    Policy p;
    std::string why;
    const std::string t = wt::readPolicyText();
    ASSERT_FALSE(t.empty());
    ASSERT_TRUE(parse(t, p, &why)) << why;
    EXPECT_EQ(p.version, 3U);
    EXPECT_EQ(p.nids, 3);
    EXPECT_EQ(p.ncaps, 15);
    EXPECT_EQ(p.nparams, 12);
    EXPECT_FLOAT_EQ(p.lim.rate_envelope, 0.14f);
    EXPECT_FLOAT_EQ(p.lim.payload_w, 8.0f);
    EXPECT_EQ(findIdentityByUser(p, "w_payload"), 1);
    EXPECT_EQ(findIdentityByUser(p, "root"), -1);
    EXPECT_TRUE(identityOwnsTag(p, 0, "adcs"));
    EXPECT_FALSE(identityOwnsTag(p, 1, "adcs"));
    EXPECT_FALSE(identityOwnsTag(p, 9, "adcs"));
    EXPECT_FALSE(identityOwnsTag(p, -1, "adcs"));
    const Capability* c = findCap(p, "adcs", WD_C_THRUSTER_FIRE);
    ASSERT_NE(c, nullptr);
    EXPECT_TRUE(c->twoStage);
    EXPECT_FALSE(c->continuous);
    EXPECT_EQ(findCap(p, "payload", WD_C_WHEEL_TORQUE), nullptr);
    ASSERT_NE(findParam(p, 13), nullptr);
    EXPECT_FLOAT_EQ(findParam(p, 13)->lo, 50.0f);
    EXPECT_EQ(findParam(p, 14), nullptr);
}

TEST(Policy, CommandNames) {
    EXPECT_EQ(cmdFromName("WHEEL_TORQUE"), 1);
    EXPECT_EQ(cmdFromName("FRAME_LOWVAL"), 10);
    EXPECT_EQ(cmdFromName("NONE"), 0);
    EXPECT_EQ(cmdFromName("wheel_torque"), 0);
    EXPECT_STREQ(cmdName(5), "THRUSTER_FIRE");
    EXPECT_STREQ(cmdName(200), "?");
}

TEST(Policy, RejectsStructuralErrors) {
    Policy p;
    const std::string g = wt::readPolicyText();
    EXPECT_FALSE(parse("", p));
    EXPECT_FALSE(parsePolicy(nullptr, 10, p, nullptr, 0));
    EXPECT_FALSE(parse(g.substr(0, g.size() - 1), p));                       // missing final newline
    EXPECT_FALSE(parse(g + "end\n", p));                                     // content after end
    EXPECT_FALSE(parse(replaceLine(g, "WARDEN-POLICY", "WARDEN-POLICY 2"), p));
    EXPECT_FALSE(parse(replaceLine(g, "version", "version 0"), p));
    EXPECT_FALSE(parse(replaceLine(g, "version", "version x"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "version 4"), p));                 // duplicate version
    EXPECT_FALSE(parse(insertBeforeEnd(g, "bogus 1"), p));                   // unknown statement
    EXPECT_FALSE(parse(insertBeforeEnd(g, ""), p));                          // empty line
    EXPECT_FALSE(parse(insertBeforeEnd(g, std::string(250, 'a')), p));      // line too long
    EXPECT_FALSE(parse(insertBeforeEnd(g, "limit soc_floor\t0.2"), p));      // non-printable
    EXPECT_FALSE(parse(insertBeforeEnd(g, "a b c d e f g h i j k"), p));     // too many tokens
    EXPECT_FALSE(parse(replaceLine(g, "end", "en"), p));
    std::string big;
    for (int i = 0; i < 200; i++) big += std::string(199, 'x') + "\n";
    EXPECT_FALSE(parse(big, p));                                             // size
}

TEST(Policy, RejectsBadIdentities) {
    Policy p;
    const std::string g = wt::readPolicyText();
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity core user=w_x tags=x1 heartbeat=1 critical=0"), p));   // dup name
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_core tags=x1 heartbeat=1 critical=0"), p)); // dup user
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags=adcs heartbeat=1 critical=0"), p));  // dup tag
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags=x1 heartbeat=2 critical=0"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags=X1 heartbeat=1 critical=0"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags=a,b,c,d,e heartbeat=1 critical=0"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil usr=w_e tags=x1 heartbeat=1 critical=0"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags=x1 heartbeat=1"), p));
    EXPECT_FALSE(parse(insertBeforeEnd(g, "identity evil user=w_e tags= heartbeat=1 critical=0"), p));
    EXPECT_TRUE(parse(insertBeforeEnd(g, "identity extra user=w_e tags=x1 heartbeat=0 critical=0"), p));
}

TEST(Policy, RejectsBadCapsParamsLimits) {
    Policy p;
    const std::string g = wt::readPolicyText();
    const std::string capOk =
        "cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1";
    EXPECT_TRUE(parse(insertBeforeEnd(g, capOk), p));
    auto bad = [&](const std::string& l) { return !parse(insertBeforeEnd(g, l), p); };
    EXPECT_TRUE(bad("cap nobody MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload FLY modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap adcs WHEEL_TORQUE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=FLYING rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=0 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=500 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=maybe twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=2,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=nan,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("param 13 1 2"));       // duplicate
    EXPECT_TRUE(bad("param 1000 1 2"));     // id range
    EXPECT_TRUE(bad("param 40 3 2"));       // lo > hi
    EXPECT_TRUE(bad("param 40 a 2"));
    EXPECT_TRUE(bad("param -1 1 2"));
    EXPECT_TRUE(bad("limit soc_floor 0.3"));     // duplicate limit
    EXPECT_TRUE(bad("limit unknown_limit 1"));
    EXPECT_TRUE(bad("limit soc_floor"));
    EXPECT_FALSE(parse(replaceLine(g, "limit boot_ticks", "limit boot_ticks inf"), p));
    // missing limit -> incomplete
    EXPECT_FALSE(parse(replaceLine(g, "limit boot_ticks", "param 99 0 1"), p));
    // no identities at all -> incomplete
    std::string noId = g;
    for (int i = 0; i < 3; i++) noId = replaceLine(noId, "identity", "param " + std::to_string(90 + i) + " 0 1");
    EXPECT_FALSE(parse(noId, p));
}

TEST(Policy, NumberAndListEdgeCases) {
    Policy p;
    const std::string g = wt::readPolicyText();
    auto bad = [&](const std::string& l) { return !parse(insertBeforeEnd(g, l), p); };
    EXPECT_TRUE(bad("param 40 1e13 2e13"));          // magnitude limit
    EXPECT_TRUE(bad("param 40 1x 2"));               // trailing characters
    EXPECT_TRUE(bad("param 99999999999 1 2"));       // u32 overflow
    EXPECT_TRUE(bad("param 4x 1 2"));
    EXPECT_TRUE(bad("identity a user= tags=x1 heartbeat=1 critical=0"));
    EXPECT_TRUE(bad("identity a user=w_a tags=x1 heartbeat=1 critical=x"));
    EXPECT_TRUE(bad("identity " + std::string(20, 'a') + " user=w_a tags=x1 heartbeat=1 critical=0"));
    EXPECT_TRUE(bad("identity a user=w_a tags=x1,,x2 heartbeat=1 critical=0"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes= rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL,SAFE,BOOT,DEGRADED,RECOVERY,SAFE rate=1 kind=cont "
                    "twostage=0 lo=0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0,0 hi=1,1,1,1"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0 hi=1,1,1,x"));
    EXPECT_TRUE(bad("cap payload MTQ_DIPOLE modes=NOMINAL rate=1 kind=cont twostage=0 lo=0,0,0,0"));
    char err[4];
    EXPECT_FALSE(parsePolicy("x\n", 2, p, err, sizeof(err)));  // error text truncated safely
    EXPECT_FALSE(parsePolicy("x\n", 2, p, err, 0));
    // too many identities / capabilities
    std::string many = g;
    for (int i = 0; i < 6; i++)
        many = insertBeforeEnd(many, "identity x" + std::to_string(i) + " user=w_x" + std::to_string(i) +
                                         " tags=t" + std::to_string(i) + " heartbeat=0 critical=0");
    EXPECT_FALSE(parse(many, p));
    std::string caps = g;
    const char* cmds[] = {"WHEEL_TORQUE", "MTQ_DIPOLE", "HEATER_POWER", "PAYLOAD_POWER", "THRUSTER_FIRE",
                          "DEPLOY_RELEASE", "PARAM_SET", "MODE_REQUEST"};
    for (const char* c : cmds)
        caps = insertBeforeEnd(caps, std::string("cap payload ") + c +
                                         " modes=NOMINAL rate=1 kind=disc twostage=0 lo=0,0,0,0 hi=1,1,1,1");
    for (const char* c : cmds)
        caps = insertBeforeEnd(caps, std::string("cap power ") + c +
                                         " modes=NOMINAL rate=1 kind=disc twostage=0 lo=0,0,0,0 hi=1,1,1,1");
    EXPECT_FALSE(parse(caps, p));  // duplicate power PAYLOAD_POWER or > MAX_CAPS
    std::string params = g;
    for (int i = 0; i < 25; i++) params = insertBeforeEnd(params, "param " + std::to_string(100 + i) + " 0 1");
    EXPECT_FALSE(parse(params, p));  // > MAX_PARAMS
}
