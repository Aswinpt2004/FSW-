#!/usr/bin/env python3
"""Ground view: what an operator sees for one run (or a plain/WARDEN pair).

Prints a timeline of uplinks, guard mode changes (from MAC-verified STATUS telemetry), hazards and the
guard's audit decisions, and draws rate / pointing error / state of charge / wheel momentum.

Usage: ground_view.py RUN_DIR [RUN_DIR2] [--png out.png] [--events N]
"""
import argparse
import json
import os
import sys

RULES = {101: "IPC-001 malformed", 102: "IPC-002 stale", 201: "ID-001 unknown uid", 202: "ID-002 impersonation",
         203: "ID-003 quarantined", 301: "CAP-001 no capability", 302: "CAP-002 mode", 303: "CAP-003 rate",
         304: "CAP-004 range", 305: "CAP-005 non-finite", 401: "2S-001 no ARM", 402: "2S-002 armed",
         403: "2S-003 bad confirm", 404: "2S-004 expired", 405: "2S-005 revalidation", 501: "INV-001 damping",
         502: "INV-002 envelope", 503: "INV-003 wheel H", 504: "INV-004 slew", 505: "INV-005 power",
         508: "INV-008 range", 509: "INV-009 gyro", 601: "PRM-001 param", 701: "MODE-001", 801: "HB-001 heartbeat",
         901: "ESC-001 repeated", 1001: "POL-001 policy", 1002: "POL-002 fallback", 1101: "DIR-001 MAC", 1102: "DIR-002 replay",
         1103: "DIR-003 precondition", 1104: "DIR-004 accepted", 1201: "REC-001 restore", 1202: "REC-002 recovery",
         1301: "BOOT-001", 1401: "GRD-001 unclean restart"}


def load(d):
    states, events = [], []
    with open(os.path.join(d, "sim.jsonl")) as f:
        for ln in f:
            r = json.loads(ln)
            (events if "ev" in r else states).append(r)
    audit = []
    p = os.path.join(d, "audit.log")
    if os.path.exists(p):
        for ln in open(p, errors="replace"):
            f = ln.rstrip("\n").split("|")
            if len(f) == 10 and f[4] != "ALLOW":
                audit.append({"t": int(f[1]) * 0.2, "ident": f[2], "cmd": f[3], "verdict": f[4], "rule": int(f[5]),
                              "detail": f[7]})
    summ = json.load(open(os.path.join(d, "summary.json"))) if os.path.exists(os.path.join(d, "summary.json")) else {}
    return states, events, audit, summ


def timeline(d, n):
    states, events, audit, summ = load(d)
    print(f"=== {d}  mode={summ.get('mode')} seed={summ.get('seed')} duration={summ.get('duration_s')} s")
    rows = []
    for e in events:
        if e["ev"] in ("uplink", "replay_attack", "hazard", "guard_mode", "action"):
            what = {k: v for k, v in e.items() if k not in ("tick", "t", "ev")}
            rows.append((e["t"], e["ev"], json.dumps(what)[:100]))
    seen = set()
    for a in audit:
        key = (a["ident"], a["rule"])
        if key in seen and a["rule"] not in (1104, 1201, 1202):
            continue
        seen.add(key)
        rows.append((round(a["t"], 1), "guard", f"{a['verdict']:8s} {RULES.get(a['rule'], a['rule'])} "
                     f"{a['ident']} {a['cmd']} {a['detail'][:50]}"))
    rows.sort(key=lambda r: r[0])
    for t, k, w in rows[:n]:
        print(f"  t={t:8.1f}  {k:13s} {w}")
    if len(rows) > n:
        print(f"  ... {len(rows) - n} more")
    print(f"  hazards: {sorted({h['id'] for h in summ.get('hazards', [])}) or 'none'}")
    print(f"  final: {json.dumps({k: round(v, 3) if isinstance(v, float) else v for k, v in summ.get('final', {}).items()})}")
    return states


def plot(runs, png):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, ax = plt.subplots(4, 1, figsize=(10, 9), sharex=True)
    for d, states in runs:
        t = [s["t"] for s in states]
        lab = os.path.basename(d.rstrip("/"))
        ax[0].plot(t, [s["w"] for s in states], label=lab, lw=1)
        ax[1].plot(t, [s["err"] for s in states], lw=1)
        ax[2].plot(t, [s["soc"] for s in states], lw=1)
        ax[3].plot(t, [s["hw"] for s in states], lw=1)
    ax[0].set_ylabel("rate [deg/s]")
    ax[0].set_yscale("symlog", linthresh=1.0)
    ax[1].set_ylabel("sun error [deg]")
    ax[2].set_ylabel("SoC")
    ax[3].set_ylabel("max |h| [N m s]")
    ax[3].axhline(0.0198, ls=":", c="k", lw=0.8)
    ax[3].set_xlabel("time [s]")
    ax[0].legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(png, dpi=110)
    print(f"plot: {png}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("runs", nargs="+")
    ap.add_argument("--png")
    ap.add_argument("--events", type=int, default=40)
    a = ap.parse_args()
    out = []
    for d in a.runs:
        if not os.path.exists(os.path.join(d, "sim.jsonl")):
            print(f"no sim.jsonl in {d}", file=sys.stderr)
            return 2
        out.append((d, timeline(d, a.events)))
    if a.png:
        plot(out, a.png)
    return 0


if __name__ == "__main__":
    sys.exit(main())
