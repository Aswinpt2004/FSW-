---------------------------- MODULE WardenModes ----------------------------
(* Abstract model of the WARDEN guard mode manager (guard/src/core/engine.cpp).
   Environment events are nondeterministic; the guard's reactions follow the implementation.
   Checked with TLC (docs/tla/WardenModes.cfg). REQ-MODE-001..006, REQ-2S-004, REQ-REC-003. *)
EXTENDS Naturals

Modes == {"BOOT", "NOMINAL", "DEGRADED", "SAFE", "RECOVERY"}

VARIABLES
    mode,         \* guard mode
    policyOk,     \* signed policy loaded at start (constant per run)
    coreAlive,    \* critical application heartbeating
    gyroFault,    \* INV-009/INV-008 latched
    armed,        \* a hazardous command is armed and awaiting CONFIRM
    payQuar,      \* payload identity quarantined
    quiet,        \* no violation within promote_quiet
    recReq,       \* "none" | "restore" | "promote"
    lastEvent     \* name of the last transition (for action properties)

vars == <<mode, policyOk, coreAlive, gyroFault, armed, payQuar, quiet, recReq, lastEvent>>

Protected == {"SAFE", "RECOVERY"}
AppDrives == mode \in {"NOMINAL", "DEGRADED"}     \* application commands reach actuators

Init ==
    /\ policyOk \in BOOLEAN
    /\ mode = IF policyOk THEN "BOOT" ELSE "SAFE"   \* also SAFE after unclean restart (not modelled separately)
    /\ coreAlive \in BOOLEAN
    /\ gyroFault = FALSE
    /\ armed = FALSE
    /\ payQuar = FALSE
    /\ quiet = FALSE
    /\ recReq = "none"
    /\ lastEvent = "init"

ToSafe(m) == IF m \in Protected THEN m ELSE "SAFE"

\* ---------------- guard reactions to environment events ----------------
BootOk ==
    /\ mode = "BOOT" /\ policyOk /\ coreAlive /\ ~gyroFault
    /\ mode' = "NOMINAL"
    /\ lastEvent' = "boot_ok"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, armed, payQuar, quiet, recReq>>

\* single counted violation by the critical application
CoreViolation ==
    /\ policyOk
    /\ mode' = IF mode = "NOMINAL" THEN "DEGRADED" ELSE mode
    /\ armed' = (armed /\ mode' = "NOMINAL")
    /\ quiet' = FALSE
    /\ lastEvent' = "core_violation"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, payQuar, recReq>>

\* violations_to_safe within the window, impersonation by core, envelope, unexpected restore
CoreEscalation ==
    /\ policyOk
    /\ mode' = ToSafe(mode)
    /\ armed' = FALSE
    /\ quiet' = FALSE
    /\ lastEvent' = "core_escalation"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, payQuar, recReq>>

\* payload impersonation / repeated violations: quarantine, not SAFE
PayloadEscalation ==
    /\ policyOk
    /\ payQuar' = TRUE
    /\ mode' = IF mode = "NOMINAL" THEN "DEGRADED" ELSE mode
    /\ armed' = (armed /\ mode' = "NOMINAL")
    /\ quiet' = FALSE
    /\ lastEvent' = "payload_escalation"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, recReq>>

CoreDies ==
    /\ coreAlive
    /\ coreAlive' = FALSE
    /\ mode' = IF mode = "BOOT" THEN "BOOT" ELSE ToSafe(mode)   \* BOOT: heartbeats not yet counted
    /\ armed' = (armed /\ mode' = "NOMINAL")
    /\ lastEvent' = "core_dies"
    /\ UNCHANGED <<policyOk, gyroFault, payQuar, quiet, recReq>>

CoreRestarts ==
    /\ ~coreAlive
    /\ coreAlive' = TRUE
    /\ lastEvent' = "core_restarts"
    /\ UNCHANGED <<mode, policyOk, gyroFault, armed, payQuar, quiet, recReq>>

GyroFails ==
    /\ policyOk /\ ~gyroFault
    /\ gyroFault' = TRUE
    /\ mode' = ToSafe(mode)
    /\ armed' = FALSE
    /\ lastEvent' = "gyro_fault"
    /\ UNCHANGED <<policyOk, coreAlive, payQuar, quiet, recReq>>

QuietElapses ==
    /\ policyOk /\ ~quiet
    /\ quiet' = TRUE
    /\ lastEvent' = "quiet"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, armed, payQuar, recReq>>

Arm ==
    /\ mode = "NOMINAL" /\ ~armed
    /\ armed' = TRUE
    /\ lastEvent' = "arm"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, payQuar, quiet, recReq>>

ArmExpires ==
    /\ armed
    /\ armed' = FALSE
    /\ lastEvent' = "arm_expired"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, payQuar, quiet, recReq>>

\* ---------------- authenticated ground directives ----------------
Confirm ==   \* executes only with re-validation: NOMINAL and no gyro fault
    /\ armed
    /\ armed' = FALSE
    /\ lastEvent' = IF mode = "NOMINAL" /\ ~gyroFault THEN "execute" ELSE "confirm_refused"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, payQuar, quiet, recReq>>

AuthNominal ==
    /\ policyOk /\ mode \in {"SAFE", "DEGRADED"} /\ coreAlive /\ ~gyroFault
    /\ mode' = "NOMINAL"
    /\ payQuar' = FALSE
    /\ lastEvent' = "auth_nominal"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, armed, quiet, recReq>>

EnterSafe ==
    /\ mode' = "SAFE"
    /\ armed' = FALSE
    /\ lastEvent' = "enter_safe"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, payQuar, quiet, recReq>>

Recover ==
    /\ mode = "SAFE" /\ recReq = "none"
    /\ mode' = "RECOVERY"
    /\ recReq' = "restore"
    /\ lastEvent' = "recover"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, armed, payQuar, quiet>>

RestoreDone ==
    /\ recReq = "restore"
    /\ recReq' = "none"
    /\ mode' = IF mode = "RECOVERY" THEN "SAFE" ELSE mode
    /\ lastEvent' = "restore_done"
    /\ UNCHANGED <<policyOk, coreAlive, gyroFault, armed, payQuar, quiet>>

Promote ==
    /\ mode = "NOMINAL" /\ quiet /\ recReq = "none"
    /\ recReq' = "promote"
    /\ lastEvent' = "promote"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, armed, payQuar, quiet>>

PromoteDone ==
    /\ recReq = "promote"
    /\ recReq' = "none"
    /\ lastEvent' = "promote_done"
    /\ UNCHANGED <<mode, policyOk, coreAlive, gyroFault, armed, payQuar, quiet>>

Next ==
    \/ BootOk \/ CoreViolation \/ CoreEscalation \/ PayloadEscalation \/ CoreDies \/ CoreRestarts
    \/ GyroFails \/ QuietElapses \/ Arm \/ ArmExpires
    \/ Confirm \/ AuthNominal \/ EnterSafe \/ Recover \/ RestoreDone \/ Promote \/ PromoteDone

Spec == Init /\ [][Next]_vars

\* ---------------- properties ----------------
TypeOK ==
    /\ mode \in Modes /\ policyOk \in BOOLEAN /\ coreAlive \in BOOLEAN /\ gyroFault \in BOOLEAN
    /\ armed \in BOOLEAN /\ payQuar \in BOOLEAN /\ quiet \in BOOLEAN
    /\ recReq \in {"none", "restore", "promote"}

\* without a valid policy the guard never lets applications drive actuators
NoPolicyNoAuthority == ~policyOk => mode \in Protected
\* a latched sensor fault keeps the application controller off the actuators
GyroFaultProtected == gyroFault => ~AppDrives
\* hazardous commands can only be pending in NOMINAL
ArmedOnlyNominal == armed => mode = "NOMINAL"
\* a hazardous command executes only in NOMINAL without a sensor fault
ExecuteOnlyHealthy == lastEvent = "execute" => (mode = "NOMINAL" /\ ~gyroFault)

\* REQ-MODE-003: leaving SAFE/DEGRADED/RECOVERY for NOMINAL only by ground AUTH_NOMINAL
OnlyGroundReturnsToNominal ==
    [][(mode' = "NOMINAL" /\ mode /= "NOMINAL") => (lastEvent' = "auth_nominal" \/ (mode = "BOOT" /\ lastEvent' = "boot_ok"))]_vars
\* RECOVERY never goes straight to NOMINAL
RecoveryNeverToNominal == [][mode = "RECOVERY" => mode' /= "NOMINAL"]_vars
\* REQ-REC-003: promotion only on ground request, in NOMINAL, after the quiet period
PromoteOnlyQuietNominal == [][(recReq' = "promote" /\ recReq /= "promote") => (mode = "NOMINAL" /\ quiet)]_vars
=============================================================================
