# todo

## Done
- [x] Phase 0 — prior art, threat model, design, requirements (docs/)
- [x] Phase 1 — F´ v4.4.2 baseline (WardenCore, WardenPayload), lockstep simulator, supervisor, wlaunch
- [x] Phase 2 — fault injection S01–S12, plain F´ baseline
- [x] Phase 3 — guard identity (SO_PEERCRED), signed default-deny policy, capabilities
- [x] Phase 4 — invariants INV-001..009, two-stage ARM/CONFIRM, authenticated directives
- [x] Phase 5 — safe controller (C), mode manager, recovery A/B store
- [x] Phase 6 — hash-chained audit + verifier, seccomp/cgroups, fuzzing, TLA+, cppcheck/clang-tidy, CI
- [x] Phase 7 — fault campaign, rules frozen (`rules-frozen-v1`), held-out H01–H12, results, demo, video
- [x] v2 (`rules-frozen-v2`) and held-out set 2 (H13–H24): 19/19 contained.
  - Compiled-in safe-controller fallback when the policy is invalid (REQ-POL-006).
  - INV-005 budgets the payload only until it can be shed. v2 nominal: 2.6 interventions per
    10 orbits (v1: 12.7).
  - The safe controller damps with the wheels during B-dot.
  - The ground model re-sends AUTH_NOMINAL.
  - Binary hashes are enforced per application.
  - The core CPU quota is 80 %.

## Open (found by the campaigns; see docs/results.md)
- [ ] **v2 nominal hazard (seed 101):** after a host stall, the clients' commands for later ticks
      were counted as rate-limit violations (303). The guard then quarantined the safe controller
      (901), so SAFE mode had no controller and H6 followed. Fixes:
  - [ ] do not count commands for ticks the guard has not reached;
  - [ ] never quarantine the safe identity while in SAFE;
  - [ ] tolerate a host-wide stall in the heartbeat check.

  These change rules, so they need a new freeze, a new held-out set and a new nominal study.
- [ ] Nominal false interventions are still 2.6 per 10 orbits (target < 1). Most are heartbeat misses
      during host stalls.
- [ ] Faster detection of slow gyro faults (H03 drift, H13 stuck, S02): INV-009 takes minutes.
- [ ] In-range bad parameters are not detected (H18 heater threshold).
- [ ] Start-up F´ health aborts under WARDEN still occur (1/20 v2 nominal runs, seed 105).
- [ ] Ground-observed mode trace is missing while the core (status relay) is down; relay status from
      the guard directly.
- [ ] Run on a real-time target (e.g. RTEMS / embedded Linux board) to measure timing without host noise.
