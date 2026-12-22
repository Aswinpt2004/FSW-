#!/usr/bin/env python3
"""Result plots from campaign.json files: hazard runs per scenario (plain vs WARDEN) and guard latency.

Usage: plots.py --campaign results/fault/campaign.json [--campaign results/heldout/campaign.json ...] --out docs/img
"""
import argparse
import json
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

PLAIN, WARDEN = "#b5651d", "#2a6f97"


def hazard_bars(res, title, path):
    rows = res["runs"]
    scen = sorted({r["scenario"] for r in rows if "error" not in r})
    def frac(s, m):
        rs = [r for r in rows if r.get("scenario") == s and r.get("mode") == m and "error" not in r]
        return (sum(bool(r["hazards"]) for r in rs), len(rs))
    fig, ax = plt.subplots(figsize=(10, 4.2))
    x = range(len(scen))
    for off, m, col, lab in ((-0.2, "plain", PLAIN, "plain F´"), (0.2, "warden", WARDEN, "WARDEN")):
        vals = [frac(s, m) for s in scen]
        ax.bar([i + off for i in x], [v[0] for v in vals], 0.4, color=col, label=lab)
        for i, v in zip(x, vals):
            ax.text(i + off, v[0] + 0.05, f"{v[0]}/{v[1]}", ha="center", fontsize=7)
    ax.set_xticks(list(x))
    ax.set_xticklabels([s.split("_", 1)[0] + "\n" + s.split("_", 1)[1].replace("_", " ")[:11] for s in scen], fontsize=7)
    ax.set_ylabel("runs reaching a hazard")
    ax.yaxis.get_major_locator().set_params(integer=True)
    ax.set_title(title)
    ax.legend(frameon=False)
    ax.spines[["top", "right"]].set_visible(False)
    fig.tight_layout()
    fig.savefig(path, dpi=130)
    plt.close(fig)


def latency(results, path):
    p99s = []
    for res in results:
        for r in res["runs"]:
            g = r.get("guard") or {}
            lq = g.get("latency_req_ms") or {}
            if "p99" in lq:
                p99s.append(lq["p99"])
    if not p99s:
        return
    fig, ax = plt.subplots(figsize=(6, 3.2))
    ax.hist(p99s, bins=30, color=WARDEN)
    ax.axvline(5.0, color="#999", ls="--")
    ax.text(5.0, ax.get_ylim()[1] * 0.9, " 5 ms target", fontsize=8)
    ax.set_xlabel("guard request latency p99 per run (ms)")
    ax.set_ylabel("runs")
    ax.set_xscale("log")
    ax.spines[["top", "right"]].set_visible(False)
    fig.tight_layout()
    fig.savefig(path, dpi=130)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--campaign", action="append", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    results = []
    for c in a.campaign:
        res = json.load(open(c))
        results.append(res)
        stem = os.path.splitext(os.path.basename(c))[0]       # results/<set>/campaign.json or <set>.json
        name = os.path.basename(os.path.dirname(os.path.abspath(c))) if stem == "campaign" else stem
        hazard_bars(res, f"{name}: runs reaching a hazard (lower is better)", os.path.join(a.out, f"hazards_{name}.png"))
    latency(results, os.path.join(a.out, "latency_p99.png"))


if __name__ == "__main__":
    main()
