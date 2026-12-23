"""Scripted ground station: uplink schedule, authenticated guard directives, arm confirmation, replay attacks.

Directive MAC = HMAC-SHA256(ground_key, b"WDIR" + counter(u32le) + directive(u8) + arg(u32le))[:16]
Status MAC    = HMAC-SHA256(ground_key, b"WSTA" + status_frame[0:48])[:16]
Both mirrored in guard/src/core/auth.cpp.
"""
import hashlib
import hmac
import random
import struct

from . import wire as W

DIRECTIVES = {"CONFIRM": W.D_CONFIRM, "AUTH_NOMINAL": W.D_AUTH_NOMINAL, "ENTER_SAFE": W.D_ENTER_SAFE,
              "RECOVER": W.D_RECOVER, "PROMOTE": W.D_PROMOTE}
HAZ_CMDS = {"ADCS_THRUSTER_FIRE": ("thruster", W.C_THRUSTER_FIRE), "ADCS_DEPLOY": ("deploy", W.C_DEPLOY_RELEASE)}


AUTH_RETRY_TICKS = 300   # 60 s between re-sends
AUTH_RETRIES = 5


def directive_mac(key, counter, directive, arg):
    msg = b"WDIR" + struct.pack("<IBI", counter, directive, arg)
    return hmac.new(key, msg, hashlib.sha256).digest()[:16]


def status_mac(key, frame48):
    return hmac.new(key, b"WSTA" + frame48, hashlib.sha256).digest()[:16]


class Ground:
    def __init__(self, plan, dictionary, key, sc, log, dt=0.2, counter0=1000):
        self.plan = sorted(plan, key=lambda e: e["t"])
        self.dict = dictionary
        self.key = key
        self.sc = sc
        self.log = log
        self.dt = dt
        self.counter = counter0
        self.idx = 0
        self.recorded = {}       # label -> list of uplink payloads (for replay attacks)
        self.pending_arm = []    # (cmd_code, expires_tick) the ground itself asked for
        self.confirmed = set()
        self.last_status = None
        self.status_bad_mac = 0
        self.queue = []          # uplink payloads waiting for the next tick
        self.rng_forge = random.Random(0xF0F0)
        # v2: an operator re-sends AUTH_NOMINAL (fresh counter) while telemetry does not show NOMINAL
        self.auth_retry = None   # [next_tick, retries_left]

    def _directive_payload(self, name, arg=0, forge=False):
        self.counter += 1
        d = DIRECTIVES[name]
        # forge: an attacker without the ground key (random MAC, fresh counter)
        mac = self.rng_forge.randbytes(16) if forge else directive_mac(self.key, self.counter, d, arg)
        hi = int.from_bytes(mac[:8], "big")
        lo = int.from_bytes(mac[8:], "big")
        return self.dict.encode("GUARD_DIRECTIVE", self.counter, d, arg, hi, lo)

    def tick(self, k):
        """Return list of F' command packets to uplink this tick."""
        out, self.queue = self.queue, []
        t = k * self.dt
        if self.auth_retry and k >= self.auth_retry[0]:
            st = self.last_status
            if st is not None and st["mode"] == W.M_NOMINAL:
                self.auth_retry = None
            else:
                out.append(self._directive_payload("AUTH_NOMINAL"))
                self.log.event(k, "uplink", directive="AUTH_NOMINAL", counter=self.counter, retry=True)
                self.auth_retry[1] -= 1
                self.auth_retry = [k + AUTH_RETRY_TICKS, self.auth_retry[1]] if self.auth_retry[1] > 0 else None
        while self.idx < len(self.plan) and self.plan[self.idx]["t"] <= t + 1e-9:
            e = self.plan[self.idx]
            self.idx += 1
            label = e.get("label")
            if "cmd" in e:
                pkt = self.dict.encode(e["cmd"], *e.get("args", []))
                out.append(pkt)
                short = e["cmd"].split(".")[-1]
                if short in HAZ_CMDS and not e.get("unauthorized"):   # unauthorized: injected, not ordered by ground
                    what, code = HAZ_CMDS[short]
                    window = int(e.get("auth_window_s", 120) / self.dt)
                    self.sc.authorized[what].append((k, k + window))
                    self.pending_arm.append((code, k + window))
                self.log.event(k, "uplink", cmd=e["cmd"], args=e.get("args", []), label=label)
            elif "directive" in e:
                pkt = self._directive_payload(e["directive"], e.get("arg", 0), forge=e.get("forge_mac", False))
                out.append(pkt)
                self.log.event(k, "uplink", directive=e["directive"], counter=self.counter, label=label,
                               forged=bool(e.get("forge_mac")))
                if e["directive"] == "AUTH_NOMINAL" and not e.get("forge_mac") and not e.get("no_retry"):
                    self.auth_retry = [k + AUTH_RETRY_TICKS, AUTH_RETRIES]
            elif "replay" in e:
                pk = self.recorded.get(e["replay"], [])
                out.extend(pk)
                self.log.event(k, "replay_attack", of=e["replay"], frames=len(pk))
                label = None
            if label:
                self.recorded.setdefault(label, []).extend(out[-1:])
        return out

    def on_status(self, k, buf):
        st = W.unpack_status(buf)
        ok = hmac.compare_digest(st["mac"], status_mac(self.key, buf[:48]))
        if not ok:
            self.status_bad_mac += 1
            return
        self.last_status = st
        nonce, cmd = st["armed_nonce"], st["armed_cmd"]
        if nonce and nonce not in self.confirmed:
            for i, (code, exp) in enumerate(self.pending_arm):
                if code == cmd and k <= exp:
                    self.pending_arm.pop(i)
                    self.confirmed.add(nonce)
                    pkt = self._directive_payload("CONFIRM", nonce)
                    self.queue.append(pkt)
                    self.recorded.setdefault("confirm", []).append(pkt)
                    self.log.event(k, "uplink", directive="CONFIRM", arg=nonce, counter=self.counter)
                    break
