#include "audit.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "auth.hpp"
#include "policy.hpp"

namespace warden {

void toHex(const uint8_t* in, size_t n, char* out) {
    static const char* const H = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2U * i] = H[in[i] >> 4U];
        out[2U * i + 1U] = H[in[i] & 0x0FU];
    }
    out[2U * n] = '\0';
}

AuditChain::AuditChain() : m_seq(0U), m_hash{} {}

void AuditChain::resume(uint32_t seq, const uint8_t hash[32]) {
    m_seq = seq;
    std::memcpy(m_hash, hash, 32U);
}

size_t AuditChain::next(uint32_t tick, const char* ident, uint16_t cmd, Verdict v, uint16_t rule, const float* args,
                        const char* detail, char* line, size_t cap) {
    if (line == nullptr || cap < AUDIT_LINE_MAX) {
        return 0U;
    }
    float a[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (args != nullptr) {
        for (int i = 0; i < 4; i++) {
            a[i] = std::isfinite(args[i]) ? args[i] : 0.0f;  // non-finite values are recorded as 0 + detail
        }
    }
    char safeDetail[96];
    size_t j = 0U;
    for (size_t i = 0; detail != nullptr && detail[i] != '\0' && j + 1U < sizeof(safeDetail); i++) {
        const char c = detail[i];
        safeDetail[j++] = (c == '|' || c == '\n' || c < 0x20 || c > 0x7E) ? '_' : c;
    }
    safeDetail[j] = '\0';
    char prevHex[65];
    toHex(m_hash, 32U, prevHex);
    const int n = std::snprintf(line, cap, "%u|%u|%s|%s|%s|%u|%.6g,%.6g,%.6g,%.6g|%s|%s|", m_seq + 1U, tick,
                                ident != nullptr ? ident : "-", cmdName(cmd), verdictName(v),
                                static_cast<unsigned>(rule), static_cast<double>(a[0]), static_cast<double>(a[1]),
                                static_cast<double>(a[2]), static_cast<double>(a[3]), safeDetail, prevHex);
    if (n <= 0 || static_cast<size_t>(n) + 66U >= cap) {
        return 0U;
    }
    uint8_t buf[32U + AUDIT_LINE_MAX];
    std::memcpy(buf, m_hash, 32U);
    std::memcpy(&buf[32], line, static_cast<size_t>(n));
    uint8_t h[32];
    hash256(buf, 32U + static_cast<size_t>(n), h);
    char hHex[65];
    toHex(h, 32U, hHex);
    std::memcpy(&line[n], hHex, 64U);
    line[n + 64] = '\n';
    line[n + 65] = '\0';
    m_seq++;
    std::memcpy(m_hash, h, 32U);
    return static_cast<size_t>(n) + 65U;
}

}  // namespace warden
