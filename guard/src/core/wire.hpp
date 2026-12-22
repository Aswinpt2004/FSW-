// Frame validation for the WARDEN IPC protocol. REQ-IPC-001..004.
#ifndef WARDEN_WIRE_HPP
#define WARDEN_WIRE_HPP

#include <warden/wire.h>

#include <cstddef>
#include <cstdint>

namespace warden {

enum class ParseResult : uint8_t { OK, SHORT, BAD_MAGIC, BAD_VERSION, BAD_TYPE, BAD_LENGTH, BAD_FIELD };

//! Expected exact size for a frame type, or 0 if the type is unknown.
size_t frameSize(uint8_t type);

//! Validate header and exact length. On OK, `hdr` is filled.
ParseResult parseHeader(const uint8_t* buf, size_t len, wd_hdr_t& hdr);

//! Validate an ACT_REQ frame completely (header, cmd range, NUL-terminated tag, finite args).
ParseResult parseActReq(const uint8_t* buf, size_t len, wd_act_req_t& out);

//! Validate a SENSOR frame (header, finite values).
ParseResult parseSensor(const uint8_t* buf, size_t len, wd_sensor_t& out);

//! Validate a DIRECTIVE frame (header, directive range).
ParseResult parseDirective(const uint8_t* buf, size_t len, wd_directive_t& out);

//! Validate END_TICK and HELLO frames.
ParseResult parseEndTick(const uint8_t* buf, size_t len, wd_end_tick_t& out);
ParseResult parseHello(const uint8_t* buf, size_t len, wd_hello_t& out);

//! True if every float in [p, p+n) is finite.
bool allFinite(const float* p, int n);

}  // namespace warden
#endif
