# Prior art

Survey done 2026-12-22. Sources are listed at the end. Where a claim comes from a secondary
aggregator rather than a primary record it is marked *(secondary)*.

## 1. F´ (F Prime), the framework we build on

- **Pinned release:** F´ **v4.4.2** (GitHub release 2026-11-04), `fprime-tools` 4.4.0,
  `fprime-gds` 4.4.1, FPP 3.4.0 (via `fprime-tools`). Pinned as a git submodule at
  `fprime-app/lib/fprime` (tag `v4.4.2`).
- Component model: components with typed ports, wired in a static topology described in FPP.
  Commands dispatched by `Svc::CmdDispatcher`, events, telemetry channels, parameters in
  `Svc::PrmDb` persisted to a file.
- **Trust model:** all components of a deployment run in one address space and any component wired
  to a port can call it. There is no caller authentication between components, no capability
  model, and no output checking. A faulty component that is wired to an actuator driver can drive
  it with any value. This is a design choice for small embedded systems, not a defect, but it is
  the gap WARDEN addresses.
- **Known security findings:**
  - `fprime-gds`: CVE-2024-55028 (template injection in dashboard), CVE-2024-55029 (XSS),
    CVE-2024-55030 (command injection) against v3.4.3; OSV lists CVE-2026-72577 (unauthenticated
    Flask endpoints, arbitrary code execution on the ground host) *(secondary)*.
  - Flight side, 2026 batch *(secondary, verify against NVD before citing)*: CVE-2026-41144
    (U32 wrap in a bounds check, fixed 4.2.0), CVE-2026-92153 (arbitrary file write via
    `Svc::FileUplink` destination path), CVE-2026-92158 (FpySequencer stack-offset overflow).
  - Lesson for WARDEN: the uplink/command path itself has had memory-safety and path bugs, so the
    guard must not trust anything that passes through the F´ deployment, including relayed ground
    commands. WARDEN authenticates ground directives end-to-end (HMAC + monotonic counter) and
    treats the F´ process only as a relay.

## 2. Runtime assurance: Simplex

- **Simplex** (Sha, 2001; Seto, Krogh, Sha, Chutinan, 1998): an unverified high-performance
  controller runs alongside a simple verified safety controller; a decision module switches to
  the safety controller when the plant approaches the boundary of a recoverable region.
- **Run-time assurance (RTA)** generalises this. Hobbs et al. (2021, tutorial) survey safety
  filters; ASTM F3269 and NASA guidance exist for RTA in aviation. A 2022 paper (Abate, Coogan et
  al.) applies an RTA filter with reachable sets to torque-limited spacecraft attitude control.
  Black-Box Simplex (2021) uses run-time lookahead instead of a statically verified baseline.
- **What WARDEN reuses:** the Simplex split (complex controller / simple dissimilar safe
  controller / decision module) and the idea that the switching rule is checked independently of
  the primary controller's internals.
- **What WARDEN does not do:** no reachable-set or SOS-certified invariant set. WARDEN's
  recoverability rules are hand-written envelopes (rate, momentum, damping sign, power budget).
  That is weaker than a certified safe set and is stated as a limitation.

## 3. Runtime monitoring: R2U2, Copilot, Ogma

- **R2U2** (Realizable, Responsive, Unobtrusive Unit; Rozier, Schumann et al.): mission-time LTL
  and Bayesian-network monitors, FPGA or C/C++, low overhead. Chosen by the Lunar Gateway Vehicle
  System Manager team for operational verification, runs in cFS/cFE.
- **Copilot** (NASA Langley): stream-based Haskell DSL generating hard real-time C99 monitors with
  constant memory. **Ogma** generates Copilot monitors, cFS applications and ROS 2 packages from
  FRET requirements.
- **Assessment:** these are mature *monitors*: they detect and report. They do not by themselves
  own actuator interfaces, authenticate callers, gate commands, or restore state. They also run
  in-process with (or as an app of) the monitored framework in the published cFS integrations.
- **What WARDEN reuses / proposes:** WARDEN's invariant checker is small enough to hand-write for
  this prototype (a dozen rules, constant memory, bounded loops, the same style Copilot would
  generate). The design keeps the rule engine behind a narrow interface (`guard/rules.*`) so the
  rules could be generated from Copilot/Ogma or replaced by an R2U2 engine. **Recommendation for a
  follow-on:** generate the temporal rules (persistence, windows) with Copilot to get constant-
  memory C99 code with a pedigree, instead of hand-written C++. Not done here to keep the
  prototype within one toolchain and because a Haskell toolchain inside the trusted base enlarges
  the build trust.

## 4. Space flight software security research

- **cFS:** VisionSpace (Olchawa, Starcik) reported easily exploitable issues in cFS and Yamcs;
  CVE-2025-25373 (Memory Management module, insecure permissions, RCE, CVSS 9.8),
  CVE-2025-25372 (segfault via crafted telecommand), CVE-2025-25374 (DoS preventing app start).
- **Satellite firmware:** Willbold et al., "Space Odyssey" (IEEE S&P 2023) analysed three real
  satellite firmware images and found missing access control between components and on the
  telecommand path.
- **Supply chain:** a 2026 arXiv preprint shows a rogue cFS app in NASA's NOS3 simulator passing
  integration and producing packets the ground accepted as genuine. This is the threat WARDEN's
  "untrusted application component" assumption models.
- **Research agenda:** Curbo and Falco (2023) note how little unclassified flight-software security
  research exists.
- **What WARDEN reuses:** the threat assumptions (compromised/faulty app, hostile uplink content).

## 5. Partitioning: ARINC 653, separation kernels, hypervisors

- **ARINC 653** gives time and space partitioning (each partition a fixed memory region and time
  window, inter-partition communication only through declared ports). Implementations: VxWorks
  653, PikeOS, LynxOS-178, and in space XtratuM (used in ESA missions) and the open AIR/TSP work.
  **seL4** gives formally verified isolation. Xen/Jailhouse/Bao hypervisors are used in research
  mixed-criticality spacecraft computers.
- **What WARDEN reuses:** the *idea* of declared, narrow inter-partition channels. Our partitions
  are Linux processes with separate users, seccomp filters and cgroup limits. That is a far weaker
  isolation base than a separation kernel: it relies on the Linux kernel being correct (out of
  scope in our threat model) and gives no hard time partitioning (cgroup CPU limits are
  bandwidth limits, not fixed windows).
- **Recommendation:** for a flight path, put the guard in its own partition on PikeOS/XtratuM/seL4
  and keep the same IPC protocol. The guard was written to need only: one seqpacket-style channel
  per peer, a monotonic clock, and a small file store.

## 6. Recovery: known-good images

- A/B (dual-bank) boot with signed images is standard in flight (golden image in protected memory)
  and in consumer devices (Android A/B, Chrome OS verified boot, MCUboot, TUF/Uptane for update
  metadata including anti-rollback).
- **What WARDEN reuses:** signed manifest of hashes, A/B slots, verification before start, an
  anti-rollback version counter (from TUF/Uptane), and the rule that nothing is promoted to
  known-good automatically right after a fault.

## 7. Audit logs

- Hash-chained append-only logs (Schneier and Kelsey 1999; Crosby and Wallach 2009 tamper-evident
  logs; Certificate Transparency). Truncation of the newest entries cannot be detected by a chain
  alone; it needs an external anchor (a signed head, a counter held elsewhere, or downlinked
  checkpoints).
- **What WARDEN does:** BLAKE2b chain over every record plus a separately stored head record
  (sequence and hash) that the verifier compares against; the head is also reported in telemetry
  so the ground holds an independent anchor.

## 8. What is (modestly) new

Nothing here is a new algorithm. The contribution is an **integration for F´** that combines, in
one small trusted process outside the F´ address space:

1. OS-derived caller identity and a signed default-deny capability policy for F´ components,
2. output invariant checks with clamp/reject/escalate verdicts (Simplex-style switching to a
   dissimilar controller),
3. two-stage hazardous commanding with end-to-end ground authentication through an untrusted relay,
4. verified known-good recovery that refuses to re-load poisoned state, and
5. a measured A/B comparison against plain F´ on the same seeded faults.

## Sources

- [F´ releases](https://github.com/nasa/fprime/releases), [fprime-tools on PyPI](https://pypi.org/project/fprime-tools/), [fprime-gds on PyPI](https://pypi.org/project/fprime-gds/)
- [OSV CVE-2024-55028](https://osv.dev/vulnerability/CVE-2024-55028), [OSV CVE-2026-72577](https://osv.dev/vulnerability/CVE-2026-72577), [Snyk fprime-gds](https://security.snyk.io/vuln/SNYK-PYTHON-FPRIMEGDS-9749309), [Shodan CVE-2026-41144](https://cvedb.shodan.io/dashboard/cve/CVE-2026-41144), [OSV CVE-2026-92153](https://osv.dev/vulnerability/CVE-2026-92153), [OSV CVE-2026-92158](https://osv.dev/vulnerability/CVE-2026-92158)
- [IEEE Spectrum on VisionSpace cFS findings](https://spectrum.ieee.org/satellite-hacking-cybersecurity-nasa-visionspace), [NVD CVE-2025-25373](https://nvd.nist.gov/vuln/detail/CVE-2025-25373), [NVD CVE-2025-25372](https://nvd.nist.gov/vuln/detail/cve-2025-25372), [NVD CVE-2025-25374](https://nvd.nist.gov/vuln/detail/cve-2025-25374), [arXiv 2603.10388 (NOS3 rogue app)](https://arxiv.org/html/2603.10388v1)
- [R2U2 (Springer, CAV 2023)](https://link.springer.com/10.1007/978-3-031-37709-9_23), [R2U2 NTRS](https://ntrs.nasa.gov/citations/20200002895), [Ogma/Copilot NTRS slides](https://ntrs.nasa.gov/api/citations/20230010722/downloads/2023-01-19-Perez-UCSC-RV-with-Ogma-v1.pdf), [SciTech 2024 R2U2+Copilot in cFS](https://ntrs.nasa.gov/api/citations/20230018233/downloads/SciTech2024_Final.pdf)
- [Abate et al. 2022, RTA for spacecraft attitude](https://coogan.ece.gatech.edu/papers/pdf/abate2022runtime.pdf), [Hobbs et al. RTA tutorial](https://arxiv.org/pdf/2110.03506), [Black-Box Simplex](https://arxiv.org/pdf/2102.12981v3), [NASA RTA guidance NTRS](https://ntrs.nasa.gov/citations/20230017350)
