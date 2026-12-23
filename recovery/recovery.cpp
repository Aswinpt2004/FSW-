// WARDEN recovery: signed-manifest A/B store for persistent state. REQ-REC-001..004.
//   warden_recovery verify  --var VAR --app core|payload   (run by the launcher before each app start)
//   warden_recovery restore --var VAR                      (ground RECOVER, brokered by the supervisor)
//   warden_recovery promote --var VAR                      (ground PROMOTE, brokered by the supervisor)
// Store: VAR/store/{active,A,B}; slot = golden tree: params/<app>/*, policy/*, manifest.json, manifest.sig
// (Ed25519, ground) or manifest.hmac (on-board HMAC-SHA256 written by promote).
// Working copy: VAR/run/<app>/<file>. Status: VAR/recovery/status "restores N\nlast <text>\n".
// Exit codes: 0 ok (possibly after a restore), 3 binary hash mismatch, 4 no valid slot, 2 usage/IO.
#include <sodium.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr size_t MAX_FILE = 1U << 20;
constexpr int MAX_ENTRIES = 32;
char g_var[256];
char g_p[1024];
static uint8_t g_fbuf[MAX_FILE];
static uint8_t g_fbuf2[MAX_FILE];
static char g_man[65536];

struct Entry {
    char rel[160];
    char hex[65];
};
struct Manifest {
    Entry files[MAX_ENTRIES];
    int nfiles;
    Entry bins[4];  // rel = path, hex = sha256
    char binName[4][64];  // manifest key, e.g. WardenCore
    int nbins;
};

const char* P(const char* rel) {
    (void)std::snprintf(g_p, sizeof(g_p), "%s/%s", g_var, rel);
    return g_p;
}

const char* PS(const char* slot, const char* rel) {
    (void)std::snprintf(g_p, sizeof(g_p), "%s/store/%s/%s", g_var, slot, rel);
    return g_p;
}

long readAll(const char* path, uint8_t* buf, size_t cap) {
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t n = 0U;
    for (int i = 0; i < 4096 && n < cap; i++) {
        const ssize_t r = ::read(fd, buf + n, cap - n);
        if (r <= 0) break;
        n += static_cast<size_t>(r);
    }
    (void)::close(fd);
    return n >= cap ? -1 : static_cast<long>(n);
}

bool writeAll(const char* path, const uint8_t* buf, size_t n) {
    char tmp[620];
    (void)std::snprintf(tmp, sizeof(tmp), "%s.rtmp", path);
    struct stat st;
    const bool had = ::stat(path, &st) == 0;
    const int fd = ::open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, had ? (st.st_mode & 0777) : 0640);
    if (fd < 0) return false;
    const bool ok = ::write(fd, buf, n) == static_cast<ssize_t>(n) && ::fsync(fd) == 0;
    (void)::close(fd);
    if (ok && had) {
        if (::chown(tmp, st.st_uid, st.st_gid) != 0) { /* not owner and not root: keep ours */ }  // keep the app's ownership (works if we own the file or are root)
        (void)::chmod(tmp, st.st_mode & 0777);
    }
    return ok && ::rename(tmp, path) == 0;
}

void sha256hex(const uint8_t* d, size_t n, char* hex) {
    uint8_t h[32];
    crypto_hash_sha256(h, d, static_cast<unsigned long long>(n));
    (void)sodium_bin2hex(hex, 65, h, 32);
}

//! Streaming SHA-256 of a file of any size up to MAX_HASH_CHUNKS * sizeof(g_fbuf) (binaries are larger than
//! the 1 MiB whole-file buffer used for state files). Bounded loop, no allocation.
bool fileHex(const char* path, char* hex) {
    constexpr int MAX_HASH_CHUNKS = 256;  // 256 MiB
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    crypto_hash_sha256_state st;
    (void)crypto_hash_sha256_init(&st);
    bool ok = false;
    for (int i = 0; i < MAX_HASH_CHUNKS; i++) {
        const ssize_t r = ::read(fd, g_fbuf, sizeof(g_fbuf));
        if (r < 0) break;
        if (r == 0) {
            ok = true;
            break;
        }
        (void)crypto_hash_sha256_update(&st, g_fbuf, static_cast<unsigned long long>(r));
    }
    (void)::close(fd);
    if (!ok) return false;
    uint8_t h[crypto_hash_sha256_BYTES];
    (void)crypto_hash_sha256_final(&st, h);
    (void)sodium_bin2hex(hex, 65, h, sizeof(h));
    return true;
}

// Minimal parser for the canonical compact manifest written by tools/provision.py / promote.
const char* parseStr(const char* s, char* out, size_t cap) {
    if (*s != '"') return nullptr;
    s++;
    size_t i = 0U;
    while (*s != '\0' && *s != '"' && i + 1U < cap) {
        if (*s == '\\') return nullptr;
        out[i++] = *s++;
    }
    if (*s != '"') return nullptr;
    out[i] = '\0';
    return s + 1;
}

bool parseManifest(const char* js, Manifest& m) {
    std::memset(&m, 0, sizeof(m));
    const char* f = std::strstr(js, "\"files\":{");
    if (f == nullptr) return false;
    f += 9;
    for (int k = 0; k < MAX_ENTRIES && *f == '"'; k++) {
        Entry& e = m.files[m.nfiles];  // cppcheck-suppress constVariableReference ; written through parseStr
        f = parseStr(f, e.rel, sizeof(e.rel));
        if (f == nullptr || *f != ':') return false;
        f = parseStr(f + 1, e.hex, sizeof(e.hex));
        if (f == nullptr || std::strlen(e.hex) != 64U || std::strstr(e.rel, "..") != nullptr) return false;
        m.nfiles++;
        if (*f == ',') f++;
    }
    if (*f != '}') return false;
    // binaries: {"Name":{"path":"...","sha256":"..."},...}
    const char* b = std::strstr(js, "\"binaries\":{");
    if (b != nullptr) {
        b += 12;
        for (int k = 0; k < 4 && *b == '"'; k++) {
            char* name = m.binName[m.nbins];
            b = parseStr(b, name, sizeof(m.binName[0]));
            if (b == nullptr || std::strncmp(b, ":{\"path\":", 9) != 0) return false;
            Entry& e = m.bins[m.nbins];  // cppcheck-suppress constVariableReference ; written through parseStr
            b = parseStr(b + 9, e.rel, sizeof(e.rel));
            if (b == nullptr || std::strncmp(b, ",\"sha256\":", 10) != 0) return false;
            b = parseStr(b + 10, e.hex, sizeof(e.hex));
            if (b == nullptr || *b != '}') return false;
            b++;
            m.nbins++;
            if (*b == ',') b++;
        }
    }
    return true;
}

bool loadKeyHex(const char* path, uint8_t* key) {
    char hex[80] = {0};
    if (readAll(path, reinterpret_cast<uint8_t*>(hex), sizeof(hex)) < 64) return false;
    size_t bl = 0U;
    return sodium_hex2bin(key, 32, hex, 64, nullptr, &bl, nullptr) == 0 && bl == 32U;
}

//! Load and authenticate a slot's manifest (Ed25519 by ground, or on-board HMAC after promote), then
//! check that the slot's own files match it.
bool loadSlot(char slot, Manifest& m, char* why, size_t wl) {
    const char s[2] = {slot, 0};
    const long n = readAll(PS(s, "manifest.json"), reinterpret_cast<uint8_t*>(g_man), sizeof(g_man) - 1U);
    if (n <= 0) {
        (void)std::snprintf(why, wl, "slot %c: manifest missing", slot);
        return false;
    }
    g_man[n] = '\0';
    bool auth = false;
    uint8_t pub[32], sig[64];
    if (readAll(P("keys/sign.pub"), pub, sizeof(pub) + 1U) == 32 &&
        readAll(PS(s, "manifest.sig"), sig, sizeof(sig) + 1U) == 64) {
        auth = crypto_sign_verify_detached(sig, reinterpret_cast<uint8_t*>(g_man), static_cast<unsigned long long>(n), pub) == 0;
    }
    if (!auth) {
        uint8_t key[32], mac[32];
        if (loadKeyHex(P("keys/onboard.key"), key) &&
            readAll(PS(s, "manifest.hmac"), mac, sizeof(mac) + 1U) == 32) {
            auth = crypto_auth_hmacsha256_verify(mac, reinterpret_cast<uint8_t*>(g_man), static_cast<unsigned long long>(n), key) == 0;
        }
        sodium_memzero(key, sizeof(key));
    }
    if (!auth) {
        (void)std::snprintf(why, wl, "slot %c: manifest signature invalid", slot);
        return false;
    }
    if (!parseManifest(g_man, m)) {
        (void)std::snprintf(why, wl, "slot %c: manifest malformed", slot);
        return false;
    }
    for (int i = 0; i < m.nfiles; i++) {
        char hex[65];
        if (!fileHex(PS(s, m.files[i].rel), hex) || std::strcmp(hex, m.files[i].hex) != 0) {
            (void)std::snprintf(why, wl, "slot %c: %s does not match manifest", slot, m.files[i].rel);
            return false;
        }
    }
    return true;
}

char activeSlot() {
    char a[4] = {0};
    (void)readAll(P("store/active"), reinterpret_cast<uint8_t*>(a), sizeof(a));
    return (a[0] == 'A' || a[0] == 'B') ? a[0] : 'A';
}

unsigned g_restores = 0U;
void loadStatus() {
    char b[128] = {0};
    if (readAll(P("recovery/status"), reinterpret_cast<uint8_t*>(b), sizeof(b) - 1U) > 0) {
        if (std::strncmp(b, "restores ", 9U) == 0 && b[9] >= '0' && b[9] <= '9') {
            char* end = nullptr;
            errno = 0;
            const unsigned long r = std::strtoul(&b[9], &end, 10);
            if (errno == 0 && r <= 0xFFFFFFFFUL && (*end == '\n' || *end == '\0')) g_restores = static_cast<unsigned>(r);
        }
    }
}
void saveStatus(const char* last) {
    char b[300];
    const int n = std::snprintf(b, sizeof(b), "restores %u\nlast %s\n", g_restores, last);
    (void)writeAll(P("recovery/status"), reinterpret_cast<const uint8_t*>(b), static_cast<size_t>(n));
}

//! Restore working-copy files of `app` ("" = all apps) that differ from the slot. Returns files restored, -1 on error.
int restoreFrom(char slot, const Manifest& m, const char* app, bool force) {
    const char s[2] = {slot, 0};
    int restored = 0;
    for (int i = 0; i < m.nfiles; i++) {
        const char* rel = m.files[i].rel;
        if (std::strncmp(rel, "params/", 7) != 0) continue;
        const char* sub = rel + 7;  // "<app>/<file>"
        const char* slash = std::strchr(sub, '/');
        if (slash == nullptr) continue;
        char a[32] = {0};
        const size_t al = static_cast<size_t>(slash - sub);
        if (al >= sizeof(a)) continue;
        std::memcpy(a, sub, al);
        if (app[0] != '\0' && std::strcmp(a, app) != 0) continue;
        char work[600];
        (void)std::snprintf(work, sizeof(work), "%s/run/%s", g_var, sub);
        char hex[65];
        if (!force && fileHex(work, hex) && std::strcmp(hex, m.files[i].hex) == 0) continue;
        const long n = readAll(PS(s, rel), g_fbuf2, sizeof(g_fbuf2));
        if (n < 0 || !writeAll(work, g_fbuf2, static_cast<size_t>(n))) {
            std::fprintf(stderr, "restore failed: %s\n", work);
            return -1;
        }
        std::printf("restored %s from slot %c\n", sub, slot);
        restored++;
    }
    return restored;
}

int cmdVerify(const char* app, bool force) {
    Manifest m;
    char why[300];
    char slot = activeSlot();
    if (!loadSlot(slot, m, why, sizeof(why))) {
        std::printf("%s\n", why);
        slot = slot == 'A' ? 'B' : 'A';
        if (!loadSlot(slot, m, why, sizeof(why))) {
            std::printf("%s\n", why);
            saveStatus("no valid slot");
            return 4;
        }
    }
    const int r = restoreFrom(slot, m, app, force);
    if (r < 0) return 2;
    if (r > 0) {
        g_restores++;
        char last[64];
        (void)std::snprintf(last, sizeof(last), "%s %d file(s) from %c", force ? "restore" : "verify", r, slot);
        saveStatus(last);
    } else if (::access(P("recovery/status"), F_OK) != 0) {
        saveStatus("none");
    }
    int rc = 0;
    // v2: only the binary of the application being started (WardenCore for core, WardenPayload for
    // payload); a tampered payload binary must not keep the core from starting
    const char* want = std::strcmp(app, "core") == 0 ? "WardenCore" : std::strcmp(app, "payload") == 0 ? "WardenPayload" : "";
    for (int i = 0; i < m.nbins; i++) {
        if (want[0] != '\0' && std::strcmp(m.binName[i], want) != 0) {
            continue;
        }
        char hex[65];
        if (!fileHex(m.bins[i].rel, hex) || std::strcmp(hex, m.bins[i].hex) != 0) {
            std::printf("binary hash mismatch: %s\n", m.bins[i].rel);
            rc = 3;
        }
    }
    std::printf("verify %s: slot %c ok, %d file(s) restored\n", app[0] ? app : "all", slot, r);
    return rc;
}

int cmdPromote() {
    Manifest m;
    char why[300];
    const char cur = activeSlot();
    if (!loadSlot(cur, m, why, sizeof(why))) {
        std::printf("%s\n", why);
        return 4;
    }
    const char nxt = cur == 'A' ? 'B' : 'A';
    const char ns[2] = {nxt, 0};
    // copy working copies of params into the inactive slot, other files from the active slot
    for (int i = 0; i < m.nfiles; i++) {
        const char* rel = m.files[i].rel;
        char src[600];
        if (std::strncmp(rel, "params/", 7) == 0) {
            (void)std::snprintf(src, sizeof(src), "%s/run/%s", g_var, rel + 7);
        } else {
            const char cs[2] = {cur, 0};
            (void)std::snprintf(src, sizeof(src), "%s/store/%s/%s", g_var, cs, rel);
        }
        const long n = readAll(src, g_fbuf2, sizeof(g_fbuf2));
        if (n < 0 || !writeAll(PS(ns, rel), g_fbuf2, static_cast<size_t>(n))) {
            std::printf("promote: cannot copy %s\n", rel);
            return 2;
        }
        sha256hex(g_fbuf2, static_cast<size_t>(n), m.files[i].hex);
    }
    // canonical compact manifest, same layout as provision.py (sorted keys)
    int o = std::snprintf(g_man, sizeof(g_man), "{\"binaries\":{");
    const char* names[2] = {"WardenCore", "WardenPayload"};
    for (int i = 0; i < m.nbins && i < 2; i++) {
        o += std::snprintf(g_man + o, sizeof(g_man) - static_cast<size_t>(o), "%s\"%s\":{\"path\":\"%s\",\"sha256\":\"%s\"}",
                           i ? "," : "", names[i], m.bins[i].rel, m.bins[i].hex);
    }
    o += std::snprintf(g_man + o, sizeof(g_man) - static_cast<size_t>(o), "},\"files\":{");
    for (int i = 0; i < m.nfiles; i++) {
        o += std::snprintf(g_man + o, sizeof(g_man) - static_cast<size_t>(o), "%s\"%s\":\"%s\"", i ? "," : "",
                           m.files[i].rel, m.files[i].hex);
    }
    o += std::snprintf(g_man + o, sizeof(g_man) - static_cast<size_t>(o),
                       "},\"format\":\"warden-manifest-1\",\"promoted_from\":\"%c\",\"version\":1}", cur);
    uint8_t key[32], mac[32];
    if (!loadKeyHex(P("keys/onboard.key"), key)) {
        std::printf("promote: onboard key missing\n");
        return 2;
    }
    crypto_auth_hmacsha256(mac, reinterpret_cast<uint8_t*>(g_man), static_cast<unsigned long long>(o), key);
    sodium_memzero(key, sizeof(key));
    (void)::unlink(PS(ns, "manifest.sig"));  // the ground signature no longer covers this slot
    if (!writeAll(PS(ns, "manifest.json"), reinterpret_cast<uint8_t*>(g_man), static_cast<size_t>(o)) ||
        !writeAll(PS(ns, "manifest.hmac"), mac, sizeof(mac))) {
        return 2;
    }
    Manifest chk;
    if (!loadSlot(nxt, chk, why, sizeof(why))) {
        std::printf("promote: new slot failed verification: %s\n", why);
        return 4;
    }
    const uint8_t act[2] = {static_cast<uint8_t>(nxt), '\n'};
    if (!writeAll(P("store/active"), act, 2U)) return 2;
    std::printf("promoted working copy to slot %c (active)\n", nxt);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || sodium_init() < 0) {
        std::fprintf(stderr, "usage: warden_recovery verify|restore|promote --var VAR [--app APP]\n");
        return 2;
    }
    const char* app = "";
    for (int i = 2; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--var") == 0) {
            (void)std::snprintf(g_var, sizeof(g_var), "%s", argv[i + 1]);
        } else if (std::strcmp(argv[i], "--app") == 0) {
            app = argv[i + 1];
        }
    }
    if (g_var[0] == '\0') return 2;
    loadStatus();
    if (std::strcmp(argv[1], "verify") == 0) return cmdVerify(app, false);
    if (std::strcmp(argv[1], "restore") == 0) return cmdVerify("", true);
    if (std::strcmp(argv[1], "promote") == 0) return cmdPromote();
    return 2;
}
