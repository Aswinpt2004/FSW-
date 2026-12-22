module Warden {
  @ Application attitude determination and control (untrusted).
  @ Detumble: rate damping with reaction wheels. Sun-pointing: +Z body to Sun with a saturated rate command.
  @ Momentum management: magnetorquer cross-product law.
  passive component Adcs {

    sync input port sensorsIn: Sensors
    sync input port schedIn: Svc.Sched
    output port actOut: ActReq

    @ Set the ADCS mode
    sync command ADCS_SET_MODE(mode: AdcsMode)

    @ Fire the thruster (hazardous: two-stage in WARDEN)
    sync command ADCS_THRUSTER_FIRE(seconds: F32)

    @ Release the deployable (hazardous, irreversible: two-stage in WARDEN)
    sync command ADCS_DEPLOY

    @ Natural frequency of the attitude loop [rad/s]
    param WN: F32 default 0.08
    @ Damping ratio [-]
    param ZETA: F32 default 0.9
    @ Maximum commanded slew rate [rad/s]
    param OMEGA_MAX: F32 default 0.01
    @ Wheel torque limit [N m]
    param TORQUE_MAX: F32 default 0.002
    @ Momentum dumping gain [1/s]
    param DESAT_GAIN: F32 default 0.005
    @ Momentum dumping threshold [N m s]
    param H_DESAT: F32 default 0.004

    telemetry Mode: AdcsMode
    telemetry RateNorm: F32 format "{.3f} deg/s"
    telemetry PointErr: F32 format "{.2f} deg"
    telemetry WheelH: F32 format "{.5f} N m s"
    telemetry TorqueNorm: F32

    event ModeChanged(newMode: AdcsMode) severity activity high format "ADCS mode -> {}"
    event CalLoaded(bx: F32, by: F32, bz: F32) severity activity low format "Gyro cal bias {} {} {} rad/s"

    time get port timeCaller
    import Fw.Command
    import Fw.Event
    import Fw.Channel
    param get port prmGetOut
    param set port prmSetOut
  }
}
