"""Lockstep simulator server. See docs/design.md section 2.

Sockets (SOCK_SEQPACKET) under <run>/sim/: sensors.sock, bus.sock, downlink.sock.
Process actions requested by the scenario (kill guard, flip bits) are written to stdout as
'ACTION <json>' lines; the supervisor performs them and replies 'ACK' on stdin.
"""
import json
import math
import os
import select
import socket
import struct
import sys
import time

from . import model as M
from . import wire as W


class Log:
    def __init__(self, path):
        self.f = open(path, "w")
        self.events = []

    def event(self, tick, kind, **kw):
        rec = {"tick": tick, "t": round(tick * 0.2, 1), "ev": kind, **kw}
        self.events.append(rec)
        self.f.write(json.dumps(rec) + "\n")

    def state(self, rec):
        self.f.write(json.dumps(rec) + "\n")

    def close(self):
        self.f.close()


class Conn:
    def __init__(self, sock, listener):
        self.sock = sock
        self.listener = listener
        self.tag = None
        self.role = None
        try:
            cred = sock.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i"))
            self.pid, self.uid, self.gid = struct.unpack("3i", cred)
        except OSError:
            self.pid = self.uid = self.gid = -1
        self.missed = 0


class SimServer:
    def __init__(self, cfg, ground_factory=None):
        self.cfg = cfg
        self.run = cfg["run_dir"]
        self.mode = cfg["mode"]
        self.dt = cfg.get("dt", 0.2)
        self.ticks = int(round(cfg["duration_s"] / self.dt))
        self.sc = M.Spacecraft(seed=cfg.get("seed", 1), omega0_deg=tuple(cfg.get("omega0_deg", (3.0, -2.0, 4.0))),
                               soc0=cfg.get("soc0", 0.8))
        for f in cfg.get("sensor_faults", []):
            self.sc.gyro_fault = {"kind": f["kind"], "start": int(f["t"] / self.dt),
                                  "bias": f.get("bias", (0, 0, 0)), "rate": f.get("rate", (0, 0, 0))}
        self.actions = sorted(cfg.get("process_actions", []), key=lambda a: a["t"])
        self.expect_sensor = cfg["expect_sensor"]
        self.expect_bus = cfg["expect_bus"]
        self.deadline = cfg.get("bus_deadline_s", 0.08)
        self.reboot_ticks = cfg.get("reboot_ticks", 25)
        self.log = Log(cfg["log_path"])
        self.ground = ground_factory(self.sc, self.log) if ground_factory else None
        self.listeners = {}
        self.conns = []
        self.seq = 0
        self.down_since = {}
        self.rejoin_fail = {}   # (listener, tag) -> consecutive failed rejoin waits
        self.stats = {"bus_frames": 0, "bus_dropped": 0, "missed_deadlines": 0, "tick_wall_s": []}
        self.last_status = None
        self.mode_trace = []

    # ---------------- sockets ----------------
    def _listen(self, name):
        d = os.path.join(self.run, "sim")
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, name)
        if os.path.exists(p):
            os.unlink(p)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        s.bind(p)
        os.chmod(p, 0o600)  # supervisor relaxes permissions per mode after READY
        s.listen(16)
        s.setblocking(False)
        self.listeners[s] = name

    def _accept_all(self):
        for ls in list(self.listeners):
            while True:
                try:
                    c, _ = ls.accept()
                except BlockingIOError:
                    break
                c.setblocking(True)
                conn = Conn(c, self.listeners[ls])
                c.settimeout(1.0)
                try:
                    buf = c.recv(W.SIZES[W.T_HELLO])
                    h = W.parse_hdr(buf)
                    if h and h[0] == W.T_HELLO:
                        conn.tag, conn.role = W.unpack_hello(buf)
                except (socket.timeout, OSError):
                    pass
                c.settimeout(None)
                c.setblocking(False)
                if conn.tag is None:
                    c.close()
                    continue
                self.conns.append(conn)
                self.down_since.pop((conn.listener, conn.tag), None)
                self.log.event(self.sc.tick, "connect", listener=conn.listener, tag=conn.tag, uid=conn.uid)

    def _drop(self, conn, why):
        try:
            conn.sock.close()
        except OSError:
            pass
        if conn in self.conns:
            self.conns.remove(conn)
        self.log.event(self.sc.tick, "disconnect", listener=conn.listener, tag=conn.tag, why=why)

    def _by(self, listener, tag=None):
        return [c for c in self.conns if c.listener == listener and (tag is None or c.tag == tag)]

    # ---------------- process actions ----------------
    def _do_actions(self):
        while self.actions and self.actions[0]["t"] <= self.sc.t + 1e-9:
            a = self.actions.pop(0)
            sys.stdout.write("ACTION " + json.dumps(a) + "\n")
            sys.stdout.flush()
            ack = sys.stdin.readline()
            self.log.event(self.sc.tick, "action", action=a, ack=ack.strip())

    # ---------------- reboot pacing ----------------
    def _await_expected(self):
        """If an expected client has been absent for more than reboot_ticks, wait (bounded) for it."""
        k = self.sc.tick
        for listener, tags in (("sensors.sock", self.expect_sensor), ("bus.sock", self.expect_bus)):
            for tag in tags:
                key = (listener, tag)
                if self._by(listener, tag):
                    self.rejoin_fail.pop(key, None)
                    continue
                if self.rejoin_fail.get(key, 0) >= 2:
                    continue  # gone (e.g. refused by the launcher): no more wall-clock waits; may still join
                since = self.down_since.setdefault(key, k)
                if k - since >= self.reboot_ticks:
                    t0 = time.monotonic()
                    while not self._by(listener, tag) and time.monotonic() - t0 < self.cfg.get("rejoin_wait_s", 20):
                        select.select(list(self.listeners), [], [], 0.05)
                        self._accept_all()
                    if not self._by(listener, tag):
                        self.down_since[key] = k  # give up for now, retry after another reboot period
                        self.rejoin_fail[key] = self.rejoin_fail.get(key, 0) + 1

    # ---------------- main loop ----------------
    def serve(self):
        for n in ("sensors.sock", "bus.sock", "downlink.sock"):
            self._listen(n)
        sys.stdout.write("READY\n")
        sys.stdout.flush()
        sys.stdin.readline()  # supervisor has fixed permissions and started processes
        t0 = time.monotonic()
        while time.monotonic() - t0 < self.cfg.get("startup_wait_s", 60):
            select.select(list(self.listeners), [], [], 0.05)
            self._accept_all()
            have_s = all(self._by("sensors.sock", t) for t in self.expect_sensor)
            have_b = all(self._by("bus.sock", t) for t in self.expect_bus)
            if have_s and have_b:
                break
        self.log.event(0, "start", mode=self.mode, conns=[(c.listener, c.tag, c.uid) for c in self.conns])
        # Time acceleration cap: a tick takes at least min_tick_s of wall time. Uncapped, the sim
        # races ahead (100x real time or more) as soon as a slow client drops out of lockstep, and
        # the F' apps' asynchronous rate groups and health pings fall behind (an artefact, not a fault).
        min_tick = self.cfg.get("min_tick_s", 0.005)
        nxt = time.monotonic()
        for _ in range(self.ticks):
            self._tick()
            nxt += min_tick
            d = nxt - time.monotonic()
            if d > 0:
                time.sleep(d)
            else:
                nxt = time.monotonic()
        self._finish()

    def _tick(self):
        tw0 = time.perf_counter()
        sc = self.sc
        k = sc.tick
        self._do_actions()
        self._accept_all()
        self._await_expected()
        # uplink to core
        if self.ground:
            for pkt in self.ground.tick(k):
                for c in self._by("sensors.sock", "core"):
                    self._send(c, W.pack_uplink(self._nseq(), k, pkt))
        s = sc.sensors()
        frame = W.pack_sensor(self._nseq(), k, s)
        for c in list(self._by("sensors.sock")):
            self._send(c, frame)
        # collect bus frames until END_TICK(k) from every connected bus client (or deadline)
        frames = []
        waiting = {c for c in self._by("bus.sock") if c.missed < 3}
        t_end = time.monotonic() + self.deadline
        done = set()
        while True:
            for c in list(self._by("bus.sock")):
                self._read_bus(c, frames, waiting, k, done)
            waiting &= set(self._by("bus.sock"))
            if not waiting:
                break
            rem = t_end - time.monotonic()
            if rem <= 0:
                for c in waiting:
                    c.missed += 1
                    self.stats["missed_deadlines"] += 1
                break
            socks = [c.sock for c in self._by("bus.sock") if c.sock.fileno() >= 0]
            if not socks:
                break
            r, _, _ = select.select(socks, [], [], rem)
            if not r:
                continue
        # only a client that actually delivered END_TICK(k) is back in lockstep; an excluded
        # (missed >= 3) client stays excluded until it delivers again
        for c in done:
            c.missed = 0
        # bus arbitration: arrival order, fixed capacity per tick
        self.stats["bus_frames"] += len(frames)
        if len(frames) > M.BUS_CAPACITY:
            self.stats["bus_dropped"] += len(frames) - M.BUS_CAPACITY
            if k % 25 == 0:
                self.log.event(k, "bus_overflow", frames=len(frames))
            frames = frames[:M.BUS_CAPACITY]
        for tag, cmd, args in frames:
            sc.apply_bus_frame(cmd, args)
        # downlink (guard status relayed by the app)
        for c in self._by("downlink.sock"):
            while True:
                try:
                    b = c.sock.recv(256)
                except BlockingIOError:
                    break
                except OSError:
                    self._drop(c, "error")
                    break
                if not b:
                    self._drop(c, "eof")
                    break
                h = W.parse_hdr(b)
                if h and h[0] == W.T_STATUS and self.ground:
                    self.ground.on_status(k, b)
                    st = W.unpack_status(b)
                    if self.last_status is None or st["mode"] != self.last_status["mode"]:
                        self.mode_trace.append((k, W.MODE_NAMES[st["mode"]]))
                        self.log.event(k, "guard_mode", mode=W.MODE_NAMES[st["mode"]])
                    self.last_status = st
        nhaz = len(sc.haz)
        sc.step(self.dt)
        for hz in sc.haz[nhaz:]:
            self.log.event(hz["tick"], "hazard", id=hz["id"], detail=hz["detail"])
        if k % 5 == 0:
            self.log.state({"tick": k, "t": round(sc.t, 1), "w": round(math.degrees(M.norm(sc.w)), 4),
                            "err": round(math.degrees(sc.pointing_err()), 2), "soc": round(sc.soc, 4),
                            "T": round(sc.temp, 2), "hw": round(max(abs(x) for x in sc.hw), 6),
                            "ecl": int(sc.eclipse), "pl": int(sc.payload_on), "htr": round(sc.heater_w, 2),
                            "mode": W.MODE_NAMES[self.last_status["mode"]] if self.last_status else None})
        self.stats["tick_wall_s"].append(time.perf_counter() - tw0)

    def _read_bus(self, c, frames, waiting, k, done):
        while True:
            try:
                b = c.sock.recv(256)
            except BlockingIOError:
                return
            except OSError:
                self._drop(c, "error")
                waiting.discard(c)
                return
            if not b:
                self._drop(c, "eof")
                waiting.discard(c)
                return
            h = W.parse_hdr(b)
            if h is None:
                continue
            t, flags, seq, tick = h
            if t == W.T_ACT_REQ:
                cmd, tag, args, ref = W.unpack_act(b)
                frames.append((tag, cmd, args))
            elif t == W.T_END_TICK and tick == k:
                waiting.discard(c)
                done.add(c)

    def _send(self, c, frame):
        try:
            c.sock.send(frame)
        except (BlockingIOError, BrokenPipeError, ConnectionResetError, OSError):
            if not isinstance(sys.exc_info()[1], BlockingIOError):
                self._drop(c, "send")

    def _nseq(self):
        self.seq += 1
        return self.seq

    def _finish(self):
        sc = self.sc
        tw = sorted(self.stats.pop("tick_wall_s"))
        summary = {
            "mode": self.mode, "seed": self.cfg.get("seed", 1), "duration_s": round(sc.t, 1),
            "hazards": sc.haz,
            "final": {"w_deg_s": math.degrees(M.norm(sc.w)), "err_deg": math.degrees(sc.pointing_err()),
                      "soc": sc.soc, "temp": sc.temp, "deployed": sc.deployed, "prop_kg": sc.prop},
            "payload_sun_s": round(sc.payload_sun_s, 1),
            "mode_trace": self.mode_trace,
            "ground": {"bad_status_mac": self.ground.status_bad_mac if self.ground else 0,
                       # external audit anchor: last MAC-verified (audit_seq, hash prefix) received on the ground
                       "audit_anchor": (f"{self.ground.last_status['audit_seq']}:{self.ground.last_status['audit_hash'].hex()}"
                                        if self.ground and self.ground.last_status else None)},
            "tick_wall_ms": {"p50": 1e3 * tw[len(tw) // 2], "p99": 1e3 * tw[int(len(tw) * 0.99)]} if tw else {},
            **self.stats,
        }
        self.log.event(sc.tick, "end", **{k: v for k, v in summary.items() if k != "hazards"})
        self.log.close()
        with open(self.cfg["summary_path"], "w") as f:
            json.dump(summary, f, indent=1)
        print("DONE", flush=True)
        for c in list(self.conns):
            c.sock.close()
