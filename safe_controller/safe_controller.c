/*
 * WARDEN safe controller (dissimilar). C99, no code shared with the F' application.
 * Sensors used: magnetometer, sun sensor, wheel speeds, battery temperature. The gyro is NOT used.
 *   - rate estimate from vector derivatives (least squares over mag and sun directions)
 *   - B-dot detumble on magnetorquers while the estimated rate is high
 *   - wheel rate damping at all times; sun acquisition of +Z added when B-dot is off and sunlit
 *   - cross-product momentum management on magnetorquers
 *   - load shedding: payload off; heater by simple thermostat at reduced power
 * Output goes to the guard (app.sock); the guard forwards it only in BOOT/SAFE/RECOVERY.
 * Requirement trace: REQ-SAFE-001..004. Usage: safe_controller --run RUN
 */
#include <warden/wire.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define DT 0.2f
#define IW 2.0e-5f
#define TAU_MAX 0.001f
#define M_MAX 0.2f
#define K_BDOT 1.0e5f
#define BDOT_ON 0.012f  /* rad/s: B-dot active above this estimated rate */
#define BDOT_OFF 0.006f
#define WN 0.05f
#define ZETA 0.9f
#define K_DESAT 0.005f
#define HEAT_ON 2.0f
#define HEAT_OFF 6.0f
#define HEAT_W 1.5f

static const float J[3] = {0.042f, 0.042f, 0.007f};
static unsigned int g_seq;

static void hdr(wd_hdr_t* h, uint8_t type, uint16_t len, uint32_t tick) {
    h->magic = WD_MAGIC;
    h->version = WD_VERSION;
    h->type = type;
    h->length = len;
    h->flags = 0U;
    h->seq = ++g_seq;
    h->tick = tick;
}

static int connect_hello(const char* path, uint8_t role) {
    struct sockaddr_un a;
    wd_hello_t hello;
    struct timeval tv;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0) {
        return -1;
    }
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, path, sizeof(a.sun_path) - 1U);
    if (connect(fd, (struct sockaddr*)&a, sizeof(a)) != 0) {
        (void)close(fd);
        return -1;
    }
    tv.tv_sec = 0;
    tv.tv_usec = 50000;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&hello, 0, sizeof(hello));
    hdr(&hello.h, WD_T_HELLO, (uint16_t)sizeof(hello), 0U);
    strncpy(hello.tag, "safe", WD_TAG_LEN - 1U);
    hello.role = role;
    if (send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) != (ssize_t)sizeof(hello)) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

static float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void cross(const float* a, const float* b, float* o) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
static float sat(float x, float m) { return x > m ? m : (x < -m ? -m : x); }

/* Accumulate (|v|^2 I - v v^T) and -v x vdot for one unit vector pair. */
static void accum(const float* v0, const float* v1, float A[3][3], float* b) {
    float v[3], vd[3], c[3];
    int i, j;
    for (i = 0; i < 3; i++) {
        v[i] = 0.5f * (v0[i] + v1[i]);
        vd[i] = (v1[i] - v0[i]) / DT;
    }
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            A[i][j] += (i == j ? dot(v, v) : 0.0f) - v[i] * v[j];
        }
    }
    cross(v, vd, c);
    for (i = 0; i < 3; i++) {
        b[i] -= c[i];
    }
}

static float det3(float m[3][3]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

/* Solve A w = b (Cramer). With a single vector A is singular: fall back to the perpendicular solution. */
static void solve(float A[3][3], const float* b, float* w) {
    float d = det3(A);
    int c, i, j;
    if (fabsf(d) < 1e-6f) {
        /* one vector: A = I - v v^T, b is perpendicular to v, so w_perp = b */
        for (i = 0; i < 3; i++) {
            w[i] = b[i];
        }
        return;
    }
    for (c = 0; c < 3; c++) {
        float m[3][3];
        for (i = 0; i < 3; i++) {
            for (j = 0; j < 3; j++) {
                m[i][j] = (j == c) ? b[i] : A[i][j];
            }
        }
        w[c] = det3(m) / d;
    }
}

static int send_act(int fd, uint16_t cmd, const float* a, uint32_t tick) {
    wd_act_req_t r;
    memset(&r, 0, sizeof(r));
    hdr(&r.h, WD_T_ACT_REQ, (uint16_t)sizeof(r), tick);
    r.cmd = cmd;
    strncpy(r.tag, "safe", WD_TAG_LEN - 1U);
    memcpy(r.args, a, sizeof(r.args));
    return send(fd, &r, sizeof(r), MSG_NOSIGNAL) == (ssize_t)sizeof(r) ? 0 : -1;
}

int main(int argc, char** argv) {
    char run[200] = {0}, p[300];
    int sfd = -1, gfd = -1, i, have = 0, bdot = 1, heat = 0, tries;
    float mprev[3] = {0}, sprev[3] = {0}, w[3] = {0}, wf[3] = {0};
    int sprev_ok = 0;
    uint8_t buf[WD_MAX_FRAME + 16];
    unsigned long ticks = 0;
    for (i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--run") == 0) {
            (void)snprintf(run, sizeof(run), "%s", argv[i + 1]);
        }
    }
    if (run[0] == '\0') {
        fprintf(stderr, "usage: safe_controller --run RUN\n");
        return 2;
    }
    for (tries = 0; tries < 400 && (sfd < 0 || gfd < 0); tries++) {
        if (sfd < 0) {
            (void)snprintf(p, sizeof(p), "%s/sim/sensors.sock", run);
            sfd = connect_hello(p, WD_R_SENSOR_SUB);
        }
        if (gfd < 0) {
            (void)snprintf(p, sizeof(p), "%s/guard/app.sock", run);
            gfd = connect_hello(p, WD_R_APP);
        }
        if (sfd < 0 || gfd < 0) {
            (void)usleep(50000);
        }
    }
    if (sfd < 0 || gfd < 0) {
        fprintf(stderr, "safe_controller: connect failed\n");
        return 1;
    }
    for (;;) {
        wd_sensor_t s;
        wd_hdr_t h;
        float mag[3], mu[3], su[3], tau[3] = {0}, m[3] = {0}, hw[3], a[4] = {0};
        float bn, wn;
        ssize_t n = recv(sfd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        /* drain replies (verdicts/status) from the guard; their content is not needed here */
        for (i = 0; i < 64; i++) {
            if (recv(gfd, p, sizeof(p), MSG_DONTWAIT) <= 0) {
                break;
            }
        }
        if ((size_t)n != sizeof(wd_sensor_t)) {
            continue;
        }
        memcpy(&h, buf, sizeof(h));
        if (h.magic != WD_MAGIC || h.type != WD_T_SENSOR || h.length != sizeof(wd_sensor_t)) {
            continue;
        }
        memcpy(&s, buf, sizeof(s));
        for (i = 0; i < 3; i++) {  /* aligned copies: never take pointers into the packed frame */
            mag[i] = s.mag[i];
        }
        bn = sqrtf(dot(mag, mag));
        if (!(bn > 1e-7f) || !isfinite(bn)) {
            continue;
        }
        for (i = 0; i < 3; i++) {
            mu[i] = mag[i] / bn;
            su[i] = s.sun[i];
        }
        if (have) {
            float A[3][3] = {{0}}, bb[3] = {0};
            accum(mprev, mu, A, bb);
            if (s.sun_valid && sprev_ok) {
                accum(sprev, su, A, bb);
            }
            solve(A, bb, w);
            for (i = 0; i < 3; i++) {
                wf[i] = 0.85f * wf[i] + 0.15f * w[i];  /* noise filter */
            }
        }
        wn = sqrtf(dot(wf, wf));
        if (bdot && wn < BDOT_OFF && have) {
            bdot = 0;
        } else if (!bdot && wn > BDOT_ON) {
            bdot = 1;
        }
        for (i = 0; i < 3; i++) {
            hw[i] = s.wheel_speed[i] * IW;
        }
        if (have && bdot) {
            for (i = 0; i < 3; i++) {
                m[i] = sat(-K_BDOT * (mag[i] - mprev[i] * bn) / DT, M_MAX);  /* mprev holds a unit vector */
            }
        } else {
            float c[3];
            cross(mag, hw, c);  /* desaturation: m = -k (b x h)/|b|^2 */
            for (i = 0; i < 3; i++) {
                m[i] = sat(-K_DESAT * c[i] / (bn * bn), M_MAX);
            }
        }
        if (have) {
            /* v2: wheel rate damping always (also during B-dot); the sun-pointing term only once B-dot is off.
             * v1 damped with wheels only after B-dot ended, which delayed sun re-acquisition after eclipse. */
            float e[3] = {0.0f, 0.0f, 0.0f};
            if (s.sun_valid && !bdot) {
                const float z[3] = {0.0f, 0.0f, 1.0f};
                cross(z, su, e);  /* rotation axis that brings +Z onto the sun */
                if (su[2] < 0.0f) {
                    float en = sqrtf(dot(e, e));
                    if (en < 1e-3f) {
                        e[0] = 1.0f;  /* anti-aligned: pick any axis */
                    } else {
                        for (i = 0; i < 3; i++) e[i] /= en;
                    }
                }
            }
            for (i = 0; i < 3; i++) {
                tau[i] = sat(J[i] * (WN * WN * e[i] - 2.0f * ZETA * WN * wf[i]), TAU_MAX);
            }
        }
        if (s.batt_temp < HEAT_ON) {
            heat = 1;
        } else if (s.batt_temp > HEAT_OFF) {
            heat = 0;
        }
        for (i = 0; i < 3; i++) {
            mprev[i] = mu[i];
            sprev[i] = su[i];
        }
        sprev_ok = s.sun_valid != 0U;
        have = 1;
        a[0] = tau[0]; a[1] = tau[1]; a[2] = tau[2];
        (void)send_act(gfd, WD_C_WHEEL_TORQUE, a, s.h.tick);
        a[0] = m[0]; a[1] = m[1]; a[2] = m[2];
        (void)send_act(gfd, WD_C_MTQ_DIPOLE, a, s.h.tick);
        a[0] = heat ? HEAT_W : 0.0f; a[1] = a[2] = 0.0f;
        (void)send_act(gfd, WD_C_HEATER_POWER, a, s.h.tick);
        a[0] = 0.0f;
        (void)send_act(gfd, WD_C_PAYLOAD_POWER, a, s.h.tick);
        {
            wd_end_tick_t e;
            memset(&e, 0, sizeof(e));
            hdr(&e.h, WD_T_END_TICK, (uint16_t)sizeof(e), s.h.tick);
            strncpy(e.tag, "safe", WD_TAG_LEN - 1U);
            if (send(gfd, &e, sizeof(e), MSG_NOSIGNAL) != (ssize_t)sizeof(e) && errno == EPIPE) {
                break;
            }
        }
        ticks++;
    }
    fprintf(stderr, "safe_controller: exit after %lu ticks\n", ticks);
    return 0;
}
