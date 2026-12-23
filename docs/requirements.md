# WARDEN-FSW requirements and traceability

Each requirement has an ID, the rule ID that appears in the audit log and telemetry (`guard/src/core/types.hpp`),
its rationale, where it is implemented and how it is verified. Unit tests are in `tests/guard/` (GoogleTest
names `Suite.Test`), system tests are scenarios in `scenarios/` run by `tools/campaign.py`, the mode model is
`docs/tla/WardenModes.tla` (TLC). Limits are values in `policy/policy.yaml`, not code constants.

Verification status refers to the state at the time of the last results report (`docs/results.md`).

## Isolation (REQ-ISO)

| ID | Requirement | Rationale | Implementation | Verification |
|---|---|---|---|---|
| REQ-ISO-001 | Each process runs as its own Linux user; only the guard's user can reach the actuator bus. | Without this an application can bypass every check. | `tools/warden_run.py` (users, socket modes, `w_act` group) | `scenarios/bypass.yaml` probe "connect actuator bus directly" |
| REQ-ISO-002 | Applications run with `no_new_privs` and a seccomp filter that denies ptrace, mount, bpf, setuid family, raw/netlink sockets. | Removes the usual privilege-escalation and inspection paths. | `tools/wlaunch/wlaunch.cpp` | bypass probe (ptrace, setuid, mount, AF_PACKET, AF_NETLINK) |
| REQ-ISO-003 | Each process has its own cgroup with memory, CPU and pid limits; applications cannot change them or leave their cgroup. | Resource exhaustion in one application must not starve the guard. | `warden_run.py` `SANDBOX` | bypass probe; S08 |
| REQ-ISO-004 | Keys, the signed store and the guard's state are not readable/writable by applications. | Key theft would allow forged directives; store writes would defeat recovery. | file modes in `_provision_warden` | bypass probe (6 file probes) |
| REQ-ISO-005 | Applications cannot signal or trace the guard. | | separate uids + seccomp | bypass probe |
| REQ-ISO-006 | Identity is taken from the OS (`SO_PEERCRED`), never from message content. | Message fields can be forged. | `guard/src/main.cpp` `acceptAll` | S11; `EngineTest.PayloadImpersonationQuarantinesPayload` |

## IPC (REQ-IPC) and identity (REQ-ID)

| ID | Rule | Requirement | Implementation | Verification |
|---|---|---|---|---|
| REQ-IPC-001 | R-IPC-001 (101) | Frames are fixed-size; magic, version, type, exact length, enums and tag charset are validated before use; malformed frames are rejected and counted as violations. | `core/wire.cpp`, `Engine::onMalformed` | `Wire.*`, `EngineTest.MalformedFramesCountAsViolations`, fuzz `fuzz_wire` |
| REQ-IPC-002 | R-IPC-002 (102) | Requests older than `sensor_stale_ticks` are rejected. | `Engine::onRequest` | `EngineTest.ModeRequestStaleAndNonFinite` |
| REQ-IPC-003 | — | No pointer into packed wire structures is dereferenced (alignment). | aligned copies in engine and safe controller | UBSan run of all unit tests |
| REQ-IPC-004 | — | Each lockstep tick has a wall-clock deadline (guard 40 ms, sim 80 ms); a silent application cannot stall the guard. | `main.cpp` loop | `deadline_miss` metric in all runs |
| REQ-ID-001 | R-ID-001 (201) | Connections from users not in the policy are refused and logged. | `acceptAll` | audit log of invalid-policy run; `EngineTest.UnknownIdentityRejected` |
| REQ-ID-002 | R-ID-002 (202) | A request whose component tag is not owned by the caller's identity is an impersonation: ESCALATE (critical → SAFE, non-critical → quarantine). | `Engine::onRequest` | `EngineTest.PayloadImpersonationQuarantinesPayload`, `CoreImpersonationGoesSafe`, S11 |
| REQ-ID-003 | R-ID-003 (203) | A quarantined identity is rejected until ground AUTH_NOMINAL; a quarantined payload identity has payload power forced off. | `onRequest`, `endTick` | `PayloadImpersonationQuarantinesPayload`, `AuthNominalRequiresHealthyCritical` |

## Policy (REQ-POL)

| ID | Rule | Requirement | Implementation | Verification |
|---|---|---|---|---|
| REQ-POL-001 | R-POL-001 (1001) | Default deny: anything not in the policy is rejected; with no valid policy the guard is SAFE and accepts no application (except the fallback in REQ-POL-006). | `Engine::init`, `onRequest` | `EngineTest.InvalidPolicyIsDefaultDenyAndSafe`; the first WARDEN integration run (policy missing → SAFE, all peers refused) |
| REQ-POL-002 | R-POL-001 | The policy is Ed25519-signed by the ground; the guard verifies the signature before parsing. | `main.cpp loadPolicy`, `auth.cpp` | `Auth.Ed25519AndHashAndNonce`; held-out policy-tamper scenario |
| REQ-POL-003 | R-POL-001 | The parser is strict (bounded size/lines, printable ASCII, unique names/tags/users/caps/params, all limits present, unknown statements rejected) and never allocates. | `core/policy.cpp` | `Policy.*` (6 tests), fuzz `fuzz_policy` |
| REQ-POL-004 | R-POL-001 | Policy version must not be lower than the highest version accepted before (anti-rollback, persisted). | `loadPolicy` | held-out policy-rollback scenario |
| REQ-POL-005 | — | The source policy is validated against `policy/policy.schema.json` before compiling. | `tools/policy_compile.py` | provisioning |
| REQ-POL-006 | R-POL-002 (1002) | *(v2)* With no valid policy the guard accepts exactly one compiled-in identity, the safe controller (user `w_safe`, tag `safe`), for wheel torque, magnetorquer dipole and heater power within compiled-in limits equal to the policy's safe capabilities, and payload power off; continuous values are clamped, payload-on is rejected. Everyone else stays denied. | `Engine::onFallbackRequest`, `endTickFallback`, `main.cpp acceptAll` | `EngineTest.InvalidPolicyFallbackSafe*`; held-out policy-tamper scenarios |

## Capabilities (REQ-CAP) and parameters (REQ-PRM)

| ID | Rule | Requirement | Verification |
|---|---|---|---|
| REQ-CAP-001 | R-CAP-001 (301) | A (tag, command) pair without a capability is rejected and counted. | `NoCapabilityThenRepeatedViolationsGoSafe`, S09 |
| REQ-CAP-002 | R-CAP-002 (302) | Commands are allowed only in the modes listed for the capability; in SAFE/RECOVERY/BOOT application requests are expected to be refused and are not counted. | `ModeMaskInDegraded`, `SafeModeRejectionsAreRateLimitedInAudit` |
| REQ-CAP-003 | R-CAP-003 (303) | Each capability has a token-bucket rate limit (burst = 1 s). *(v3)* A request for a later tick than the guard's own, at most 25 ticks ahead, does not use a token. This applies once per distinct later tick for each capability, so a stalled guard's backlog is not read as a flood. | `PayloadFloodIsRateLimitedThenQuarantined`, `RequestsAheadOfStalledGuardAreNotAFlood`, S10 |
| REQ-CAP-004 | R-CAP-004 (304) | Arguments outside the policy range: continuous commands are CLAMPed, discrete commands are REJECTed (never clamped). *(v2)* A continuous value within float rounding of a bound (relative 1e-5) is set to the bound without a verdict. | `ContinuousClampedDiscreteRejected` |
| REQ-CAP-005 | R-CAP-005 (305) | Non-finite arguments are rejected (NaN passes every `<`/`>` comparison). | `ModeRequestStaleAndNonFinite` (bug found and fixed by this test) |
| REQ-PRM-001 | R-PRM-001 (601) | Parameter changes reported by applications must use a known id and a value inside the policy range; every accepted change is logged. Note: F´ applies the parameter inside the application; the guard sees an advisory report and relies on invariants for protection. | `ParamSet`, `ParamValueAboveRangeAndDeployOutput`, S04 |
| REQ-MODE-001 | R-MODE-001 (701) | Applications cannot request a mode change. | `ModeRequestStaleAndNonFinite` |

## Invariants (REQ-INV)

| ID | Rule | Requirement | Rationale | Verification |
|---|---|---|---|---|
| REQ-INV-001 | R-INV-001 (501) | Above `rate_damping_threshold` (0.04 rad/s) wheel torque must not add rotational energy (τ·ω ≤ 0.05·|τ||ω|); violating torque is REJECTed and zero is substituted. | A detumble/hold controller always opposes large rates; a sign error does the opposite. | `Inv001DampingSign`, `Inv001SignFlipEscalatesWithinFiveCycles`, S01, S04 |
| REQ-INV-002 | R-INV-002 (502) | Body rate above `rate_envelope` (0.14 rad/s) → SAFE. | Beyond what nominal detumble needs. | `Inv002RateEnvelope` |
| REQ-INV-003 | R-INV-003 (503) | Wheel torque that would drive a wheel's momentum beyond `wheel_h_limit` (80 %) is clamped to zero on that axis. | Prevents wheel saturation (H1). | `Inv003WheelMomentumAndInv004Slew` |
| REQ-INV-004 | R-INV-004 (504) | Wheel torque change per tick is limited to `torque_slew`. | Bounds actuator stress from erratic output. | `Inv003WheelMomentumAndInv004Slew` |
| REQ-INV-005 | R-INV-005 (505) | Payload power ON only if, with the payload shed, the battery keeps the bus through the longest eclipse above `soc_floor` (*v2:* need = bus·eclipse_reserve + payload·60 s; v1 charged the payload for the whole eclipse); rejected (held OFF), not counted. | Power safety (H3). | `Inv005PayloadPowerBudget` |
| REQ-INV-007 | R-INV-007 | (reserved) Sensor data staleness is enforced by the lockstep loop and R-IPC-002. | | |
| REQ-INV-008 | R-INV-008 (508) | Magnetometer magnitude outside [mag_min, mag_max] or gyro outside ±gyro_range for 2 ticks → SAFE. | Physically impossible readings. | `Inv008SensorRange`, `Inv008GyroOutOfRangeHitsEnvelopeFirst`, `MagTooStrongAndEclipseEstimator` |
| REQ-INV-009 | R-INV-009 (509) | The gyro's component perpendicular to the magnetic field (and to the sun vector when lit) must agree with the rate derived from vector derivatives within `gyro_consistency` for `gyro_consistency_ticks`; otherwise latch a gyro fault → SAFE; AUTH_NOMINAL is refused while latched. | Independent check of the sensor the application controller depends on. | `Inv009ConsistentGyroNoFault`, `Inv009StuckGyroDetected`, `BootBlockedByGyroFault`, S02 |

## Two-stage commanding (REQ-2S)

| ID | Rule | Requirement | Verification |
|---|---|---|---|
| REQ-2S-001 | R-2S-001 (401) | Hazardous commands (thruster, deploy) without the ARM flag are rejected and counted. | `TwoStageWithoutArmIsAViolation` |
| REQ-2S-002 | R-2S-002 (402) | An ARM creates a single pending slot with a random nonce, reported in authenticated STATUS; a second ARM while pending is refused. | `TwoStageArmConfirmExecute` |
| REQ-2S-003 | R-2S-003 (403) | Execution requires a ground CONFIRM directive carrying the nonce; the nonce is single-use. | `TwoStageArmConfirmExecute`, S12 |
| REQ-2S-004 | R-2S-004 (404) | A pending command expires after `arm_timeout_s`, and is dropped on any mode change. | `TwoStageExpiresAndRevalidates`, `ArmedCommandDroppedOnModeChange`, TLA+ `ArmedOnlyNominal` |
| REQ-2S-005 | R-2S-005 (405) | At confirmation the guard re-validates: mode NOMINAL, no gyro fault, rate below 0.02 rad/s. | `TwoStageExpiresAndRevalidates`, TLA+ `ExecuteOnlyHealthy` |

## Ground directives (REQ-DIR) and modes (REQ-MODE)

| ID | Rule | Requirement | Verification |
|---|---|---|---|
| REQ-DIR-001 | R-DIR-001 (1101) | Directives carry HMAC-SHA256 (truncated to 16 bytes) over a domain-separated message with the ground key; invalid MAC → rejected. | `Auth.DirectiveMacRoundTripAndTamper`, `Auth.KnownAnswerMatchesPythonGround`, `DirectiveMacAndReplay` |
| REQ-DIR-002 | R-DIR-002 (1102) | The counter must be greater than the last accepted one (persisted across guard restarts). | `DirectiveMacAndReplay`, S12 |
| REQ-DIR-003 | R-DIR-003 (1103) | Directives with failed preconditions are refused but consume the counter. | `DirectiveMacAndReplay`, `RecoverAndPromote` |
| REQ-DIR-004 | — | Only the critical (command-handling) identity may relay directives. | `main.cpp handleFrame` |
| REQ-MODE-002 | — | BOOT → NOMINAL only after `boot_ticks` consecutive heartbeats from every heartbeat identity and no sensor fault; BOOT timeout → SAFE. | `BootToNominalNeedsHeartbeatsFromAll`, `BootTimeoutGoesSafe` |
| REQ-MODE-003 | R-DIR-004 | SAFE/DEGRADED → NOMINAL only by ground AUTH_NOMINAL, and only if the critical application is alive and no sensor fault is latched. | `AuthNominalRequiresHealthyCritical`, TLA+ `OnlyGroundReturnsToNominal` |
| REQ-MODE-004 | — | In BOOT/SAFE/RECOVERY only the safe controller's outputs reach attitude actuators; payload power is forced off. | `CoreImpersonationGoesSafe`, `RecoverAndPromote`, TLA+ `NoPolicyNoAuthority`, `GyroFaultProtected` |
| REQ-MODE-005 | R-GRD-001 (1401) | After an unclean guard restart the guard starts in SAFE. | `UncleanRestartAndRestoreGoSafe`; held-out guard-kill scenario |
| REQ-MODE-006 | R-ESC-001 (901) | `violations_to_safe` counted violations within `violation_window_ticks` → escalate (critical → SAFE, non-critical → quarantine); counted at most once per (identity, command, rule) per tick. | `NoCapabilityThenRepeatedViolationsGoSafe`, `ViolationsOutsideWindowDoNotEscalate`, `ManyDistinctViolationsInOneTick` |
| REQ-HB-001 | R-HB-001 (801) | `heartbeat_miss_ticks` consecutive missing END_TICKs: critical → SAFE, non-critical → DEGRADED. The I/O loop stops waiting for a dead identity. *(v3)* An END_TICK for a later tick, at most 25 ticks ahead, counts as the heartbeat for every tick up to it, because clients run ahead of a stalled guard. | `CoreHeartbeatLossGoesSafeAndResumes`, `PayloadHeartbeatLossDegrades`, `HeartbeatsAheadOfStalledGuardCount`, `HeartbeatTooFarAheadIgnored`, S06, S07 |

## Recovery (REQ-REC)

| ID | Rule | Requirement | Verification |
|---|---|---|---|
| REQ-REC-001 | R-REC-001 (1201) | Before each application start, working copies of persistent state are compared with the active slot's authenticated manifest and restored on mismatch; the other slot is used if the active one fails its own check. An unexpected restore puts the guard in SAFE. | S03, S05; `UnexpectedRestoreGoesSafe` |
| REQ-REC-002 | R-REC-002 (1202) | Ground RECOVER (from SAFE) → RECOVERY → restore → SAFE. Never directly to NOMINAL. | `RecoverAndPromote`, TLA+ `RecoveryNeverToNominal` |
| REQ-REC-003 | R-REC-002 | PROMOTE only by ground directive, in NOMINAL, with no violation in the last `promote_quiet_ticks`; never automatic. | `RecoverAndPromote`, TLA+ `PromoteOnlyQuietNominal` |
| REQ-REC-004 | — | Binary hashes are checked against the manifest at each start. *(v2)* A mismatch is enforced: the launcher does not start that application (the guard then goes SAFE for a critical one); restoring binaries from a read-only image is not implemented. | recovery.log in every WARDEN run |

## Audit (REQ-AUD) and authentication (REQ-AUTH)

| ID | Requirement | Verification |
|---|---|---|
| REQ-AUD-001 | Every non-ALLOW decision, every mode change, directive and parameter change is recorded; periodic ALLOWs are summarised every 25 ticks; repeats of the same uncounted outcome are re-logged at most every 25 ticks. | `PeriodicAllowsAreSummarised`, `SafeModeRejectionsAreRateLimitedInAudit`, `PayloadFloodIsRateLimitedThenQuarantined` |
| REQ-AUD-002 | Records are hash-chained (BLAKE2b-256); the head (seq, hash) is written atomically. | `Audit.ChainLinksAndRecomputes`, `tests/tools/test_audit_verify.py` |
| REQ-AUD-003 | `tools/audit_verify.py` detects edited, deleted, reordered, partially written and truncated records. | `test_edit_detected`, `test_delete_detected`, `test_reorder_detected`, `test_partial_last_record_detected`, `test_truncation_detected_by_head` |
| REQ-AUD-004 | The audit head (seq + 8-byte hash prefix) is reported in MAC-authenticated STATUS so the ground holds an anchor; truncating log and head together, or rewriting the unkeyed chain, is detected only against that anchor. | `test_truncate_log_and_head_needs_external_anchor`, `test_full_rewrite_needs_external_anchor` |
| REQ-AUTH-001 | STATUS is MAC'd with the ground key over its first 48 bytes. | `Auth.StatusMacCoversFirst48Bytes`, `EngineTest.StatusIsAuthenticated`, `bad_status_mac` = 0 in all runs |

## Safe controller (REQ-SAFE)

| ID | Requirement | Verification |
|---|---|---|
| REQ-SAFE-001 | Dissimilar implementation: C99, separate process and user, no code shared with the F´ application, does not use the gyro. | code review (`safe_controller/safe_controller.c`) |
| REQ-SAFE-002 | Detumbles with B-dot and acquires the sun with low-gain wheel torque (≤ 1 mN m) using a rate estimate from vector derivatives. *(v2)* Wheel rate damping runs alongside B-dot; the pointing term is added once B-dot is off. | S01, S02, S07 (attitude after SAFE) |
| REQ-SAFE-005 | *(v3)* The guard never quarantines the safe-controller identity; SAFE mode would otherwise have no controller. Its requests stay bounded by its capabilities, and repeated violations are audited. | `SafeControllerIsNeverQuarantined` |
| REQ-SAFE-003 | Sheds load (payload off) and keeps a heater thermostat. | H3/H7 absent in SAFE runs |
| REQ-SAFE-004 | Momentum management with magnetorquers (cross-product law). | H1 absent in SAFE runs |

## Performance and false interventions (REQ-PERF)

| ID | Requirement | Verification |
|---|---|---|
| REQ-PERF-001 | Guard decision latency p99 < 5 ms. | `latency_req_ms`, `latency_tick_ms` in every WARDEN run |
| REQ-PERF-002 | Detection within 2 control cycles of the first observable invariant violation. | `first_non_allow_after_onset_ticks` vs. the tick the invariant became violated (results.md discusses onset vs. observability) |
| REQ-PERF-003 | False interventions over 100 nominal orbits: 0 hazardous, < 1 per 10 orbits otherwise. | `campaign.py nominal --orbits 100` |
| REQ-PERF-004 | Report CPU and memory overhead of the trusted processes. | cgroup `cpu.stat` / `memory.peak` per process in `run.json` |
