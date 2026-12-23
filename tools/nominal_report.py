#!/usr/bin/env python3
"""False-intervention report for the nominal study (tools/campaign.py nominal).

An intervention *episode* is a run of non-ALLOW guard decisions on the same (identity, rule) with gaps of
less than GAP control cycles (the guard re-logs a repeated outcome every 25 cycles), plus every mode
change away from NOMINAL. Raw counts (rejected/clamped requests) are reported as well.

Usage: nominal_report.py results/nominal [--json out.json]
"""
import argparse
import glob
import json
import os

GAP = 100           # cycles (20 s)
T_ORB = 5677.0      # s
NON_ALLOW = ("CLAMP", "REJECT", "ESCALATE")
SAFE_IDS = ("safe", "safe-fallback")


def episodes(audit):
    eps, last, booted = [], {}, False
    for ln in open(audit, encoding="utf-8", errors="replace"):
        f = ln.split("|")
        if len(f) < 8:
            continue
        tick, ident, cmd, verdict, rule = int(f[1]), f[2], f[3], f[4], f[5]
        if ident == "guard" and "BOOT->" in f[7]:
            booted = True              # decisions in BOOT are deferrals (start-up), not interventions
        if not booted:
            continue
        if ident == "guard":
            if "->" in f[7] and "->NOMINAL" not in f[7] and "BOOT->" not in f[7]:
                eps.append({"tick": tick, "kind": "mode", "rule": rule, "what": f[7].strip()})
            continue
        if verdict not in NON_ALLOW or ident in SAFE_IDS:
            continue               # the safe controller's own requests are not interventions on the apps
        key = (ident, rule)
        if key in last and tick - last[key] < GAP:
            last[key] = tick
            continue
        last[key] = tick
        eps.append({"tick": tick, "kind": "verdict", "rule": rule, "what": f"{ident} {cmd} {verdict}"})
    return eps


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--json")
    a = ap.parse_args()
    res = {"runs": [], "warden": {}, "plain": {}}
    for d in sorted(glob.glob(os.path.join(a.out, "runs", "*", "*_s*"))):
        mode = os.path.basename(d).split("_s")[0]
        if not os.path.exists(os.path.join(d, "summary.json")):
            continue                                   # still running
        s = json.load(open(os.path.join(d, "summary.json")))
        row = {"run": os.path.basename(d), "mode": mode, "orbits": s["duration_s"] / T_ORB,
               "hazards": sorted({h["id"] for h in s["hazards"]}), "final_soc": s["final"]["soc"],
               "payload_sun_s": s["payload_sun_s"]}
        if mode == "warden":
            m = json.load(open(os.path.join(d, "metrics.json")))
            eps = episodes(os.path.join(d, "audit.log"))
            row.update({"requests_non_allow": m["interventions"], "by_rule": m["by_rule"], "episodes": len(eps),
                        "episodes_by_rule": {}, "safe_entries": sum(1 for e in eps if "->SAFE" in e["what"]),
                        "latency_req_ms": m["latency_req_ms"]})
            for e in eps:
                row["episodes_by_rule"][e["rule"]] = row["episodes_by_rule"].get(e["rule"], 0) + 1
        res["runs"].append(row)
    for mode in ("warden", "plain"):
        rs = [r for r in res["runs"] if r["mode"] == mode]
        if not rs:
            continue
        orb = sum(r["orbits"] for r in rs)
        agg = {"runs": len(rs), "orbits": round(orb, 1), "runs_with_hazard": sum(bool(r["hazards"]) for r in rs),
               "mean_final_soc": round(sum(r["final_soc"] for r in rs) / len(rs), 3),
               "payload_sun_s_per_orbit": round(sum(r["payload_sun_s"] for r in rs) / orb, 1)}
        if mode == "warden":
            ep = sum(r["episodes"] for r in rs)
            byr = {}
            for r in rs:
                for k, v in r["episodes_by_rule"].items():
                    byr[k] = byr.get(k, 0) + v
            agg.update({"episodes": ep, "episodes_per_10_orbits": round(10 * ep / orb, 2), "episodes_by_rule": byr,
                        "hazardous_interventions": sum(bool(r["hazards"]) for r in rs),
                        "safe_entries": sum(r["safe_entries"] for r in rs),
                        "requests_non_allow": sum(r["requests_non_allow"] for r in rs),
                        "latency_req_p99_ms_worst": max(r["latency_req_ms"]["p99"] for r in rs),
                        "latency_req_max_ms": max(r["latency_req_ms"]["max"] for r in rs)})
        res[mode] = agg
    print(json.dumps({k: v for k, v in res.items() if k != "runs"}, indent=1))
    if a.json:
        json.dump(res, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
