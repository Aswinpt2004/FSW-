// REQ-AUTH-001..003, REQ-AUD-001..004.
#include <gtest/gtest.h>
#include <sodium.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

#include "core/audit.hpp"
#include "core/auth.hpp"
#include "test_util.hpp"

using namespace warden;

namespace {
struct Init {
    Init() { (void)authInit(); }
} g_init;

const uint8_t KEY[KEY_LEN] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                              17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
}  // namespace

TEST(Auth, DirectiveMacRoundTripAndTamper) {
    wd_directive_t d;
    std::memset(&d, 0, sizeof(d));
    d.counter = 1001;
    d.directive = WD_D_CONFIRM;
    d.arg = 0xdeadbeef;
    directiveMac(KEY, d.counter, d.directive, d.arg, d.mac);
    EXPECT_TRUE(verifyDirective(KEY, d));
    wd_directive_t x = d;
    x.counter++;
    EXPECT_FALSE(verifyDirective(KEY, x));
    x = d;
    x.arg ^= 1U;
    EXPECT_FALSE(verifyDirective(KEY, x));
    x = d;
    x.directive = WD_D_PROMOTE;
    EXPECT_FALSE(verifyDirective(KEY, x));
    x = d;
    x.mac[15] ^= 0x80;
    EXPECT_FALSE(verifyDirective(KEY, x));
    uint8_t other[KEY_LEN];
    std::memcpy(other, KEY, KEY_LEN);
    other[0] ^= 1;
    EXPECT_FALSE(verifyDirective(other, d));
}

TEST(Auth, KnownAnswerMatchesPythonGround) {
    // Same construction as sim/warden_sim/ground.py: HMAC-SHA256(key, "WDIR"||u32le||u8||u32le)[:16]
    uint8_t msg[13] = {'W', 'D', 'I', 'R', 0xe9, 0x03, 0, 0, 2, 0, 0, 0, 0};
    uint8_t full[32];
    crypto_auth_hmacsha256(full, msg, sizeof(msg), KEY);
    uint8_t mac[16];
    directiveMac(KEY, 1001, 2, 0, mac);
    EXPECT_EQ(0, std::memcmp(full, mac, 16));
}

TEST(Auth, StatusMacCoversFirst48Bytes) {
    wd_status_t st;
    std::memset(&st, 0, sizeof(st));
    st.mode = 3;
    st.violations = 9;
    signStatus(KEY, st);
    uint8_t m1[16];
    std::memcpy(m1, st.mac, 16);
    st.violations = 10;
    signStatus(KEY, st);
    EXPECT_NE(0, std::memcmp(m1, st.mac, 16));
    st.violations = 9;
    signStatus(KEY, st);
    EXPECT_EQ(0, std::memcmp(m1, st.mac, 16));
}

TEST(Auth, Ed25519AndHashAndNonce) {
    uint8_t pk[32], sk[64], sig[64];
    crypto_sign_keypair(pk, sk);
    const uint8_t msg[] = "WARDEN-POLICY 1\n";
    crypto_sign_detached(sig, nullptr, msg, sizeof(msg), sk);
    EXPECT_TRUE(verifySignature(pk, msg, sizeof(msg), sig));
    sig[3] ^= 1;
    EXPECT_FALSE(verifySignature(pk, msg, sizeof(msg), sig));
    uint8_t h1[32], h2[32];
    hash256(msg, sizeof(msg), h1);
    hash256(msg, sizeof(msg) - 1, h2);
    EXPECT_NE(0, std::memcmp(h1, h2, 32));
    for (int i = 0; i < 100; i++) EXPECT_NE(randomNonce(), 0U);
}

TEST(Audit, ChainLinksAndRecomputes) {
    AuditChain c;
    char l1[AUDIT_LINE_MAX], l2[AUDIT_LINE_MAX];
    const float a[4] = {0.001f, -2.0f, 0, 0};
    const size_t n1 = c.next(5, "core", WD_C_WHEEL_TORQUE, Verdict::REJECT, R_INV_001, a, "tag=adcs", l1, sizeof(l1));
    ASSERT_GT(n1, 0U);
    EXPECT_EQ(c.seq(), 1U);
    EXPECT_EQ(l1[n1 - 1], '\n');
    EXPECT_EQ(std::string(l1).rfind("1|5|core|WHEEL_TORQUE|REJECT|501|", 0), 0U);
    // recompute hash of record 1: BLAKE2b(prev(0^32) || line up to and including the '|' before hash)
    const std::string s1(l1, n1 - 1);
    const size_t cut = s1.size() - 64;
    uint8_t buf[32 + AUDIT_LINE_MAX] = {0};
    std::memcpy(buf + 32, s1.data(), cut);
    uint8_t h[32];
    hash256(buf, 32 + cut, h);
    char hex[65];
    toHex(h, 32, hex);
    EXPECT_EQ(s1.substr(cut), std::string(hex));
    const size_t n2 = c.next(6, nullptr, 0, Verdict::ALLOW, R_NONE, nullptr, nullptr, l2, sizeof(l2));
    ASSERT_GT(n2, 0U);
    // record 2 carries record 1's hash as prev
    EXPECT_NE(std::string(l2).find(std::string(hex) + "|"), std::string::npos);
    EXPECT_EQ(std::string(l2).rfind("2|6|-|NONE|ALLOW|0|0,0,0,0||", 0), 0U);
}

TEST(Audit, SanitisesDetailAndNonFinite) {
    AuditChain c;
    char l[AUDIT_LINE_MAX];
    const float a[4] = {std::numeric_limits<float>::quiet_NaN(), 1, 2, 3};
    const size_t n = c.next(1, "p", 1, Verdict::CLAMP, 1, a, "evil|line\nbreak\x7f", l, sizeof(l));
    ASSERT_GT(n, 0U);
    const std::string s(l, n);
    EXPECT_NE(s.find("|0,1,2,3|evil_line_break_|"), std::string::npos);
    EXPECT_EQ(std::count(s.begin(), s.end(), '\n'), 1);
    EXPECT_EQ(std::count(s.begin(), s.end(), '|'), 9);
}

TEST(Audit, ResumeAndCapacity) {
    AuditChain c;
    uint8_t h[32];
    std::memset(h, 0xab, 32);
    c.resume(41, h);
    EXPECT_EQ(c.seq(), 41U);
    char l[AUDIT_LINE_MAX];
    ASSERT_GT(c.next(1, "x", 0, Verdict::ALLOW, 0, nullptr, "", l, sizeof(l)), 0U);
    EXPECT_EQ(std::string(l).rfind("42|", 0), 0U);
    EXPECT_NE(std::string(l).find(std::string(64, 'a').replace(0, 64, "abababababababababababababababababababababababababababababababab")),
              std::string::npos);
    char small[10];
    EXPECT_EQ(c.next(1, "x", 0, Verdict::ALLOW, 0, nullptr, "", small, sizeof(small)), 0U);
    EXPECT_EQ(c.next(1, "x", 0, Verdict::ALLOW, 0, nullptr, "", nullptr, 400), 0U);
    EXPECT_EQ(c.seq(), 42U);
}
