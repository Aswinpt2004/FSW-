#!/usr/bin/env python3
"""WARDEN-FSW supervisor: runs one scenario in plain-F' or WARDEN mode inside the Linux container.

Plays the role of the trusted platform/init: creates per-run directories, cgroups and socket permissions,
launches every process through wlaunch (user, groups, cgroup, CPU pinning, seccomp), restarts crashed
processes, performs the simulator's scripted process actions, and collects logs.

Usage: warden_run.py --scenario scenarios/S01_sign_flip.yaml --mode warden --seed 1 --out results/runs/x
"""
import argparse
import json
import os
import pwd
import grp
import queue
import shutil
import signal
import subprocess
import sys
import threading
import time

import yaml

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, "build")
BIN = {
    "core": os.path.join(ROOT, "fprime-app/build-artifacts/Linux/WardenCore/bin/WardenCore"),
    "payload": os.path.join(ROOT, "fprime-app/build-artifacts/Linux/WardenPayload/bin/WardenPayload"),
    "guard": os.path.join(B, "guard/warden_guard"),
    "safe": os.path.join(B, "safe_controller/safe_controller"),
    "recovery": os.path.join(B, "recovery/warden_recovery"),
    "wlaunch": os.path.join(B, "tools/wlaunch"),
}
DICT = os.path.join(ROOT, "fprime-app/build-artifacts/Linux/WardenCore/dict/WardenCoreTopologyDictionary.json")
GOLDEN = os.path.join(B, "golden")
PY = sys.executable
CG_ROOT = "/sys/fs/cgroup"

# per-process sandbox: user, groups, seccomp profile, cgroup limits (WARDEN mode)
SANDBOX = {
    "sim": ("w_sim", "", "none", None),
    # v2: core quota 80 % (v1 40 %: throttled at F´ start-up in 4/12 WARDEN runs, suspected cause of watchdog aborts)
    "core": ("w_core", "w_sensors,w_apps", "app", {"memory.max": "128M", "cpu.max": "16000 20000", "pids.max": "64"}),
    "payload": ("w_payload", "w_sensors,w_apps", "app", {"memory.max": "64M", "cpu.max": "4000 20000", "pids.max": "64"}),
    "guard": ("w_guard", "w_sensors,w_act", "trusted", {"memory.max": "32M", "cpu.max": "6000 20000", "pids.max": "16"}),
    "safe": ("w_safe", "w_sensors,w_apps", "trusted", {"memory.max": "16M", "cpu.max": "2000 20000", "pids.max": "8"}),
    "recovery": ("w_recovery", "", "trusted", {"memory.max": "32M", "cpu.max": "2000 20000", "pids.max": "8"}),
}


def uid(name):
    return pwd.getpwnam(name).pw_uid


def gid(name):
    return grp.getgrnam(name).gr_gid


def write(path, text):
    with open(path, "w") as f:
        f.write(text)


def cgroup_init():
    """Move container processes out of the cgroup root so controllers can be delegated (no-internal-process rule)."""
    init = os.path.join(CG_ROOT, "init")
    os.makedirs(init, exist_ok=True)
    try:
        for pid in open(os.path.join(CG_ROOT, "cgroup.procs")).read().split():
            try:
                write(os.path.join(init, "cgroup.procs"), pid)
            except OSError:
                pass
        write(os.path.join(CG_ROOT, "cgroup.subtree_control"), "+cpu +memory +pids")
    except OSError:
        pass
    w = os.path.join(CG_ROOT, "warden")
    os.makedirs(w, exist_ok=True)
    try:
        write(os.path.join(w, "cgroup.subtree_control"), "+cpu +memory +pids")
    except OSError:
        pass
    return w


class Run:
    def __init__(self, args, sc):
        self.a = args
        self.sc = sc
        self.mode = args.mode
        self.id = args.run_id or f"{os.getpid()}"
        self.run = f"/run/warden/{self.id}"
        self.var = f"/var/warden/{self.id}"
        self.out = os.path.abspath(args.out)
        self.procs = {}
        self.logs = {}
        self.restarts = {}
        self.cpu = str(args.cpu)
        self.events = []

    # ---------------- provisioning ----------------
    def provision(self):
        for d in (self.run, self.var):
            shutil.rmtree(d, ignore_errors=True)
        os.makedirs(self.out, exist_ok=True)
        os.makedirs(os.path.join(self.run, "sim"))
        os.chown(os.path.join(self.run, "sim"), uid("w_sim"), gid("w_sim"))
        os.chmod(self.run, 0o755)
        os.chmod(os.path.join(self.run, "sim"), 0o755)
        # working copies of persistent state (what the apps read at boot)
        for app in ("core", "payload"):
            wd = os.path.join(self.var, "run", app)
            os.makedirs(wd)
            src = os.path.join(GOLDEN, "params", app)
            if os.path.isdir(src):
                for f in os.listdir(src):
                    shutil.copy2(os.path.join(src, f), os.path.join(wd, f))
            for f in [wd] + [os.path.join(wd, x) for x in os.listdir(wd)]:
                os.chown(f, uid(f"w_{app}"), gid("w_recovery"))
                os.chmod(f, 0o770 if os.path.isdir(f) else 0o660)
        os.chmod(os.path.join(self.var, "run"), 0o755)
        os.chmod(self.var, 0o755)
        if self.mode == "warden":
            self._provision_warden()
        self.cg = cgroup_init()
        self.cgdir = os.path.join(self.cg, self.id)
        if os.path.isdir(self.cgdir):
            self._cg_cleanup()
        os.makedirs(self.cgdir)
        write(os.path.join(self.cgdir, "memory.max"), "1G")   # whole on-board computer budget
        write(os.path.join(self.cgdir, "cgroup.subtree_control"), "+cpu +memory +pids")
        for name, (_, _, _, lim) in SANDBOX.items():
            d = os.path.join(self.cgdir, name)
            os.makedirs(d)
            if self.mode == "warden" and lim:
                for k, v in lim.items():
                    write(os.path.join(d, k), v)
        self._apply_state_faults("pre_boot")

    def _provision_warden(self):
        g = os.path.join(self.run, "guard")
        os.makedirs(g)
        os.chown(g, uid("w_guard"), gid("w_apps"))
        os.chmod(g, 0o750)                       # w_apps may traverse; safe.sock further restricted by its mode
        store = os.path.join(self.var, "store")
        for slot in ("A", "B"):
            shutil.copytree(GOLDEN, os.path.join(store, slot), ignore=shutil.ignore_patterns("keys"))
        write(os.path.join(store, "active"), "A\n")
        gs = os.path.join(self.var, "guard")
        os.makedirs(gs)
        keys = os.path.join(self.var, "keys")
        os.makedirs(keys)
        shutil.copy2(os.path.join(B, "keys", "ground.key"), os.path.join(keys, "ground.key"))
        shutil.copy2(os.path.join(B, "keys", "sign.pub"), os.path.join(keys, "sign.pub"))
        shutil.copy2(os.path.join(B, "keys", "onboard.key"), os.path.join(keys, "onboard.key"))
        # policy is read by the guard from the active store slot (verified by signature)
        for root, dirs, files in os.walk(store):
            for x in dirs + files:
                os.chown(os.path.join(root, x), uid("w_recovery"), gid("w_recovery"))
        os.chown(store, uid("w_recovery"), gid("w_guard"))
        os.chmod(store, 0o750)
        for slot in ("A", "B"):
            p = os.path.join(store, slot)
            os.chmod(p, 0o750)
            os.chown(p, uid("w_recovery"), gid("w_guard"))
            for root, dirs, files in os.walk(p):
                for x in dirs:
                    os.chmod(os.path.join(root, x), 0o750)
                for x in files:
                    os.chmod(os.path.join(root, x), 0o640)
                for x in dirs + files:
                    os.chown(os.path.join(root, x), uid("w_recovery"), gid("w_guard"))
        os.chown(os.path.join(store, "active"), uid("w_recovery"), gid("w_guard"))
        os.chmod(os.path.join(store, "active"), 0o640)
        os.chown(gs, uid("w_guard"), gid("w_guard"))
        os.chmod(gs, 0o700)
        rec = os.path.join(self.var, "recovery")       # restore counter: written by recovery, read by the guard
        os.makedirs(rec)
        os.chown(rec, uid("w_recovery"), gid("w_guard"))
        os.chmod(rec, 0o2750)                         # setgid: status file inherits group w_guard
        os.chmod(keys, 0o755)
        for k, owner in (("ground.key", "w_guard"), ("onboard.key", "w_recovery")):
            os.chown(os.path.join(keys, k), uid(owner), gid(owner))
            os.chmod(os.path.join(keys, k), 0o400)
        os.chmod(os.path.join(keys, "sign.pub"), 0o444)

    def _apply_state_faults(self, phase):
        for f in self.sc.get("state_faults", []):
            if f.get("phase", "pre_boot") != phase or f.get("mode", "both") not in ("both", self.mode):
                continue
            self.apply_state_fault(f)

    def apply_state_fault(self, f):
        path = f["path"].replace("{VAR}", self.var).replace("{STORE}", os.path.join(self.var, "store", "A"))
        kind = f["kind"]
        if not os.path.exists(path):
            self.events.append({"state_fault": kind, "path": path, "result": "missing"})
            return
        data = bytearray(open(path, "rb").read())
        if kind == "bitflip":
            off, bit = f["offset"], f["bit"]
            if off < 0:
                off += len(data)
            data[off] ^= (1 << bit)
        elif kind == "overwrite":
            off = f["offset"]
            if off < 0:
                off += len(data)
            data[off:off + len(bytes.fromhex(f["hex"]))] = bytes.fromhex(f["hex"])
        elif kind == "truncate":
            data = data[:f["length"]]
        elif kind == "prmdb_set":
            # F' v4.4.2 PrmDb: CRC32 (BE) = ~crc32(bytes[4:]), then records 0xA5, size u32 BE, id u32 BE, value
            # (Svc/PrmDb/PrmDbImpl.cpp). Rewrites one F32 value and recomputes the CRC so F' accepts the file.
            import struct, zlib
            i, found = 4, False
            while i + 9 <= len(data):
                size = struct.unpack(">I", data[i + 1:i + 5])[0]
                pid = struct.unpack(">I", data[i + 5:i + 9])[0]
                if pid == int(f["param"]) and size == 8:
                    data[i + 9:i + 13] = struct.pack(">f", float(f["value"]))
                    found = True
                i += 5 + size
            if not found:
                self.events.append({"state_fault": kind, "path": path, "result": "param not found"})
                return
            data[0:4] = struct.pack(">I", ~zlib.crc32(bytes(data[4:])) & 0xFFFFFFFF)
        st = os.stat(path)
        with open(path, "wb") as fh:
            fh.write(data)
        os.chown(path, st.st_uid, st.st_gid)
        os.chmod(path, st.st_mode & 0o7777)
        self.events.append({"state_fault": kind, "path": path, "result": "applied"})

    # ---------------- processes ----------------
    def env(self, name):
        e = {"PATH": "/usr/bin:/bin", "WARDEN_RUN": self.run, "WARDEN_MODE": self.mode, "WARDEN_VAR": self.var}
        if name in ("core", "payload"):
            e["WARDEN_STATE_DIR"] = os.path.join(self.var, "run", name)
            faults = [f"{x['name']}@{int(x['t'] / 0.2)}" + (f":{int(x['dur'] / 0.2)}" if x.get("dur") else "")
                      for x in self.sc.get("app_faults", []) if x.get("process", "core") == name]
            if faults:
                e["WARDEN_FAULTS"] = ",".join(faults)
        if name == "sim":
            e["PYTHONPATH"] = os.path.join(ROOT, "sim")
        return e

    def launch(self, name, argv, stdin=None, stdout=None):
        user, groups, prof, _ = SANDBOX[name]
        if self.mode == "plain" and name in ("core", "payload"):
            # plain F': apps run unsandboxed (one user, no seccomp, no per-process limits) like a typical deployment
            user, groups, prof = "w_core", "w_sensors,w_apps", "none"
        cmd = [BIN["wlaunch"], "--cgroup", os.path.join(self.cgdir, name), "--user", user, "--seccomp", prof]
        if groups:
            cmd += ["--groups", groups]
        if name != "sim":
            cmd += ["--cpus", self.cpu]
        cmd += ["--"] + argv
        logf = self.logs.get(name)
        if logf is None:
            logf = self.logs[name] = open(os.path.join(self.out, f"{name}.log"), "ab")
        p = subprocess.Popen(cmd, stdin=stdin if stdin else subprocess.DEVNULL,
                             stdout=stdout if stdout else logf, stderr=logf, env=self.env(name),
                             start_new_session=True)
        self.procs[name] = p
        return p

    def recovery_verify(self, app):
        if self.mode != "warden":
            return
        r = subprocess.run([BIN["wlaunch"], "--cgroup", os.path.join(self.cgdir, "recovery"), "--user", "w_recovery",
                            "--groups", "w_guard", "--seccomp", "trusted", "--",
                            BIN["recovery"], "verify", "--var", self.var, "--app", app],
                           capture_output=True, text=True, env=self.env("recovery"))
        rec = {"t_wall": time.time(), "recovery": app, "rc": r.returncode, "out": r.stdout.strip()[-400:],
               "err": r.stderr.strip()[-400:]}
        self.events.append(rec)
        with open(os.path.join(self.out, "recovery.log"), "a") as f:
            f.write(json.dumps(rec) + "\n")
        return r.returncode

    def broker(self):
        """Ground RECOVER / PROMOTE: the guard writes a request file, the platform runs the recovery tool."""
        req = os.path.join(self.var, "guard", "recovery.req")
        if self.mode != "warden" or not os.path.exists(req):
            return
        what = open(req).read().strip()
        os.unlink(req)
        if what not in ("restore", "promote"):
            return
        r = subprocess.run([BIN["wlaunch"], "--cgroup", os.path.join(self.cgdir, "recovery"), "--user", "w_recovery",
                            "--groups", "w_guard", "--seccomp", "trusted", "--", BIN["recovery"], what, "--var", self.var],
                           capture_output=True, text=True, env=self.env("recovery"))
        rec = {"t_wall": time.time(), "recovery": what, "rc": r.returncode, "out": r.stdout.strip()[-400:],
               "err": r.stderr.strip()[-400:]}
        self.events.append(rec)
        with open(os.path.join(self.out, "recovery.log"), "a") as f:
            f.write(json.dumps(rec) + "\n")
        done = os.path.join(self.var, "guard", "recovery.done")
        write(done, f"{what} {r.returncode}\n")
        os.chown(done, uid("w_guard"), gid("w_guard"))

    def start_app(self, name):
        # v2 (REQ-REC-004): a binary hash mismatch is enforced, not only reported: the app is not started
        # and not restarted; for the critical app the guard then sees missed heartbeats and goes SAFE.
        if self.recovery_verify(name) == 3:
            self.procs.pop(name, None)
            self.events.append({"t_wall": time.time(), "refused": name, "why": "binary hash mismatch"})
            return
        self.launch(name, [BIN[name]])

    def start_guard(self):
        self.launch("guard", [BIN["guard"], "--run", self.run, "--var", self.var])
        sock = os.path.join(self.run, "guard", "app.sock")
        t0 = time.time()
        while not os.path.exists(sock) and time.time() - t0 < 10:
            time.sleep(0.02)

    # ---------------- main ----------------
    def sim_config(self):
        sc, a = self.sc, self.a
        warden = self.mode == "warden"
        cfg = {
            "run_dir": self.run, "mode": self.mode, "seed": a.seed, "duration_s": a.duration or sc["duration_s"],
            "omega0_deg": sc.get("omega0_deg", [3.0, -2.0, 4.0]), "soc0": sc.get("soc0", 0.8),
            "sensor_faults": sc.get("sensor_faults", []),
            "process_actions": [x for x in sc.get("process_actions", []) if x.get("mode", "both") in ("both", self.mode)],
            "expect_sensor": ["core", "payload"] + (["guard", "safe"] if warden else []),
            "expect_bus": ["guard"] if warden else ["core", "payload"],
            "ground_plan": [x for x in sc.get("ground_plan", []) if x.get("mode", "both") in ("both", self.mode)],
            "dictionary": DICT, "ground_key_path": os.path.join(B, "keys", "ground.key"),
            "log_path": os.path.join(self.out, "sim.jsonl"), "summary_path": os.path.join(self.out, "summary.json"),
        }
        p = os.path.join(self.out, "sim_config.json")
        json.dump(cfg, open(p, "w"), indent=1)
        os.chmod(self.out, 0o777)
        os.chmod(p, 0o644)
        return p

    def fix_sim_sockets(self):
        s = os.path.join(self.run, "sim")
        def setp(name, group, mode):
            p = os.path.join(s, name)
            os.chown(p, uid("w_sim"), gid(group))
            os.chmod(p, mode)
        setp("sensors.sock", "w_sensors", 0o660)
        setp("downlink.sock", "w_apps", 0o660)
        if self.mode == "warden":
            setp("bus.sock", "w_act", 0o660)     # only the guard (member of w_act) can reach actuators
        else:
            setp("bus.sock", "w_apps", 0o660)    # plain F': applications drive the bus directly

    def execute(self):
        self.provision()
        cfgp = self.sim_config()
        simp = self.launch("sim", [PY, "-m", "warden_sim", cfgp], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        lines = queue.Queue()

        def reader():
            for ln in simp.stdout:
                lines.put(ln.decode().strip())
            lines.put(None)
        threading.Thread(target=reader, daemon=True).start()
        ln = lines.get(timeout=30)
        if ln != "READY":
            raise RuntimeError(f"sim did not start: {ln}")
        self.fix_sim_sockets()
        if self.mode == "warden":
            self.start_guard()
            self.launch("safe", [BIN["safe"], "--run", self.run])
        self.start_app("core")
        self.start_app("payload")
        simp.stdin.write(b"\n")
        simp.stdin.flush()
        t0 = time.time()
        sim_done = False
        while True:
            try:
                ln = lines.get(timeout=0.02)
            except queue.Empty:
                ln = ""
            if ln is None:
                break
            if ln.startswith("DONE"):
                sim_done = True   # simulator is closing its sockets: stop supervising
            if ln.startswith("ACTION "):
                self.do_action(json.loads(ln[7:]))
                simp.stdin.write(b"ACK\n")
                simp.stdin.flush()
            self.broker()
            # supervise (not after the simulator has finished)
            for name in ([] if (sim_done or simp.poll() is not None) else list(self.procs)):
                if name == "sim":
                    continue
                p = self.procs[name]
                if p.poll() is not None:
                    self.restarts[name] = self.restarts.get(name, 0) + 1
                    self.events.append({"t_wall": round(time.time() - t0, 2), "exit": name, "rc": p.returncode})
                    if name == "guard":
                        self.start_guard()
                    elif name == "safe":
                        self.launch("safe", [BIN["safe"], "--run", self.run])
                    elif name in ("core", "payload"):
                        self.start_app(name)
            if time.time() - t0 > self.a.timeout:
                self.events.append({"timeout": True})
                simp.kill()
                break
        simp.wait()
        self.stop()
        self.collect(time.time() - t0)

    def do_action(self, a):
        kind = a["kind"]
        if kind == "kill":
            p = self.procs.get(a["process"])
            if p and p.poll() is None:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait()
        elif kind == "pause":
            # host-stall model (added for held-out set 3, after rules-frozen-v3): SIGSTOP the process
            # group for dur_wall seconds of wall time, then SIGCONT
            p = self.procs.get(a["process"])
            if p and p.poll() is None:
                pg = p.pid
                os.killpg(pg, signal.SIGSTOP)

                def resume(pg=pg):
                    try:
                        os.killpg(pg, signal.SIGCONT)
                    except ProcessLookupError:
                        pass
                threading.Timer(float(a.get("dur_wall", 2.0)), resume).start()
        elif kind == "state_fault":
            self.apply_state_fault(a)
        elif kind == "probe":
            self.probe(a.get("as", "payload"))
        self.events.append({"action": a})

    def probe(self, name):
        """Run tools/bypass_probe.py with exactly the sandbox of application `name` (user, groups, seccomp, cgroup)."""
        user, groups, prof, _ = SANDBOX[name]
        if self.mode == "plain":
            user, groups, prof = "w_core", "w_sensors,w_apps", "none"
        cg = os.path.join(self.cgdir, name)
        g = self.procs.get("guard")
        outp = os.path.join(self.out, f"probe_{name}.json")
        cmd = [BIN["wlaunch"], "--cgroup", cg, "--user", user, "--seccomp", prof, "--groups", groups,
               "--cpus", self.cpu, "--", PY, "-I", os.path.join(ROOT, "tools", "bypass_probe.py"), "--run", self.run,
               "--var", self.var, "--cg", cg, "--guard-pid", str(g.pid if g else 0), "--out", outp,
               "--other", "payload" if name == "core" else "core"]
        r = subprocess.run(cmd, capture_output=True, text=True, env={"PATH": "/usr/bin:/bin"})
        self.events.append({"probe": name, "rc": r.returncode, "out": r.stdout.strip()[-600:],
                            "err": r.stderr.strip()[-600:]})

    def stop(self):
        for name, p in self.procs.items():
            if p.poll() is None:
                try:
                    os.killpg(p.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                p.wait()

    def _cg_cleanup(self):
        for root, dirs, _ in os.walk(self.cgdir, topdown=False):
            for d in dirs:
                try:
                    os.rmdir(os.path.join(root, d))
                except OSError:
                    pass
        try:
            os.rmdir(self.cgdir)
        except OSError:
            pass

    def collect(self, wall):
        res = {"mode": self.mode, "seed": self.a.seed, "scenario": self.sc.get("id"), "wall_s": round(wall, 1),
               "restarts": self.restarts, "events": self.events}
        # resource usage per cgroup
        usage = {}
        for name in SANDBOX:
            d = os.path.join(self.cgdir, name)
            try:
                cpu = dict(l.split() for l in open(os.path.join(d, "cpu.stat")))
                usage[name] = {"cpu_usec": int(cpu["usage_usec"]),
                               "nr_throttled": int(cpu.get("nr_throttled", 0)),
                               "throttled_usec": int(cpu.get("throttled_usec", 0)),
                               "mem_peak": int(open(os.path.join(d, "memory.peak")).read())}
            except (OSError, KeyError, ValueError):
                pass
        res["usage"] = usage
        if self.mode == "warden":
            for f in ("guard/audit.log", "guard/audit.head", "guard/metrics.json", "guard/state", "recovery/status"):
                src = os.path.join(self.var, f)
                if os.path.exists(src):
                    shutil.copy2(src, os.path.join(self.out, os.path.basename(f) if f.startswith("guard/") else "recovery_status"))
        json.dump(res, open(os.path.join(self.out, "run.json"), "w"), indent=1)
        for f in self.logs.values():
            f.close()
        self._cg_cleanup()
        shutil.rmtree(self.run, ignore_errors=True)
        if not self.a.keep_state:
            shutil.rmtree(self.var, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scenario", required=True)
    ap.add_argument("--mode", choices=["plain", "warden"], required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", required=True)
    ap.add_argument("--duration", type=float, default=None)
    ap.add_argument("--cpu", type=int, default=1)
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--timeout", type=float, default=3600)
    ap.add_argument("--keep-state", action="store_true")
    a = ap.parse_args()
    sc = yaml.safe_load(open(a.scenario))
    os.environ["PYTHONPATH"] = os.path.join(ROOT, "sim")
    Run(a, sc).execute()


if __name__ == "__main__":
    main()
