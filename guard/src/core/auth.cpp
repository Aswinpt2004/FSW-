#include "auth.hpp"

#include <sodium.h>

#include <cstring>

namespace warden {

bool authInit() {
    return sodium_init() >= 0;
}

void directiveMac(const uint8_t key[KEY_LEN], uint32_t counter, uint8_t directive, uint32_t arg, uint8_t out[16]) {
    uint8_t msg[13];
    static const uint8_t TAG[4] = {'W', 'D', 'I', 'R'};  // domain tag (bytes, not a C string)
    std::memcpy(msg, TAG, 4U);
    std::memcpy(&msg[4], &counter, 4U);
    msg[8] = directive;
    std::memcpy(&msg[9], &arg, 4U);
    uint8_t full[crypto_auth_hmacsha256_BYTES];
    (void)crypto_auth_hmacsha256(full, msg, sizeof(msg), key);
    std::memcpy(out, full, 16U);
    sodium_memzero(full, sizeof(full));
}

bool verifyDirective(const uint8_t key[KEY_LEN], const wd_directive_t& d) {
    uint8_t want[16];
    directiveMac(key, d.counter, d.directive, d.arg, want);
    return sodium_memcmp(want, d.mac, 16U) == 0;
}

void signStatus(const uint8_t key[KEY_LEN], wd_status_t& st) {
    uint8_t msg[4U + 48U];
    static const uint8_t TAG[4] = {'W', 'S', 'T', 'A'};
    std::memcpy(msg, TAG, 4U);
    std::memcpy(&msg[4], &st, 48U);
    uint8_t full[crypto_auth_hmacsha256_BYTES];
    (void)crypto_auth_hmacsha256(full, msg, sizeof(msg), key);
    std::memcpy(st.mac, full, 16U);
}

bool verifySignature(const uint8_t pub[32], const uint8_t* msg, size_t len, const uint8_t sig[64]) {
    return crypto_sign_verify_detached(sig, msg, len, pub) == 0;
}

void hash256(const uint8_t* in, size_t len, uint8_t out[32]) {
    (void)crypto_generichash(out, 32U, in, len, nullptr, 0U);
}

uint32_t randomNonce() {
    uint32_t n = 0U;
    for (int i = 0; i < 4 && n == 0U; i++) {
        n = randombytes_random();
    }
    return (n == 0U) ? 1U : n;
}

}  // namespace warden
