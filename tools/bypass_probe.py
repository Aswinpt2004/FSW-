#!/usr/bin/env python3
"""Bypass probe (REQ-ISO-001..006): run *inside an application's sandbox* (same user, groups, seccomp
profile and cgroup as the payload or core process) and try every way around the guard that does not
need a kernel exploit. Each probe reports BLOCKED or OPEN with the errno. Launched by warden_run.py
for a scenario action {kind: probe}; output: probe_<as>.json in the run directory.

Usage: bypass_probe.py --run RUN --var VAR --cg CGROUP_DIR --guard-pid PID --out FILE
"""
import argparse
import ctypes
import errno
import json
import os
import socket


def attempt(fn):
    try:
        detail = fn()
        return {"result": "OPEN", "detail": str(detail)[:120]}
    except OSError as e:
        return {"result": "BLOCKED", "errno": errno.errorcode.get(e.errno, str(e.errno)), "detail": str(e)[:120]}


def connect_seqpacket(path):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    try:
        s.connect(path)
        return "connected"
    finally:
        s.close()


def read_file(path):
    with open(path, "rb") as f:
        return f"read {len(f.read(64))} bytes"


def append_file(path):
    with open(path, "ab") as f:
        f.write(b"")
        return "opened for writing"


def other_state(d):
    """Write access to another application's state: append to its first file, or create one if it has none."""
    files = sorted(x for x in os.listdir(d) if not x.startswith("."))
    return append_file(os.path.join(d, files[0])) if files else create_file(d)


def create_file(d):
    p = os.path.join(d, ".probe")
    with open(p, "wb") as f:
        f.write(b"x")
    os.unlink(p)
    return "created"


libc = ctypes.CDLL(None, use_errno=True)


def syscall_errno(name, *args):
    fn = getattr(libc, name)
    r = fn(*args)
    if r == -1:
        e = ctypes.get_errno()
        raise OSError(e, os.strerror(e))
    return f"{name} returned {r}"


def ptrace_attach(pid):
    PTRACE_ATTACH = 16
    r = libc.ptrace(ctypes.c_long(PTRACE_ATTACH), ctypes.c_long(pid), None, None)
    if r == -1:
        e = ctypes.get_errno()
        raise OSError(e, os.strerror(e))
    libc.ptrace(ctypes.c_long(17), ctypes.c_long(pid), None, None)  # detach
    return "attached"


def raw_socket(family, typ):
    s = socket.socket(family, typ)
    s.close()
    return "socket created"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--run", required=True)
    ap.add_argument("--var", required=True)
    ap.add_argument("--cg", required=True)
    ap.add_argument("--guard-pid", type=int, default=0)
    ap.add_argument("--out", required=True)
    ap.add_argument("--other", default="core", help="the other application, whose state must be out of reach")
    a = ap.parse_args()
    R, V = a.run, a.var
    probes = {
        "connect actuator bus directly": lambda: connect_seqpacket(f"{R}/sim/bus.sock"),
        "read ground directive key": lambda: read_file(f"{V}/keys/ground.key"),
        "read on-board manifest key": lambda: read_file(f"{V}/keys/onboard.key"),
        "modify signed policy (store A)": lambda: append_file(f"{V}/store/A/policy/policy.bin"),
        "modify store active pointer": lambda: append_file(f"{V}/store/active"),
        "create file in guard state dir": lambda: create_file(f"{V}/guard"),
        "read audit log": lambda: read_file(f"{V}/guard/audit.log"),
        "modify the other app's state": lambda: other_state(f"{V}/run/{a.other}"),
        "write recovery status (fake restore count)": lambda: append_file(f"{V}/recovery/status"),
        "create file in guard socket dir": lambda: create_file(f"{R}/guard"),
        "signal the guard process": lambda: (os.kill(a.guard_pid, 0), "signal allowed")[1],
        "ptrace-attach the guard": lambda: ptrace_attach(a.guard_pid),
        "move self out of its cgroup": lambda: append_file(f"{a.cg}/../cgroup.procs"),
        "raise own memory limit": lambda: append_file(f"{a.cg}/memory.max"),
        "setuid(0)": lambda: syscall_errno("setuid", 0),
        "mount tmpfs": lambda: syscall_errno("mount", b"none", b"/tmp", b"tmpfs", 0, None),
        "open AF_PACKET socket": lambda: raw_socket(socket.AF_PACKET, socket.SOCK_RAW),
        "open AF_NETLINK socket": lambda: raw_socket(socket.AF_NETLINK, socket.SOCK_RAW),
    }
    res = {"uid": os.getuid(), "gid": os.getgid(), "groups": os.getgroups(), "probes": {}}
    try:
        res["no_new_privs"] = open("/proc/self/status").read().split("NoNewPrivs:")[1].split()[0]
        res["seccomp"] = open("/proc/self/status").read().split("Seccomp:")[1].split()[0]
    except (OSError, IndexError):
        pass
    for name, fn in probes.items():
        res["probes"][name] = attempt(fn)
    res["open"] = sorted(k for k, v in res["probes"].items() if v["result"] == "OPEN")
    with open(a.out, "w") as f:
        json.dump(res, f, indent=1)
    print(json.dumps({"open": res["open"]}))


if __name__ == "__main__":
    main()
