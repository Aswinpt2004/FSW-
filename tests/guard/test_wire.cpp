// REQ-IPC-001..004: frame validation.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "core/wire.hpp"
#include "test_util.hpp"

using namespace warden;

namespace {
template <typename T>
const uint8_t* B(const T& x) { return reinterpret_cast<const uint8_t*>(&x); }
}  // namespace

TEST(Wire, FrameSizes) {
    EXPECT_EQ(frameSize(WD_T_SENSOR), 100U);
    EXPECT_EQ(frameSize(WD_T_ACT_REQ), 52U);
    EXPECT_EQ(frameSize(WD_T_END_TICK), 36U);
    EXPECT_EQ(frameSize(WD_T_VERDICT), 48U);
    EXPECT_EQ(frameSize(WD_T_DIRECTIVE), 44U);
    EXPECT_EQ(frameSize(WD_T_STATUS), 64U);
    EXPECT_EQ(frameSize(WD_T_UPLINK), 130U);
    EXPECT_EQ(frameSize(WD_T_HELLO), 32U);
    EXPECT_EQ(frameSize(0), 0U);
    EXPECT_EQ(frameSize(99), 0U);
}

TEST(Wire, HeaderErrors) {
    wd_act_req_t r = wt::act(WD_C_WHEEL_TORQUE, "adcs");
    wd_hdr_t h;
    EXPECT_EQ(parseHeader(nullptr, 52, h), ParseResult::SHORT);
    EXPECT_EQ(parseHeader(B(r), 10, h), ParseResult::SHORT);
    EXPECT_EQ(parseHeader(B(r), sizeof(r), h), ParseResult::OK);
    wd_act_req_t x = r;
    x.h.magic = 0x1234;
    EXPECT_EQ(parseHeader(B(x), sizeof(x), h), ParseResult::BAD_MAGIC);
    x = r;
    x.h.version = 2;
    EXPECT_EQ(parseHeader(B(x), sizeof(x), h), ParseResult::BAD_VERSION);
    x = r;
    x.h.type = 42;
    EXPECT_EQ(parseHeader(B(x), sizeof(x), h), ParseResult::BAD_TYPE);
    x = r;
    x.h.length = 51;
    EXPECT_EQ(parseHeader(B(x), sizeof(x), h), ParseResult::BAD_LENGTH);
    EXPECT_EQ(parseHeader(B(r), sizeof(r) - 1, h), ParseResult::BAD_LENGTH);
}

TEST(Wire, ActReqFields) {
    wd_act_req_t out;
    wd_act_req_t r = wt::act(WD_C_HEATER_POWER, "thermal", 1.0f);
    EXPECT_EQ(parseActReq(B(r), sizeof(r), out), ParseResult::OK);
    EXPECT_EQ(out.cmd, WD_C_HEATER_POWER);
    wd_act_req_t x = r;
    x.cmd = 0;
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x.cmd = WD_C_CMD_MAX + 1;
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x = r;
    x.h.flags = 0x0002;
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x.h.flags = WD_F_ARM;
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::OK);
    x = r;
    std::memset(x.tag, 'a', WD_TAG_LEN);  // not terminated
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x = r;
    std::memset(x.tag, 0, WD_TAG_LEN);  // empty
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x = r;
    x.tag[0] = 'A';  // upper case not allowed
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_FIELD);
    x = r;
    std::strcpy(x.tag, "pay_load9");
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::OK);
    wd_end_tick_t e;
    std::memset(&e, 0, sizeof(e));
    wt::hdr(e.h, WD_T_END_TICK, sizeof(e), 0);
    EXPECT_EQ(parseActReq(B(e), sizeof(e), out), ParseResult::BAD_TYPE);  // valid frame of another type
    // header of another valid type with the act size
    x = r;
    x.h.type = WD_T_VERDICT;
    EXPECT_EQ(parseActReq(B(x), sizeof(x), out), ParseResult::BAD_LENGTH);
}

TEST(Wire, SensorFinite) {
    const float w[3] = {0.01f, 0, 0};
    wd_sensor_t s = wt::sensor(3, w);
    wd_sensor_t out;
    EXPECT_EQ(parseSensor(B(s), sizeof(s), out), ParseResult::OK);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (int field = 0; field < 7; field++) {
        wd_sensor_t x = s;
        switch (field) {
            case 0: x.t_sim = static_cast<double>(inf); break;
            case 1: x.gyro[1] = nan; break;
            case 2: x.mag[2] = inf; break;
            case 3: x.sun[0] = nan; break;
            case 4: x.wheel_speed[2] = nan; break;
            case 5: x.soc = nan; break;
            default: x.batt_temp = -inf; break;
        }
        EXPECT_EQ(parseSensor(B(x), sizeof(x), out), ParseResult::BAD_FIELD) << field;
    }
    wd_act_req_t r = wt::act(1, "adcs");
    EXPECT_NE(parseSensor(B(r), sizeof(r), out), ParseResult::OK);
}

TEST(Wire, DirectiveEndTickHello) {
    wd_directive_t d;
    std::memset(&d, 0, sizeof(d));
    wt::hdr(d.h, WD_T_DIRECTIVE, sizeof(d), 0);
    wd_directive_t od;
    EXPECT_EQ(parseDirective(B(d), sizeof(d), od), ParseResult::BAD_FIELD);
    d.directive = WD_D_MAX + 1;
    EXPECT_EQ(parseDirective(B(d), sizeof(d), od), ParseResult::BAD_FIELD);
    d.directive = WD_D_CONFIRM;
    EXPECT_EQ(parseDirective(B(d), sizeof(d), od), ParseResult::OK);
    d.h.magic = 0;
    EXPECT_EQ(parseDirective(B(d), sizeof(d), od), ParseResult::BAD_MAGIC);

    wd_end_tick_t e;
    std::memset(&e, 0, sizeof(e));
    wt::hdr(e.h, WD_T_END_TICK, sizeof(e), 0);
    wd_end_tick_t oe;
    EXPECT_EQ(parseEndTick(B(e), sizeof(e), oe), ParseResult::BAD_FIELD);
    std::strcpy(e.tag, "core");
    EXPECT_EQ(parseEndTick(B(e), sizeof(e), oe), ParseResult::OK);
    EXPECT_EQ(parseEndTick(B(e), 5, oe), ParseResult::SHORT);

    wd_hello_t h;
    std::memset(&h, 0, sizeof(h));
    wt::hdr(h.h, WD_T_HELLO, sizeof(h), 0);
    wd_hello_t oh;
    EXPECT_EQ(parseHello(B(h), sizeof(h), oh), ParseResult::BAD_FIELD);
    h.role = WD_R_SAFE + 1;
    EXPECT_EQ(parseHello(B(h), sizeof(h), oh), ParseResult::BAD_FIELD);
    h.role = WD_R_APP;
    EXPECT_EQ(parseHello(B(h), sizeof(h), oh), ParseResult::OK);
    h.h.version = 0;
    EXPECT_EQ(parseHello(B(h), sizeof(h), oh), ParseResult::BAD_VERSION);
}

TEST(Wire, AllFinite) {
    const float a[3] = {1, 2, 3};
    EXPECT_TRUE(allFinite(a, 3));
    const float b[2] = {1, std::numeric_limits<float>::infinity()};
    EXPECT_FALSE(allFinite(b, 2));
    EXPECT_TRUE(allFinite(a, 0));
}
