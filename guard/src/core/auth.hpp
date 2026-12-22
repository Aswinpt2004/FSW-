// Cryptographic checks (libsodium). REQ-AUTH-001..003, REQ-POL-002.
#ifndef WARDEN_AUTH_HPP
#define WARDEN_AUTH_HPP

#include <warden/wire.h>

#include <cstddef>
#include <cstdint>

namespace warden {

constexpr size_t KEY_LEN = 32U;

//! Initialise libsodium; false on failure.
bool authInit();

//! HMAC-SHA256(key, "WDIR" || counter || directive || arg)[0:16] == d.mac
bool verifyDirective(const uint8_t key[KEY_LEN], const wd_directive_t& d);

//! Compute the MAC that verifyDirective expects (ground side; used by tests).
void directiveMac(const uint8_t key[KEY_LEN], uint32_t counter, uint8_t directive, uint32_t arg, uint8_t out[16]);

//! Fill st.mac = HMAC-SHA256(key, "WSTA" || first 48 bytes of the status frame)[0:16]
void signStatus(const uint8_t key[KEY_LEN], wd_status_t& st);

//! Ed25519 detached signature check.
bool verifySignature(const uint8_t pub[32], const uint8_t* msg, size_t len, const uint8_t sig[64]);

//! BLAKE2b-256
void hash256(const uint8_t* in, size_t len, uint8_t out[32]);

//! Uniform random u32 (non-zero), for arm nonces.
uint32_t randomNonce();

}  // namespace warden
#endif
