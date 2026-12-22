// Hash-chained append-only audit record formatting. REQ-AUD-001..004.
// Record line: seq|tick|ident|cmd|verdict|rule|a0,a1,a2,a3|detail|prevhex|hashhex
// hash = BLAKE2b-256(prev_hash_bytes || line-up-to-and-including the '|' before prevhex)
// Verified by tools/audit_verify.py.
#ifndef WARDEN_AUDIT_HPP
#define WARDEN_AUDIT_HPP

#include "types.hpp"

namespace warden {

constexpr size_t AUDIT_LINE_MAX = 400U;

class AuditChain {
  public:
    AuditChain();
    //! Resume from an existing head (seq, hash). seq 0 = empty log.
    void resume(uint32_t seq, const uint8_t hash[32]);
    //! Format the next record into `line` (NUL-terminated, ends with '\n'); returns length or 0.
    size_t next(uint32_t tick, const char* ident, uint16_t cmd, Verdict v, uint16_t rule, const float* args,
                const char* detail, char* line, size_t cap);
    uint32_t seq() const { return m_seq; }
    const uint8_t* head() const { return m_hash; }

  private:
    uint32_t m_seq;
    uint8_t m_hash[32];
};

void toHex(const uint8_t* in, size_t n, char* out);  // out must hold 2n+1

}  // namespace warden
#endif
