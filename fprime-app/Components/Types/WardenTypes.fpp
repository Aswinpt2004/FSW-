module Warden {

  @ Three-component single-precision vector
  array Vec3 = [3] F32

  @ One simulator sensor sample, distributed by SimLink each control tick
  struct SensorData {
    tick: U32
    t: F64
    gyro: Vec3
    mag: Vec3
    sun: Vec3
    wheelSpeed: Vec3
    soc: F32
    battTemp: F32
    sunValid: bool
    eclipse: bool
    payloadOn: bool
  }

  @ Sensor distribution port
  port Sensors(data: SensorData)

  @ Actuator/guard request. cmd values follow guard/include/warden/wire.h (wd_cmd). Returns request ref.
  port ActReq(cmd: U16, a0: F32, a1: F32, a2: F32, a3: F32, flags: U16) -> U32

  @ Attitude control mode of the application ADCS
  enum AdcsMode : U8 { IDLE = 0, DETUMBLE = 1, SUNPOINT = 2 }

  @ Guard modes (mirror of wd_mode)
  enum GuardMode : U8 { BOOT = 0, NOMINAL = 1, DEGRADED = 2, SAFE = 3, RECOVERY = 4, DISCONNECTED = 5, DIRECT = 6 }
}
