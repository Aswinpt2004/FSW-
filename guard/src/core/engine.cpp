// WARDEN decision engine. Requirement trace in docs/requirements.md (REQ-ID, REQ-CAP, REQ-2S, REQ-INV,
// REQ-MODE, REQ-HB, REQ-DIR, REQ-REC). No heap, no recursion, all loops bounded by compile-time limits.
#include "engine.hpp"

#include "wire.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace warden {

static_assert(Output::MAX >= 6, "endTick emits at most 6 bus commands per tick");

namespace {

constexpr uint32_t SUMMARY_TICKS = 25U;      // periodic ALLOW summary (5 s)
constexpr uint32_t RELOG_TICKS = 25U;        // repeated identical non-counted outcome re-logged at most every 5 s
constexpr uint32_t BOOT_TIMEOUT_TICKS = 300U;
constexpr float EXEC_MAX_RATE = 0.02f;       // rad/s, execute-time re-validation for hazardous commands
constexpr float DAMP_TOL = 0.05f;            // cos tolerance for INV-001
constexpr float EMA_A = 0.8f;
constexpr int RANGE_PERSIST = 2;
constexpr float PAYLOAD_SHED_S = 60.0f;      // v2 INV-005: payload draw budgeted until the guard can shed it
constexpr float RANGE_REL_TOL = 1.0e-5f;     // v2 REQ-CAP-004: float rounding at a policy bound is not a clamp

float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float norm3(const float* a) { return std::sqrt(dot3(a, a)); }
void cross3(const float* a, const float* b, float* o) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
uint8_t modeBit(Mode m) { return static_cast<uint8_t>(1U << static_cast<unsigned>(m)); }

//! |perp. component of mean gyro| vs. -(v x vdot)/|v|^2 for a vector fixed in inertial space (approximately).
float vectorResidual(const float* v0, const float* v1, const float* gmean, float span) {
    const float mid[3] = {0.5f * (v0[0] + v1[0]), 0.5f * (v0[1] + v1[1]), 0.5f * (v0[2] + v1[2])};
    const float n2 = dot3(mid, mid);
    if (!(n2 > 0.0f)) {
        return 0.0f;
    }
    const float vd[3] = {(v1[0] - v0[0]) / span, (v1[1] - v0[1]) / span, (v1[2] - v0[2]) / span};
    float est[3];
    cross3(mid, vd, est);
    for (int i = 0; i < 3; i++) {
        est[i] = -est[i] / n2;
    }
    const float along = dot3(gmean, mid) / n2;
    float r[3];
    for (int i = 0; i < 3; i++) {
        r[i] = (gmean[i] - along * mid[i]) - est[i];
    }
    return norm3(r);
}

}  // namespace

Engine::Engine() { std::memset(static_cast<void*>(this), 0, sizeof(*this)); }

void Engine::init(const Policy* policy, const BootInfo& boot, AuditSink* sink, const uint8_t groundKey[KEY_LEN]) {
    std::memset(static_cast<void*>(this), 0, sizeof(*this));
    m_audit = sink;
    std::memcpy(m_key, groundKey, KEY_LEN);
    m_lastCounter = boot.lastCounter;
    m_metrics.firstEscalationTick = -1;
    m_metrics.firstNonAllowTick = -1;
    m_metrics.firstSafeTick = -1;
    m_safeIdent = -1;
    m_mode = Mode::BOOT;
    if (policy == nullptr || !boot.policyValid) {
        m_policyValid = false;
        m_safeIdent = FALLBACK_SAFE_IDENT;  // its decisions are not interventions
        toSafe(R_POL_001, "policy invalid: default deny except compiled-in safe controller");
        return;
    }
    m_policy = *policy;
    m_policyValid = true;
    for (int i = 0; i < m_policy.nids; i++) {
        if (identityOwnsTag(m_policy, i, "safe")) {
            m_safeIdent = i;
        }
    }
    for (int c = 0; c < m_policy.ncaps; c++) {
        m_tokens[c] = m_policy.caps[c].rate > 1.0f ? m_policy.caps[c].rate : 1.0f;
    }
    audit(-1, 0, Verdict::ALLOW, R_NONE, nullptr, "guard start");
    if (boot.unclean) {
        toSafe(R_GRD_001, "guard restarted after unclean shutdown");
    } else if (boot.restoredAtBoot) {
        toSafe(R_REC_001, "persistent state was restored before boot");
    }
}

// ------------------------------------------------------------------ helpers

void Engine::audit(int ident, uint16_t cmd, Verdict v, uint16_t rule, const float* args, const char* detail) {
    if (m_audit == nullptr) {
        return;
    }
    const char* name = "guard";
    if (ident >= 0 && m_policyValid && ident < m_policy.nids) {
        name = m_policy.ids[ident].name;
    } else if (!m_policyValid && ident == FALLBACK_SAFE_IDENT) {
        name = "safe-fallback";
    } else if (ident == -2) {
        name = "ground";
    }
    m_audit->record(m_tick, name, cmd, v, rule, args, detail);
}

void Engine::countRule(uint16_t rule) {
    for (int i = 0; i < m_metrics.nRules; i++) {
        if (m_metrics.byRule[i].rule == rule) {
            m_metrics.byRule[i].count++;
            return;
        }
    }
    if (m_metrics.nRules < Metrics::MAX_RULES) {
        m_metrics.byRule[m_metrics.nRules].rule = rule;
        m_metrics.byRule[m_metrics.nRules].count = 1U;
        m_metrics.nRules++;
    }
}

void Engine::setMode(Mode m, uint16_t rule, const char* why) {
    if (m == m_mode) {
        return;
    }
    char d[96];
    (void)std::snprintf(d, sizeof(d), "mode %s->%s: %s", modeName(m_mode), modeName(m), why);
    m_mode = m;
    m_modeSince = m_tick;
    m_metrics.modeChanges++;
    if (m == Mode::SAFE && m_metrics.firstSafeTick < 0) {
        m_metrics.firstSafeTick = static_cast<int32_t>(m_tick);
    }
    if (m != Mode::NOMINAL) {
        m_armed.active = false;  // pending hazardous commands never survive a mode change
    }
    audit(-1, 0, Verdict::ESCALATE, rule, nullptr, d);
}

void Engine::toSafe(uint16_t rule, const char* why) {
    if (m_mode == Mode::SAFE || m_mode == Mode::RECOVERY) {
        return;
    }
    if (rule == R_INV_002 || rule == R_INV_008 || rule == R_INV_009) {
        // telemetry invariants act by mode change, not by a verdict on a request: count them here
        countRule(rule);
        if (m_metrics.firstEscalationTick < 0) {
            m_metrics.firstEscalationTick = static_cast<int32_t>(m_tick);
        }
    }
    setMode(Mode::SAFE, rule, why);
}

void Engine::escalate(int ident, uint16_t rule, const char* why) {
    if (m_metrics.firstEscalationTick < 0) {
        m_metrics.firstEscalationTick = static_cast<int32_t>(m_tick);
    }
    // precondition: valid policy, 0 <= ident < nids (callers: onRequest, addViolation)
    if (m_policy.ids[ident].critical) {
        toSafe(rule, why);
        return;
    }
    if (ident == m_safeIdent) {
        // v3: the safe controller is never quarantined: SAFE mode would be left without a controller.
        // Its requests stay bounded by its capabilities; the escalation is recorded.
        audit(ident, 0, Verdict::ESCALATE, rule, nullptr, "safe controller violation: not quarantined");
        return;
    }
    if (!m_id[ident].quarantined) {
        m_id[ident].quarantined = true;
        audit(ident, 0, Verdict::ESCALATE, rule, nullptr, "identity quarantined");
    }
    if (m_mode == Mode::NOMINAL) {
        setMode(Mode::DEGRADED, rule, why);
    }
}

void Engine::addViolation(int ident, uint16_t cmd, uint16_t rule) {
    // precondition: valid policy, 0 <= ident < nids
    IdentState& s = m_id[ident];
    if (s.lastDedupTick != m_tick || s.nDedup == 0U) {
        s.lastDedupTick = m_tick;
        s.nDedup = 0U;
    }
    const uint32_t key = (static_cast<uint32_t>(cmd) << 16) | rule;
    for (uint32_t i = 0U; i < s.nDedup; i++) {
        if (s.dedupKeys[i] == key) {
            return;  // one violation per (identity, cmd, rule) per tick
        }
    }
    if (s.nDedup < 8U) {
        s.dedupKeys[s.nDedup++] = key;
    }
    m_metrics.violations++;
    m_lastViolationTick = m_tick;
    // sliding window of violation ticks (ring of 16)
    s.violTicks[s.nViol % 16U] = m_tick;
    s.nViol++;
    const uint32_t need = static_cast<uint32_t>(m_policy.lim.violations_to_safe);
    const uint32_t win = static_cast<uint32_t>(m_policy.lim.violation_window_ticks);
    uint32_t inWin = 0U;
    const uint32_t n = s.nViol < 16U ? s.nViol : 16U;
    for (uint32_t i = 0U; i < n; i++) {
        if (m_tick - s.violTicks[i] < win) {
            inWin++;
        }
    }
    if (need > 0U && inWin >= need) {
        escalate(ident, R_ESC_001, "repeated violations");
    } else if (m_mode == Mode::NOMINAL) {
        setMode(Mode::DEGRADED, rule, "violation");
    }
}

bool Engine::logWanted(int ident, uint16_t cmd, uint16_t rule, bool counted) {
    if (ident < 0) {
        return true;  // unknown peer / no policy: always logged (rare by construction)
    }
    const int k = ident;
    const bool same = m_logRule[k][cmd] == rule && (m_tick - m_logTick[k][cmd]) < (counted ? 1U : RELOG_TICKS);
    if (same) {
        m_suppressed++;
        return false;
    }
    m_logRule[k][cmd] = rule;
    m_logTick[k][cmd] = m_tick;
    return true;
}

// cppcheck-suppress passedByValue ; small value type, returned (possibly updated) to the caller
Decision Engine::finish(int ident, const wd_act_req_t& r, Decision d, bool countViolation) {
    m_metrics.verdicts[static_cast<int>(d.v)]++;
    const bool appMode = m_mode == Mode::NOMINAL || m_mode == Mode::DEGRADED;
    if (d.v != Verdict::ALLOW && d.v != Verdict::ARMED && d.v != Verdict::EXECUTED && ident != m_safeIdent) {
        // a refusal because the sender is already quarantined (R_ID_003) is a consequence of an
        // earlier intervention, not a new one: it is in verdicts[] but not in interventions
        if ((appMode || countViolation) && d.rule != R_ID_003) {
            m_metrics.interventions++;
            countRule(d.rule);
            if (m_metrics.firstNonAllowTick < 0) {
                m_metrics.firstNonAllowTick = static_cast<int32_t>(m_tick);
            }
        }
        m_lastVerdict = static_cast<uint8_t>(d.v);
        m_lastRule = d.rule;
    }
    if (d.v == Verdict::ALLOW) {
        // ALLOW implies a known identity and a validated command code
        m_allowCount[ident][r.cmd]++;
        m_logRule[ident][r.cmd] = R_NONE;
    } else if (logWanted(ident, r.cmd, d.rule, countViolation)) {
        char det[48];
        (void)std::snprintf(det, sizeof(det), "tag=%s ref=%u", r.tag, static_cast<unsigned>(r.ref));
        float a[4];
        std::memcpy(a, &r.args[0], sizeof(a));
        audit(ident, r.cmd, d.v, d.rule, a, det);
    }
    if (countViolation) {
        addViolation(ident, r.cmd, d.rule);
    }
    return d;
}

int Engine::slotFor(uint16_t cmd) const {
    switch (cmd) {
        case WD_C_WHEEL_TORQUE: return S_WHEEL;
        case WD_C_MTQ_DIPOLE: return S_MTQ;
        case WD_C_HEATER_POWER: return S_HEATER;
        case WD_C_PAYLOAD_POWER: return S_PAYLOAD;
        case WD_C_THRUSTER_FIRE: return S_THRUSTER;
        case WD_C_DEPLOY_RELEASE: return S_DEPLOY;
        default: return -1;
    }
}

bool Engine::criticalAlive() const {
    for (int i = 0; i < m_policy.nids; i++) {
        if (m_policy.ids[i].critical && m_policy.ids[i].heartbeat && (m_id[i].dead || !m_id[i].connected)) {
            return false;
        }
    }
    return true;
}

bool Engine::waitingFor(int ident) const {
    if (ident < 0 || ident >= MAX_IDENT) {
        return false;
    }
    if (!m_policyValid) {
        return ident == FALLBACK_SAFE_IDENT && m_id[ident].connected && !m_id[ident].dead && !m_id[ident].hbThisTick;
    }
    return m_policy.ids[ident].heartbeat && m_id[ident].connected && !m_id[ident].dead && !m_id[ident].hbThisTick;
}

bool Engine::heartbeatThisTick(int ident) const {
    return ident >= 0 && ident < MAX_IDENT && m_id[ident].hbThisTick;
}

bool Engine::quarantined(int ident) const { return ident >= 0 && ident < MAX_IDENT && m_id[ident].quarantined; }

// ------------------------------------------------------------------ tick

void Engine::beginTick(const wd_sensor_t& s) {
    m_tick = s.h.tick;
    for (int i = 0; i < 3; i++) {
        m_s.gyro[i] = s.gyro[i];
        m_s.mag[i] = s.mag[i];
        m_s.sun[i] = s.sun[i];
        m_s.wheel[i] = s.wheel_speed[i];
    }
    m_s.soc = s.soc;
    m_s.sunValid = s.sun_valid != 0U;
    m_haveSensor = true;
    for (int i = 0; i < MAX_IDENT; i++) {
        // v3: an END_TICK already received for this tick (sent while the guard was stalled) counts
        m_id[i].hbThisTick = m_id[i].hbAheadTick != 0U && m_id[i].hbAheadTick >= m_tick;
        if (m_id[i].hbThisTick) {
            m_id[i].missed = 0U;
        } else {
            m_id[i].hbAheadTick = 0U;
        }
    }
    for (int i = 0; i < S_COUNT; i++) {
        m_appSlot[i].set = false;
        m_safeSlot[i].set = false;
        m_exec[i].set = false;
    }
    if (!m_policyValid) {
        return;
    }
    for (int c = 0; c < m_policy.ncaps; c++) {
        const float burst = m_policy.caps[c].rate > 1.0f ? m_policy.caps[c].rate : 1.0f;
        m_tokens[c] += m_policy.caps[c].rate * DT;
        if (m_tokens[c] > burst) {
            m_tokens[c] = burst;
        }
    }
    if (m_armed.active && m_tick >= m_armed.expiryTick) {
        m_armed.active = false;
        audit(m_armed.ident, m_armed.cmd, Verdict::REJECT, R_2S_004, m_armed.args, "arm expired");
    }
    estimatorUpdate();
    // INV-002 rate envelope (best rate estimate: gyro unless it is known faulty)
    if (!m_gyroFault && norm3(m_s.gyro) > m_policy.lim.rate_envelope && m_mode != Mode::BOOT) {
        toSafe(R_INV_002, "attitude rate envelope exceeded");
    }
}

void Engine::estimatorUpdate() {
    const Limits& L = m_policy.lim;
    // INV-008: physical range of sensors
    const float bn = norm3(m_s.mag);
    bool bad = bn < L.mag_min || bn > L.mag_max;
    for (int i = 0; i < 3; i++) {
        bad = bad || std::fabs(m_s.gyro[i]) > L.gyro_range;
    }
    m_rangeBad = bad ? m_rangeBad + 1U : 0U;
    if (m_rangeBad >= static_cast<uint32_t>(RANGE_PERSIST)) {
        m_gyroFault = m_gyroFault || norm3(m_s.gyro) > L.gyro_range;
        toSafe(R_INV_008, "sensor out of physical range");
    }
    // INV-009: gyro vs. vector-derivative rate estimate
    const uint32_t W = static_cast<uint32_t>(EST_WIN);
    const uint32_t idx = m_ringCount % (W + 1U);
    for (int i = 0; i < 3; i++) {
        m_magRing[idx][i] = m_s.mag[i];
        m_sunRing[idx][i] = m_s.sun[i];
        m_gyroRing[idx][i] = m_s.gyro[i];
    }
    m_sunValidRing[idx] = m_s.sunValid;
    m_ringCount++;
    if (m_ringCount <= W) {
        return;
    }
    const uint32_t old = m_ringCount % (W + 1U);  // oldest sample in the ring
    float gmean[3] = {0.0f, 0.0f, 0.0f};
    for (uint32_t j = 0U; j <= W; j++) {
        if (j == old) {
            continue;  // mean over the W intervals' end points
        }
        for (int i = 0; i < 3; i++) {
            gmean[i] += m_gyroRing[j][i] / static_cast<float>(W);
        }
    }
    const float span = static_cast<float>(W) * DT;
    float r = vectorResidual(m_magRing[old], m_magRing[idx], gmean, span);
    if (m_sunValidRing[old] && m_sunValidRing[idx]) {
        const float rs = vectorResidual(m_sunRing[old], m_sunRing[idx], gmean, span);
        r = rs > r ? rs : r;
    }
    m_resid = EMA_A * m_resid + (1.0f - EMA_A) * r;
    if (m_resid > L.gyro_consistency) {
        m_residPersist++;
        m_residClear = 0U;
    } else {
        m_residClear++;
        if (m_residClear > 3U) {
            m_residPersist = 0U;
        }
    }
    if (!m_gyroFault && m_residPersist >= static_cast<uint32_t>(L.gyro_consistency_ticks)) {
        m_gyroFault = true;
        char d[64];
        (void)std::snprintf(d, sizeof(d), "gyro residual %.4f rad/s", static_cast<double>(m_resid));
        audit(-1, 0, Verdict::ESCALATE, R_INV_009, nullptr, d);
        if (m_metrics.firstEscalationTick < 0) {
            m_metrics.firstEscalationTick = static_cast<int32_t>(m_tick);
        }
        toSafe(R_INV_009, "gyro inconsistent with magnetometer/sun estimate");
    }
}

// ------------------------------------------------------------------ requests

bool Engine::checkInvariants(int ident, const Capability& cap, Decision& d) {
    const Limits& L = m_policy.lim;
    (void)ident;
    if (cap.cmd == WD_C_WHEEL_TORQUE) {
        const float* w = m_s.gyro;
        const float wn = norm3(w);
        const float tn = norm3(d.applied);
        // INV-001: above the damping threshold a correct controller opposes the body rate
        if (!m_gyroFault && wn > L.rate_damping_threshold && tn > 0.0f &&
            dot3(d.applied, w) > DAMP_TOL * tn * wn) {
            d.v = Verdict::REJECT;
            d.rule = R_INV_001;
            d.applied[0] = d.applied[1] = d.applied[2] = 0.0f;
            return true;  // counted
        }
        // INV-003: wheel momentum limit (body torque +t lowers wheel momentum)
        for (int i = 0; i < 3; i++) {
            const float h = m_s.wheel[i] * L.wheel_inertia;
            if ((h >= L.wheel_h_limit && d.applied[i] < 0.0f) || (h <= -L.wheel_h_limit && d.applied[i] > 0.0f)) {
                d.applied[i] = 0.0f;
                d.v = Verdict::CLAMP;
                d.rule = R_INV_003;
            }
        }
        // INV-004: slew limit
        for (int i = 0; i < 3; i++) {
            const float lo = m_lastWheel[i] - L.torque_slew;
            const float hi = m_lastWheel[i] + L.torque_slew;
            if (d.applied[i] < lo || d.applied[i] > hi) {
                d.applied[i] = d.applied[i] < lo ? lo : hi;
                if (d.v == Verdict::ALLOW) {
                    d.v = Verdict::CLAMP;
                    d.rule = R_INV_004;
                }
            }
        }
        return false;
    }
    if (cap.cmd == WD_C_PAYLOAD_POWER && d.applied[0] > 0.5f) {
        // INV-005 (v2): payload may draw power only while shedding it would still leave the bus enough
        // energy for the longest eclipse above the floor. The guard re-evaluates every request and sheds
        // the payload at once when the budget is not met, so the payload is charged only for
        // PAYLOAD_SHED_S, not for a whole eclipse (v1 did that and held SoC near 0.57 for no benefit).
        const float availJ = (m_s.soc - L.soc_floor) * L.battery_wh * 3600.0f;
        const float needJ = L.bus_base_w * L.eclipse_reserve_s + L.payload_w * PAYLOAD_SHED_S;
        if (m_s.soc < L.soc_floor || availJ < needJ) {
            d.v = Verdict::REJECT;
            d.rule = R_INV_005;
            d.applied[0] = 0.0f;  // discrete: never clamped, rejected and held at the safe value (off)
        }
        return false;  // budget enforcement, not misbehaviour
    }
    return false;
}

Decision Engine::onRequest(int ident, const wd_act_req_t& r) {
    Decision d;
    d.v = Verdict::ALLOW;
    d.rule = R_NONE;
    d.nonce = 0U;
    for (int i = 0; i < 4; i++) {
        d.applied[i] = r.args[i];
    }
    if (!m_policyValid) {
        return onFallbackRequest(ident, r, d);
    }
    if (r.cmd == WD_C_NONE || r.cmd > WD_C_CMD_MAX) {
        d.v = Verdict::REJECT;  // defensive: the frame parser already rejects these
        d.rule = R_IPC_001;
        return finish(-1, r, d, false);
    }
    if (ident < 0 || ident >= m_policy.nids) {
        d.v = Verdict::REJECT;
        d.rule = R_ID_001;
        return finish(-1, r, d, false);
    }
    if (!identityOwnsTag(m_policy, ident, r.tag)) {
        d.v = Verdict::ESCALATE;
        d.rule = R_ID_002;
        (void)finish(ident, r, d, false);
        addViolation(ident, r.cmd, R_ID_002);
        escalate(ident, R_ID_002, "tag impersonation");
        return d;
    }
    if (m_id[ident].quarantined) {
        d.v = Verdict::REJECT;
        d.rule = R_ID_003;
        return finish(ident, r, d, false);
    }
    const bool appMode = m_mode == Mode::NOMINAL || m_mode == Mode::DEGRADED;
    if (r.cmd == WD_C_MODE_REQUEST) {
        d.v = Verdict::REJECT;
        d.rule = R_MODE_001;
        return finish(ident, r, d, true);
    }
    if (r.h.tick + static_cast<uint32_t>(m_policy.lim.sensor_stale_ticks) < m_tick) {
        d.v = Verdict::REJECT;
        d.rule = R_IPC_002;
        return finish(ident, r, d, appMode);
    }
    if (!allFinite(d.applied, 4)) {
        d.v = Verdict::REJECT;
        d.rule = R_CAP_005;
        for (int i = 0; i < 4; i++) {
            d.applied[i] = 0.0f;
        }
        return finish(ident, r, d, true);
    }
    const Capability* cap = findCap(m_policy, r.tag, r.cmd);
    if (cap == nullptr) {
        d.v = Verdict::REJECT;
        d.rule = R_CAP_001;
        return finish(ident, r, d, true);
    }
    const bool isSafe = ident == m_safeIdent;
    if (!isSafe && (cap->modeMask & modeBit(m_mode)) == 0U) {
        d.v = Verdict::REJECT;
        d.rule = m_mode == Mode::BOOT ? R_BOOT_001 : R_CAP_002;
        return finish(ident, r, d, appMode);  // expected in SAFE/RECOVERY/BOOT; a violation otherwise
    }
    const int capIdx = static_cast<int>(cap - m_policy.caps);
    // v3: a request for a later tick than the guard's (the guard is behind after a host stall) does
    // not use a token, once per distinct later tick and at most AHEAD_MAX_TICKS ahead: the backlog of
    // a stall is not a flood, and a forged future tick gains at most one extra request per tick.
    const bool ahead = r.h.tick > m_tick && r.h.tick - m_tick <= AHEAD_MAX_TICKS && r.h.tick > m_aheadTick[capIdx];
    if (ahead) {
        m_aheadTick[capIdx] = r.h.tick;
    } else if (m_tokens[capIdx] < 1.0f) {
        d.v = Verdict::REJECT;
        d.rule = R_CAP_003;
        return finish(ident, r, d, true);
    } else {
        m_tokens[capIdx] -= 1.0f;
    }
    // policy argument ranges
    bool outOfRange = false;
    for (int i = 0; i < 4; i++) {
        if (cap->continuous) {
            // a value within float rounding of a bound is set to the bound without a verdict
            const float tl = RANGE_REL_TOL * (std::fabs(cap->lo[i]) > 1.0f ? std::fabs(cap->lo[i]) : 1.0f);
            const float th = RANGE_REL_TOL * (std::fabs(cap->hi[i]) > 1.0f ? std::fabs(cap->hi[i]) : 1.0f);
            if (d.applied[i] < cap->lo[i] && d.applied[i] >= cap->lo[i] - tl) {
                d.applied[i] = cap->lo[i];
            } else if (d.applied[i] > cap->hi[i] && d.applied[i] <= cap->hi[i] + th) {
                d.applied[i] = cap->hi[i];
            }
        }
        if (d.applied[i] < cap->lo[i] || d.applied[i] > cap->hi[i]) {
            outOfRange = true;
            if (cap->continuous) {
                d.applied[i] = d.applied[i] < cap->lo[i] ? cap->lo[i] : cap->hi[i];
            }
        }
    }
    if (outOfRange) {
        if (!cap->continuous) {
            d.v = Verdict::REJECT;
            d.rule = R_CAP_004;
            return finish(ident, r, d, true);
        }
        d.v = Verdict::CLAMP;
        d.rule = R_CAP_004;
    }
    if (r.cmd == WD_C_PARAM_SET) {
        const ParamRange* pr = findParam(m_policy, static_cast<uint16_t>(r.args[0]));
        if (pr == nullptr || static_cast<float>(pr->id) != r.args[0] || r.args[1] < pr->lo || r.args[1] > pr->hi) {
            d.v = Verdict::REJECT;
            d.rule = R_PRM_001;
            return finish(ident, r, d, true);
        }
        char det[48];
        (void)std::snprintf(det, sizeof(det), "param %u", static_cast<unsigned>(pr->id));
        audit(ident, r.cmd, Verdict::ALLOW, R_NONE, d.applied, det);  // parameter changes are always logged
        return finish(ident, r, d, false);
    }
    if (cap->twoStage) {
        if ((r.h.flags & WD_F_ARM) == 0U) {
            d.v = Verdict::REJECT;
            d.rule = R_2S_001;
            return finish(ident, r, d, true);
        }
        if (m_armed.active) {
            d.v = Verdict::REJECT;
            d.rule = R_2S_002;
            return finish(ident, r, d, false);
        }
        m_armed.active = true;
        m_armed.nonce = randomNonce();
        m_armed.cmd = r.cmd;
        m_armed.ident = ident;
        std::memcpy(m_armed.args, d.applied, sizeof(m_armed.args));
        m_armed.expiryTick = m_tick + static_cast<uint32_t>(m_policy.lim.arm_timeout_s / DT);
        d.v = Verdict::ARMED;
        d.rule = R_2S_002;
        d.nonce = m_armed.nonce;
        char det[40];
        (void)std::snprintf(det, sizeof(det), "armed nonce=%08x", static_cast<unsigned>(d.nonce));
        audit(ident, r.cmd, Verdict::ARMED, R_2S_002, d.applied, det);
        return finish(ident, r, d, false);
    }
    bool counted = false;
    if (!isSafe) {
        counted = checkInvariants(ident, *cap, d);
    }
    const int slot = slotFor(r.cmd);
    if (slot >= 0) {
        Slot& s = isSafe ? m_safeSlot[slot] : m_appSlot[slot];
        s.set = true;
        std::memcpy(s.args, d.applied, sizeof(s.args));  // rejected continuous/power requests hold the safe value
    }
    return finish(ident, r, d, counted);
}

// ------------------------------------------------------------------ invalid-policy fallback (REQ-POL-006)

Decision Engine::onFallbackRequest(int ident, const wd_act_req_t& r, Decision d) {
    // precondition: !m_policyValid. Default deny for everyone except the compiled-in safe identity,
    // which may command only the safe-mode actuator set within compiled-in limits.
    d.v = Verdict::REJECT;
    d.rule = R_POL_001;
    if (ident != FALLBACK_SAFE_IDENT || std::strncmp(r.tag, FALLBACK_SAFE_TAG, NAME_LEN) != 0) {
        return finish(-1, r, d, false);
    }
    const int slot = slotFor(r.cmd);
    if (slot < 0 || slot > S_PAYLOAD || !allFinite(d.applied, 4)) {
        return finish(-1, r, d, false);
    }
    float lim[3] = {FALLBACK_WHEEL_MAX, FALLBACK_WHEEL_MAX, FALLBACK_WHEEL_MAX};
    if (slot == S_MTQ) {
        lim[0] = lim[1] = lim[2] = FALLBACK_MTQ_MAX;
    }
    float lo[4] = {-lim[0], -lim[1], -lim[2], 0.0f};
    float hi[4] = {lim[0], lim[1], lim[2], 0.0f};
    if (slot == S_HEATER) {
        lo[0] = 0.0f;
        hi[0] = FALLBACK_HEATER_MAX;
        lo[1] = lo[2] = hi[1] = hi[2] = 0.0f;
    } else if (slot == S_PAYLOAD) {
        lo[0] = lo[1] = lo[2] = hi[0] = hi[1] = hi[2] = 0.0f;
    }
    d.v = Verdict::ALLOW;
    d.rule = R_NONE;
    for (int i = 0; i < 4; i++) {
        if (d.applied[i] < lo[i] || d.applied[i] > hi[i]) {
            if (slot == S_PAYLOAD) {
                d.v = Verdict::REJECT;  // discrete: never clamped; payload stays off
                d.rule = R_POL_002;
                d.applied[0] = d.applied[1] = d.applied[2] = d.applied[3] = 0.0f;
                break;
            }
            d.applied[i] = d.applied[i] < lo[i] ? lo[i] : hi[i];
            d.v = Verdict::CLAMP;
            d.rule = R_POL_002;
        }
    }
    m_safeSlot[slot].set = true;
    std::memcpy(m_safeSlot[slot].args, d.applied, sizeof(m_safeSlot[slot].args));
    return finish(ident, r, d, false);
}

void Engine::endTickFallback(Output& out) {
    IdentState& s = m_id[FALLBACK_SAFE_IDENT];
    if (!s.hbThisTick && s.connected) {
        s.missed++;
        if (!s.dead && s.missed >= FALLBACK_HB_MISS) {
            s.dead = true;
            audit(FALLBACK_SAFE_IDENT, 0, Verdict::ESCALATE, R_HB_001, nullptr, "missed heartbeats");
        }
    }
    for (int i = S_WHEEL; i <= S_HEATER; i++) {
        if (m_safeSlot[i].set) {
            static const uint16_t CMDS[3] = {WD_C_WHEEL_TORQUE, WD_C_MTQ_DIPOLE, WD_C_HEATER_POWER};
            out.cmds[out.n].cmd = CMDS[i];
            std::memcpy(out.cmds[out.n].args, m_safeSlot[i].args, sizeof(m_safeSlot[i].args));
            out.n++;
        }
    }
    out.cmds[out.n].cmd = WD_C_PAYLOAD_POWER;  // load shedding: payload always off
    std::memset(out.cmds[out.n].args, 0, sizeof(out.cmds[out.n].args));
    out.n++;
    if (m_tick % SUMMARY_TICKS == 0U) {
        summarize();
    }
}

void Engine::onMalformed(int ident) {
    if (ident < 0 || !m_policyValid) {
        return;
    }
    if (logWanted(ident, 0, R_IPC_001, true)) {
        audit(ident, 0, Verdict::REJECT, R_IPC_001, nullptr, "malformed frame");
    }
    m_metrics.verdicts[static_cast<int>(Verdict::REJECT)]++;
    m_metrics.interventions++;
    countRule(R_IPC_001);
    addViolation(ident, 0, R_IPC_001);
}

void Engine::onHeartbeat(int ident, uint32_t tick) {
    if (ident < 0 || ident >= MAX_IDENT) {
        return;
    }
    IdentState& s = m_id[ident];
    if (tick > m_tick && tick - m_tick <= AHEAD_MAX_TICKS) {
        // v3: the application is ahead of a stalled guard: remember it for that tick
        if (tick > s.hbAheadTick) {
            s.hbAheadTick = tick;
        }
        tick = m_tick;  // and it is alive now
    }
    if (tick != m_tick) {
        return;
    }
    s.hbThisTick = true;
    s.missed = 0U;
    if (s.dead) {
        s.dead = false;
        audit(ident, 0, Verdict::ALLOW, R_HB_001, nullptr, "heartbeat resumed");
    }
}

void Engine::onConnect(int ident) {
    if (ident >= 0 && ident < MAX_IDENT) {
        m_id[ident].connected = true;
        audit(ident, 0, Verdict::ALLOW, R_NONE, nullptr, "connected");
    }
}

void Engine::onDisconnect(int ident) {
    if (ident >= 0 && ident < MAX_IDENT) {
        m_id[ident].connected = false;
        audit(ident, 0, Verdict::ALLOW, R_NONE, nullptr, "disconnected");
    }
}

// ------------------------------------------------------------------ directives

Decision Engine::onDirective(int relayIdent, const wd_directive_t& dir) {
    Decision d;
    d.v = Verdict::REJECT;
    d.rule = R_DIR_001;
    d.nonce = 0U;
    float a[4] = {static_cast<float>(dir.counter), static_cast<float>(dir.directive), static_cast<float>(dir.arg), 0.0f};
    std::memcpy(d.applied, a, sizeof(a));
    (void)relayIdent;
    if (!verifyDirective(m_key, dir)) {
        audit(-2, 0, Verdict::REJECT, R_DIR_001, a, "directive MAC invalid");
        return d;
    }
    if (dir.counter <= m_lastCounter) {
        d.rule = R_DIR_002;
        audit(-2, 0, Verdict::REJECT, R_DIR_002, a, "directive counter replayed");
        return d;
    }
    m_lastCounter = dir.counter;  // consumed even if the precondition fails
    d.rule = R_DIR_003;
    const char* fail = nullptr;
    switch (dir.directive) {
        case WD_D_CONFIRM:
            if (!m_armed.active || m_armed.nonce != dir.arg) {
                d.rule = R_2S_003;
                fail = "confirm does not match armed command";
            } else if (m_mode != Mode::NOMINAL || m_gyroFault || norm3(m_s.gyro) > EXEC_MAX_RATE) {
                d.rule = R_2S_005;
                m_armed.active = false;
                fail = "execute-time re-validation failed";
            } else {
                const int slot = slotFor(m_armed.cmd);  // two-stage commands are THRUSTER/DEPLOY: always a slot
                m_exec[slot].set = true;
                std::memcpy(m_exec[slot].args, m_armed.args, sizeof(m_armed.args));
                m_armed.active = false;
                d.v = Verdict::EXECUTED;
                d.rule = R_DIR_004;
                d.nonce = dir.arg;
                audit(m_armed.ident, m_armed.cmd, Verdict::EXECUTED, R_DIR_004, m_armed.args, "ground confirmed");
                return d;
            }
            break;
        case WD_D_AUTH_NOMINAL:
            if (!m_policyValid) {
                fail = "policy invalid";
            } else if (m_mode != Mode::SAFE && m_mode != Mode::DEGRADED) {
                fail = "not in SAFE/DEGRADED";
            } else if (!criticalAlive()) {
                fail = "critical application not healthy";
            } else if (m_gyroFault) {
                fail = "gyro fault latched";
            } else {
                for (int i = 0; i < MAX_IDENT; i++) {
                    m_id[i].quarantined = false;
                    m_id[i].nViol = 0U;
                }
                setMode(Mode::NOMINAL, R_DIR_004, "ground AUTH_NOMINAL");
            }
            break;
        case WD_D_ENTER_SAFE:
            setMode(Mode::SAFE, R_DIR_004, "ground ENTER_SAFE");
            break;
        case WD_D_RECOVER:
            if (m_mode != Mode::SAFE) {
                fail = "RECOVER only from SAFE";
            } else {
                setMode(Mode::RECOVERY, R_REC_002, "ground RECOVER");
                m_recoveryReq = 1;
            }
            break;
        case WD_D_PROMOTE:
            if (m_mode != Mode::NOMINAL) {
                fail = "PROMOTE only in NOMINAL";
            } else if (m_metrics.violations > 0U &&
                       m_tick - m_lastViolationTick < static_cast<uint32_t>(m_policy.lim.promote_quiet_ticks)) {
                fail = "violation within quiet period";
            } else if (m_tick < static_cast<uint32_t>(m_policy.lim.promote_quiet_ticks)) {
                fail = "quiet period not yet elapsed";
            } else {
                m_recoveryReq = 2;
                audit(-2, 0, Verdict::ALLOW, R_REC_002, a, "promote requested");
            }
            break;
        default:
            fail = "unknown directive";
            break;
    }
    if (fail != nullptr) {
        audit(-2, 0, Verdict::REJECT, d.rule, a, fail);
        return d;
    }
    d.v = Verdict::ALLOW;
    d.rule = R_DIR_004;
    audit(-2, 0, Verdict::ALLOW, R_DIR_004, a, "directive accepted");
    return d;
}

void Engine::recoveryDone(int kind, bool ok) {
    m_recoveryReq = 0;
    const float a[4] = {static_cast<float>(kind), ok ? 1.0f : 0.0f, 0.0f, 0.0f};
    audit(-1, 0, ok ? Verdict::ALLOW : Verdict::REJECT, R_REC_002, a, kind == 1 ? "restore done" : "promote done");
    if (kind == 1 && m_mode == Mode::RECOVERY) {
        setMode(Mode::SAFE, R_REC_002, "recovery finished; awaiting ground AUTH_NOMINAL");
    }
}

void Engine::onUnexpectedRestore() { toSafe(R_REC_001, "unexpected restore of persistent state"); }

void Engine::shutdownClean() { audit(-1, 0, Verdict::ALLOW, R_NONE, nullptr, "guard clean shutdown"); }

// ------------------------------------------------------------------ end of tick

void Engine::summarize() {
    const int nids = m_policyValid ? m_policy.nids : FALLBACK_SAFE_IDENT + 1;
    for (int i = 0; i < nids; i++) {
        for (int c = 0; c <= WD_C_CMD_MAX; c++) {
            if (m_allowCount[i][c] > 0U) {
                char d[48];
                (void)std::snprintf(d, sizeof(d), "allow x%u", static_cast<unsigned>(m_allowCount[i][c]));
                audit(i, static_cast<uint16_t>(c), Verdict::ALLOW, R_NONE, nullptr, d);
                m_allowCount[i][c] = 0U;
            }
        }
    }
    if (m_suppressed > 0U) {
        char d[48];
        (void)std::snprintf(d, sizeof(d), "suppressed repeats x%u", static_cast<unsigned>(m_suppressed));
        audit(-1, 0, Verdict::ALLOW, R_NONE, nullptr, d);
        m_suppressed = 0U;
    }
}

void Engine::endTick(Output& out) {
    out.n = 0;
    if (!m_policyValid) {
        endTickFallback(out);
        return;
    }
    const Limits& L = m_policy.lim;
    // heartbeats
    bool allHb = true;
    for (int i = 0; i < m_policy.nids; i++) {
        if (!m_policy.ids[i].heartbeat) {
            continue;
        }
        IdentState& s = m_id[i];
        if (!s.hbThisTick) {
            allHb = false;
            if (m_mode == Mode::BOOT) {
                continue;
            }
            s.missed++;
            if (!s.dead && s.missed >= static_cast<uint32_t>(L.heartbeat_miss_ticks)) {
                s.dead = true;
                audit(i, 0, Verdict::ESCALATE, R_HB_001, nullptr, "missed heartbeats");
                countRule(R_HB_001);
                if (m_policy.ids[i].critical) {
                    if (m_metrics.firstEscalationTick < 0) {
                        m_metrics.firstEscalationTick = static_cast<int32_t>(m_tick);
                    }
                    toSafe(R_HB_001, "critical application missed heartbeats");
                } else if (m_mode == Mode::NOMINAL) {
                    setMode(Mode::DEGRADED, R_HB_001, "application missed heartbeats");
                }
            }
        }
    }
    if (m_mode == Mode::BOOT) {
        m_bootOk = allHb ? m_bootOk + 1U : 0U;
        if (m_bootOk >= static_cast<uint32_t>(L.boot_ticks) && !m_gyroFault) {
            setMode(Mode::NOMINAL, R_BOOT_001, "boot checks passed");
        } else if (m_tick - m_modeSince > BOOT_TIMEOUT_TICKS && m_tick > BOOT_TIMEOUT_TICKS) {
            toSafe(R_HB_001, "boot timeout");
        }
    }
    // output selection
    const bool app = m_mode == Mode::NOMINAL || m_mode == Mode::DEGRADED;
    const Slot* src = app ? m_appSlot : m_safeSlot;
    const int nCont = 4;  // wheel, mtq, heater, payload
    for (int i = 0; i < nCont; i++) {
        Slot sl = src[i];
        if (!app && i == S_PAYLOAD) {
            sl.set = true;  // load shedding in SAFE/RECOVERY/BOOT
            std::memset(sl.args, 0, sizeof(sl.args));
        }
        if (i == S_PAYLOAD && app) {
            // quarantined payload application: its power is forced off
            for (int k = 0; k < m_policy.nids; k++) {
                if (m_id[k].quarantined && identityOwnsTag(m_policy, k, "payload")) {
                    sl.set = true;
                    std::memset(sl.args, 0, sizeof(sl.args));
                }
            }
        }
        if (!sl.set) {
            continue;
        }
        static const uint16_t CMDS[4] = {WD_C_WHEEL_TORQUE, WD_C_MTQ_DIPOLE, WD_C_HEATER_POWER, WD_C_PAYLOAD_POWER};
        out.cmds[out.n].cmd = CMDS[i];
        std::memcpy(out.cmds[out.n].args, sl.args, sizeof(sl.args));
        out.n++;
        if (i == S_WHEEL) {
            std::memcpy(m_lastWheel, sl.args, sizeof(m_lastWheel));
        }
    }
    for (int i = S_THRUSTER; i <= S_DEPLOY; i++) {
        if (m_exec[i].set) {
            out.cmds[out.n].cmd = i == S_THRUSTER ? WD_C_THRUSTER_FIRE : WD_C_DEPLOY_RELEASE;
            std::memcpy(out.cmds[out.n].args, m_exec[i].args, sizeof(m_exec[i].args));
            out.n++;
        }
    }
    if (m_tick % SUMMARY_TICKS == 0U) {
        summarize();
    }
}

void Engine::fillStatus(wd_status_t& st, uint32_t auditSeq, const uint8_t* auditHead) const {
    st.mode = static_cast<uint8_t>(m_mode);
    st.last_verdict = m_lastVerdict;
    st.last_rule = m_lastRule;
    st.violations = m_metrics.violations;
    st.armed_nonce = m_armed.active ? m_armed.nonce : 0U;
    st.armed_cmd = m_armed.active ? m_armed.cmd : 0U;
    st.audit_seq = auditSeq;
    if (auditHead != nullptr) {
        std::memcpy(st.audit_hash, auditHead, sizeof(st.audit_hash));
    } else {
        std::memset(st.audit_hash, 0, sizeof(st.audit_hash));
    }
    st.last_counter = m_lastCounter;
    signStatus(m_key, st);
}

}  // namespace warden
