// ======================================================================
// Faults.hpp: fault-injection hooks for the *untrusted* application (test only).
// Parsed once at start-up from env WARDEN_FAULTS, e.g. "adcs_sign_flip@1500,payload_flood@900".
// Each entry is name@tick[:duration_ticks]. Bounded table, no allocation, no recursion.
// ======================================================================
#ifndef WARDEN_FAULTS_HPP
#define WARDEN_FAULTS_HPP

#include <cstdlib>
#include <cstring>
#include <cstdint>

namespace Warden {

class Faults {
  public:
    static constexpr int MAX_FAULTS = 8;
    static constexpr int NAME_LEN = 24;

    //! True if fault `name` is configured and active at `tick`.
    static bool active(const char* name, uint32_t tick) {
        const Table& t = table();
        for (int i = 0; i < t.count; i++) {
            if (std::strncmp(t.names[i], name, NAME_LEN) == 0 && tick >= t.start[i] &&
                (t.dur[i] == 0u || tick < t.start[i] + t.dur[i])) {
                return true;
            }
        }
        return false;
    }

    //! True if fault `name` is configured at all.
    static bool configured(const char* name) {
        const Table& t = table();
        for (int i = 0; i < t.count; i++) {
            if (std::strncmp(t.names[i], name, NAME_LEN) == 0) {
                return true;
            }
        }
        return false;
    }

  private:
    struct Table {
        int count;
        char names[MAX_FAULTS][NAME_LEN];
        uint32_t start[MAX_FAULTS];
        uint32_t dur[MAX_FAULTS];
    };

    static const Table& table() {
        static Table t = parse();
        return t;
    }

    static Table parse() {
        Table t;
        std::memset(&t, 0, sizeof(t));
        const char* env = std::getenv("WARDEN_FAULTS");
        if (env == nullptr) {
            return t;
        }
        const char* p = env;
        for (int guard = 0; guard < MAX_FAULTS && *p != '\0'; guard++) {
            const char* at = std::strchr(p, '@');
            if (at == nullptr) {
                break;
            }
            size_t n = static_cast<size_t>(at - p);
            if (n >= static_cast<size_t>(NAME_LEN)) {
                n = static_cast<size_t>(NAME_LEN) - 1u;
            }
            std::memcpy(t.names[t.count], p, n);
            t.names[t.count][n] = '\0';
            char* end = nullptr;
            t.start[t.count] = static_cast<uint32_t>(std::strtoul(at + 1, &end, 10));
            if (end != nullptr && *end == ':') {
                t.dur[t.count] = static_cast<uint32_t>(std::strtoul(end + 1, &end, 10));
            }
            t.count++;
            if (end == nullptr || *end != ',') {
                break;
            }
            p = end + 1;
        }
        return t;
    }
};

}  // namespace Warden
#endif
