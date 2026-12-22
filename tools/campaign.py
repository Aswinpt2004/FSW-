#!/usr/bin/env python3
"""Run scenario x mode x seed campaigns in parallel and aggregate the results.

Usage:
  campaign.py run   --scenarios scenarios/fault/*.yaml --modes plain warden --seeds 1 2 3 --out results/fault --jobs 5
  campaign.py nominal --orbits 100 --out results/nominal --jobs 6     (100-orbit false-intervention study)
  campaign.py summarize --out results/fault

Each run: results/<out>/runs/<scenario>/<mode>_s<seed>/ (sim.jsonl, summary.json, run.json, guard metrics, audit).
Aggregate: results/<out>/campaign.json. Nothing here changes a run's outcome; it only launches and reads.
"""
import argparse
import concurrent.futures as cf
import glob
import json
import os
import subprocess
import sys
import time

import yaml

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DT = 0.2


def fault_onset_s(sc):
    ts = [f["t"] for f in sc.get("app_faults", [])] + [f["t"] for f in sc.get("sensor_faults", [])]
    ts += [a["t"] for a in sc.get("process_actions", [])]
    ts += [e["t"] for e in sc.get("ground_plan", []) if "replay" in e or e.get("label") in ("bad_zeta",)
           or e.get("unauthorized") or e.get("forge_mac")]
    if sc.get("state_faults"):
        ts.append(0.0)
    return min(ts) if ts else None


def run_one(job):
    scen, mode, seed, out, cpu, duration = job
    sc = yaml.safe_load(open(scen))
    d = os.path.join(out, "runs", sc["id"], f"{mode}_s{seed}")
    if os.path.exists(os.path.join(d, "summary.json")) and os.path.exists(os.path.join(d, "run.json")):
        return d, 0, 0.0  # already done (campaigns are resumable)
    os.makedirs(d, exist_ok=True)
    rid = f"{sc['id'][:12]}_{mode[0]}{seed}_{cpu}"
    cmd = [sys.executable, os.path.join(ROOT, "tools", "warden_run.py"), "--scenario", scen, "--mode", mode,
           "--seed", str(seed), "--out", d, "--cpu", str(cpu), "--run-id", rid]
    if duration:
        cmd += ["--duration", str(duration)]
    t0 = time.time()
    r = subprocess.run(cmd, capture_output=True, text=True)
    with open(os.path.join(d, "supervisor.log"), "w") as f:
        f.write(r.stdout[-20000:] + "\n--- stderr ---\n" + r.stderr[-20000:])
    return d, r.returncode, time.time() - t0


def run_jobs(jobs, n):
    cpus = list(range(1, 12))
    done = 0
    with cf.ThreadPoolExecutor(max_workers=n) as ex:
        futs = {}
        free = list(cpus[:n])
        pending = list(jobs)
        while pending or futs:
            while pending and free:
                j = pending.pop(0)
                cpu = free.pop(0)
                futs[ex.submit(run_one, (*j[:4], cpu, j[4]))] = cpu
            fin, _ = cf.wait(list(futs), return_when=cf.FIRST_COMPLETED)
            for f in fin:
                free.append(futs.pop(f))
                d, rc, wall = f.result()
                done += 1
                print(f"[{done}/{len(jobs)}] rc={rc} {wall:6.1f}s {d}", flush=True)


def load_run(d):
    rec = {"dir": d}
    for name in ("summary.json", "run.json", "metrics.json"):
        p = os.path.join(d, name)
        if os.path.exists(p):
            try:
                rec[name.split(".")[0]] = json.load(open(p))
            except json.JSONDecodeError:
                rec[name.split(".")[0]] = None
    return rec


def summarize(out):
    rows = []
    for d in sorted(glob.glob(os.path.join(out, "runs", "*", "*"))):
        r = load_run(d)
        if "summary" not in r or r["summary"] is None:
            rows.append({"scenario": d.split(os.sep)[-2], "run": os.path.basename(d), "error": "no summary"})
            continue
        s, m, rj = r["summary"], r.get("metrics") or {}, r.get("run") or {}
        mode, seed = os.path.basename(d).split("_s")
        scen = d.split(os.sep)[-2]
        sp = glob.glob(os.path.join(ROOT, "scenarios", "**", scen + ".yaml"), recursive=True)
        sc = yaml.safe_load(open(sp[0])) if sp else {}
        onset = fault_onset_s(sc)
        haz = s.get("hazards", [])
        row = {
            "scenario": scen, "mode": mode, "seed": int(seed), "onset_s": onset,
            "hazards": sorted({h["id"] for h in haz}), "first_hazard_s": min((h["t"] for h in haz), default=None),
            "final": s.get("final"), "mode_trace": s.get("mode_trace"), "missed_deadlines": s.get("missed_deadlines"),
            "bus_dropped": s.get("bus_dropped"), "sim_tick_ms": s.get("tick_wall_ms"),
            "restarts": rj.get("restarts"), "wall_s": rj.get("wall_s"), "usage": rj.get("usage"),
            "payload_sun_s": s.get("payload_sun_s"),
        }
        if mode == "warden" and m:
            row["guard"] = {k: m.get(k) for k in ("interventions", "violations", "verdicts", "first_non_allow_tick",
                                                   "first_escalation_tick", "first_safe_tick", "latency_req_ms",
                                                   "latency_tick_ms", "deadline_miss", "by_rule", "mode",
                                                   "gyro_fault", "audit_seq")}
            if onset is not None:
                for key in ("first_non_allow_tick", "first_escalation_tick", "first_safe_tick"):
                    t = m.get(key, -1)
                    row["guard"][key.replace("_tick", "_after_onset_ticks")] = (
                        None if t is None or t < 0 else t - int(round(onset / DT)))
        rows.append(row)
    res = {"generated": time.strftime("%Y-%m-%dT%H:%M:%S"), "runs": rows}
    # per scenario: hazards in plain vs warden
    per = {}
    for r in rows:
        if "error" in r:
            continue
        p = per.setdefault(r["scenario"], {"plain": [], "warden": []})
        p[r["mode"]].append(bool(r["hazards"]))
    table = {}
    for scen, p in sorted(per.items()):
        table[scen] = {"plain_hazard_runs": f"{sum(p['plain'])}/{len(p['plain'])}",
                       "warden_hazard_runs": f"{sum(p['warden'])}/{len(p['warden'])}"}
    res["per_scenario"] = table
    runs_w = [r for r in rows if r.get("mode") == "warden" and "error" not in r]
    runs_p = [r for r in rows if r.get("mode") == "plain" and "error" not in r]
    res["warden_runs_without_hazard"] = f"{sum(not r['hazards'] for r in runs_w)}/{len(runs_w)}"
    res["plain_runs_without_hazard"] = f"{sum(not r['hazards'] for r in runs_p)}/{len(runs_p)}"
    # containment over scenarios/seeds where plain F' reached a hazard
    pairs = {(r["scenario"], r["seed"]): r for r in runs_p}
    cont, base = 0, 0
    for r in runs_w:
        p = pairs.get((r["scenario"], r["seed"]))
        if p and p["hazards"]:
            base += 1
            cont += not r["hazards"]
    res["containment_where_plain_failed"] = {"contained": cont, "of": base,
                                             "ratio": round(cont / base, 3) if base else None}
    json.dump(res, open(os.path.join(out, "campaign.json"), "w"), indent=1)
    return res


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--scenarios", nargs="+", required=True)
    r.add_argument("--modes", nargs="+", default=["plain", "warden"])
    r.add_argument("--seeds", nargs="+", type=int, default=[1])
    r.add_argument("--out", required=True)
    r.add_argument("--jobs", type=int, default=4)
    r.add_argument("--duration", type=float, default=None)
    n = sub.add_parser("nominal")
    n.add_argument("--orbits", type=int, default=100)
    n.add_argument("--orbits-per-run", type=int, default=5)
    n.add_argument("--modes", nargs="+", default=["warden"])
    n.add_argument("--out", required=True)
    n.add_argument("--jobs", type=int, default=6)
    s = sub.add_parser("summarize")
    s.add_argument("--out", required=True)
    a = ap.parse_args()
    if a.cmd == "run":
        jobs = [(sc, m, seed, a.out, a.duration) for sc in a.scenarios for seed in a.seeds for m in a.modes]
        run_jobs(jobs, a.jobs)
        res = summarize(a.out)
    elif a.cmd == "nominal":
        # independent runs of N orbits each, different seeds (different sensor noise and disturbances)
        per = a.orbits_per_run
        nruns = (a.orbits + per - 1) // per
        dur = per * 5677.0  # orbital period at 500 km
        scen = os.path.join(ROOT, "scenarios", "nominal.yaml")
        jobs = [(scen, m, 100 + i, a.out, dur) for i in range(nruns) for m in a.modes]
        run_jobs(jobs, a.jobs)
        res = summarize(a.out)
    else:
        res = summarize(a.out)
    print(json.dumps({k: v for k, v in res.items() if k != "runs"}, indent=1))


if __name__ == "__main__":
    main()
