# WARDEN-FSW design

## 1. Processes, users, channels

| Process | Linux user | Language | Talks to |
|---|---|---|---|
| `sim` | `w_sim` | Python | sensor socket (out), actuator bus socket (in) |
| `WardenCore` (F´: Adcs, Power, Thermal, SimLink, GuardLink + F´ CDH/comms) | `w_core` | C++ (F´ v4.4.2) | sim sensors, guard app socket, GDS (TCP) |
| `WardenPayload` (F´: Payload, SimLink, GuardLink) | `w_payload` | C++ (F´) | sim sensors, guard app socket |
| `guard` | `w_guard` | C++17, no F´ | sim sensors, app socket, safe socket, actuator bus, recovery |
| `safe_controller` | `w_safe` | C99 | sim sensors, guard safe socket |
| `recovery` | `w_recovery` | C++17 | called by launcher before app start; guard control socket |
| launcher (`wlaunch`, supervisor) | root → drops | C++ / Python | starts everything |

All channels are Unix-domain `SOCK_SEQPACKET` sockets under `/run/warden/`. File-system modes on
the socket files and directories enforce who can connect; the server reads `SO_PEERCRED` to learn
the caller's uid.

| Socket | Server | Who may connect (WARDEN) | Plain F´ |
|---|---|---|---|
| `/run/warden/sim/sensors.sock` | sim | group `w_sensors` | same |
| `/run/warden/sim/bus.sock` | sim | `w_guard` only (mode 0600-equivalent via dir) | `w_core`, `w_payload` |
| `/run/warden/guard/app.sock` | guard | group `w_apps` | n/a |
| (safe controller) | — | connects to `app.sock`; the guard identifies it as `safe` by uid | n/a |

## 2. Time: lockstep with deadlines

Control rate 5 Hz (`dt = 0.2 s` simulated). Tick *k*:

1. sim sends `SENSOR(k)` to every sensor subscriber (uplink frames only to `w_core`).
2. apps run their control code, send `ACT_REQ` frames, then `END_TICK(k)` (this is the heartbeat).
3. In WARDEN, the guard collects requests until every expected app sent `END_TICK(k)` and the safe
   controller sent its outputs, or a wall-clock deadline (default 40 ms) passes. It decides,
   forwards approved commands and `END_TICK(k)` to the bus.
4. sim waits for `END_TICK(k)` from its bus clients (deadline 80 ms wall), applies commands
   (latched: an actuator keeps its last command), integrates, and starts tick *k+1*.

So runs are deterministic for a given seed, faster than real time, and timing faults (hangs, CPU
starvation) still show up as missed deadlines.

Actuator electronics model (in sim): if no bus command for an actuator arrives for
`BUS_WATCHDOG = 10` ticks (2 s), wheels go to zero torque, MTQ off, thruster closed, deploy
inhibited, payload off, heater on its hardware thermostat. Bus capacity: 32 frames per tick;
extra frames are dropped (models a shared bus).

## 3. Wire protocol (`guard/include/warden/wire.h`, shared by all parties)

Little-endian, fixed-size frames. Header (16 bytes):

| Field | Type | Notes |
|---|---|---|
| magic | u16 | `0x5744` |
| version | u8 | 1 |
| type | u8 | see below |
| length | u16 | total frame length; must equal the size for `type` |
| flags | u16 | bit0 `ARM` |
| seq | u32 | sender sequence |
| tick | u32 | |

Types: `1 SENSOR`, `2 ACT_REQ`, `3 END_TICK`, `4 VERDICT`, `5 DIRECTIVE`, `6 STATUS`,
`7 DOWNLINK`. Payload layouts are fixed C structs in `wire.h`; the parser checks magic, version,
type, exact length, finite floats and enum ranges before any field is used.

`ACT_REQ` payload: `cmd u16`, `tag char[14]` (component sub-identity), `args f32[4]`, `ref u32`.

Commands: `WHEEL_TORQUE(x,y,z)` N·m, `MTQ_DIPOLE(x,y,z)` A·m², `HEATER_POWER(w)` W,
`PAYLOAD_POWER(on)`, `THRUSTER_FIRE(seconds)`, `DEPLOY_RELEASE()`, `PARAM_SET(id, value)`,
`MODE_REQUEST(mode)`.

`DIRECTIVE` (ground → guard, relayed by `WardenCore`): `counter u32`, `directive u8`, `arg u32`,
`mac[16]` = first 16 bytes of HMAC-SHA256(ground_key, "WDIR"‖counter‖directive‖arg).
Directives: `CONFIRM(nonce)`, `AUTH_NOMINAL`, `ENTER_SAFE`, `RECOVER`, `PROMOTE`.
The guard accepts a directive only if the MAC verifies and `counter` is greater than the last
accepted counter (persisted).

`STATUS` (guard → apps, every tick): mode, violation count, last verdict, armed nonce, audit head
sequence and hash prefix, MAC over the status with the ground key, so the relayed telemetry is
authentic at the ground.

## 4. Guard

Pure logic (`guard/src/core/*`, unit tested, no I/O) plus a thin I/O loop (`guard/src/main.cpp`).
No heap allocation after `init()`: all tables are fixed arrays sized by compile-time limits.

Pipeline per `ACT_REQ`:

1. **Parse/validate** frame (`wire.cpp`). Malformed → `REJECT R-IPC-001`.
2. **Identity**: uid from `SO_PEERCRED` → identity record from policy. The `tag` field must be one
   of that uid's tags, else `REJECT R-ID-002` + escalate (impersonation).
3. **Capability**: (identity, cmd) in policy, mode allowed, args within policy ranges, token
   bucket not empty. Else `REJECT R-CAP-*`.
4. **Two-stage**: hazardous commands need `ARM` then `CONFIRM(nonce)` from ground within
   `arm_timeout` (60 s sim); nonce single-use.
5. **Invariants** (`rules.cpp`): see `docs/requirements.md` §INV. Verdict `ALLOW`, `CLAMP`
   (continuous only), `REJECT`, `ESCALATE`.
6. **Audit**: every non-trivial decision appended; `ALLOW` of periodic commands is summarised once
   per second to bound log growth (counts per identity/cmd).

### Mode manager

```
BOOT ──checks ok──► NOMINAL ──minor violation──► DEGRADED
  │                    │  ▲                          │
  │ policy bad /       │  └── AUTH_NOMINAL ──────────┤
  │ unclean restart    ▼                             ▼
  └──────────────────► SAFE ◄── repeated violations, missed heartbeats, consistency failure
                       │  ▲
              RECOVER  ▼  │ restore verified
                     RECOVERY
SAFE ──AUTH_NOMINAL (ground, healthy apps)──► NOMINAL
```

In `SAFE` and `RECOVERY` only `safe_controller` outputs reach attitude/power actuators. App
requests are still checked and logged but not forwarded (except payload power OFF).

## 5. Safe controller (dissimilar)

C99, no shared code with the F´ app. Uses **magnetometer and sun sensor only** (no gyro):
B-dot detumble on magnetorquers; sun acquisition with low-gain wheel torque from the sun-vector
error and a rate estimate from vector derivatives; load shedding (payload off, heater thermostat
at reduced power).

## 6. Recovery

Store layout `/var/warden/store/{A,B}/` with `params/`, `policy/`, `manifest.json`,
`manifest.sig` (Ed25519). Working copy `/var/warden/run/`. Before every app start the launcher
runs `recovery verify`: working copy hashes must equal the active slot's signed manifest; if not,
the working copy is restored from the active slot, or from the other slot if the active slot fails
its own verification. Binaries are hash-checked against the manifest (restored from the read-only
image). `PROMOTE` (ground directive) snapshots the working copy into the inactive slot and flips
the active pointer **only if** no violation was recorded in the last `promote_quiet` (600 s sim).
On-board promotion signs the new manifest with an on-board HMAC key held by `w_recovery`; the
ground-signed Ed25519 manifest remains the root.

## 7. Audit log

Each record: seq, sim time, identity, cmd, verdict, rule id, args, prev_hash, hash =
BLAKE2b-256(prev_hash ‖ record). A head file (seq, hash) is rewritten atomically after each
append and the head is reported in `STATUS`. `tools/audit_verify.py` recomputes the chain and
compares with the head, so edits, deletions and truncation of the newest records are detected.

## 8. Plain F´ baseline

Same F´ binaries, `GuardLink` in `DIRECT` mode: requests go straight to the bus. No guard, no
safe controller, no recovery. The supervisor restarts a crashed app (a typical watchdog reboot).

## 9. Changes made during implementation

Recorded here so that the design and the code agree; each was made for a stated reason, none to make a
test pass.

| Change | Reason |
|---|---|
| The safe controller connects to `app.sock` (its uid maps to identity `safe`) instead of a separate `safe.sock`. | One listening socket, one identity path (`SO_PEERCRED`). `w_safe` is in group `w_apps` so it can traverse the guard's socket directory. Its commands are stored separately and forwarded only in BOOT/SAFE/RECOVERY. |
| In BOOT the safe controller's outputs drive the actuators. | Applications are not trusted until the boot checks pass; there must still be attitude control. |
| cgroup CPU limits use a 20 ms period (`cpu.max 4000 20000` etc.) instead of 100 ms. | With a 100 ms CFS period a short burst exhausted the payload's 20 % quota and throttled it for up to 80 ms, i.e. it missed the 40 ms lockstep deadline every ~9 s (measured: 60 misses in 3000 ticks; 0 with the 20 ms period). The CPU share is unchanged. |
| Simulator rigid-body integration: RK4 with 8 substeps, wheel speed limiter per substep; gyro saturates at ±400 °/s. | Explicit Euler on the gyroscopic term added energy; with the sign-flipped controller it diverged to 10^7 °/s and crashed the simulator. |
| Engine keeps aligned copies of sensor values; no pointers into packed wire structs. | UBSan: misaligned float loads (undefined behaviour; a fault on strict-alignment flight CPUs). |
| Non-finite request arguments are rejected (R-CAP-005) before range checks. | A NaN passes every `<` / `>` comparison; found by a unit test. |
| Recovery is brokered: the guard writes `VAR/guard/recovery.req`, the platform supervisor runs `warden_recovery` as `w_recovery` and writes `recovery.done`. | The guard has no write access to the store (by design); the supervisor stands in for the platform's privileged boot/restore service. |
| F´ prints "Framework Version v4.3.0" in the container. | The container copy has no `.git`, so F´'s `git describe` falls back to the constant in `cmake/target/version/generate_version_info.py`, which in v4.4.2 still reads v4.3.0. The checked-out framework is tag v4.4.2 (`f22ce8f`). |
