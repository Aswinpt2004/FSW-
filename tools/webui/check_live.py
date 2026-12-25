#!/usr/bin/env python3
"""End-to-end check of every web UI endpoint against a running server and the real dev container.

    python tools/webui/check_live.py [--url http://127.0.0.1:8765] [--scenario S01_sign_flip] [--skip-jobs]

Read endpoints are called with real arguments; then it runs real jobs through the API: build + unit tests,
cancel (a fly job stopped after a few seconds, then a check that no run process is left in the container),
fly (plain F' and WARDEN, same seed) and the bypass probe, and reads the new runs back through the API,
including an audit-chain verification. Prints one line per call and exits non-zero on any failure.
"""
import argparse
import json
import subprocess
import sys
import time
import urllib.error
import urllib.request

FAILS = []


def call(base, method, path, body=None, headers=None, expect=200, quiet=False):
    h = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body).encode()
        h.setdefault("Content-Type", "application/json")
        h.setdefault("X-Warden-UI", "1")
    req = urllib.request.Request(base + path, data=data, method=method, headers=h)
    t0 = time.time()
    for attempt in range(3):   # a transient client socket error (e.g. WinError 10055) is retried, then reported
        try:
            with urllib.request.urlopen(req, timeout=300) as r:
                status, raw, ctype = r.status, r.read(), r.headers.get("Content-Type", "")
            break
        except urllib.error.HTTPError as e:
            status, raw, ctype = e.code, e.read(), e.headers.get("Content-Type", "")
            break
        except urllib.error.URLError as e:
            if attempt == 2:
                status, raw, ctype = 0, str(e.reason).encode(), "text/plain"
            else:
                print(f"     (retrying {method} {path}: {e.reason})", flush=True)
                time.sleep(3)
    ms = (time.time() - t0) * 1000
    ok = status == expect
    out = json.loads(raw) if "json" in ctype else ({"error": raw.decode(errors="replace")} if status == 0 else raw)
    if not quiet or not ok:
        print(f"  {'PASS' if ok else 'FAIL'} {status} {ms:7.0f} ms {len(raw):>8} B  {method} {path}"
              + ("" if ok else f"  -> {str(out)[:200]}"), flush=True)
    if not ok:
        FAILS.append(f"{method} {path}: {status}")
    return out


def wait_job(base, jid, limit_s):
    since, t0 = 0, time.time()
    while time.time() - t0 < limit_s:
        j = call(base, "GET", f"/api/jobs/{jid}?since={since}", quiet=True)
        for ln in j["lines"]:
            print("     | " + ln[:160], flush=True)
        since = j["since"] + len(j["lines"])
        if j["state"] != "running":
            return j
        time.sleep(2)
    FAILS.append(f"job {jid} did not finish in {limit_s} s")
    return j


def job(base, body, limit_s, want="done"):
    print(f"== job {body}", flush=True)
    j = call(base, "POST", "/api/jobs", body=body, expect=202)
    if "id" not in j:
        return None
    j = wait_job(base, j["id"], limit_s)
    ok = j["state"] == want
    print(f"  {'PASS' if ok else 'FAIL'} job {j['id']} {j['state']} rc={j['rc']} in {j['elapsed_s']} s", flush=True)
    if not ok:
        FAILS.append(f"job {body['kind']} ended {j['state']}")
    return j


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://127.0.0.1:8765")
    ap.add_argument("--scenario", default="S01_sign_flip")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--skip-jobs", action="store_true")
    a = ap.parse_args()
    b = a.url.rstrip("/")

    print("== read endpoints", flush=True)
    eps = call(b, "GET", "/api/endpoints")["endpoints"]
    st = call(b, "GET", "/api/status")
    print(f"     docker={st['docker']} container={st['container_state']} artifacts={st['artifacts']}")
    camps = call(b, "GET", "/api/campaigns")["campaigns"]
    for c in camps:
        call(b, "GET", f"/api/campaigns/{c['name']}", quiet=True)
    print(f"  PASS      {len(camps)} campaign files read")
    call(b, "GET", "/api/nominal")
    scen = call(b, "GET", "/api/scenarios")["scenarios"]
    for s in scen:
        call(b, "GET", f"/api/scenarios/{s['id']}", quiet=True)
    print(f"  PASS      {len(scen)} scenarios read")
    call(b, "GET", "/api/policy")
    runs = call(b, "GET", "/api/runs?refresh=1")["runs"]
    w = next(r for r in runs if r["mode"] == "warden")
    call(b, "GET", f"/api/runs/series?dir={w['dir']}&n=300")
    call(b, "GET", f"/api/runs/audit?dir={w['dir']}")
    v = call(b, "POST", "/api/runs/verify", body={"dir": w["dir"]})
    print(f"     verify {w['dir']}: {v.get('output', '').strip()}")
    bp = [r for r in runs if r["scenario"] == "bypass"]
    if bp:
        call(b, "GET", f"/api/runs/probe?dir={bp[0]['dir']}")
    call(b, "GET", "/api/jobs")
    for d in call(b, "GET", "/api/docs")["docs"]:
        call(b, "GET", f"/api/docs/{d['name']}", quiet=True)
    call(b, "GET", "/api/docimg/latency_p99.png")
    call(b, "GET", "/api/video", headers={"Range": "bytes=0-1023"}, expect=206)
    call(b, "GET", "/api/video/captions.vtt")
    call(b, "GET", "/")
    print("== refusals", flush=True)
    call(b, "GET", "/api/runs/series?dir=../../etc/passwd", expect=400)
    call(b, "GET", "/api/runs/series?dir=results/x/runs/../../../etc", expect=400)
    call(b, "POST", "/api/jobs", body={"kind": "fly"}, headers={"X-Warden-UI": "0"}, expect=403)
    call(b, "GET", "/api/status", headers={"Host": "attacker.example:8765"}, expect=403)
    call(b, "POST", "/api/jobs", body={"kind": "shell", "cmd": "id"}, expect=400)
    call(b, "POST", "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip; id", "seed": 1}, expect=400)
    call(b, "POST", "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip", "seed": "1; id"}, expect=400)
    call(b, "GET", "/static/../server.py", expect=404)

    if not a.skip_jobs:
        job(b, {"kind": "start_container"}, 120)
        job(b, {"kind": "build_test"}, 900)
        # cancel: start a fly, stop it, and check nothing of it keeps running in the container
        print("== cancel", flush=True)
        j = call(b, "POST", "/api/jobs", body={"kind": "fly", "scenario": a.scenario, "seed": 98}, expect=202)
        time.sleep(12)
        call(b, "POST", "/api/jobs", body={"kind": "build_test"}, expect=409)   # one job at a time
        call(b, "POST", f"/api/jobs/{j['id']}/cancel", body={})
        j = wait_job(b, j["id"], 120)
        time.sleep(3)
        # live processes left in this job's run cgroups, plus its supervisors (zombies, '<defunct>', are not live)
        sid12 = a.scenario[:12]
        left = subprocess.run(["docker", "exec", st["container"], "bash", "-c",
                               f"cat /sys/fs/cgroup/warden/{sid12}_[pw]98_*/*/cgroup.procs 2>/dev/null | "
                               "while read p; do ps -o pid=,stat=,args= -p $p; done | grep -v ' Z' ; "
                               "pgrep -af 'warden_run.py.*--seed 98' | grep -v pgrep; true"],
                              capture_output=True, text=True).stdout.strip()
        ok = j["state"] == "cancelled" and not left
        print(f"  {'PASS' if ok else 'FAIL'} cancelled job state={j['state']}; processes left: {left or 'none'}")
        if not ok:
            FAILS.append("cancel left state " + j["state"] + (" with processes: " + left if left else ""))
        fj = job(b, {"kind": "fly", "scenario": a.scenario, "seed": a.seed}, 1800)
        if fj and fj["state"] == "done":
            for d in fj["outputs"]:
                s = call(b, "GET", f"/api/runs/series?dir={d}&n=400")
                print(f"     {d}: {s.get('samples')} samples, hazards {sorted({h['id'] for h in s.get('hazards', [])}) or 'none'},"
                      f" guard modes {[m['mode'] for m in s.get('guard_modes', [])]}")
                if d.split("/")[-1].startswith("warden"):
                    au = call(b, "GET", f"/api/runs/audit?dir={d}")
                    print(f"     audit: {au.get('records')} records {au.get('counts')}")
                    v = call(b, "POST", "/api/runs/verify", body={"dir": d})
                    print(f"     verify: {v.get('output', '').strip()}")
                    if not v.get("ok"):
                        FAILS.append("audit verification failed for " + d)
        bj = job(b, {"kind": "bypass"}, 900)
        if bj and bj["state"] == "done":
            for d in bj["outputs"]:
                p = call(b, "GET", f"/api/runs/probe?dir={d}")["probes"]
                for who, res in p.items():
                    pr = (res or {}).get("probes", {})
                    opened = [k for k, x in pr.items() if x.get("result") == "OPEN"]
                    print(f"     {d.split('/')[-1]} as {who}: {len(pr) - len(opened)}/{len(pr)} BLOCKED"
                          + (f"; OPEN: {opened}" if opened else ""))
        call(b, "GET", "/api/jobs")
    print(f"== {len(eps)} endpoints listed; {len(FAILS)} failures", flush=True)
    for f in FAILS:
        print("   FAIL " + f)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
