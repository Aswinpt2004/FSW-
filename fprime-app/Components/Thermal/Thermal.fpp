module Warden {
  @ Application thermal control (untrusted): battery heater thermostat.
  passive component Thermal {
    sync input port sensorsIn: Sensors
    sync input port schedIn: Svc.Sched
    output port actOut: ActReq

    @ Heater power when on [W]
    param HEATER_W: F32 default 1.5
    @ Heater on below [degC]
    param T_ON: F32 default 5.0
    @ Heater off above [degC]
    param T_OFF: F32 default 10.0

    telemetry BattTemp: F32
    telemetry HeaterCmd: F32

    time get port timeCaller
    import Fw.Event
    import Fw.Channel
    import Fw.Command
    param get port prmGetOut
    param set port prmSetOut
  }
}
