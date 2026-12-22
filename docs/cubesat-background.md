# How a CubeSat works, and how WARDEN-FSW models it

Primary source: Yost, Kempa, Burkhard, Santos Soto, Steinfeld, Pedrotty, Benavides, Weston,
*State-of-the-Art Small Spacecraft Technology*, NASA/TP-20260003140, NASA Ames Research Center,
May 2026 (cited below as **SOA-2026**, with section numbers). Values quoted from SOA-2026 are the
report's survey of manufacturer data. SOA-2026 itself notes these were "not independently verified by
NASA". The simulator values chosen from them are ours.

## 1. The spacecraft as a system

- **Form factor.** CubeSats are "modular small satellites built from 10 cm cube units, denoted 'U'",
  from sub-1U up to 27U-class (SOA-2026 §2.2.2.2). 1U–3U buses "often suit low-power payloads and
  missions with relaxed pointing or data demands" (§2.2.2.2). **We simulate a 3U.**
- **Subsystems** (SOA-2026 chapter list): power (EPS), propulsion, GNC/ADCS, structures and
  mechanisms, thermal, avionics (onboard computer + flight software), communications,
  integration/deployment, ground systems, deorbit. They are coupled: attitude sets solar input,
  which sets the energy budget for heaters and payload, which sets the thermal state, and the
  onboard computer and its flight software arbitrate all of it. **That arbitration point is where
  WARDEN sits.**

## 2. Subsystems, SOA-2026 figures, and the simulator values we chose

| Subsystem | SOA-2026 says | WARDEN sim (3U) |
|---|---|---|
| Reaction wheels | 0.00023–0.3 N·m peak torque, 0.0005–8 N·m·s storage (Table 5-1); e.g. a 0.18 kg wheel at 0.002 N·m / 0.02 N·m·s (Table 5-3) | 3 orthogonal wheels, 0.002 N·m, 0.02 N·m·s (≈ 0.02/Iw rad/s limit) |
| Magnetic torquers | 0.15–15 A·m² (Table 5-1); CubeSat boards ≈0.2–0.4 A·m² (Table 5-4) | 3-axis, 0.2 A·m² |
| Gyros | best-in-class 0.15°/h bias stability, 0.02°/√h ARW (Table 5-1) | MEMS-grade, noisier than best-in-class, plus injectable stuck/bias/drift faults |
| Sun sensors | 0.1° accuracy (Table 5-1); "often used for fault" detection/safe-mode acquisition (§5.2.7) | Unit vector + noise, invalid in eclipse |
| Magnetometers | §5.2.6 | 3-axis, dipole field model + noise |
| Momentum management | wheel momentum must be dumped with magnetic torquers (§5.2.2) | cross-product desaturation law |
| Power generation | CubeSats "typically use fixed body-mounted solar cells, small batteries, and a single low-voltage bus" (§3.1) | body-mounted panel on +Z, cosine law, eclipse cycle |
| Energy storage | Li-ion is standard; commercial cells 150–270 Wh/kg, 3.6 V average (§3.4); risks: overheating, overcharge, depth of discharge drives ageing (§3.4) | 20 Wh pack; deep-discharge (<15% SoC) counted as damage |
| Thermal | heat balance q_solar + q_albedo + q_planetshine + Q_gen = Q_stored + Q_out,rad (§7.1, Eq. 1); COTS parts typically −40 to +85 °C (§3.1) | single-node battery model with heater; battery survival band treated as −10…+45 °C (our choice, tighter than parts limits) |
| Propulsion / mechanisms | §4, §6.3 | one cold-gas thruster and one irreversible deployable, both hazardous commands |
| Onboard computer and OS | RTOS (FreeRTOS, Zephyr, RTEMS) "to full Linux stacks" (§8.3) | Linux, one CPU core for all flight processes |
| Radiation | mitigation via "watchdog timers, selective power cycling, and software-based fault isolation" (§8.1) | bit flips in persistent state injected; app watchdog restart |

## 3. Flight software: what the report says

- Frameworks compared in Table 8-5: cFS (C), **F´ (C++)**, NanoSat MO Framework, Space ROS, PyCubed,
  GERICOS, RODOS, and others. F´ "is more rigid than cFS, with much of the architecture baked-in at
  compile time" (§8.3.2).
- "It is essential that mission-critical FSW be as simple as possible" (§8.3). This is why WARDEN
  keeps the guard small and reports its line count.
- Cybersecurity "is mostly handled through the encryption of commands" (§8.4), and SmallSats "can
  also be a testbed for demonstrating new hardware and software for cybersecurity" (§8.4).

## 4. Why WARDEN-FSW is a research contribution against this baseline

SOA-2026 §11.8.3 ("Defense in Depth") recommends, for flight and ground:

1. "Secure boot and runtime integrity checks; cryptographic verification of onboard
   software/firmware; compartmentalization/segmentation of critical functions to limit lateral
   movement." WARDEN provides the signed manifest, verify-before-start recovery and per-process
   isolation.
2. "Onboard intrusion detection/response proportional to platform SWaP and risk." WARDEN provides
   the capability checks and invariant checker with Simplex-style response.
3. "Validation gates for critical commanding (time-based checks, user approvals, execution delays,
   pre-execution re-validation, comprehensive logging)." WARDEN provides two-stage arm/execute with
   timeout, ground confirmation, re-check at execute time, and the hash-chained audit log.

§11.8.1 requires *authenticated encryption* of command authority (FIPS 140-3, e.g. AES-GCM).
WARDEN's ground directives use HMAC-SHA-256 for authentication only. That covers the integrity part.
Confidentiality and FIPS validation are out of scope here and listed as a gap.

The report describes these as practices. It gives no measured evidence that they contain faults on
an F´ CubeSat. **The research question here is measurement:** on identical seeded faults, does an
independent guard of this kind contain what a plain F´ deployment does not, and at what cost in
latency, CPU, memory and false alarms? The answers are in [results.md](results.md).

## 5. Onboard AI (context for WARDEN-AI)

SOA-2026 §8.2.6 describes edge processing for Earth observation: process on orbit and "downlink
only distilled, useful information". It cites RL attitude control on 3U CubeSats and the ASTREA
LLM-guided thermal experiment on the ISS. WARDEN's position is that such models belong in
*untrusted* application processes. They may *request* actions such as downlink priority, and the
guard keeps the control and safety path free of ML (see WARDEN-AI).
