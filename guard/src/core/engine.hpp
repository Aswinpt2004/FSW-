// WARDEN decision engine: identity/capability checks, invariants, two-stage commanding,
// heartbeats, mode manager, output selection. Pure logic: no I/O, no allocation after init().
#ifndef WARDEN_ENGINE_HPP
#define WARDEN_ENGINE_HPP

#include <warden/wire.h>

#include "auth.hpp"
#include "policy.hpp"
#include "types.hpp"

namespace warden {

struct Decision {
    Verdict v;
    uint16_t rule;
    float applied[4];
    uint32_t nonce;
};

struct BusCmd {
    uint16_t cmd;
    float args[4];
};

struct Output {
    static constexpr int MAX = 8;
    BusCmd cmds[MAX];
    int n;
};

struct BootInfo {
    bool policyValid;
    bool unclean;          // previous guard run did not shut down cleanly
    bool restoredAtBoot;   // recovery had to restore persistent state before this boot
    uint32_t lastCounter;  // highest accepted ground directive counter
};

struct RuleCount {
    uint16_t rule;
    uint32_t count;
};

struct Metrics {
    static constexpr int MAX_RULES = 32;
    uint32_t verdicts[6];
    uint32_t interventions;      // CLAMP/REJECT/ESCALATE on application requests in NOMINAL/DEGRADED
    RuleCount byRule[MAX_RULES]; // interventions and mode-change causes per rule
    int nRules;
    uint32_t violations;
    uint32_t modeChanges;
    int32_t firstEscalationTick;
    int32_t firstNonAllowTick;
    int32_t firstSafeTick;
};

class Engine {
  public:
    Engine();
    //! policy may be nullptr when invalid (default deny + SAFE).
    void init(const Policy* policy, const BootInfo& boot, AuditSink* sink, const uint8_t groundKey[KEY_LEN]);

    void beginTick(const wd_sensor_t& s);
    Decision onRequest(int ident, const wd_act_req_t& r);
    void onHeartbeat(int ident, uint32_t tick);
    void onConnect(int ident);
    void onDisconnect(int ident);
    Decision onDirective(int relayIdent, const wd_directive_t& d);
    void onMalformed(int ident);
    void endTick(Output& out);
    void fillStatus(wd_status_t& st, uint32_t auditSeq, const uint8_t* auditHead) const;

    //! Recovery broker: 0 none, 1 restore requested, 2 promote requested. Cleared by recoveryDone().
    int recoveryRequest() const { return m_recoveryReq; }
    void recoveryDone(int kind, bool ok);
    void onUnexpectedRestore();
    void shutdownClean();

    Mode mode() const { return m_mode; }
    uint32_t lastCounter() const { return m_lastCounter; }
    uint32_t tick() const { return m_tick; }
    bool waitingFor(int ident) const;  //!< should the I/O loop wait for this identity's END_TICK?
    bool heartbeatThisTick(int ident) const;
    bool quarantined(int ident) const;
    bool gyroFault() const { return m_gyroFault; }
    const Metrics& metrics() const { return m_metrics; }
    const Policy* policy() const { return m_policyValid ? &m_policy : nullptr; }

  private:
    struct IdentState {
        bool connected;
        bool hbThisTick;
        bool dead;
        bool quarantined;
        uint32_t missed;
        uint32_t hbAheadTick;  // v3: highest END_TICK seen for a tick the guard has not reached (0 = none)
        uint32_t violTicks[16];
        uint32_t nViol;
        uint32_t lastDedupTick;
        uint32_t dedupKeys[8];
        uint32_t nDedup;
    };
    struct Slot {
        bool set;
        float args[4];
    };
    enum SlotId { S_WHEEL = 0, S_MTQ, S_HEATER, S_PAYLOAD, S_THRUSTER, S_DEPLOY, S_COUNT };
    struct Armed {
        bool active;
        uint32_t nonce;
        uint16_t cmd;
        int ident;
        float args[4];
        uint32_t expiryTick;
    };

    void setMode(Mode m, uint16_t rule, const char* why);
    void toSafe(uint16_t rule, const char* why);
    void escalate(int ident, uint16_t rule, const char* why);
    void addViolation(int ident, uint16_t cmd, uint16_t rule);
    void audit(int ident, uint16_t cmd, Verdict v, uint16_t rule, const float* args, const char* detail);
    Decision finish(int ident, const wd_act_req_t& r, Decision d, bool countViolation);
    bool checkInvariants(int ident, const Capability& cap, Decision& d);
    void estimatorUpdate();
    void summarize();
    void countRule(uint16_t rule);
    bool logWanted(int ident, uint16_t cmd, uint16_t rule, bool counted);
    int slotFor(uint16_t cmd) const;
    bool criticalAlive() const;
    Decision onFallbackRequest(int ident, const wd_act_req_t& r, Decision d);
    void endTickFallback(Output& out);

    Policy m_policy;
    bool m_policyValid;
    AuditSink* m_audit;
    uint8_t m_key[KEY_LEN];
    Mode m_mode;
    uint32_t m_tick;
    bool m_haveSensor;
    struct Sense {  // aligned copy of the (packed) sensor frame: no pointers into packed structs
        float gyro[3];
        float mag[3];
        float sun[3];
        float wheel[3];
        float soc;
        bool sunValid;
    };
    Sense m_s;
    IdentState m_id[MAX_IDENT];
    float m_tokens[MAX_CAPS];
    uint32_t m_aheadTick[MAX_CAPS];  // v3: last request tick admitted ahead of the guard without a token
    Slot m_appSlot[S_COUNT];
    Slot m_safeSlot[S_COUNT];
    Slot m_exec[S_COUNT];
    float m_lastWheel[3];
    Armed m_armed;
    uint32_t m_lastCounter;
    uint32_t m_lastViolationTick;
    int m_recoveryReq;
    // independent estimator (magnetometer / sun sensor vector derivatives)
    float m_magRing[EST_WIN + 1][3];
    float m_sunRing[EST_WIN + 1][3];
    float m_gyroRing[EST_WIN + 1][3];
    bool m_sunValidRing[EST_WIN + 1];
    uint32_t m_ringCount;
    float m_resid;
    uint32_t m_residPersist;
    uint32_t m_residClear;
    bool m_gyroFault;
    uint32_t m_rangeBad;
    // aggregated ALLOW counters for the periodic audit summary
    uint32_t m_allowCount[MAX_IDENT][WD_C_CMD_MAX + 1];
    uint16_t m_logRule[MAX_IDENT][WD_C_CMD_MAX + 1];
    uint32_t m_logTick[MAX_IDENT][WD_C_CMD_MAX + 1];
    uint32_t m_bootOk;
    uint32_t m_modeSince;
    int m_safeIdent;
    uint32_t m_suppressed;
    uint8_t m_lastVerdict;
    uint16_t m_lastRule;
    Metrics m_metrics;
};

}  // namespace warden
#endif
