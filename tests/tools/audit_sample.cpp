// Writes a sample audit log + head with the guard's own AuditChain (for tests/tools/test_audit_verify.py).
#include <cstdio>
#include <cstdlib>

#include "core/audit.hpp"
#include "core/auth.hpp"

int main(int argc, char** argv) {
    if (argc != 4 || !warden::authInit()) {
        std::fprintf(stderr, "usage: audit_sample LOG HEAD N\n");
        return 2;
    }
    FILE* f = std::fopen(argv[1], "wb");
    if (f == nullptr) return 2;
    warden::AuditChain c;
    const int n = std::atoi(argv[3]);
    char line[warden::AUDIT_LINE_MAX];
    for (int i = 0; i < n; i++) {
        const float a[4] = {0.001f * static_cast<float>(i), -1.5f, 0.0f, 2.0f};
        const size_t len = c.next(static_cast<uint32_t>(10 * i), i % 2 ? "core" : "payload",
                                  static_cast<uint16_t>(1 + i % 10), warden::Verdict::REJECT, 501, a,
                                  "sample record", line, sizeof(line));
        std::fwrite(line, 1, len, f);
    }
    std::fclose(f);
    char hex[65];
    warden::toHex(c.head(), 32, hex);
    FILE* h = std::fopen(argv[2], "wb");
    if (h == nullptr) return 2;
    std::fprintf(h, "%u %s\n", static_cast<unsigned>(c.seq()), hex);
    std::fclose(h);
    return 0;
}
