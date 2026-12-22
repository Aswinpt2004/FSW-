// libFuzzer: policy loader (REQ-POL-003). Seed corpus: the compiled golden policy.
#include <cstddef>
#include <cstdint>

#include "core/policy.hpp"

static warden::Policy g_p;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    char err[96];
    if (warden::parsePolicy(reinterpret_cast<const char*>(data), size, g_p, err, sizeof(err))) {
        // a policy that parses must satisfy the loader's structural guarantees
        if (g_p.nids < 1 || g_p.nids > warden::MAX_IDENT || g_p.ncaps > warden::MAX_CAPS) __builtin_trap();
        for (int i = 0; i < g_p.ncaps; i++) {
            if (g_p.caps[i].ident < 0 || g_p.caps[i].ident >= g_p.nids) __builtin_trap();
            for (int k = 0; k < 4; k++)
                if (g_p.caps[i].lo[k] > g_p.caps[i].hi[k]) __builtin_trap();
        }
    }
    return 0;
}
