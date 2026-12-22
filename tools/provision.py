#!/usr/bin/env python3
"""Provision the golden image: keys, signed policy, golden persistent state, signed manifest.

Ground-side tool (holds the Ed25519 signing key). Outputs into build/:
  keys/ground.key   HMAC-SHA256 ground directive key (hex)   [flight copy: guard only]
  keys/onboard.key  on-board manifest HMAC key (hex)         [flight copy: recovery only]
  keys/sign.key     Ed25519 signing key (ground only, never flown)
  keys/sign.pub     Ed25519 verify key (flight)
  golden/policy/policy.bin + policy.sig
  golden/params/core/{PrmDb.dat,adcs_cal.bin}
  golden/manifest.json + manifest.sig
Usage: provision.py [--keys] [--policy] [--state] [--manifest] (default: all)
"""
import argparse
import hashlib
import json
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, "build")
KEYS = os.path.join(B, "keys")
GOLD = os.path.join(B, "golden")
sys.path.insert(0, os.path.join(ROOT, "tools"))


def keys():
    import nacl.signing
    os.makedirs(KEYS, exist_ok=True)
    gk = os.path.join(KEYS, "ground.key")
    if not os.path.exists(gk):
        # deterministic test keys derived from a fixed seed so runs are reproducible (NOT for flight)
        seed = hashlib.sha256(b"warden-test-ground-key").digest()
        open(gk, "w").write(seed.hex() + "\n")
        open(os.path.join(KEYS, "onboard.key"), "w").write(hashlib.sha256(b"warden-test-onboard-key").hexdigest() + "\n")
        sk = nacl.signing.SigningKey(hashlib.sha256(b"warden-test-sign-key").digest())
        open(os.path.join(KEYS, "sign.key"), "wb").write(bytes(sk))
        open(os.path.join(KEYS, "sign.pub"), "wb").write(bytes(sk.verify_key))
    for f in os.listdir(KEYS):
        os.chmod(os.path.join(KEYS, f), 0o644)  # test environment: the simulator's ground model reads them


def sign(data: bytes) -> bytes:
    import nacl.signing
    sk = nacl.signing.SigningKey(open(os.path.join(KEYS, "sign.key"), "rb").read())
    return sk.sign(data).signature


def policy():
    import policy_compile
    os.makedirs(os.path.join(GOLD, "policy"), exist_ok=True)
    blob = policy_compile.compile_file(os.path.join(ROOT, "policy", "policy.yaml"))
    open(os.path.join(GOLD, "policy", "policy.bin"), "wb").write(blob)
    open(os.path.join(GOLD, "policy", "policy.sig"), "wb").write(sign(blob))


def state():
    d = os.path.join(GOLD, "params", "core")
    os.makedirs(d, exist_ok=True)
    os.makedirs(os.path.join(GOLD, "params", "payload"), exist_ok=True)
    # gyro calibration: magic + 3 x f32 bias (rad/s)
    open(os.path.join(d, "adcs_cal.bin"), "wb").write(b"WCAL" + struct.pack("<3f", 0.0, 0.0, 0.0))
    prm = os.path.join(d, "PrmDb.dat")
    if not os.path.exists(prm):
        # Let F' itself write the parameter file (exact PrmDb format and CRC): short plain-mode provisioning run.
        out = os.path.join(B, "provision_run")
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "warden_run.py"), "--scenario",
                            os.path.join(ROOT, "scenarios", "provision.yaml"), "--mode", "plain", "--out", out,
                            "--run-id", "provision", "--keep-state"], capture_output=True, text=True)
        src = "/var/warden/provision/run/core/PrmDb.dat"
        if r.returncode != 0 or not os.path.exists(src):
            sys.exit(f"provisioning run failed: {r.stderr[-2000:]}")
        open(prm, "wb").write(open(src, "rb").read())


def manifest():
    files = {}
    for root, _, fs in os.walk(GOLD):
        for f in sorted(fs):
            p = os.path.join(root, f)
            rel = os.path.relpath(p, GOLD)
            if rel.startswith("manifest"):
                continue
            files[rel] = hashlib.sha256(open(p, "rb").read()).hexdigest()
    bins = {}
    for name, rel in (("WardenCore", "fprime-app/build-artifacts/Linux/WardenCore/bin/WardenCore"),
                      ("WardenPayload", "fprime-app/build-artifacts/Linux/WardenPayload/bin/WardenPayload")):
        p = os.path.join(ROOT, rel)
        if os.path.exists(p):
            bins[name] = {"path": p, "sha256": hashlib.sha256(open(p, "rb").read()).hexdigest()}
    m = {"format": "warden-manifest-1", "version": 1, "files": dict(sorted(files.items())), "binaries": bins}
    blob = json.dumps(m, sort_keys=True, separators=(",", ":")).encode()
    open(os.path.join(GOLD, "manifest.json"), "wb").write(blob)
    open(os.path.join(GOLD, "manifest.sig"), "wb").write(sign(blob))


def main():
    ap = argparse.ArgumentParser()
    for f in ("keys", "policy", "state", "manifest"):
        ap.add_argument("--" + f, action="store_true")
    a = ap.parse_args()
    allsteps = not (a.keys or a.policy or a.state or a.manifest)
    if allsteps or a.keys:
        keys()
    if allsteps or a.policy:
        policy()
    if allsteps or a.state:
        state()
    if allsteps or a.manifest:
        manifest()
    print("provisioned", GOLD)


if __name__ == "__main__":
    main()
