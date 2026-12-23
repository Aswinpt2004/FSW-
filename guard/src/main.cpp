// WARDEN guard process: thin I/O loop around warden::Engine.
// Usage: warden_guard --run <RUN> --var <VAR>
//   RUN/sim/{sensors,bus}.sock  (client)      RUN/guard/app.sock (server, identity from SO_PEERCRED)
//   VAR/keys/{ground.key,sign.pub}            VAR/store/{active,A,B}/policy/policy.{bin,sig}
//   VAR/guard/{state,audit.log,audit.head,metrics.json,recovery.req,recovery.done}
// All buffers are static; nothing is allocated after start-up.
#include <pwd.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/audit.hpp"
#include "core/auth.hpp"
#include "core/engine.hpp"
#include "core/policy.hpp"
#include "core/wire.hpp"

using namespace warden;

namespace {

constexpr int MAX_CONN = 12;
constexpr int MAX_FRAMES_PER_CONN = 256;   // per tick; the rest stays queued (back-pressure on the sender)
constexpr double TICK_DEADLINE_S = 0.040;
constexpr int LAT_BINS = 1000;             // 10 us bins up to 10 ms
constexpr int MAX_UID = MAX_IDENT;

volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

char g_run[200];
char g_var[200];
char g_path[512];

const char* pathOf(const char* base, const char* rel) {
    (void)std::snprintf(g_path, sizeof(g_path), "%s/%s", base, rel);
    return g_path;
}

double now() {
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + 1e-9 * static_cast<double>(ts.tv_nsec);
}

size_t readFile(const char* p, uint8_t* buf, size_t cap) {
    const int fd = ::open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return 0U;
    }
    size_t n = 0U;
    for (int i = 0; i < 64 && n < cap; i++) {
        const ssize_t r = ::read(fd, buf + n, cap - n);
        if (r <= 0) {
            break;
        }
        n += static_cast<size_t>(r);
    }
    (void)::close(fd);
    return n;
}

bool writeAtomic(const char* p, const char* data, size_t len) {
    char tmp[560];
    (void)std::snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    const int fd = ::open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    const bool ok = ::write(fd, data, len) == static_cast<ssize_t>(len);
    (void)::close(fd);
    return ok && ::rename(tmp, p) == 0;
}

int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

//! Strict "<key> <unsigned>" reader: finds `key` followed by a space at a word start in `s` and parses the
//! decimal value with strtoul (conversion errors and overflow are reported, unlike sscanf).
bool readUField(const char* s, const char* key, unsigned& out) {
    const size_t kl = std::strlen(key);
    for (const char* p = s; *p != '\0'; p++) {
        if ((p == s || p[-1] == ' ' || p[-1] == '\n') && std::strncmp(p, key, kl) == 0 && p[kl] == ' ') {
            const char* v = p + kl + 1;
            if (*v < '0' || *v > '9') {
                return false;
            }
            char* end = nullptr;
            errno = 0;
            const unsigned long x = std::strtoul(v, &end, 10);
            if (errno != 0 || x > 0xFFFFFFFFUL || (*end != '\0' && *end != ' ' && *end != '\n')) {
                return false;
            }
            out = static_cast<unsigned>(x);
            return true;
        }
    }
    return false;
}

bool parseHex(const char* s, uint8_t* out, size_t n) {
    for (size_t i = 0U; i < n; i++) {
        const int hi = hexval(s[2U * i]);
        const int lo = hexval(s[2U * i + 1U]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

// ---------------------------------------------------------------- persistent guard state
struct Persist {
    uint32_t counter;
    uint32_t clean;
    uint32_t policyVersion;
    uint32_t restores;
    bool existed;
};
Persist g_state;

void loadState() {
    std::memset(&g_state, 0, sizeof(g_state));
    char buf[256];
    const size_t n = readFile(pathOf(g_var, "guard/state"), reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1U);
    if (n == 0U) {
        g_state.clean = 1U;
        return;
    }
    buf[n] = '\0';
    g_state.existed = true;
    unsigned c = 0, cl = 0, pv = 0, rs = 0;
    if (readUField(buf, "counter", c) && readUField(buf, "clean", cl) && readUField(buf, "policy", pv) &&
        readUField(buf, "restores", rs)) {
        g_state.counter = c;
        g_state.clean = cl;
        g_state.policyVersion = pv;
        g_state.restores = rs;
    } else {
        // unreadable anti-rollback state: boot as after an unclean shutdown (SAFE until the ground
        // re-authorises); the directive counter restarts at 0 (see README limitations)
        g_state.clean = 0U;
    }
}

void saveState() {
    char buf[160];
    const int n = std::snprintf(buf, sizeof(buf), "counter %u clean %u policy %u restores %u\n",
                                static_cast<unsigned>(g_state.counter), static_cast<unsigned>(g_state.clean),
                                static_cast<unsigned>(g_state.policyVersion), static_cast<unsigned>(g_state.restores));
    (void)writeAtomic(pathOf(g_var, "guard/state"), buf, static_cast<size_t>(n));
}

// ---------------------------------------------------------------- audit sink
class FileAudit : public AuditSink {
  public:
    int fd = -1;
    AuditChain chain;
    uint32_t writeErrors = 0U;
    void open() {
        uint8_t hb[128];
        const size_t n = readFile(pathOf(g_var, "guard/audit.head"), hb, sizeof(hb) - 1U);
        if (n > 0U) {
            hb[n] = 0U;
            // "<seq> <64 hex>"
            const char* t = reinterpret_cast<const char*>(hb);
            char* end = nullptr;
            errno = 0;
            const unsigned long seq = std::strtoul(t, &end, 10);
            if (end != t && errno == 0 && seq <= 0xFFFFFFFFUL && *end == ' ' && std::strlen(end + 1) >= 64U) {
                uint8_t h[32];
                char hex[65];
                std::memcpy(hex, end + 1, 64U);
                hex[64] = '\0';
                if (parseHex(hex, h, 32U)) {
                    chain.resume(static_cast<uint32_t>(seq), h);
                }
            }
        }
        fd = ::open(pathOf(g_var, "guard/audit.log"), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    }
    void record(uint32_t tick, const char* ident, uint16_t cmd, Verdict v, uint16_t rule, const float* args,
                const char* detail) override {
        char line[AUDIT_LINE_MAX];
        const size_t n = chain.next(tick, ident, cmd, v, rule, args, detail, line, sizeof(line));
        if (n == 0U || fd < 0) {
            return;
        }
        if (::write(fd, line, n) != static_cast<ssize_t>(n)) {
            writeErrors++;
        }
        dirty = true;
    }
    void flushHead() {
        if (!dirty) {
            return;
        }
        char hex[65];
        toHex(chain.head(), 32U, hex);
        char buf[96];
        const int n = std::snprintf(buf, sizeof(buf), "%u %s\n", static_cast<unsigned>(chain.seq()), hex);
        (void)writeAtomic(pathOf(g_var, "guard/audit.head"), buf, static_cast<size_t>(n));
        dirty = false;
    }

  private:
    bool dirty = false;
};

FileAudit g_audit;
Engine g_engine;
Policy g_policy;
uint8_t g_key[KEY_LEN];
uint8_t g_policyBuf[16384];
uint8_t g_sig[128];

bool loadPolicy(char* why, size_t whyLen) {
    uint8_t pub[64];
    if (readFile(pathOf(g_var, "keys/sign.pub"), pub, sizeof(pub)) != 32U) {
        (void)std::snprintf(why, whyLen, "sign.pub missing");
        return false;
    }
    char active[8] = {0};
    (void)readFile(pathOf(g_var, "store/active"), reinterpret_cast<uint8_t*>(active), 2U);
    if (active[0] != 'A' && active[0] != 'B') {
        (void)std::snprintf(why, whyLen, "store/active invalid");
        return false;
    }
    char rel[64];
    (void)std::snprintf(rel, sizeof(rel), "store/%c/policy/policy.bin", active[0]);
    const size_t n = readFile(pathOf(g_var, rel), g_policyBuf, sizeof(g_policyBuf));
    (void)std::snprintf(rel, sizeof(rel), "store/%c/policy/policy.sig", active[0]);
    const size_t ns = readFile(pathOf(g_var, rel), g_sig, sizeof(g_sig));
    if (n == 0U || n >= sizeof(g_policyBuf) || ns != 64U) {
        (void)std::snprintf(why, whyLen, "policy or signature missing");
        return false;
    }
    if (!verifySignature(pub, g_policyBuf, n, g_sig)) {
        (void)std::snprintf(why, whyLen, "policy signature invalid");
        return false;
    }
    char err[96];
    if (!parsePolicy(reinterpret_cast<const char*>(g_policyBuf), n, g_policy, err, sizeof(err))) {
        (void)std::snprintf(why, whyLen, "policy rejected: %s", err);
        return false;
    }
    if (g_policy.version < g_state.policyVersion) {
        (void)std::snprintf(why, whyLen, "policy rollback %u < %u", static_cast<unsigned>(g_policy.version),
                            static_cast<unsigned>(g_state.policyVersion));
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- sockets
struct Conn {
    int fd;
    int ident;
    bool hello;
};
Conn g_conns[MAX_CONN];
int g_listen = -1;
int g_sensor = -1;
int g_bus = -1;
uint32_t g_seq = 0U;
int g_uidOf[MAX_UID];  // policy identity index -> uid

void hdr(wd_hdr_t& h, uint8_t type, size_t len, uint32_t tick) {
    h.magic = WD_MAGIC;
    h.version = WD_VERSION;
    h.type = type;
    h.length = static_cast<uint16_t>(len);
    h.flags = 0U;
    h.seq = ++g_seq;
    h.tick = tick;
}

int connectHello(const char* path, uint8_t role) {
    const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un a;
    std::memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    (void)std::strncpy(a.sun_path, path, sizeof(a.sun_path) - 1U);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) != 0) {
        (void)::close(fd);
        return -1;
    }
    struct timeval tv = {0, 50000};
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    wd_hello_t h;
    std::memset(&h, 0, sizeof(h));
    hdr(h.h, WD_T_HELLO, sizeof(h), 0U);
    (void)std::strncpy(h.tag, "guard", WD_TAG_LEN - 1U);
    h.role = role;
    if (::send(fd, &h, sizeof(h), MSG_NOSIGNAL) != static_cast<ssize_t>(sizeof(h))) {
        (void)::close(fd);
        return -1;
    }
    return fd;
}

int listenApp() {
    const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        return -1;
    }
    const char* p = pathOf(g_run, "guard/app.sock");
    (void)::unlink(p);
    struct sockaddr_un a;
    std::memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    (void)std::strncpy(a.sun_path, p, sizeof(a.sun_path) - 1U);
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) != 0 || ::listen(fd, 16) != 0) {
        (void)::close(fd);
        return -1;
    }
    (void)::chmod(p, 0666);  // access is controlled by the directory (group w_apps) and by SO_PEERCRED
    return fd;
}

void acceptAll() {
    for (int k = 0; k < 16; k++) {
        const int fd = ::accept4(g_listen, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) {
            return;
        }
        struct ucred cr;
        socklen_t cl = sizeof(cr);
        int ident = -1;
        if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &cl) == 0) {
            for (int i = 0; i < MAX_UID; i++) {  // unused entries are -1
                if (g_uidOf[i] >= 0 && static_cast<uid_t>(g_uidOf[i]) == cr.uid) {
                    ident = i;
                }
            }
        }
        int slot = -1;
        for (int i = 0; i < MAX_CONN; i++) {
            if (g_conns[i].fd < 0) {
                slot = i;
                break;
            }
        }
        if (ident < 0 || slot < 0) {
            const float a[4] = {static_cast<float>(cr.uid), 0.0f, 0.0f, 0.0f};
            g_audit.record(g_engine.tick(), "?", 0, Verdict::REJECT, R_ID_001, a,
                           slot < 0 ? "connection table full" : "unknown peer uid");
            (void)::close(fd);
            continue;
        }
        g_conns[slot].fd = fd;
        g_conns[slot].ident = ident;
        g_conns[slot].hello = false;
        g_engine.onConnect(ident);
    }
}

void dropConn(int i) {
    (void)::close(g_conns[i].fd);
    g_conns[i].fd = -1;
    bool other = false;
    for (int k = 0; k < MAX_CONN; k++) {
        other = other || (g_conns[k].fd >= 0 && g_conns[k].ident == g_conns[i].ident);
    }
    if (!other) {
        g_engine.onDisconnect(g_conns[i].ident);
    }
}

// ---------------------------------------------------------------- metrics
uint32_t g_latReq[LAT_BINS + 1];
uint32_t g_latTick[LAT_BINS + 1];
double g_latReqMax = 0.0;
double g_latTickMax = 0.0;
uint32_t g_ticks = 0U;
uint32_t g_deadlineMiss = 0U;
uint32_t g_requests = 0U;
char g_mbuf[8192];

void latAdd(uint32_t* h, double& mx, double s) {
    int b = static_cast<int>(s * 1e5);
    if (b < 0) b = 0;
    if (b > LAT_BINS) b = LAT_BINS;
    h[b]++;
    if (s > mx) mx = s;
}

double latPct(const uint32_t* h, double p) {
    uint32_t tot = 0U;
    for (int i = 0; i <= LAT_BINS; i++) tot += h[i];
    if (tot == 0U) return 0.0;
    const double want = p * static_cast<double>(tot);
    uint32_t acc = 0U;
    for (int i = 0; i <= LAT_BINS; i++) {
        acc += h[i];
        if (static_cast<double>(acc) >= want) return (static_cast<double>(i) + 1.0) * 1e-5;
    }
    return static_cast<double>(LAT_BINS) * 1e-5;
}

void writeMetrics() {
    const Metrics& m = g_engine.metrics();
    int n = std::snprintf(g_mbuf, sizeof(g_mbuf),
        "{\"ticks\":%u,\"requests\":%u,\"deadline_miss\":%u,\"mode\":\"%s\",\"violations\":%u,"
        "\"interventions\":%u,\"mode_changes\":%u,\"first_escalation_tick\":%d,\"first_non_allow_tick\":%d,"
        "\"first_safe_tick\":%d,\"gyro_fault\":%s,"
        "\"verdicts\":{\"ALLOW\":%u,\"CLAMP\":%u,\"REJECT\":%u,\"ESCALATE\":%u,\"ARMED\":%u,\"EXECUTED\":%u},"
        "\"latency_req_ms\":{\"p50\":%.4f,\"p99\":%.4f,\"max\":%.4f},"
        "\"latency_tick_ms\":{\"p50\":%.4f,\"p99\":%.4f,\"max\":%.4f},\"audit_seq\":%u,\"by_rule\":{",
        static_cast<unsigned>(g_ticks), static_cast<unsigned>(g_requests), static_cast<unsigned>(g_deadlineMiss),
        modeName(g_engine.mode()), static_cast<unsigned>(m.violations), static_cast<unsigned>(m.interventions),
        static_cast<unsigned>(m.modeChanges), static_cast<int>(m.firstEscalationTick),
        static_cast<int>(m.firstNonAllowTick), static_cast<int>(m.firstSafeTick), g_engine.gyroFault() ? "true" : "false",
        static_cast<unsigned>(m.verdicts[0]), static_cast<unsigned>(m.verdicts[1]), static_cast<unsigned>(m.verdicts[2]),
        static_cast<unsigned>(m.verdicts[3]), static_cast<unsigned>(m.verdicts[4]), static_cast<unsigned>(m.verdicts[5]),
        1e3 * latPct(g_latReq, 0.5), 1e3 * latPct(g_latReq, 0.99), 1e3 * g_latReqMax,
        1e3 * latPct(g_latTick, 0.5), 1e3 * latPct(g_latTick, 0.99), 1e3 * g_latTickMax,
        static_cast<unsigned>(g_audit.chain.seq()));
    for (int i = 0; i < m.nRules && n > 0 && static_cast<size_t>(n) < sizeof(g_mbuf) - 64U; i++) {
        n += std::snprintf(g_mbuf + n, sizeof(g_mbuf) - static_cast<size_t>(n), "%s\"%u\":%u", i ? "," : "",
                           static_cast<unsigned>(m.byRule[i].rule), static_cast<unsigned>(m.byRule[i].count));
    }
    if (n > 0 && static_cast<size_t>(n) < sizeof(g_mbuf) - 4U) {
        n += std::snprintf(g_mbuf + n, sizeof(g_mbuf) - static_cast<size_t>(n), "}}\n");
        (void)writeAtomic(pathOf(g_var, "guard/metrics.json"), g_mbuf, static_cast<size_t>(n));
    }
}

// ---------------------------------------------------------------- frame handling
uint8_t g_buf[WD_MAX_FRAME + 16];
uint32_t g_lateLog = 0U;

void sendVerdict(int fd, const wd_act_req_t& r, const Decision& d, uint32_t tick) {
    wd_verdict_t v;
    std::memset(&v, 0, sizeof(v));
    hdr(v.h, WD_T_VERDICT, sizeof(v), tick);
    v.ref = r.ref;
    v.cmd = r.cmd;
    v.rule = d.rule;
    v.verdict = static_cast<uint8_t>(d.v);
    v.mode = static_cast<uint8_t>(g_engine.mode());
    v.nonce = d.nonce;
    std::memcpy(v.applied, d.applied, sizeof(v.applied));
    (void)::send(fd, &v, sizeof(v), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void handleFrame(int ci, const uint8_t* buf, size_t n) {
    Conn& c = g_conns[ci];
    wd_hdr_t h;
    if (parseHeader(buf, n, h) != ParseResult::OK) {
        g_engine.onMalformed(c.ident);
        return;
    }
    switch (h.type) {
        case WD_T_HELLO: {
            wd_hello_t hello;
            if (parseHello(buf, n, hello) != ParseResult::OK || c.hello) {
                g_engine.onMalformed(c.ident);
            }
            c.hello = true;
            return;
        }
        case WD_T_ACT_REQ: {
            wd_act_req_t r;
            if (parseActReq(buf, n, r) != ParseResult::OK) {
                g_engine.onMalformed(c.ident);
                return;
            }
            const double t0 = now();
            const Decision d = g_engine.onRequest(c.ident, r);
            latAdd(g_latReq, g_latReqMax, now() - t0);
            g_requests++;
            if (d.v != Verdict::ALLOW) {
                sendVerdict(c.fd, r, d, g_engine.tick());
            }
            return;
        }
        case WD_T_END_TICK: {
            wd_end_tick_t e;
            if (parseEndTick(buf, n, e) != ParseResult::OK) {
                g_engine.onMalformed(c.ident);
                return;
            }
            if (e.h.tick != g_engine.tick() && g_lateLog++ < 20U) {
                std::fprintf(stderr, "END_TICK from identity %d for tick %u during tick %u\n", c.ident,
                             static_cast<unsigned>(e.h.tick), static_cast<unsigned>(g_engine.tick()));
            }
            g_engine.onHeartbeat(c.ident, e.h.tick);
            return;
        }
        case WD_T_DIRECTIVE: {
            wd_directive_t d;
            if (parseDirective(buf, n, d) != ParseResult::OK) {
                g_engine.onMalformed(c.ident);
                return;
            }
            const Policy* p = g_engine.policy();
            if (p == nullptr || !p->ids[c.ident].critical) {
                g_engine.onMalformed(c.ident);  // only the command-handling application relays directives
                return;
            }
            const uint32_t before = g_engine.lastCounter();
            const Decision dec = g_engine.onDirective(c.ident, d);
            wd_act_req_t pseudo;
            std::memset(&pseudo, 0, sizeof(pseudo));
            pseudo.ref = d.counter;
            sendVerdict(c.fd, pseudo, dec, g_engine.tick());
            if (g_engine.lastCounter() != before) {
                g_state.counter = g_engine.lastCounter();
                saveState();
            }
            return;
        }
        default:
            g_engine.onMalformed(c.ident);
            return;
    }
}

void readConn(int ci) {
    for (int k = 0; k < MAX_FRAMES_PER_CONN; k++) {
        const ssize_t n = ::recv(g_conns[ci].fd, g_buf, sizeof(g_buf), MSG_DONTWAIT);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                dropConn(ci);
            }
            return;
        }
        if (n == 0) {
            dropConn(ci);
            return;
        }
        handleFrame(ci, g_buf, static_cast<size_t>(n));
    }
}

bool anyWaiting() {
    for (int i = 0; i < MAX_IDENT; i++) {
        if (g_engine.waitingFor(i)) {
            return true;
        }
    }
    return false;
}

void sendBus(const Output& out, uint32_t tick) {
    for (int i = 0; i < out.n; i++) {
        wd_act_req_t r;
        std::memset(&r, 0, sizeof(r));
        hdr(r.h, WD_T_ACT_REQ, sizeof(r), tick);
        r.cmd = out.cmds[i].cmd;
        (void)std::strncpy(r.tag, "guard", WD_TAG_LEN - 1U);
        std::memcpy(r.args, out.cmds[i].args, sizeof(r.args));
        (void)::send(g_bus, &r, sizeof(r), MSG_NOSIGNAL);
    }
    wd_end_tick_t e;
    std::memset(&e, 0, sizeof(e));
    hdr(e.h, WD_T_END_TICK, sizeof(e), tick);
    (void)std::strncpy(e.tag, "guard", WD_TAG_LEN - 1U);
    (void)::send(g_bus, &e, sizeof(e), MSG_NOSIGNAL);
}

void sendStatus(uint32_t tick) {
    wd_status_t st;
    std::memset(&st, 0, sizeof(st));
    hdr(st.h, WD_T_STATUS, sizeof(st), tick);
    g_engine.fillStatus(st, g_audit.chain.seq(), g_audit.chain.head());
    for (int i = 0; i < MAX_CONN; i++) {
        if (g_conns[i].fd >= 0) {
            (void)::send(g_conns[i].fd, &st, sizeof(st), MSG_NOSIGNAL | MSG_DONTWAIT);
        }
    }
}

// ---------------------------------------------------------------- recovery broker
int g_reqPending = 0;

void pollRecovery() {
    // restore counter written by warden_recovery (group-readable by w_guard); checked before the broker
    // reply so that a restore the ground asked for is not mistaken for an unexpected one
    char b[64] = {0};
    const size_t n = readFile(pathOf(g_var, "recovery/status"), reinterpret_cast<uint8_t*>(b), sizeof(b) - 1U);
    unsigned restores = 0;
    if (n > 0U && readUField(b, "restores", restores) && restores != g_state.restores) {
        if (restores > g_state.restores && g_reqPending != 1) {
            g_engine.onUnexpectedRestore();
        }
        g_state.restores = restores;
        saveState();
    }
    const int want = g_engine.recoveryRequest();
    if (want != 0 && g_reqPending == 0) {
        const char* s = want == 1 ? "restore\n" : "promote\n";
        if (writeAtomic(pathOf(g_var, "guard/recovery.req"), s, std::strlen(s))) {
            g_reqPending = want;
        }
    }
    if (g_reqPending != 0) {
        char d[64] = {0};
        const size_t m = readFile(pathOf(g_var, "guard/recovery.done"), reinterpret_cast<uint8_t*>(d), sizeof(d) - 1U);
        if (m > 0U) {
            // "<what> <rc>": anything but an exact rc of 0 counts as failure
            unsigned rc = 1U;
            const char* sp = std::strchr(d, ' ');
            if (sp != nullptr) {
                char* end = nullptr;
                errno = 0;
                const unsigned long v = std::strtoul(sp + 1, &end, 10);
                if (end != sp + 1 && errno == 0 && (*end == '\0' || *end == '\n')) {
                    rc = v == 0UL ? 0U : 1U;
                }
            }
            (void)::unlink(pathOf(g_var, "guard/recovery.done"));
            g_engine.recoveryDone(g_reqPending, rc == 0U);
            g_reqPending = 0;
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--run") == 0) {
            (void)std::snprintf(g_run, sizeof(g_run), "%s", argv[i + 1]);
        } else if (std::strcmp(argv[i], "--var") == 0) {
            (void)std::snprintf(g_var, sizeof(g_var), "%s", argv[i + 1]);
        }
    }
    if (g_run[0] == '\0' || g_var[0] == '\0') {
        std::fprintf(stderr, "usage: warden_guard --run RUN --var VAR\n");
        return 2;
    }
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onSignal;
    (void)sigaction(SIGTERM, &sa, nullptr);
    (void)sigaction(SIGINT, &sa, nullptr);
    (void)signal(SIGPIPE, SIG_IGN);
    for (int i = 0; i < MAX_CONN; i++) {
        g_conns[i].fd = -1;
    }
    if (!authInit()) {
        std::fprintf(stderr, "libsodium init failed\n");
        return 1;
    }
    char keyhex[80] = {0};
    if (readFile(pathOf(g_var, "keys/ground.key"), reinterpret_cast<uint8_t*>(keyhex), 64U) != 64U ||
        !parseHex(keyhex, g_key, KEY_LEN)) {
        std::fprintf(stderr, "ground key missing\n");
        return 1;
    }
    loadState();
    g_audit.open();
    char why[128] = {0};
    const bool polOk = loadPolicy(why, sizeof(why));
    for (int i = 0; i < MAX_UID; i++) {
        g_uidOf[i] = -1;
        if (polOk && i < g_policy.nids) {
            const struct passwd* pw = getpwnam(g_policy.ids[i].user);
            if (pw != nullptr) {
                g_uidOf[i] = static_cast<int>(pw->pw_uid);
            }
        }
    }
    if (!polOk) {
        // REQ-POL-006: the only identity trusted without a policy is the compiled-in safe controller
        const struct passwd* pw = getpwnam(FALLBACK_SAFE_USER);
        if (pw != nullptr) {
            g_uidOf[FALLBACK_SAFE_IDENT] = static_cast<int>(pw->pw_uid);
        }
    }
    BootInfo bi;
    bi.policyValid = polOk;
    bi.unclean = g_state.existed && g_state.clean == 0U;
    bi.restoredAtBoot = false;
    bi.lastCounter = g_state.counter;
    g_engine.init(polOk ? &g_policy : nullptr, bi, &g_audit, g_key);
    if (!polOk) {
        g_audit.record(0, "guard", 0, Verdict::ESCALATE, R_POL_001, nullptr, why);
        std::fprintf(stderr, "policy: %s\n", why);
    } else if (g_policy.version > g_state.policyVersion) {
        g_state.policyVersion = g_policy.version;
    }
    g_state.clean = 0U;
    saveState();
    g_audit.flushHead();

    g_listen = listenApp();
    for (int t = 0; t < 200 && (g_sensor < 0 || g_bus < 0); t++) {
        if (g_sensor < 0) g_sensor = connectHello(pathOf(g_run, "sim/sensors.sock"), WD_R_SENSOR_SUB);
        if (g_bus < 0) g_bus = connectHello(pathOf(g_run, "sim/bus.sock"), WD_R_BUS_CLIENT);
        if (g_sensor < 0 || g_bus < 0) (void)usleep(50000);
    }
    if (g_listen < 0 || g_sensor < 0 || g_bus < 0) {
        std::fprintf(stderr, "socket setup failed (listen=%d sensor=%d bus=%d)\n", g_listen, g_sensor, g_bus);
        return 1;
    }
    std::fprintf(stderr, "guard up: policy %s, mode %s\n", polOk ? "ok" : why, modeName(g_engine.mode()));

    Output out;
    while (g_stop == 0) {
        // 1. wait for SENSOR(k); accept connections meanwhile
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(g_sensor, &rs);
        FD_SET(g_listen, &rs);
        struct timeval tv = {0, 200000};
        const int maxfd = g_sensor > g_listen ? g_sensor : g_listen;
        if (::select(maxfd + 1, &rs, nullptr, nullptr, &tv) < 0) {
            continue;
        }
        if (FD_ISSET(g_listen, &rs)) {
            acceptAll();
        }
        if (!FD_ISSET(g_sensor, &rs)) {
            continue;
        }
        const ssize_t sn = ::recv(g_sensor, g_buf, sizeof(g_buf), 0);
        if (sn <= 0) {
            break;  // simulator finished
        }
        wd_hdr_t sh;
        if (parseHeader(g_buf, static_cast<size_t>(sn), sh) != ParseResult::OK) {
            continue;
        }
        if (sh.type == WD_T_UPLINK) {
            continue;  // uplink goes to the command-handling application, not to the guard
        }
        wd_sensor_t s;
        if (parseSensor(g_buf, static_cast<size_t>(sn), s) != ParseResult::OK) {
            continue;
        }
        const double tStart = now();
        g_engine.beginTick(s);
        // 2. collect application frames until every live application ended the tick, or the deadline
        double tReady = tStart;
        for (int guardIter = 0; guardIter < 10000; guardIter++) {
            acceptAll();
            fd_set as;
            FD_ZERO(&as);
            int mx = g_listen;
            FD_SET(g_listen, &as);
            for (int i = 0; i < MAX_CONN; i++) {
                if (g_conns[i].fd >= 0) {
                    FD_SET(g_conns[i].fd, &as);
                    mx = g_conns[i].fd > mx ? g_conns[i].fd : mx;
                }
            }
            for (int i = 0; i < MAX_CONN; i++) {
                if (g_conns[i].fd >= 0) {
                    readConn(i);
                }
            }
            tReady = now();
            if (!anyWaiting()) {
                break;
            }
            const double rem = TICK_DEADLINE_S - (tReady - tStart);
            if (rem <= 0.0) {
                g_deadlineMiss++;
                if (g_deadlineMiss <= 20U) {
                    for (int i = 0; i < MAX_IDENT; i++) {
                        if (g_engine.waitingFor(i)) {
                            std::fprintf(stderr, "tick %u: deadline, waiting for identity %d\n",
                                         static_cast<unsigned>(s.h.tick), i);
                        }
                    }
                }
                break;
            }
            struct timeval wt = {0, static_cast<suseconds_t>(rem * 1e6)};
            (void)::select(mx + 1, &as, nullptr, nullptr, &wt);
        }
        // 3. decide outputs, drive the bus, publish status
        g_engine.endTick(out);
        sendBus(out, s.h.tick);
        latAdd(g_latTick, g_latTickMax, now() - tReady);
        sendStatus(s.h.tick);
        g_ticks++;
        if (s.h.tick % 5U == 0U) {
            pollRecovery();
            g_audit.flushHead();
        }
        if (s.h.tick % 25U == 0U) {
            writeMetrics();
        }
    }
    g_engine.shutdownClean();
    g_audit.flushHead();
    writeMetrics();
    g_state.clean = 1U;
    saveState();
    return 0;
}
