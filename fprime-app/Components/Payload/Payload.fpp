module Warden {
  @ Hosted payload (untrusted, third-party, separate process): images in sunlight when powered and
  @ requests downlink priority. Carries the attack behaviours used by the campaign.
  passive component Payload {
    sync input port sensorsIn: Sensors
    sync input port schedIn: Svc.Sched
    output port actOut: ActReq

    telemetry Frames: U32

    time get port timeCaller
    import Fw.Channel
  }
}
