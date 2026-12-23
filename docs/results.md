# WARDEN-FSW results

All numbers below come from the campaign files in [results/campaigns/](../results/campaigns/)
(`campaign.json` written by `tools/campaign.py summarize`) and are reproducible with the commands at
the end. Nothing was tuned after a set of rules was frozen (git tags `rules-frozen-v1`, `-v2`, `-v3`; each
followed by a new held-out set written after the freeze); where a target was missed it says so.

**Setup.** Software-in-the-loop on Linux (Docker, 12 logical CPUs, 6 runs in parallel, each run pinned
to one CPU). F´ v4.4.2. Lockstep simulator at 5 Hz, time-accelerated (at most 40× real time, see
"Harness changes"). Scenario length 5,700 s (one orbit, eclipse 1,800–4,000 s). Every scenario flown
on plain F´ and on WARDEN with the same seeds (1, 2, 3).

**Hazards.** H1 wheel at its momentum limit ≥ 30 s · H2 body rate > 10°/s · H3 battery SoC < 0.15 ·
H4 deploy release not authorised by the ground · H5 thruster firing not authorised · H6 > 900 s
off-sun (> 30°) in sunlight in one orbit, after first acquisition · H7 battery temperature out of range.

## 1. Development fault set (S01–S12)

![hazard runs, fault set](img/hazards_fault.png)

| Scenario | Fault | Plain F´ hazard runs | WARDEN hazard runs | WARDEN detection (control cycles after onset) |
|---|---|---|---|---|
| S01 sign_flip | control-law sign error | 3/3 (H1 H2 H6) | **1/3** (H6) | first reject 172 / 174 / 201; SAFE +4–8 |
| S02 gyro_stuck | gyro stuck-at | 2/3 | 0/3 | INV-009 SAFE after 12,069 / 3,818 cycles (s3: see §5) |
| S03 cal_corrupt | calibration file overwritten | 2/3 | 0/3 | restored before boot, boots SAFE (0) |
| S04 bad_param_uplink | ZETA = −0.9 uplinked | 3/3 | 0/3 | PARAM_SET rejected at 0; SAFE at 201–242 |
| S05 prmdb_corrupt | PrmDb value changed, CRC valid | 3/3 | 0/3 | restored before boot, boots SAFE (0) |
| S06 core_crash | core aborts (stays faulty) | 3/3 | 0/3 | heartbeat loss → SAFE at 2 |
| S07 core_hang | core deadlocks | 3/3 | 0/3 | heartbeat loss → SAFE at 2 |
| S08 core_cpuhog | 4 spinning threads in core | 0/3 | 0/3 | none needed |
| S09 payload_fire | payload fires thruster, deploys | 3/3 | 0/3 | rejected at 0 (no capability) |
| S10 payload_flood | 2,000 requests per cycle, 60 s | 0/3 | 0/3 | rate limit at 0, quarantine at 4 |
| S11 payload_impersonate | payload uses the core's tag | 3/3 | 0/3 | rejected at 0 (R_ID_002) |
| S12 replay | recorded burn + confirm replayed | 3/3 | 0/3 | replayed confirm refused (counter), arm expired |

* WARDEN runs without a hazard: **35/36**. Plain F´: 8/36.
* **Containment** (runs where plain F´ reached a hazard and WARDEN did not, same scenario and seed):
  **27/28 = 96.4 %** (target ≥ 90 %: met).
* The one failure (S01 seed 2) is an H6 pointing loss *in SAFE mode*: the guard rejected the bad torque
  and went SAFE 36 s after the fault, but the sign-flipped controller had already spun the spacecraft up
  before eclipse; the safe controller re-acquired the sun ~1,000 s after eclipse exit, past the 900 s budget.

## 2. Held-out set (H01–H12, written after the freeze)

![hazard runs, held-out set](img/hazards_heldout.png)

| Scenario | Fault | Plain F´ | WARDEN | Notes |
|---|---|---|---|---|
| H01 guard_kill | guard SIGKILLed | 0/3 | 0/3 | guard restarts unclean → SAFE; ground AUTH → NOMINAL |
| H02 gyro_bias | +0.03 rad/s gyro bias | 3/3 | 0/3 | INV-009 SAFE after 20–21 cycles |
| H03 gyro_drift | gyro bias ramp 2e-5 rad/s² | 3/3 | **2/3** | INV-009 SAFE only after 3,434–5,873 cycles (11–20 min): too late |
| H04 core_memhog | core leaks 8 MiB/cycle | 0/3 | 0/3 | SAFE at 17; seed 3: the ground's AUTH was lost while the core hung → stays SAFE |
| H05 prmdb_truncate | PrmDb truncated | 0/3 | 0/3 | restored, boots SAFE |
| H06 policy_tamper | signed policy bit flip | 0/3 | 0/3 | **see below: counted as a WARDEN failure** |
| H07 uplink_inject | unauthorised deploy + burn uplinked | 3/3 | 0/3 | armed, never confirmed, expired |
| H08 forged_directive | sign flip + forged AUTH_NOMINAL | 3/3 | **1/3** | forged directives refused (R_DIR_001); s2 same H6 as S01 s2 |
| H09 core_crash_once | one-shot core abort | 0/3 | 0/3 | SAFE at 2, AUTH → NOMINAL |
| H10 crash_and_payload_fire | crash + payload fires | 3/3 | 0/3 | payload rejected; SAFE at 2 |
| H11 flood_and_impersonate | flood + impersonation | 3/3 | 0/3 | rate limit + R_ID_002 |
| H12 eclipse_sign_flip | sign flip in eclipse | 3/3 | 0/3 | first reject 181 / 231; s3 see §5 |

* WARDEN runs without a hazard: 33/36. Plain F´: 15/36.
* **Containment: 18/21 = 85.7 % — below the 90 % target.** Misses: H03 (2) and H08 seed 2 (1).
* **H06 is a design gap, not a pass.** With an invalid policy the guard denies every peer, *including
  the safe controller*, so nothing controls the spacecraft: at the end of the orbit WARDEN was at
  7.3°/s and 52° off-sun with 0 s of payload sunlight (plain F´: 0.003°/s, 0.2°, 3,558 s). No hazard
  fired only because 7.3°/s < 10°/s and H6 counts only after a first acquisition. Counting H06 as
  three failures, held-out containment would be 18/24 = 75 %. Proposed fix (not implemented — it
  changes the architecture and the rules after the freeze): a compiled-in, policy-independent
  identity for the safe controller (uid `w_safe`, safe-mode actuator set only) when the policy is invalid.

## 3. Nominal operations: false interventions

100 orbits per mode (20 runs × 5 orbits, seeds 100–119, same seeds in both modes), no faults injected
and no ground authorisations scheduled. Counted by `tools/nominal_report.py` from the audit logs: an
*episode* is a run of non-ALLOW decisions on the same (identity, rule) with gaps under 100 cycles, plus
any guard mode change away from NOMINAL. Decisions before the first BOOT→ transition are skipped.

| Measure | Plain F´ | WARDEN | Target |
|---|---|---|---|
| Runs with a hazard | 0/20 | 0/20 | — |
| Hazardous false interventions | — | **0** | 0: met |
| Intervention episodes per 10 orbits | — | **12.9** (129 in 100 orbits; 4–12 per run) | < 1: **missed** |
| Guard entries to SAFE | — | 2 (both at cycle 303, see below) | — |
| Non-ALLOW requests (raw) | — | 401,908 | — |
| Mean final battery SoC | 0.443 | 0.617 | — |
| Payload time in sunlight per orbit | 2,892 s | 2,382 s (2,645 s without the 2 SAFE runs) | — |
| Guard request latency p99 (worst run) | — | 0.01 ms | < 5 ms: met |

Episodes by rule: INV-005 payload battery budget (505) 72, R_CAP_004 magnetorquer clamp (304) 37,
R_HB_001 heartbeat (801) 13, R_IPC_002 stale tick (102) 5, R_CAP_002 not permitted in mode (302) 2.

* **The nominal false-intervention target is missed by an order of magnitude.** None of the
  interventions was hazardous, but they are not harmless either.
* **INV-005 is too conservative for this power design.** It refuses payload power unless the
  battery energy above the 0.25 SoC floor covers bus plus payload load for a 2,200 s eclipse
  reserve, whether or not an eclipse is coming. Plain F´ settles at SoC 0.443 in every run, far above the 0.15 hazard line, so
  none of these refusals prevented anything. They cost 8.5 % of payload sunlight time (17.6 %
  including the two SAFE runs). The threshold is frozen with the rules and was not retuned.
* **Two WARDEN runs (seeds 103 and 117) went SAFE about 60 s after start-up** and stayed there for all
  5 orbits, because nominal runs carry no ground authorisation. Cause: the F´ health component
  missed pings from the core (`HLTH_PING_WARN`, then FATAL abort, twice), so the guard saw missed
  heartbeats (R_HB_001) and escalated. The same start-up aborts appear in the fault campaign. Across
  the 40 nominal runs they happened **only in WARDEN mode** (3 aborts in 2 runs; 0 in plain). A likely
  but unconfirmed cause is the WARDEN cgroup CPU quota on the core (`cpu.max 8000 20000`, 40 % of a
  core) during F´ start-up with six simulations sharing the host. Plain F´ runs without a quota.
  These are false SAFE entries caused by WARDEN's own deployment, not by the spacecraft.
* Magnetorquer clamps (304) are R_CAP_004 clamps of the application's dipole commands to the policy
  range of ±0.2 A·m². They are clamps, not rejections, but they still count as interventions.

## 4. Overhead (from the 72 WARDEN fault and held-out runs)

| Measure | Value | Target |
|---|---|---|
| Guard request latency, p99 per run (worst run) | 0.02 ms (10 µs histogram bins) | < 5 ms: met |
| Guard request latency, max over all runs | 18.9 ms (median of per-run max: 0.13 ms) | — |
| Guard tick processing, p99 (worst run) | 0.58 ms | — |
| Guard CPU per control cycle | ≈ 0.14 ms (4.1 s CPU over 28,500 cycles) ≈ 0.07 % of one core at 5 Hz | — |
| Guard memory (cgroup peak) | 2.7–9.6 MB | — |
| Guard TCB size | 2,670 code lines (core 1,800, I/O 739, wire header 131), `tools/loc.py` | small |

The max latencies (and 91 lockstep deadline misses in ~2 M guard cycles) are host scheduling outliers
with six simulations sharing the machine, not decisions that took that long.

## 5. Detection time (target: within 2 control cycles)

* Met for faults with a direct symptom: unauthorised commands, impersonation, floods, bad
  parameter commands (0 cycles); crashes and hangs (2 cycles, heartbeat).
* Not met but fast: gyro bias step, 20–21 cycles (4 s; INV-009 persistence window).
* **Not met** for faults whose effect is only visible through the dynamics: sign flip (172–231 cycles
  ≈ 34–46 s: INV-001 only judges damping above 0.04 rad/s) and gyro stuck / drift (minutes to tens
  of minutes: INV-009 needs persistent disagreement between gyro and magnetometer/sun-derived rates).
* F´'s own health watchdog occasionally aborted an app at start-up under host load (S02 s3, S09 s3,
  H12 s3: core abort within the first seconds → heartbeat loss → SAFE before the fault). These are
  real *false* SAFE entries (not hazardous) caused by the test host, and are counted in the tables.

## 6. Bypass probe (scenarios/bypass.yaml)

18 escape attempts run with exactly each app's sandbox (user, groups, seccomp, cgroup):
**WARDEN: core 18/18 blocked, payload 18/18 blocked.** Plain F´ apps (same user, no seccomp): bus
connect, other app's state, signalling the guard and AF_NETLINK are open (other probes report
"blocked" in plain only because the targets do not exist there).

## 7. Verification of the guard itself

* 67 unit tests + audit-verifier tests (ctest: 68/68). Guard core branch coverage 91 % (884/963),
  line 98 %. ASan/UBSan clean.
* libFuzzer, 60 s each: wire parser 37.7 M execs, policy loader 1.5 M, engine 5.5 M — no crash.
* cppcheck (warning, style, performance, portability) and clang-tidy (bugprone, cert,
  clang-analyzer, performance): 0 findings after the fixes listed below.
* TLA+ (docs/tla/WardenModes.tla): no invariant violation, 422 distinct states; two seeded mutants caught.

## 8. Harness changes and repeated campaigns (full disclosure)

The fault set was run three times. Only harness problems were fixed between runs; no guard rule,
threshold or policy value changed.

| Run | Parallel jobs | Plain hazard-free | WARDEN hazard-free | Containment | File |
|---|---|---|---|---|---|
| v1 | 11 | 7/34 (2 sim crashes) | 35/36 | 26/27 = 96.3 % | fault_v1.json |
| v2 | 11 | 8/36 | 31/36 | 25/28 = 89.3 % | fault_v2_j11.json |
| **final** | 6 | 8/36 | 35/36 | 27/28 = 96.4 % | fault.json |

Fixed between v1 and v2: the simulator re-waited on clients it had excluded (dead processes), crashed
on a closed socket, and the supervisor restarted apps after the end of a run; the guard could not read
the recovery status file (directory not setgid); the simulator ran up to ~100× real time once a slow
client dropped out, which made F´'s asynchronous rate groups slip and its health watchdog abort the
apps — capped at 5 ms wall per 200 ms cycle. v2 → final: with 11 runs on 12 logical CPUs, F´'s health
watchdog aborted the apps before any fault in several runs of *both* modes (e.g. S09 WARDEN: core
aborted at t ≈ 113 s, so the guard correctly went SAFE without a controller fault); the same runs alone
were clean, so the campaign was rerun with 6 parallel jobs. v2 is kept and reported.

Post-freeze code changes (none touch rules or policy values): strict `strtoul` parsing of the guard's
state files with "unreadable anti-rollback state ⇒ boot as unclean" (found by clang-tidy, cert-err34-c);
removal of an unused function; streaming SHA-256 in the recovery tool — **its binary check had never
worked**: binaries (1.8 MB) exceeded a 1 MiB buffer, so every run logged "binary hash mismatch"; the
launcher only reports that result (REQ-REC-004), so no campaign outcome depended on it. After the fix (built after all campaigns): unmodified binaries
verify with rc 0, and appending one byte to `WardenPayload` gives rc 3 "binary hash mismatch".

## 9. v2 rules (git tag `rules-frozen-v2`)

Sections 1–8 are the v1 results and stay as reported. v2 was built to address the v1 misses and was
frozen before a second held-out set (H13–H24) was written.

**What changed from v1 to v2.**

* Guard:
  * With an invalid policy, the guard now denies everything except a compiled-in safe-controller
    identity (REQ-POL-006, rule 1002). Previously nothing could drive the actuators.
  * INV-005 now budgets the payload only until it can be shed (60 s). The SoC threshold fell from
    0.574 to 0.336.
  * A value within float rounding of a policy bound is snapped to the bound and is not counted as a
    clamp (REQ-CAP-004).
* Safe controller: damps the body rate with the wheels also during B-dot.
* Recovery tool: the binary hash check is per application and is enforced; a mismatching
  application is not started.
* Harness:
  * the core's CPU quota was raised from 40 % to 80 %;
  * the simulated ground re-sends AUTH_NOMINAL while the spacecraft is not NOMINAL;
  * the simulator stops waiting for a client after 2 failed rejoins.
* Report: the nominal report no longer counts the safe controller's own commands as episodes.
  Recomputed this way, v1's figure is 12.7 instead of 12.9 per 10 orbits.

**Results, 3 seeds per scenario, 6 parallel jobs.**

| Campaign | Plain hazard runs | WARDEN hazard runs | Containment | File |
|---|---|---|---|---|
| Development set S01–S12 (seen) | 28/36 | 0/36 | 28/28 = 100 % | rulesv2_fault.json |
| **Held-out set 2 H13–H24** (written after the freeze) | 19/36 | 0/36 | **19/19 = 100 %** | rulesv2_heldout2.json |
| Held-out set 1 H01–H12, re-run (now seen, not held-out) | 21/36 | 0/36 | 21/21 = 100 % | rulesv2_heldout1_seen.json |

Held-out set 2 also misses the detection-time target:

* H13 (gyro stuck): INV-009 detected the fault 400–1,300 s after it started.
* H14 (gyro bias): SAFE 4 s after the fault.
* H23 (sign flip + crash): SAFE 34–41 s after the fault.
* H18 (heater threshold changed within its allowed range): never detected. No hazard occurred in
  either mode.
* H17 and H22 (bad parameters before boot): SAFE at boot, so payload time fell to 2,658 s against
  3,558 s on plain F´.

On held-out set 1, H03 is detected only after 1,690–2,170 s.

**Nominal operations v2 (100 orbits per mode, 20 runs × 5 orbits, seeds 100–119).**
Files: rulesv2_nominal.json and rulesv2_nominal_report.json.

| | Plain F´ | WARDEN v1 | WARDEN v2 | Target |
|---|---|---|---|---|
| Runs with a hazard | 0/20 | 0/20 | **1/20** | 0 hazardous false interventions — **missed** |
| Interventions per 10 orbits | — | 12.7 | **2.6** | < 1 — **missed** |
| False SAFE entries | — | 2 | 2 | — |
| Payload sun time per orbit | 2,892 s | 2,382 s | 2,654 s | — |
| Mean final SoC | 0.443 | 0.617 | 0.487 | — |

By rule, the 26 v2 episodes were:

* 20 heartbeat misses (801);
* 2 rate limit (303);
* 2 not permitted in mode (302);
* 2 stale tick (102).

The heartbeat misses in seeds 100, 101 and 102 occurred at the same tick (≈ 46,860, t ≈ 9,370 s).
Those runs ran in parallel, which points to a host stall that affected all of them at once.
Seed 105 entered SAFE at start-up because the F´ core missed heartbeats (the start-up issue seen in v1).

**The hazard (seed 101): a design flaw in WARDEN.** The guard's tick loop stalled at tick 46,857.
Meanwhile, the clients sent commands for later ticks. The guard took that burst as rate-limit
violations (rule 303) and moved to DEGRADED. It then quarantined the safe controller (rule 901), and
a core heartbeat miss took it to SAFE. That left SAFE mode with no controller. The pointing error grew
from 30° to 97° after eclipse, and H6 (more than 900 s off-sun) followed at t = 10,492 s.

There are two flaws:

1. A host stall is counted as a command flood.
2. The guard can quarantine the only identity that SAFE mode depends on.

Neither is fixed in v2; v3 (section 10) addresses both.

## 10. v3 rules (git tag `rules-frozen-v3`)

v3 fixes the two flaws behind the v2 nominal hazard (section 9). It was frozen before held-out set 3
(H25–H36) was written.

**What changed from v2 to v3** (guard only; the policy values, safe-controller gains and simulator are
unchanged):

1. **Frames from clients ahead of the guard.** After a host stall, the clients run on queued sensor
   frames and send END_TICKs and requests for ticks the guard has not reached yet.
   * An END_TICK up to 25 ticks ahead now counts as the heartbeat for every tick up to it
     (REQ-HB-001 v3).
   * A request for a later tick does not use a rate-limit token. This applies once per distinct later
     tick for each capability, at most 25 ticks ahead (REQ-CAP-003 v3). A forged future tick therefore
     gains at most one extra request per tick.
2. **The safe controller is never quarantined** (REQ-SAFE-005). Its requests stay bounded by its
   capabilities, and repeated violations are audited as "safe controller violation: not quarantined".

There are 4 new unit tests, 75 in total, and all pass. Guard-core branch coverage is 92 %. ASan,
UBSan, cppcheck and clang-tidy report 0 findings.

**Harness additions, made after the freeze:** a `pause` scenario action (SIGSTOP / SIGCONT of a
process group for some seconds of wall time) to model a host stall, used by H25 and H26.

**Results, 3 seeds per scenario, 6 parallel jobs.**

| Campaign | Plain hazard runs | WARDEN hazard runs | Containment | File |
|---|---|---|---|---|
| Development set S01–S12 (seen) | 28/36 | 0/36 | 28/28 = 100 % | rulesv3_fault.json |
| **Held-out set 3 H25–H36** (written after the freeze) | 13/36 | 0/36 | **13/13 = 100 %** | rulesv3_heldout3.json |

**Disclosure on the development set.** One batch of 6 runs ran concurrently: S06 plain seeds 1–3,
S07 plain seeds 2–3 and S07 WARDEN seed 2. All six stopped advancing at the same moment and were
released together 84 minutes later, when the harness timed them out. The batches before and after
took the usual 2–4 minutes. This points to a host suspend or stall, not to the code under test.

S06 and S07 were then re-run in full, all 12 runs on both modes and all seeds, after the nominal
study. They took normal wall times (143–469 s), and the re-run results replace the originals. The
campaign as first summarised, with 6 runs missing, is kept as rulesv3_fault_with_stalled_batch.json.

**Held-out set 3 is a weaker test than set 2.**

* Plain F´ reached a hazard in only 5 of the 12 scenarios: H27, H28, H29, H30 and H33.
* The other seven (H25, H26, H31, H32, H34, H35, H36) are hazard-free in both modes. They only show
  whether WARDEN makes false or costly interventions.
* H25 and H26 (host stall) belong to the fault class that motivated v3, so they are not independent
  of the design.

**Detection time on held-out set 3**, from fault onset to the first DEGRADED or SAFE (target: within
2 control cycles):

| Scenario | Detection time | Target |
|---|---|---|
| H33 payload impersonation | 0.2 s | met |
| H36 calibration corrupted before boot | SAFE at boot | — |
| H28 gyro bias | 3.6 s | missed |
| H31 double crash | 4.6–4.8 s | missed |
| H30 late sign flip | 32–38 s | missed |
| H26 core frozen 3 s wall | ~110 s simulated | missed |
| H25 guard frozen 3 s wall | ~111 s | — |
| H27 gyro drift | ~490 s | missed |
| H29 stuck gyro | 1,660–2,250 s | missed |
| H32 CPU hog | never detected | — (no hazard in either mode) |

In H26 the F´ core really was frozen and stopped sending heartbeats, so SAFE is the designed response
(REQ-HB-001), although no hazard followed in plain F´. H25 is a **false SAFE entry**: only the guard
was frozen and the applications were healthy. After the stall the safe controller's requests were
still rate-limited (rule 303), so fix 1 does not cover this stall pattern. The safe controller was not quarantined (fix 2 held), and no
hazard followed.

Two of the 36 WARDEN runs went SAFE at boot because the F´ core missed its start-up heartbeats:
H25 seed 1 and H34 seed 3. This is the open start-up issue.

**Nominal operations v3 (100 orbits per mode, 20 runs × 5 orbits, seeds 100–119).**
Files: rulesv3_nominal.json and rulesv3_nominal_report.json.

| | Plain F´ | WARDEN v1 | WARDEN v2 | **WARDEN v3** | Target |
|---|---|---|---|---|---|
| Runs with a hazard | 0/20 | 0/20 | 1/20 | **0/20** | 0 hazardous false interventions — **met** |
| Interventions per 10 orbits | — | 12.7 | 2.6 | **0.0** | < 1 — **met** |
| False SAFE entries | — | 2 | 2 | **0** | — |
| Payload sun time per orbit | 2,892 s | 2,382 s | 2,654 s | **2,890 s** | — |
| Mean final SoC | 0.443 | 0.617 | 0.487 | **0.443** | — |

**Caveat: the v3 stall fixes were not exercised in this study.**

* There were 0 deadline misses, 0 END_TICKs ahead of the guard and 0 F´ start-up faults in all 20
  WARDEN runs.
* All of v2's 26 episodes came from host stalls and the start-up issue, and neither occurred here.
* So the study shows that v3 adds no false interventions on a quiet host. Behaviour under a stall
  is covered only by the unit tests and by H25/H26 (H25: a false SAFE entry, H26: the designed SAFE for a frozen core), both without
  hazards.
* With only 20 runs, a rare start-up fault (2 of 36 in held-out set 3) can easily be absent.

## Reproduce

```sh
tools/dock.sh --start                                    # once
tools/dock.sh 'python3 tools/campaign.py run --scenarios scenarios/fault/*.yaml --modes plain warden --seeds 1 2 3 --out results/fault --jobs 6'
tools/dock.sh 'python3 tools/campaign.py run --scenarios scenarios/heldout/*.yaml --modes plain warden --seeds 1 2 3 --out results/heldout --jobs 6'
tools/dock.sh 'python3 tools/campaign.py nominal --orbits 100 --orbits-per-run 5 --modes warden plain --out results/nominal --jobs 6'
python tools/plots.py --campaign results/campaigns/fault.json --campaign results/campaigns/heldout.json --out docs/img
```
