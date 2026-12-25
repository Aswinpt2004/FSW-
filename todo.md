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
- [x] v3 (`rules-frozen-v3`) and held-out set 3 (H25–H36): 13/13 contained.
  - Frames from clients ahead of a stalled guard count as heartbeats and do not use rate-limit
    tokens.
  - The safe controller is never quarantined.
  - v3 nominal: 0 interventions per 10 orbits and 0 hazards.
- [x] v2 (`rules-frozen-v2`) and held-out set 2 (H13–H24): 19/19 contained.
  - Compiled-in safe-controller fallback when the policy is invalid (REQ-POL-006).
  - INV-005 budgets the payload only until it can be shed. v2 nominal: 2.6 interventions per
    10 orbits (v1: 12.7).
  - The safe controller damps with the wheels during B-dot.
  - The ground model re-sends AUTH_NOMINAL.
  - Binary hashes are enforced per application.
  - The core CPU quota is 80 %.
- [x] Web console (tools/webui): local, offline UI and API over the campaigns, scenarios, policy, run
      logs and jobs (build + tests, fly, bypass probe, cancel), audit verification, docs and video.
      Tests: tests/tools/test_webui.py (no Docker) and tools/webui/check_live.py (real container jobs).

## Open (found by the campaigns; see docs/results.md)
- [ ] False SAFE entry when the guard itself is stalled (H25). After the stall, the safe
      controller's requests are still rate-limited (303), so v3 fix 1 does not cover that pattern.
- [ ] Stall handling is untested in a long nominal study: the v3 100-orbit study saw no stalls. Add
      injected stalls to a nominal study.
- [ ] Held-out set 3 is weak: 7 of 12 scenarios have no hazard in plain F´ either. Write harder
      scenarios.
- [ ] Faster detection of slow gyro faults (H03, H27 drift; H13, H29 stuck; S02): INV-009 takes minutes.
- [ ] Not detected: in-range bad parameters (H18 heater threshold) and a CPU-hogging core (H32).
- [ ] Start-up F´ health aborts under WARDEN still occur (1/20 v2 nominal runs; 2/36 held-out set 3 runs).
- [ ] Ground-observed mode trace is missing while the core (status relay) is down; relay status from
      the guard directly.
- [ ] Run on a real-time target (e.g. RTEMS / embedded Linux board) to measure timing without host noise.
