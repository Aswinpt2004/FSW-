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

## Quick start

Requires Docker (Linux container; seccomp, cgroups and multiple users are Linux features).

```sh
tools/demo.sh            # one-command: build, run demo, run campaign, produce results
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

## Licence

Apache-2.0 for WARDEN code. F´ is Apache-2.0 (NASA/JPL).
