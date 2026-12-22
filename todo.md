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

## Open (found by the campaigns; see docs/results.md)
- [ ] Policy-independent safe identity so an invalid policy does not leave the spacecraft
      uncontrolled (H06). Architecture change: needs approval; then a new freeze and a new held-out set.
- [ ] Faster detection of slow gyro faults (H03 drift, S02 stuck): INV-009 takes minutes.
- [ ] Safe controller: re-acquisition after eclipse when entering SAFE at a high rate (S01/H08 seed 2).
- [ ] Ground model: re-send AUTH_NOMINAL when no acknowledgement is seen (H04 seed 3).
- [ ] Ground-observed mode trace is missing while the core (status relay) is down; relay status from
      the guard directly.
- [ ] Nominal false interventions 12.9/10 orbits (target < 1): INV-005 battery budget should use the
      predicted eclipse energy, not a fixed 2,200 s reserve at all times (needs a new frozen rule set).
- [ ] Start-up F´ health aborts only under WARDEN (2/20 nominal runs): test whether the core's cgroup
      CPU quota (`cpu.max 8000 20000`) causes them; size the quota for F´ start-up.
- [ ] Enforce (not only report) binary hashes at start-up.
- [ ] Run on a real-time target (e.g. RTEMS / embedded Linux board) to measure timing without host noise.
