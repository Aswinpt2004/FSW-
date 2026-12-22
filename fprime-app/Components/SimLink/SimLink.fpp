module Warden {
  @ Bridges the simulator into the topology. Owns a receive thread on the simulator sensor socket.
  @ Per tick: distributes sensor data, runs the control chain synchronously (lockstep), and drives
  @ the F' rate group driver. Uplinked command packets are forwarded to the command dispatcher.
  passive component SimLink {

    @ Sensor data to application components
    output port sensorsOut: [5] Sensors

    @ Synchronous control chain, invoked in index order every tick (last: GuardLink end-of-tick)
    output port ctrlOut: [5] Svc.Sched

    @ Drives the rate group driver (framework services)
    output port cycleOut: Svc.Cycle

    @ Uplinked command packets to the command dispatcher
    output port cmdOut: Fw.Com

    @ Command status from the dispatcher
    sync input port cmdResponseIn: Fw.CmdResponse

    @ Current simulator tick
    telemetry Tick: U32

    @ Uplink frames accepted
    telemetry UplinkCount: U32

    @ Malformed simulator frames dropped
    telemetry BadFrames: U32

    event SimConnected(tag: string size 16) severity activity high format "Connected to simulator as {}"
    event SimLost() severity warning high format "Simulator connection closed"

    time get port timeCaller
    import Fw.Event
    import Fw.Channel
  }
}
