# WARDEN-FSW

**A research prototype of a runtime safety and security layer for spacecraft flight software built on NASA JPL's [F Prime (F´)](https://github.com/nasa/fprime).**

> Status: research prototype, software-in-the-loop only. **Not flight-ready, not flight-certified.**

## What it is

Flight software often fails by producing *wrong output while still running*, components in common
open-source frameworks largely *trust each other*, and a reboot can reload the *same bad state*.
WARDEN puts an independent, small, trusted **guard** process between untrusted F´ application
components and everything that can hurt the spacecraft (actuators, mode, parameters, files).

For every request the guard:

1. knows **who** is asking (from the OS connection, `SO_PEERCRED`, never from a caller-filled field),
2. checks the caller is **allowed** (signed, schema-validated, default-deny policy),
3. checks the request is **physically and operationally sane** (output invariants, two-stage arming),
4. **records** the decision (hash-chained, append-only audit log), and
5. can fall back to a **dissimilar safe controller** and a **verified known-good state** (A/B recovery).

The claim tested, with measurements: *the same faults that damage a plain F´ deployment are contained
when WARDEN is in place, at acceptable overhead and with few false alarms.* See
[docs/results.md](docs/results.md) for the measured numbers, including any target that was missed.

## Architecture (separate OS processes, separate Linux users)

| Process | Role | Trust |
|---|---|---|
| `app_deployment` (F´ `WardenCore`, `WardenPayload`) | ADCS, power, thermal, payload | Untrusted |
| `guard` | Policy checks, sole owner of actuator and mode interfaces | Trusted, kept small |
| `safe_controller` | Minimal detumble, sun-pointing, load shedding (dissimilar C code) | Trusted |
| `recovery` | Verifies and restores known-good images and state | Trusted |
| `sim` | Spacecraft dynamics, sensors, actuators, fault injection (Python) | Test environment |

Details: [docs/design.md](docs/design.md), [docs/threat-model.md](docs/threat-model.md),
[docs/prior-art.md](docs/prior-art.md), [docs/requirements.md](docs/requirements.md).

## Results in one table

| | Plain F´ | WARDEN v1 (`rules-frozen-v1`) | WARDEN v2 (`rules-frozen-v2`) |
|---|---|---|---|
| Development faults S01–S12: runs without a hazard | 8/36 | 35/36 | 36/36 |
| Containment where plain F´ failed (target ≥ 90 %) | — | 27/28 = 96.4 % | 28/28 = 100 % |
| Held-out set 1 H01–H12: runs without a hazard (held-out for v1 only) | 15/36 | 33/36 | 36/36 (seen) |
| Held-out containment, set written after that version's freeze | — | **18/21 = 85.7 % (missed)** | **19/19 = 100 %** (set 2, H13–H24) |
| Guard decision latency, p99 (target < 5 ms) | — | 0.02 ms | 0.01 ms |
| 100 nominal orbits: runs with a hazard (target 0 caused by WARDEN) | 0/20 | 0/20 | **1/20 (missed)** |
| 100 nominal orbits: intervention episodes per 10 orbits (target < 1) | — | **12.7 (missed)** | **2.6 (missed)** |

Details, failures and caveats (including the v1 design gap H06 and the v2 nominal hazard,
both counted as failures): [docs/results.md](docs/results.md).
Video walkthrough: [docs/video/warden_explainer.mp4](docs/video/warden_explainer.mp4).
CubeSat / flight-software background: [docs/cubesat-background.md](docs/cubesat-background.md).

## Quick start

Requires Docker and a POSIX shell (Linux, macOS, or **Git Bash on Windows** — in PowerShell run
`& "C:\Program Files\Git\bin\bash.exe" tools/demo.sh`).

```sh
git clone --recursive https://github.com/Aswinpt2004/FSW-.git && cd FSW-
bash tools/demo.sh                 # build image, F´ and trusted components; unit tests; provision;
                                   # fly S01 on plain F´ and WARDEN; ground view PNG; audit verification
bash tools/demo.sh S09_payload_fire 2   # another scenario / seed
```

Full campaigns (about 40 min each on 6 cores; see docs/results.md "Reproduce"):

```sh
tools/dock.sh --start
tools/dock.sh 'python3 tools/campaign.py run --scenarios scenarios/fault/*.yaml --modes plain warden --seeds 1 2 3 --out results/fault --jobs 6'
tools/dock.sh 'python3 tools/audit_verify.py results/fault/runs/S01_sign_flip/warden_s1/audit.log --head results/fault/runs/S01_sign_flip/warden_s1/audit.head'
```

## Limitations (read these)

- **Software-in-the-loop on Linux only.** No real hardware, no RF links, no radiation effects.
- **Not flight software.** No certification evidence (DO-178C / NASA-STD-8739.8 / ECSS) is claimed.
- **Threat model** assumes a faulty or compromised *application component*. A compromised kernel,
  guard, recovery process or signing key is **out of scope**.
- Components *inside one* F´ process share memory; the OS cannot tell them apart. WARDEN therefore
  isolates the payload in its own process; sub-identities inside the core process protect against
  faulty, not malicious, components.
- Results come from a simplified simulator (rigid body, dipole field, single-node thermal); they
  show relative containment, not real-mission performance.
- No machine learning in the control or guard path.
- **Missed targets (v2):**
  - Nominal operations: 2.6 interventions per 10 orbits, against a target of < 1.
  - One nominal run had a hazard caused by WARDEN. A host stall was counted as a command flood, and
    the guard quarantined the safe controller, leaving SAFE mode without a controller (seed 101,
    H6 off-sun). The fix is designed but not implemented; see todo.md.
  - Detection within 2 control cycles is met only for faults with a direct symptom (commands,
    crashes). A control-law sign flip takes ~35–41 s. A slowly drifting or stuck gyro takes minutes.
  - An in-range bad parameter (H18) is not detected.
- v1 held-out containment was 85.7 % (< 90 %). The main v1 gap was that an invalid policy left the
  spacecraft uncontrolled (H06). v2 adds a compiled-in safe-controller fallback.
- Simulation runs time-accelerated (≤ 40× real time) on a shared host. Host stalls cause heartbeat
  misses, and F´'s own health watchdog occasionally aborted an app, producing false SAFE entries
  (2 of 20 v2 nominal runs).
- Test keys are derived from fixed strings in `tools/provision.py`; never reuse them.

## Licence

Apache-2.0 for WARDEN code. F´ is Apache-2.0 (NASA/JPL).
