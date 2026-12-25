#!/usr/bin/env python3
"""In-container query helper for the WARDEN web UI (tools/webui/server.py).

Runs inside the dev container (python3 -I /work/tools/webui/runq.py ...) and reads run directories under
/work/results. It only reads; nothing here changes a run. Output: one JSON document on stdout.

  runq.py list                      every run directory that has a summary.json
  runq.py series DIR [--n 1200]     downsampled state series, events, guard modes, hazards, summary, metrics
  runq.py audit DIR [--max 400]     guard decisions other than ALLOW (deduplicated like ground_view.py)
  runq.py probe DIR                 bypass probe results (probe_*.json)
  runq.py verify DIR                tools/audit_verify.py against the run's head and ground anchor
"""
import argparse
import glob
import json
import os
import subprocess
import sys

WORK = os.environ.get("WARDEN_WORK", "/work")
RES = os.path.join(WORK, "results")
sys.path.insert(0, os.path.join(WORK, "tools"))


def fail(msg, code=3):
    print(json.dumps({"error": msg}))
    sys.exit(code)


def run_dir(rel):
    """Resolve a run directory given relative to /work and refuse anything outside /work/results."""
    if not rel or "\x00" in rel:
        fail("bad dir")
    p = os.path.realpath(os.path.join(WORK, rel))
    if not p.startswith(RES + os.sep) or not os.path.isdir(p):
        fail("not a run directory under results/")
    return p


def jload(p):
    try:
        with open(p) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def cmd_list(_a):
    out = []
    for s in sorted(glob.glob(os.path.join(RES, "*", "runs", "*", "*", "summary.json"))):
        d = os.path.dirname(s)
        parts = os.path.relpath(d, RES).split(os.sep)   # campaign/runs/scenario/mode_sN
        summ = jload(s) or {}
        mode, _, seed = parts[3].partition("_s")
        out.append({"dir": os.path.relpath(d, WORK), "campaign": parts[0], "scenario": parts[2], "run": parts[3],
                    "mode": mode, "seed": int(seed) if seed.isdigit() else None,
                    "hazards": sorted({h["id"] for h in summ.get("hazards", [])}),
                    "duration_s": summ.get("duration_s"), "mtime": int(os.path.getmtime(s))})
    print(json.dumps({"runs": out}))


def onset_for(scenario):
    try:
        import yaml
        from campaign import fault_onset_s
        sp = glob.glob(os.path.join(WORK, "scenarios", "**", scenario + ".yaml"), recursive=True)
        return fault_onset_s(yaml.safe_load(open(sp[0]))) if sp else None
    except Exception:   # noqa: BLE001 - onset is a display aid only
        return None


def cmd_series(a):
    d = run_dir(a.dir)
    p = os.path.join(d, "sim.jsonl")
    if not os.path.exists(p):
        fail("no sim.jsonl in run")
    states, events, modes = [], [], []
    with open(p) as f:
        for ln in f:
            try:
                r = json.loads(ln)
            except ValueError:
                continue
            if "ev" in r:
                if r["ev"] == "guard_mode":
                    modes.append({"t": r["t"], "mode": r.get("mode")})
                elif r["ev"] != "connect":
                    events.append({k: v for k, v in r.items() if k != "tick"})
            elif "w" in r:
                states.append(r)
    # bucket downsampling: per bucket keep the max of rate/error/momentum (so spikes survive) and the last SoC/T
    n = max(50, min(a.n, 5000))
    step = max(1, -(-len(states) // n))
    keys = ("t", "w", "err", "soc", "hw", "T", "ecl")
    ser = {k: [] for k in keys}
    for i in range(0, len(states), step):
        b = states[i:i + step]
        ser["t"].append(b[0]["t"])
        for k in ("w", "err", "hw"):
            ser[k].append(max(s.get(k, 0.0) for s in b))
        for k in ("soc", "T"):
            ser[k].append(b[-1].get(k))
        ser["ecl"].append(max(s.get("ecl", 0) for s in b))
    summ = jload(os.path.join(d, "summary.json")) or {}
    scen = os.path.basename(os.path.dirname(d))
    print(json.dumps({"dir": os.path.relpath(d, WORK), "scenario": scen, "run": os.path.basename(d),
                      "samples": len(states), "step": step, "series": ser, "events": events[:2000],
                      "guard_modes": modes, "hazards": summ.get("hazards", []), "summary": summ,
                      "metrics": jload(os.path.join(d, "metrics.json")), "run_info": jload(os.path.join(d, "run.json")),
                      "onset_s": onset_for(scen), "has_audit": os.path.exists(os.path.join(d, "audit.log"))}))


def cmd_audit(a):
    d = run_dir(a.dir)
    p = os.path.join(d, "audit.log")
    if not os.path.exists(p):
        print(json.dumps({"records": 0, "decisions": [], "counts": {}, "note": "no audit log (plain F' run)"}))
        return
    from ground_view import RULES
    total, counts, seen, rows = 0, {}, set(), []
    with open(p, errors="replace") as f:
        for ln in f:
            fl = ln.rstrip("\n").split("|")
            if len(fl) != 10:
                continue
            total += 1
            counts[fl[4]] = counts.get(fl[4], 0) + 1
            if fl[4] == "ALLOW":
                continue
            rule = int(fl[5]) if fl[5].isdigit() else 0
            key = (fl[2], rule)
            if key in seen and rule not in (1104, 1201, 1202):
                continue
            seen.add(key)
            if len(rows) < a.max:
                rows.append({"seq": int(fl[0]), "t": round(int(fl[1]) * 0.2, 1), "ident": fl[2], "cmd": fl[3],
                             "verdict": fl[4], "rule": rule, "rule_name": RULES.get(rule, str(rule)), "detail": fl[7]})
    print(json.dumps({"records": total, "counts": counts, "decisions": rows}))


def cmd_probe(a):
    d = run_dir(a.dir)
    out = {}
    for p in sorted(glob.glob(os.path.join(d, "probe_*.json"))):
        out[os.path.basename(p)[6:-5]] = jload(p)
    print(json.dumps({"probes": out}))


def cmd_verify(a):
    d = run_dir(a.dir)
    log, head = os.path.join(d, "audit.log"), os.path.join(d, "audit.head")
    if not os.path.exists(log):
        fail("no audit log (plain F' run)")
    anchor = ((jload(os.path.join(d, "summary.json")) or {}).get("ground") or {}).get("audit_anchor") or ""
    cmd = [sys.executable, "-I", os.path.join(WORK, "tools", "audit_verify.py"), log, "--head", head]
    if anchor:
        cmd += ["--anchor", anchor]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    print(json.dumps({"rc": r.returncode, "ok": r.returncode == 0, "anchor": anchor,
                      "output": (r.stdout + r.stderr)[-4000:]}))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    s = sub.add_parser("series")
    s.add_argument("dir")
    s.add_argument("--n", type=int, default=1200)
    au = sub.add_parser("audit")
    au.add_argument("dir")
    au.add_argument("--max", type=int, default=400)
    for name in ("probe", "verify"):
        sub.add_parser(name).add_argument("dir")
    a = ap.parse_args()
    {"list": cmd_list, "series": cmd_series, "audit": cmd_audit, "probe": cmd_probe, "verify": cmd_verify}[a.cmd](a)


if __name__ == "__main__":
    main()
