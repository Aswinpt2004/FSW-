# Threat model

## Assets
1. Spacecraft physical safety: attitude (no tumble), reaction-wheel health, battery (no deep
   discharge), thermal limits, irreversible mechanisms (deployment), propellant (thruster).
2. Mode authority: who decides `NOMINAL` vs `SAFE`.
3. Persistent state: parameters, policy, binaries, guard counters.
4. The audit record of decisions.

## Trust boundaries

```
 ground (trusted key holder) ──uplink──► [ F´ WardenCore ]  ──IPC──►  [ guard ] ──► actuator bus (sim)
                                         [ F´ WardenPayload] ──IPC──►     ▲  │
                                                 (untrusted)             │  └──► recovery (trusted)
                                         [ safe_controller ] ──IPC──────┘
```

| Element | Trust | Why |
|---|---|---|
| F´ application processes (`WardenCore`, `WardenPayload`) | **Untrusted** | Large, complex, third-party components, parse uplink. |
| Uplink content | **Untrusted** in transit | Relayed by the untrusted F´ process. Ground directives to the guard carry an HMAC and a monotonic counter. |
| `guard` | Trusted (TCB) | Small; audited; fuzzed. |
| `safe_controller` | Trusted | Small, dissimilar from ADCS app code. |
| `recovery` | Trusted | Small; verifies signatures. |
| Launcher (`tools/wlaunch` + supervisor) | Trusted | Plays the role of the OS init / partition manager. |
| Linux kernel | **Assumed correct** (out of scope) | |
| Signing keys (Ed25519 policy/manifest key, ground HMAC key) | **Assumed not compromised** (out of scope) | |
| Simulator | Test environment | Stands in for hardware. |

## Adversary / fault model (in scope)

A *faulty or compromised application component* that can run arbitrary code **as its own Linux
user** inside its sandbox. It may:

- produce wrong but plausible output (sign flip, unit mismatch, stuck/biased sensor use),
- flood requests, crash, hang, exhaust its memory or CPU,
- request actuators it does not own, claim another component's identity in any message field,
- try to bypass the guard: open the actuator bus, write state files, signal/ptrace other
  processes, raise its own cgroup limits,
- replay previously seen uplink frames or ground directives it relayed,
- corrupt files it can write, and persistent state can suffer bit flips.

Physical sensor faults (gyro stuck/bias/drift) are injected by the simulator.

## Out of scope (stated plainly)

- Compromised kernel, hypervisor, guard, recovery, launcher or signing keys.
- Hardware attacks, radiation effects on the trusted processes themselves, side channels.
- RF-link security (we assume the ground can MAC directives; no real link crypto).
- Denial of service against the ground segment.
- Malicious behaviour *between components inside one F´ process*: they share an address space, so
  the OS cannot distinguish them. Sub-identities inside `WardenCore` (adcs/power/thermal) are
  stamped by the framework port of origin and protect against *faulty* components only. The
  third-party payload runs in its own process for this reason.
- Hard real-time guarantees: cgroup CPU limits are bandwidth limits, not time partitions.

## Threats and mitigations

| ID | Threat (STRIDE) | Mitigation | Scenario |
|---|---|---|---|
| T1 | Spoofing: component claims another identity | Identity from `SO_PEERCRED` uid; tag must belong to uid | 6 |
| T2 | Elevation: payload commands actuator it does not own | Default-deny capability table | 5 |
| T3 | Tampering: wrong output (sign flip, unit mismatch) | Output invariants, Simplex fallback | 1, 2 |
| T4 | Tampering: sensor fault drives controller wrong | Independent rate estimate from magnetometer/sun sensor | 3 |
| T5 | DoS: request flood | Per-identity token bucket; bounded queues | 4 |
| T6 | Tampering: policy or parameter file | Ed25519-signed policy, signed manifest, default deny, A/B restore | 7, 9 |
| T7 | DoS: crash/hang/resource exhaustion | Heartbeats, cgroups, safe controller | 8 |
| T8 | Replay of hazardous command | Two-stage arm/execute, single-use nonce, monotonic counter, timeout | 10 |
| T9 | Persistent poisoned state | Verify-before-start, no auto-promotion after fault | 11 |
| T10 | Guard failure | Bus actuator watchdog reverts to safe defaults; guard restarts into SAFE | 12 |
| T11 | Bypass of guard via files/sockets/signals | Separate users, file modes, seccomp denylist, cgroup ownership | bypass test |
| T12 | Repudiation / log tampering | Hash-chained audit log + external head anchor | audit test |
| T13 | Rollback to an old (validly signed) policy | Monotonic policy version stored by guard | held-out |
