// libFuzzer: IPC frame validation (REQ-IPC-001). Any input must be classified without UB.
#include <cstddef>
#include <cstdint>

#include "core/wire.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    wd_hdr_t h;
    wd_act_req_t a;
    wd_sensor_t s;
    wd_directive_t d;
    wd_end_tick_t e;
    wd_hello_t hello;
    (void)warden::parseHeader(data, size, h);
    (void)warden::parseActReq(data, size, a);
    (void)warden::parseSensor(data, size, s);
    (void)warden::parseDirective(data, size, d);
    (void)warden::parseEndTick(data, size, e);
    (void)warden::parseHello(data, size, hello);
    return 0;
}
