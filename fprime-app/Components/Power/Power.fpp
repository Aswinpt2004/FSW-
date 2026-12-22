module Warden {
  @ Application power manager (untrusted): payload load shedding by battery state of charge.
  @ All thresholds are in PERCENT state of charge.
  passive component Power {
    sync input port sensorsIn: Sensors
    sync input port schedIn: Svc.Sched
    output port actOut: ActReq

    @ Shed payload in sunlight below this SoC [%]
    param SOC_SHED: F32 default 30.0
    @ Resume payload in sunlight above this SoC [%]
    param SOC_RESUME: F32 default 45.0
    @ Allow payload in eclipse only above this SoC [%]
    param SOC_ECL_MIN: F32 default 70.0

    telemetry SocPct: F32
    telemetry PayloadCmd: bool

    event PayloadSwitched(isOn: bool, soc: F32) severity activity high format "Payload power -> {} at SoC {.1f}%"

    time get port timeCaller
    import Fw.Event
    import Fw.Channel
    import Fw.Command
    param get port prmGetOut
    param set port prmSetOut
  }
}
