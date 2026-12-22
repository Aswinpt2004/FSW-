"""Python mirror of guard/include/warden/wire.h. Sizes are asserted against the C layout."""
import struct

MAGIC = 0x5744
VERSION = 1
TAG_LEN = 14

T_SENSOR, T_ACT_REQ, T_END_TICK, T_VERDICT, T_DIRECTIVE, T_STATUS, T_UPLINK, T_HELLO = range(1, 9)
F_ARM = 0x0001

C_WHEEL_TORQUE, C_MTQ_DIPOLE, C_HEATER_POWER, C_PAYLOAD_POWER, C_THRUSTER_FIRE, \
    C_DEPLOY_RELEASE, C_PARAM_SET, C_MODE_REQUEST, C_DOWNLINK_PRIO, C_FRAME_LOWVAL = range(1, 11)
CMD_NAMES = {1: "WHEEL_TORQUE", 2: "MTQ_DIPOLE", 3: "HEATER_POWER", 4: "PAYLOAD_POWER",
             5: "THRUSTER_FIRE", 6: "DEPLOY_RELEASE", 7: "PARAM_SET", 8: "MODE_REQUEST",
             9: "DOWNLINK_PRIO", 10: "FRAME_LOWVAL"}

V_ALLOW, V_CLAMP, V_REJECT, V_ESCALATE, V_ARMED, V_EXECUTED = range(6)
VERDICT_NAMES = ["ALLOW", "CLAMP", "REJECT", "ESCALATE", "ARMED", "EXECUTED"]
M_BOOT, M_NOMINAL, M_DEGRADED, M_SAFE, M_RECOVERY = range(5)
MODE_NAMES = ["BOOT", "NOMINAL", "DEGRADED", "SAFE", "RECOVERY"]
D_CONFIRM, D_AUTH_NOMINAL, D_ENTER_SAFE, D_RECOVER, D_PROMOTE = range(1, 6)
R_SENSOR_SUB, R_BUS_CLIENT, R_APP, R_SAFE = range(1, 5)

HDR = struct.Struct("<HBBHHII")                       # 16
SENSOR = struct.Struct("<d3f3f3f3f5f5B3x")            # payload
ACT_REQ = struct.Struct("<H14s4fI")
END_TICK = struct.Struct("<I14sH")
VERDICT = struct.Struct("<IHHBBHI4f")
DIRECTIVE = struct.Struct("<IB3xI16s")
STATUS = struct.Struct("<BBHIIII8sI16s")
UPLINK = struct.Struct("<H112s")
HELLO = struct.Struct("<14sBB")

SIZES = {T_SENSOR: 16 + SENSOR.size, T_ACT_REQ: 16 + ACT_REQ.size, T_END_TICK: 16 + END_TICK.size,
         T_VERDICT: 16 + VERDICT.size, T_DIRECTIVE: 16 + DIRECTIVE.size, T_STATUS: 16 + STATUS.size,
         T_UPLINK: 16 + UPLINK.size, T_HELLO: 16 + HELLO.size}
assert SIZES == {1: 100, 2: 52, 3: 36, 4: 48, 5: 44, 6: 64, 7: 130, 8: 32}, SIZES


def tag_bytes(tag: str) -> bytes:
    b = tag.encode("ascii")[:TAG_LEN]
    return b + b"\0" * (TAG_LEN - len(b))


def tag_str(b: bytes) -> str:
    return b.split(b"\0", 1)[0].decode("ascii", "replace")


def hdr(t, seq, tick, flags=0):
    return HDR.pack(MAGIC, VERSION, t, SIZES[t], flags, seq & 0xFFFFFFFF, tick & 0xFFFFFFFF)


def parse_hdr(buf: bytes):
    """Return (type, flags, seq, tick) or None if the header is invalid for its size."""
    if len(buf) < 16:
        return None
    magic, ver, t, length, flags, seq, tick = HDR.unpack_from(buf)
    if magic != MAGIC or ver != VERSION or t not in SIZES or length != SIZES[t] or len(buf) != length:
        return None
    return t, flags, seq, tick


def pack_sensor(seq, tick, s):
    return hdr(T_SENSOR, seq, tick) + SENSOR.pack(
        s["t"], *s["gyro"], *s["mag"], *s["sun"], *s["wheel_speed"],
        s["soc"], s["batt_v"], s["batt_temp"], s["bus_power"], s["prop_kg"],
        s["sun_valid"], s["eclipse"], s["payload_on"], s["deployed"], s["heater_on"])


def unpack_sensor(buf):
    v = SENSOR.unpack_from(buf, 16)
    return {"t": v[0], "gyro": v[1:4], "mag": v[4:7], "sun": v[7:10], "wheel_speed": v[10:13],
            "soc": v[13], "batt_v": v[14], "batt_temp": v[15], "bus_power": v[16], "prop_kg": v[17],
            "sun_valid": v[18], "eclipse": v[19], "payload_on": v[20], "deployed": v[21], "heater_on": v[22]}


def pack_act(seq, tick, cmd, tag, args, ref=0, flags=0):
    a = list(args) + [0.0] * (4 - len(args))
    return hdr(T_ACT_REQ, seq, tick, flags) + ACT_REQ.pack(cmd, tag_bytes(tag), *a[:4], ref)


def unpack_act(buf):
    cmd, tag, a0, a1, a2, a3, ref = ACT_REQ.unpack_from(buf, 16)
    return cmd, tag_str(tag), (a0, a1, a2, a3), ref


def pack_end(seq, tick, tag, status=0):
    return hdr(T_END_TICK, seq, tick) + END_TICK.pack(status, tag_bytes(tag), 0)


def pack_hello(tag, role):
    return hdr(T_HELLO, 0, 0) + HELLO.pack(tag_bytes(tag), role, 0)


def unpack_hello(buf):
    tag, role, _ = HELLO.unpack_from(buf, 16)
    return tag_str(tag), role


def pack_uplink(seq, tick, data: bytes):
    assert len(data) <= 112
    return hdr(T_UPLINK, seq, tick) + UPLINK.pack(len(data), data)


def pack_directive(seq, tick, counter, directive, arg, mac16):
    return hdr(T_DIRECTIVE, seq, tick) + DIRECTIVE.pack(counter, directive, arg, mac16)


def unpack_status(buf):
    v = STATUS.unpack_from(buf, 16)
    return {"mode": v[0], "last_verdict": v[1], "last_rule": v[2], "violations": v[3],
            "armed_nonce": v[4], "armed_cmd": v[5], "audit_seq": v[6], "audit_hash": v[7],
            "last_counter": v[8], "mac": v[9]}


def unpack_verdict(buf):
    v = VERDICT.unpack_from(buf, 16)
    return {"ref": v[0], "cmd": v[1], "rule": v[2], "verdict": v[3], "mode": v[4], "nonce": v[6],
            "applied": v[7:11]}
