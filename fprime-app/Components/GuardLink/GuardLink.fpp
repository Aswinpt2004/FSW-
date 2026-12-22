module Warden {
  @ The application's only path to actuators, modes and parameters.
  @ WARDEN mode: requests go to the guard over its app socket (identity from SO_PEERCRED at the guard).
  @ Plain mode (baseline): requests go straight to the simulator actuator bus, as in an unguarded F' deployment.
  @ The sub-identity tag of each request is fixed by the input port index (topology wiring), not by the caller.
  passive component GuardLink {

    @ Requests from components. Index: 0 adcs, 1 power, 2 thermal, 3 payload
    guarded input port actIn: [4] ActReq

    @ Sensor data (for the tick number)
    sync input port sensorsIn: Sensors

    @ End of control tick: flush, send END_TICK heartbeat, read verdicts and status
    sync input port schedIn: Svc.Sched

    @ Relay an authenticated ground directive (HMAC computed on the ground) to the guard
    sync command GUARD_DIRECTIVE(
      counter: U32 @< Monotonic directive counter
      directive: U8 @< wd_directive
      arg: U32 @< Directive argument (e.g. nonce)
      macHi: U64 @< MAC bytes 0..7 (big-endian packing)
      macLo: U64 @< MAC bytes 8..15
    )

    @ Restart the application process (operator-commanded reboot)
    sync command CORE_REBOOT

    telemetry GuardModeTlm: GuardMode
    telemetry Violations: U32
    telemetry ArmedNonce: U32
    telemetry AuditSeq: U32
    telemetry Rejected: U32

    event VerdictNotAllow(cmd: U16, verdict: U8, rule: U16) severity warning low format "Guard verdict cmd={} verdict={} rule={}" throttle 20
    event Armed(cmd: U16, nonce: U32) severity activity high format "Guard ARMED cmd {} nonce {}: awaiting ground CONFIRM"
    event GuardLost() severity warning high format "Lost connection to guard/bus"
    event Rebooting() severity warning high format "Application reboot commanded"

    time get port timeCaller
    import Fw.Command
    import Fw.Event
    import Fw.Channel
  }
}
