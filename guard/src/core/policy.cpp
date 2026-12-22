#include "policy.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace warden {

namespace {

constexpr size_t MAX_LINES = 128U;
constexpr size_t MAX_LINE = 200U;
constexpr int MAX_TOK = 10;

const char* const CMD_NAMES[] = {"NONE",          "WHEEL_TORQUE", "MTQ_DIPOLE", "HEATER_POWER",  "PAYLOAD_POWER",
                                 "THRUSTER_FIRE", "DEPLOY_RELEASE", "PARAM_SET", "MODE_REQUEST", "DOWNLINK_PRIO",
                                 "FRAME_LOWVAL"};
constexpr int N_CMDS = static_cast<int>(sizeof(CMD_NAMES) / sizeof(CMD_NAMES[0]));

struct LimitDef {
    const char* name;
    size_t offset;
};
#define LIM(f) {#f, offsetof(Limits, f)}
const LimitDef LIMIT_DEFS[] = {
    LIM(rate_damping_threshold), LIM(rate_envelope), LIM(wheel_h_limit), LIM(wheel_inertia), LIM(torque_slew),
    LIM(soc_floor), LIM(eclipse_reserve_s), LIM(battery_wh), LIM(bus_base_w), LIM(payload_w),
    LIM(gyro_consistency), LIM(gyro_consistency_ticks), LIM(gyro_range), LIM(mag_min), LIM(mag_max),
    LIM(sensor_stale_ticks), LIM(heartbeat_miss_ticks), LIM(violations_to_safe), LIM(violation_window_ticks),
    LIM(arm_timeout_s), LIM(promote_quiet_ticks), LIM(boot_ticks)};
#undef LIM
constexpr int N_LIMITS = static_cast<int>(sizeof(LIMIT_DEFS) / sizeof(LIMIT_DEFS[0]));

void setErr(char* err, size_t n, size_t line, const char* why) {
    if (err != nullptr && n > 0U) {
        (void)std::snprintf(err, n, "line %zu: %s", line, why);
    }
}

bool nameOk(const char* s, size_t maxLen) {
    const size_t n = std::strlen(s);
    if (n == 0U || n >= maxLen) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool parseFloat(const char* s, float& out) {
    if (s == nullptr || *s == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || !std::isfinite(v) || std::fabs(v) > 1.0e12) {
        return false;
    }
    out = static_cast<float>(v);
    return true;
}

bool parseU32(const char* s, uint32_t& out) {
    if (s == nullptr || *s < '0' || *s > '9') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long v = std::strtoul(s, &end, 10);
    if (errno != 0 || *end != '\0' || v > 0xFFFFFFFFUL) {
        return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

bool parseBool(const char* s, bool& out) {
    if (std::strcmp(s, "0") == 0) {
        out = false;
        return true;
    }
    if (std::strcmp(s, "1") == 0) {
        out = true;
        return true;
    }
    return false;
}

//! Split `s` (modified in place) on `sep` into at most `maxParts`; false if more.
int splitList(char* s, char sep, char** parts, int maxParts) {
    int n = 0;
    char* p = s;
    for (int guard = 0; guard <= maxParts; guard++) {
        if (n == maxParts) {
            return -1;
        }
        parts[n++] = p;
        char* q = std::strchr(p, sep);
        if (q == nullptr) {
            return n;
        }
        *q = '\0';
        p = q + 1;
    }
    return -1;
}

//! value of key=value token, or nullptr
char* kv(char* tok, const char* key) {
    const size_t k = std::strlen(key);
    if (std::strncmp(tok, key, k) == 0 && tok[k] == '=') {
        return tok + k + 1;
    }
    return nullptr;
}

bool parseModes(char* s, uint8_t& mask) {
    static const char* const NAMES[] = {"BOOT", "NOMINAL", "DEGRADED", "SAFE", "RECOVERY"};
    char* parts[6];
    const int n = splitList(s, ',', parts, 5);
    if (n <= 0) {
        return false;
    }
    mask = 0U;
    for (int i = 0; i < n; i++) {
        bool found = false;
        for (unsigned m = 0; m < 5U; m++) {
            if (std::strcmp(parts[i], NAMES[m]) == 0) {
                mask = static_cast<uint8_t>(mask | (1U << m));
                found = true;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

bool parseVec4(char* s, float* out) {
    char* parts[5];
    if (splitList(s, ',', parts, 4) != 4) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (!parseFloat(parts[i], out[i])) {
            return false;
        }
    }
    return true;
}

bool doIdentity(Policy& p, char** tok, int nt) {
    if (nt != 6 || p.nids >= MAX_IDENT || !nameOk(tok[1], NAME_LEN)) {
        return false;
    }
    Identity& id = p.ids[p.nids];
    std::memset(&id, 0, sizeof(id));
    (void)std::snprintf(id.name, sizeof(id.name), "%s", tok[1]);
    char* user = kv(tok[2], "user");
    char* tags = kv(tok[3], "tags");
    char* hb = kv(tok[4], "heartbeat");
    char* cr = kv(tok[5], "critical");
    if (user == nullptr || tags == nullptr || hb == nullptr || cr == nullptr || !nameOk(user, USER_LEN) ||
        !parseBool(hb, id.heartbeat) || !parseBool(cr, id.critical)) {
        return false;
    }
    (void)std::snprintf(id.user, sizeof(id.user), "%s", user);
    char* parts[MAX_TAGS + 1];
    const int n = splitList(tags, ',', parts, MAX_TAGS);
    if (n <= 0) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if (!nameOk(parts[i], NAME_LEN)) {
            return false;
        }
        for (int j = 0; j < p.nids; j++) {  // a tag may belong to only one identity
            if (identityOwnsTag(p, j, parts[i])) {
                return false;
            }
        }
        (void)std::snprintf(id.tags[i], NAME_LEN, "%s", parts[i]);
    }
    id.ntags = n;
    for (int j = 0; j < p.nids; j++) {
        if (std::strcmp(p.ids[j].name, id.name) == 0 || std::strcmp(p.ids[j].user, id.user) == 0) {
            return false;
        }
    }
    p.nids++;
    return true;
}

bool doCap(Policy& p, char** tok, int nt) {
    if (nt != 9 || p.ncaps >= MAX_CAPS) {
        return false;
    }
    Capability& c = p.caps[p.ncaps];
    std::memset(&c, 0, sizeof(c));
    c.ident = -1;
    for (int i = 0; i < p.nids; i++) {
        if (identityOwnsTag(p, i, tok[1])) {
            c.ident = i;
        }
    }
    c.cmd = cmdFromName(tok[2]);
    if (c.ident < 0 || c.cmd == 0U || findCap(p, tok[1], c.cmd) != nullptr) {
        return false;
    }
    (void)std::snprintf(c.tag, sizeof(c.tag), "%s", tok[1]);
    char* modes = kv(tok[3], "modes");
    char* rate = kv(tok[4], "rate");
    char* kind = kv(tok[5], "kind");
    char* ts = kv(tok[6], "twostage");
    char* lo = kv(tok[7], "lo");
    char* hi = kv(tok[8], "hi");
    if (modes == nullptr || rate == nullptr || kind == nullptr || ts == nullptr || lo == nullptr || hi == nullptr ||
        !parseModes(modes, c.modeMask) || !parseFloat(rate, c.rate) || !(c.rate > 0.0f && c.rate <= 100.0f) ||
        !parseBool(ts, c.twoStage) || !parseVec4(lo, c.lo) || !parseVec4(hi, c.hi)) {
        return false;
    }
    if (std::strcmp(kind, "cont") == 0) {
        c.continuous = true;
    } else if (std::strcmp(kind, "disc") != 0) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (c.lo[i] > c.hi[i]) {
            return false;
        }
    }
    p.ncaps++;
    return true;
}

bool doParam(Policy& p, char** tok, int nt) {
    uint32_t id = 0U;
    if (nt != 4 || p.nparams >= MAX_PARAMS || !parseU32(tok[1], id) || id > 999U) {
        return false;
    }
    ParamRange& r = p.params[p.nparams];
    r.id = static_cast<uint16_t>(id);
    if (!parseFloat(tok[2], r.lo) || !parseFloat(tok[3], r.hi) || r.lo > r.hi || findParam(p, r.id) != nullptr) {
        return false;
    }
    p.nparams++;
    return true;
}

bool doLimit(Policy& p, char** tok, int nt, uint32_t& seen) {
    if (nt != 3) {
        return false;
    }
    for (int i = 0; i < N_LIMITS; i++) {
        if (std::strcmp(tok[1], LIMIT_DEFS[i].name) == 0) {
            const uint32_t bit = 1U << static_cast<unsigned>(i);
            float v = 0.0f;
            if ((seen & bit) != 0U || !parseFloat(tok[2], v)) {
                return false;
            }
            seen |= bit;
            std::memcpy(reinterpret_cast<char*>(&p.lim) + LIMIT_DEFS[i].offset, &v, sizeof(v));
            return true;
        }
    }
    return false;  // unknown limit name
}

}  // namespace

uint16_t cmdFromName(const char* name) {
    for (int i = 1; i < N_CMDS; i++) {
        if (std::strcmp(name, CMD_NAMES[i]) == 0) {
            return static_cast<uint16_t>(i);
        }
    }
    return 0U;
}

const char* cmdName(uint16_t cmd) {
    return (cmd < N_CMDS) ? CMD_NAMES[cmd] : "?";
}

int findIdentityByUser(const Policy& p, const char* user) {
    for (int i = 0; i < p.nids; i++) {
        if (std::strcmp(p.ids[i].user, user) == 0) {
            return i;
        }
    }
    return -1;
}

bool identityOwnsTag(const Policy& p, int ident, const char* tag) {
    if (ident < 0 || ident >= p.nids) {
        return false;
    }
    for (int t = 0; t < p.ids[ident].ntags; t++) {
        if (std::strncmp(p.ids[ident].tags[t], tag, NAME_LEN) == 0) {
            return true;
        }
    }
    return false;
}

const Capability* findCap(const Policy& p, const char* tag, uint16_t cmd) {
    for (int i = 0; i < p.ncaps; i++) {
        if (p.caps[i].cmd == cmd && std::strncmp(p.caps[i].tag, tag, NAME_LEN) == 0) {
            return &p.caps[i];
        }
    }
    return nullptr;
}

const ParamRange* findParam(const Policy& p, uint16_t id) {
    for (int i = 0; i < p.nparams; i++) {
        if (p.params[i].id == id) {
            return &p.params[i];
        }
    }
    return nullptr;
}

bool parsePolicy(const char* text, size_t len, Policy& out, char* err, size_t errLen) {
    std::memset(&out, 0, sizeof(out));
    if (text == nullptr || len == 0U || len > MAX_LINES * (MAX_LINE + 1U)) {
        setErr(err, errLen, 0U, "size");
        return false;
    }
    char line[MAX_LINE + 1U];
    size_t pos = 0U;
    size_t lineNo = 0U;
    bool header = false;
    bool haveVersion = false;
    bool ended = false;
    uint32_t limitsSeen = 0U;
    for (; lineNo < MAX_LINES && pos < len; lineNo++) {
        size_t n = 0U;
        while (pos < len && text[pos] != '\n') {
            if (n >= MAX_LINE) {
                setErr(err, errLen, lineNo + 1U, "line too long");
                return false;
            }
            const char c = text[pos];
            if (c < 0x20 || c > 0x7E) {
                setErr(err, errLen, lineNo + 1U, "non-printable");
                return false;
            }
            line[n++] = c;
            pos++;
        }
        if (pos >= len) {
            setErr(err, errLen, lineNo + 1U, "missing newline");
            return false;
        }
        pos++;  // consume '\n'
        line[n] = '\0';
        if (ended) {
            setErr(err, errLen, lineNo + 1U, "content after end");
            return false;
        }
        char* tok[MAX_TOK + 1];
        int nt = 0;
        char* save = nullptr;
        for (char* t = strtok_r(line, " ", &save); t != nullptr; t = strtok_r(nullptr, " ", &save)) {
            if (nt >= MAX_TOK) {
                setErr(err, errLen, lineNo + 1U, "too many tokens");
                return false;
            }
            tok[nt++] = t;
        }
        if (nt == 0) {
            setErr(err, errLen, lineNo + 1U, "empty line");
            return false;
        }
        bool ok = false;
        if (!header) {
            ok = (nt == 2 && std::strcmp(tok[0], "WARDEN-POLICY") == 0 && std::strcmp(tok[1], "1") == 0);
            header = ok;
        } else if (std::strcmp(tok[0], "version") == 0) {
            ok = (nt == 2 && !haveVersion && parseU32(tok[1], out.version) && out.version > 0U);
            haveVersion = ok;
        } else if (std::strcmp(tok[0], "identity") == 0) {
            ok = doIdentity(out, tok, nt);
        } else if (std::strcmp(tok[0], "cap") == 0) {
            ok = doCap(out, tok, nt);
        } else if (std::strcmp(tok[0], "param") == 0) {
            ok = doParam(out, tok, nt);
        } else if (std::strcmp(tok[0], "limit") == 0) {
            ok = doLimit(out, tok, nt, limitsSeen);
        } else if (std::strcmp(tok[0], "end") == 0) {
            ok = (nt == 1);
            ended = ok;
        }
        if (!ok) {
            setErr(err, errLen, lineNo + 1U, "invalid statement");
            return false;
        }
    }
    if (!ended || pos != len) {
        setErr(err, errLen, lineNo, "missing end or trailing data");
        return false;
    }
    if (!haveVersion || out.nids == 0 || limitsSeen != ((1U << static_cast<unsigned>(N_LIMITS)) - 1U)) {
        setErr(err, errLen, lineNo, "incomplete policy (version, identities or limits)");
        return false;
    }
    return true;
}

}  // namespace warden
