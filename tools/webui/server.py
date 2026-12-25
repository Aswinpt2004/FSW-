#!/usr/bin/env python3
"""WARDEN-FSW web UI: a local, offline control and results console.

    python tools/webui/server.py [--port 8765] [--no-docker]      then open http://127.0.0.1:8765/

Python standard library only (PyYAML optional, for the policy and scenario views). Listens on 127.0.0.1 only.
The host side reads the committed results (results/campaigns, scenarios, policy, docs, the explainer
video); everything that needs Linux (building, flying a scenario, reading run logs, verifying an audit
chain) runs in the dev container through `docker exec`, exactly as tools/dock.sh and tools/demo.sh do.
The UI launches only the fixed job types listed in JOB_KINDS; no request can supply a shell command.

API (all JSON unless noted); GET /api/endpoints lists them:
  GET  /api/status                     Docker, container, image, build artefacts, provisioned keys
  GET  /api/campaigns                  committed campaign files with headline numbers
  GET  /api/campaigns/<name>           one campaign: per-run rows, per-scenario table, containment, run links
  GET  /api/nominal                    nominal-study reports (interventions per 10 orbits, latency)
  GET  /api/scenarios                  scenario catalogue (development, held-out 1-3, nominal, bypass)
  GET  /api/scenarios/<id>             one scenario: YAML source and parsed fields
  GET  /api/policy                     capability policy: YAML source and parsed tables
  GET  /api/runs                       run directories present in the container
  GET  /api/runs/series?dir=D          downsampled telemetry, guard modes, events, hazards, metrics
  GET  /api/runs/audit?dir=D           guard decisions other than ALLOW
  GET  /api/runs/probe?dir=D           bypass-probe results
  POST /api/runs/verify  {dir}         verify the run's audit hash chain against the ground anchor
  GET  /api/jobs                       jobs started from this server
  POST /api/jobs  {kind, ...}          start a job (see JOB_KINDS); one job runs at a time
  GET  /api/jobs/<id>?since=N          job state and log lines from N
  POST /api/jobs/<id>/cancel           stop a running job
  GET  /api/docs, /api/docs/<name>     project documents (markdown); /api/docimg/<name>.png their figures
  GET  /api/video, /api/video/captions.vtt   explainer video (byte ranges) and its captions
"""
import argparse
import collections
import glob
import json
import os
import re
import subprocess
import sys
import threading
import time
import urllib.parse
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    import yaml
except ImportError:  # the policy and scenario views fall back to raw text
    yaml = None

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STATIC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static")
CONTAINER = os.environ.get("WARDEN_CONTAINER", "wdev")
IMAGE = os.environ.get("WARDEN_IMAGE", "warden-dev:2")
RUNQ = "/work/tools/webui/runq.py"
# same sync as tools/dock.sh: copy the read-only source mount into the work volume, keep build and results
SYNC = ("rsync -a --delete --exclude 'build*/' --exclude '.git/' --exclude '/results/' --exclude 'fprime-app/build-*' "
        "--exclude '__pycache__/' --filter 'P build*/' --filter 'P fprime-app/build-*' --filter 'P /results/' "
        "/src/ /work/")
NOWIN = getattr(subprocess, "CREATE_NO_WINDOW", 0)
DIR_RE = re.compile(r"^results/[A-Za-z0-9_.\-]+/runs/[A-Za-z0-9_.\-]+/[A-Za-z0-9_.\-]+$")
ID_RE = re.compile(r"^[A-Za-z0-9_\-]{1,64}$")

# committed campaign files: label, version, set, and the container output folders holding their run logs
CAMPAIGNS = {
    "fault": ("v1 development set (S01-S12)", "v1", "development", ["fault"]),
    "heldout": ("v1 held-out set 1 (H01-H12)", "v1", "held-out 1", ["heldout"]),
    "nominal": ("v1 nominal study (100 orbits)", "v1", "nominal", ["nominal"]),
    "rulesv2_fault": ("v2 development set", "v2", "development", ["fault_v2r"]),
    "rulesv2_heldout2": ("v2 held-out set 2 (H13-H24)", "v2", "held-out 2", ["heldout2"]),
    "rulesv2_heldout1_seen": ("v2 re-run of held-out set 1 (now seen)", "v2", "held-out 1 (seen)", ["heldout1_v2"]),
    "rulesv2_nominal": ("v2 nominal study (100 orbits)", "v2", "nominal", ["nominal_v2"]),
    "rulesv3_fault": ("v3 development set", "v3", "development", ["v3_fault_rerun", "v3_fault"]),
    "rulesv3_heldout3": ("v3 held-out set 3 (H25-H36)", "v3", "held-out 3", ["v3_heldout3"]),
    "rulesv3_nominal": ("v3 nominal study (100 orbits)", "v3", "nominal", ["v3_nominal"]),
    "fault_v1": ("harness run 1 of the development set, 11 jobs (superseded)", "v1", "harness", ["fault_v1"]),
    "fault_v2_j11": ("harness run 2 of the development set, 11 jobs (superseded)", "v1", "harness", ["fault_v2_j11"]),
    "rulesv3_fault_with_stalled_batch": ("v3 development set, first pass with a stalled batch (superseded)", "v3",
                                         "harness", ["v3_fault"]),
}
SCENARIO_SETS = [("development", "scenarios/fault"), ("held-out 1", "scenarios/heldout"),
                 ("held-out 2", "scenarios/heldout2"), ("held-out 3", "scenarios/heldout3")]
DOCS = ["README.md", "docs/results.md", "docs/design.md", "docs/requirements.md", "docs/threat-model.md",
        "docs/cubesat-background.md", "docs/prior-art.md", "todo.md"]
VIDEO = os.path.join(ROOT, "docs", "video", "warden_explainer.mp4")
CAPTIONS = os.path.join(ROOT, "docs", "video", "warden_explainer.srt")


class ApiError(Exception):
    def __init__(self, status, msg):
        super().__init__(msg)
        self.status = status


# ---------------------------------------------------------------- docker ----------------------------------------------
class Docker:
    def __init__(self, enabled=True):
        self.enabled = enabled
        self._synced = False
        self._lock = threading.Lock()

    def run(self, args, timeout=60, stdin=None):
        if not self.enabled:
            raise ApiError(HTTPStatus.SERVICE_UNAVAILABLE, "Docker access is disabled (--no-docker)")
        try:
            return subprocess.run(["docker", *args], capture_output=True, text=True, timeout=timeout, input=stdin,
                                  creationflags=NOWIN, encoding="utf-8", errors="replace")
        except FileNotFoundError:
            raise ApiError(HTTPStatus.SERVICE_UNAVAILABLE, "docker is not installed or not on PATH") from None
        except subprocess.TimeoutExpired:
            raise ApiError(HTTPStatus.GATEWAY_TIMEOUT, f"docker {args[0]} timed out after {timeout} s") from None

    def container_state(self):
        r = self.run(["inspect", "-f", "{{.State.Status}}", CONTAINER], timeout=15)
        return r.stdout.strip() if r.returncode == 0 else "missing"

    def exec(self, script, timeout=60):
        return self.run(["exec", CONTAINER, "bash", "-c", script], timeout=timeout)

    def sync(self, force=False):
        with self._lock:
            if self._synced and not force:
                return
            r = self.exec(SYNC, timeout=120)
            if r.returncode != 0:
                raise ApiError(HTTPStatus.SERVICE_UNAVAILABLE, "could not sync sources into the container: "
                               + (r.stderr.strip() or r.stdout.strip())[-300:])
            self._synced = True

    def runq(self, *args, timeout=90):
        if self.container_state() != "running":
            raise ApiError(HTTPStatus.SERVICE_UNAVAILABLE, f"container {CONTAINER} is not running (Overview: Start)")
        self.sync()
        r = self.run(["exec", CONTAINER, "python3", "-I", RUNQ, *args], timeout=timeout)
        try:
            out = json.loads(r.stdout)
        except ValueError:
            raise ApiError(HTTPStatus.BAD_GATEWAY, "run query failed: " + (r.stderr or r.stdout)[-400:]) from None
        if r.returncode != 0 or (isinstance(out, dict) and "error" in out and len(out) == 1):
            raise ApiError(HTTPStatus.NOT_FOUND if r.returncode == 3 else HTTPStatus.BAD_GATEWAY,
                           out.get("error", "run query failed") if isinstance(out, dict) else "run query failed")
        return out


# ---------------------------------------------------------------- jobs ------------------------------------------------
def scenario_index():
    out = {}
    for setname, d in SCENARIO_SETS:
        for p in sorted(glob.glob(os.path.join(ROOT, d, "*.yaml"))):
            out[os.path.basename(p)[:-5]] = (setname, os.path.relpath(p, ROOT).replace("\\", "/"))
    for sid, rel in (("nominal", "scenarios/nominal.yaml"), ("bypass", "scenarios/bypass.yaml")):
        out[sid] = ("other", rel)
    return out


def progress_loop(dirs, total):
    """Shell fragment: every 10 s print each run's simulated time (last state record of its sim.jsonl)."""
    tot = f" of {float(total):.0f}" if isinstance(total, (int, float)) else ""
    body = "; ".join(f"t=$(tail -c 400 {d}/sim.jsonl 2>/dev/null | grep -o '\"t\": [0-9.]*' | tail -1 | cut -d' ' -f2); "
                     f"echo \"  {d.split('/')[-1]}: simulated ${{t:-0}}{tot} s\"" for d in dirs)
    return f"( while sleep 10; do {body}; done ) & PROG=$!;"


def job_script(kind, p):
    """Fixed command templates. Returns (title, in-container script, run dirs it writes, needs_container)."""
    build = "cmake -S . -B build -G Ninja >/dev/null && cmake --build build"
    if kind == "start_container":
        return "Start the dev container", None, [], False
    if kind == "build_test":
        return ("Build trusted components and run unit tests",
                f"{build} && ctest --test-dir build --output-on-failure", [], True)
    if kind == "build_fprime":
        return ("Build the F\u00b4 deployments (several minutes)",
                "cd fprime-app && . /opt/venv/bin/activate && fprime-util generate -f && fprime-util build && "
                "(fprime-util generate -f WardenPayload || true)", [], True)
    if kind == "provision":
        return "Provision test keys, signed policy and golden state", f"{build} >/dev/null && python3 tools/provision.py", [], True
    if kind == "fly":
        sid = p.get("scenario", "")
        seed = p.get("seed", 1)
        idx = scenario_index()
        if sid not in idx or sid == "bypass":
            raise ApiError(HTTPStatus.BAD_REQUEST, "unknown scenario")
        if not isinstance(seed, int) or isinstance(seed, bool) or not 1 <= seed <= 99:
            raise ApiError(HTTPStatus.BAD_REQUEST, "seed must be an integer 1..99")
        modes = p.get("modes") or ["plain", "warden"]
        if not isinstance(modes, list) or not modes or any(m not in ("plain", "warden") for m in modes):
            raise ApiError(HTTPStatus.BAD_REQUEST, "modes must be a subset of [plain, warden]")
        modes = sorted(set(modes), key=["plain", "warden"].index)
        dur = p.get("duration_s")
        if dur is not None and (not isinstance(dur, (int, float)) or isinstance(dur, bool) or not 30 <= dur <= 60000):
            raise ApiError(HTTPStatus.BAD_REQUEST, "duration_s must be 30..60000")
        dirs = [f"results/webui/runs/{sid}/{m}_s{seed}" for m in modes]
        total = dur
        if total is None and yaml is not None:
            total = (yaml.safe_load(open(os.path.join(ROOT, idx[sid][1]), encoding="utf-8")) or {}).get("duration_s")
        script = (f"rm -rf {' '.join(dirs)} || exit 1; {progress_loop(dirs, total)} python3 tools/campaign.py run "
                  f"--scenarios {idx[sid][1]} --modes {' '.join(modes)} --seeds {seed} --out results/webui --jobs 2"
                  + (f" --duration {float(dur)}" if dur else "") + "; rc=$?; kill $PROG 2>/dev/null; exit $rc")
        return f"Fly {sid} (seed {seed}) on {' and '.join(modes)}", script, dirs, True
    if kind == "bypass":
        dirs = ["results/webui_bypass/runs/bypass/plain_s1", "results/webui_bypass/runs/bypass/warden_s1"]
        return ("Bypass probe: sandbox escape attempts from the payload and core identities",
                f"rm -rf {' '.join(dirs)} || exit 1; {progress_loop(dirs, 120)} python3 tools/campaign.py run "
                "--scenarios scenarios/bypass.yaml --modes plain warden --seeds 1 --out results/webui_bypass --jobs 2"
                "; rc=$?; kill $PROG 2>/dev/null; exit $rc", dirs, True)
    raise ApiError(HTTPStatus.BAD_REQUEST, f"unknown job kind {kind!r}")


def run_id_prefixes(job):
    """Run-id prefixes of the runs a fly or bypass job starts (campaign.run_one: f"{id[:12]}_{mode[0]}{seed}_{cpu}")."""
    out = []
    for d in job.outputs:
        parts = d.split("/")            # results/<out>/runs/<scenario>/<mode>_s<seed>
        mode, _, seed = parts[-1].partition("_s")
        sid = parts[-2]
        if ID_RE.match(sid) and mode in ("plain", "warden") and seed.isdigit():
            out.append(f"{sid[:12]}_{mode[0]}{seed}_")
    return out


JOB_KINDS = ["start_container", "build_test", "build_fprime", "provision", "fly", "bypass"]


class Job:
    def __init__(self, jid, kind, params, title, outputs):
        self.id, self.kind, self.params, self.title, self.outputs = jid, kind, params, title, outputs
        self.state, self.rc, self.started, self.ended = "running", None, time.time(), None
        self.lines = collections.deque(maxlen=4000)
        self.dropped = 0
        self.proc = None
        self.cancelled = False

    def log(self, line):
        if len(self.lines) == self.lines.maxlen:
            self.dropped += 1
        self.lines.append(line.rstrip("\r\n"))

    def view(self, since=None):
        v = {"id": self.id, "kind": self.kind, "params": self.params, "title": self.title, "state": self.state,
             "rc": self.rc, "started": self.started, "ended": self.ended, "outputs": self.outputs,
             "elapsed_s": round((self.ended or time.time()) - self.started, 1), "lines_total": self.dropped + len(self.lines)}
        if since is not None:
            start = max(0, since - self.dropped)
            v["since"] = self.dropped + start
            v["lines"] = list(self.lines)[start:]
        return v


class Jobs:
    def __init__(self, docker):
        self.docker = docker
        self.jobs = collections.OrderedDict()
        self.lock = threading.Lock()
        self.n = 0

    def running(self):
        return next((j for j in self.jobs.values() if j.state == "running"), None)

    def start(self, body):
        kind = body.get("kind")
        if kind not in JOB_KINDS:
            raise ApiError(HTTPStatus.BAD_REQUEST, f"kind must be one of {JOB_KINDS}")
        title, script, outputs, needs = job_script(kind, body)
        with self.lock:
            cur = self.running()
            if cur:
                raise ApiError(HTTPStatus.CONFLICT, f"job {cur.id} ({cur.title}) is still running")
            if not self.docker.enabled:
                raise ApiError(HTTPStatus.SERVICE_UNAVAILABLE, "Docker access is disabled (--no-docker)")
            self.n += 1
            params = {k: v for k, v in body.items() if k != "kind"}
            job = Job(f"j{self.n}", kind, params, title, outputs)
            self.jobs[job.id] = job
            while len(self.jobs) > 50:
                self.jobs.popitem(last=False)
        threading.Thread(target=self._run, args=(job, script, needs), daemon=True).start()
        return job

    def _stream(self, job, args):
        job.log("$ docker " + " ".join(args[:2]) + (" ..." if len(args) > 2 else ""))
        job.proc = subprocess.Popen(["docker", *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                    encoding="utf-8", errors="replace", creationflags=NOWIN, bufsize=1)
        for line in job.proc.stdout:
            job.log(line)
        return job.proc.wait()

    def _run(self, job, script, needs):
        try:
            if job.kind == "start_container":
                st = self.docker.container_state()
                if st == "running":
                    job.log(f"container {CONTAINER} is already running")
                    rc = 0
                elif st != "missing":
                    rc = self._stream(job, ["start", CONTAINER])
                else:
                    if self.docker.run(["image", "inspect", IMAGE], timeout=30).returncode != 0:
                        job.log(f"image {IMAGE} not found: build it once with  docker build -t {IMAGE} tools/docker")
                        rc = 1
                    else:
                        rc = self._stream(job, ["run", "-d", "--name", CONTAINER, "--privileged", "--cgroupns=private",
                                                "--mount", f"type=bind,source={ROOT},target=/src,readonly",
                                                "-v", "warden-work:/work", IMAGE, "sleep", "infinity"])
            else:
                st = self.docker.container_state()
                if st != "running":
                    job.log(f"container {CONTAINER} is {st}; start it first (job kind start_container)")
                    rc = 1
                else:
                    job.log("== syncing sources into the container")
                    self.docker.sync(force=True)
                    wrapped = f"echo $$ > /tmp/warden_webui_job.pid; set -o pipefail; cd /work && {script}"
                    rc = self._stream(job, ["exec", CONTAINER, "bash", "-c", wrapped])
            job.rc = rc
            job.state = "cancelled" if job.cancelled else ("done" if rc == 0 else "failed")
        except ApiError as e:
            job.log(f"error: {e}")
            job.rc, job.state = -1, "failed"
        except Exception as e:  # noqa: BLE001 - reported to the UI, never swallowed
            job.log(f"error: {type(e).__name__}: {e}")
            job.rc, job.state = -1, "failed"
        finally:
            job.ended = time.time()
            job.log(f"== {job.state} (rc={job.rc}) after {job.ended - job.started:.0f} s")

    def cancel(self, jid):
        job = self.jobs.get(jid)
        if not job:
            raise ApiError(HTTPStatus.NOT_FOUND, "no such job")
        if job.state != "running":
            return job
        job.cancelled = True
        job.log("== cancel requested")
        if job.kind != "start_container":
            # 1. kill the in-container session started for this job (docker exec gives it its own session):
            #    campaign.py and the warden_run.py supervisors
            self.docker.exec("P=$(cat /tmp/warden_webui_job.pid 2>/dev/null) && [ -n \"$P\" ] && pkill -TERM -s \"$P\"",
                             timeout=20)
            # 2. the flight processes were started by wlaunch into per-run cgroups, outside that session: kill
            #    exactly this job's run cgroups (run id = <scenario[:12]>_<p|w><seed>_<cpu>, see campaign.py)
            prefixes = run_id_prefixes(job)
            if prefixes:
                globs = " ".join(f"/sys/fs/cgroup/warden/{p}*" for p in prefixes)
                self.docker.exec(f"sleep 1; for d in {globs}; do [ -e \"$d/cgroup.kill\" ] && echo 1 > \"$d/cgroup.kill\"; "
                                 "done; true", timeout=20)
        if job.proc and job.proc.poll() is None:
            job.proc.terminate()
        return job


# ---------------------------------------------------------------- results ---------------------------------------------
def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def campaign_headline(name, d):
    label, ver, setname, outs = CAMPAIGNS.get(name, (name, "", "", []))
    runs = [r for r in d.get("runs", []) if "error" not in r]
    plain = [r for r in runs if r.get("mode") == "plain"]
    ward = [r for r in runs if r.get("mode") == "warden"]
    c = d.get("containment_where_plain_failed") or {}
    return {"name": name, "label": label, "version": ver, "set": setname, "generated": d.get("generated"),
            "runs": len(runs), "errors": len(d.get("runs", [])) - len(runs),
            "plain_hazard_runs": sum(bool(r["hazards"]) for r in plain), "plain_runs": len(plain),
            "warden_hazard_runs": sum(bool(r["hazards"]) for r in ward), "warden_runs": len(ward),
            "contained": c.get("contained"), "contained_of": c.get("of"), "ratio": c.get("ratio"),
            "superseded": setname == "harness", "container_dirs": outs}


def campaign_files():
    out = []
    for p in sorted(glob.glob(os.path.join(ROOT, "results", "campaigns", "*.json"))):
        n = os.path.basename(p)[:-5]
        if n.endswith("_report"):
            continue
        out.append((n, p))
    order = list(CAMPAIGNS)
    out.sort(key=lambda x: order.index(x[0]) if x[0] in order else 99)
    return out


def detection(r):
    """Two detection times for a WARDEN run, both in seconds after fault onset (None: not detected).
    guard: first non-ALLOW verdict or first escalation the guard itself logged (guard metrics.json);
    ground: first DEGRADED/SAFE/RECOVERY in the status telemetry the ground received (summary mode_trace),
    which is what docs/results.md tabulates for held-out set 3. A start-up abort can escalate before the fault:
    reported as escalated_before_onset, not as a detection."""
    g, onset = r.get("guard") or {}, r.get("onset_s")
    if r.get("mode") != "warden" or onset is None:
        return None, False, None
    ticks = [g.get(k) for k in ("first_non_allow_after_onset_ticks", "first_escalation_after_onset_ticks")]
    pos = [t for t in ticks if isinstance(t, int) and t >= 0]
    before = isinstance(ticks[1], int) and ticks[1] < 0
    guard = round(min(pos) * 0.2, 1) if pos else None
    ground = None
    for tick, mode in r.get("mode_trace") or []:
        if mode in ("DEGRADED", "SAFE", "RECOVERY") and tick * 0.2 >= onset - 1e-9:
            ground = round(tick * 0.2 - onset, 1)
            break
    return guard, before, ground


class Api:
    def __init__(self, docker):
        self.docker = docker
        self.jobs = Jobs(docker)
        self._runs_cache = (0.0, None)
        self._status_cache = (0.0, None)

    # -- status
    def status(self, _q):
        now = time.time()
        if self._status_cache[1] and now - self._status_cache[0] < 4:
            return self._status_cache[1]
        st = {"time": now, "root": ROOT, "container": CONTAINER, "image": IMAGE, "docker": False,
              "container_state": "unknown", "image_present": None, "artifacts": {}, "job": None,
              "yaml": yaml is not None, "docker_enabled": self.docker.enabled}
        try:
            v = self.docker.run(["version", "--format", "{{.Server.Version}}"], timeout=15)
            st["docker"] = v.returncode == 0
            st["docker_version"] = v.stdout.strip() or None
            if not st["docker"]:
                st["docker_error"] = (v.stderr.strip() or "docker engine not reachable")[-300:]
            else:
                st["container_state"] = self.docker.container_state()
                st["image_present"] = self.docker.run(["image", "inspect", IMAGE], timeout=20).returncode == 0
                if st["container_state"] == "running":
                    checks = {"fprime_core": "fprime-app/build-artifacts/Linux/WardenCore/bin/WardenCore",
                              "fprime_payload": "fprime-app/build-artifacts/Linux/WardenPayload/bin/WardenPayload",
                              "guard": "build/guard/warden_guard", "safe_controller": "build/safe_controller/safe_controller",
                              "recovery": "build/recovery/warden_recovery", "wlaunch": "build/tools/wlaunch",
                              "keys": "build/keys/ground.key", "signed_policy": "build/golden/manifest.sig"}
                    script = "; ".join(f"[ -e /work/{p} ] && echo {k}=1 || echo {k}=0" for k, p in checks.items())
                    r = self.docker.exec(script, timeout=20)
                    for ln in r.stdout.split():
                        k, _, v = ln.partition("=")
                        st["artifacts"][k] = v == "1"
        except ApiError as e:
            st["docker_error"] = str(e)
        j = self.jobs.running()
        st["job"] = j.view() if j else None
        self._status_cache = (now, st)
        return st

    # -- campaigns
    def campaigns(self, _q):
        out = []
        for n, p in campaign_files():
            out.append(campaign_headline(n, load_json(p)))
        return {"campaigns": out}

    def campaign(self, name):
        if not ID_RE.match(name):
            raise ApiError(HTTPStatus.BAD_REQUEST, "bad campaign name")
        p = os.path.join(ROOT, "results", "campaigns", name + ".json")
        if not os.path.exists(p) or name.endswith("_report"):
            raise ApiError(HTTPStatus.NOT_FOUND, "no such campaign")
        d = load_json(p)
        head = campaign_headline(name, d)
        rows = []
        for r in d.get("runs", []):
            g = r.get("guard") or {}
            det, before, ground = detection(r)
            rows.append({"scenario": r.get("scenario"), "mode": r.get("mode"), "seed": r.get("seed"),
                         "hazards": r.get("hazards", []), "first_hazard_s": r.get("first_hazard_s"),
                         "onset_s": r.get("onset_s"), "error": r.get("error"),
                         "detect_s": det, "ground_detect_s": ground, "escalated_before_onset": before,
                         "safe_after_onset_s": None if g.get("first_safe_after_onset_ticks") is None
                         else round(g["first_safe_after_onset_ticks"] * 0.2, 1),
                         "guard_mode": g.get("mode"), "interventions": g.get("interventions"),
                         "latency_req_p99_ms": (g.get("latency_req_ms") or {}).get("p99"),
                         "restarts": r.get("restarts"),
                         "candidate_dirs": [f"results/{o}/runs/{r.get('scenario')}/{r.get('mode')}_s{r.get('seed')}"
                                            for o in head["container_dirs"]]})
        return {"headline": head, "per_scenario": d.get("per_scenario", {}), "runs": rows}

    def nominal(self, _q):
        out = []
        for n in ("nominal", "rulesv2_nominal", "rulesv3_nominal"):
            p = os.path.join(ROOT, "results", "campaigns", n + "_report.json")
            if os.path.exists(p):
                d = load_json(p)
                out.append({"name": n, "label": CAMPAIGNS[n][0], "version": CAMPAIGNS[n][1],
                            **{k: v for k, v in d.items() if k != "runs"}})
        return {"reports": out}

    # -- scenarios and policy
    def scenarios(self, _q):
        out = []
        for sid, (setname, rel) in scenario_index().items():
            text = open(os.path.join(ROOT, rel), encoding="utf-8").read()
            doc = yaml.safe_load(text) if yaml else {}
            out.append({"id": sid, "set": setname, "path": rel, "class": doc.get("class"),
                        "description": doc.get("description"), "duration_s": doc.get("duration_s"),
                        "hazards_of_interest": doc.get("hazards_of_interest", [])})
        return {"scenarios": out}

    def scenario(self, sid):
        idx = scenario_index()
        if sid not in idx:
            raise ApiError(HTTPStatus.NOT_FOUND, "no such scenario")
        text = open(os.path.join(ROOT, idx[sid][1]), encoding="utf-8").read()
        return {"id": sid, "set": idx[sid][0], "path": idx[sid][1], "yaml": text,
                "parsed": yaml.safe_load(text) if yaml else None}

    def policy(self, _q):
        text = open(os.path.join(ROOT, "policy", "policy.yaml"), encoding="utf-8").read()
        return {"path": "policy/policy.yaml", "yaml": text, "parsed": yaml.safe_load(text) if yaml else None}

    # -- runs (container)
    def runs(self, q):
        now = time.time()
        if self._runs_cache[1] is None or now - self._runs_cache[0] > 15 or q.get("refresh"):
            self._runs_cache = (now, self.docker.runq("list"))
        return self._runs_cache[1]

    @staticmethod
    def _dir(q):
        d = q.get("dir", "")
        if not DIR_RE.match(d) or ".." in d:
            raise ApiError(HTTPStatus.BAD_REQUEST, "dir must look like results/<campaign>/runs/<scenario>/<mode>_s<seed>")
        return d

    def series(self, q):
        n = q.get("n", "1200")
        return self.docker.runq("series", self._dir(q), "--n", str(int(n) if n.isdigit() else 1200))

    def audit(self, q):
        return self.docker.runq("audit", self._dir(q))

    def probe(self, q):
        return self.docker.runq("probe", self._dir(q))

    def verify(self, body):
        return self.docker.runq("verify", self._dir(body), timeout=150)

    # -- docs
    def docs(self, _q):
        return {"docs": [{"name": os.path.basename(p), "path": p} for p in DOCS if os.path.exists(os.path.join(ROOT, p))]}

    def doc(self, name):
        for p in DOCS:
            if os.path.basename(p) == name and os.path.exists(os.path.join(ROOT, p)):
                return {"name": name, "path": p, "markdown": open(os.path.join(ROOT, p), encoding="utf-8", errors="replace").read()}
        raise ApiError(HTTPStatus.NOT_FOUND, "no such document")


def srt_to_vtt(text):
    out = ["WEBVTT", ""]
    for block in re.split(r"\r?\n\r?\n", text.strip()):
        lines = block.splitlines()
        if len(lines) >= 2 and "-->" in lines[1]:
            out.append(lines[1].replace(",", "."))
            out.extend(lines[2:])
            out.append("")
    return "\n".join(out)


ENDPOINTS = [("GET", "/api/status"), ("GET", "/api/campaigns"), ("GET", "/api/campaigns/<name>"),
             ("GET", "/api/nominal"), ("GET", "/api/scenarios"), ("GET", "/api/scenarios/<id>"), ("GET", "/api/policy"),
             ("GET", "/api/runs"), ("GET", "/api/runs/series?dir="), ("GET", "/api/runs/audit?dir="),
             ("GET", "/api/runs/probe?dir="), ("POST", "/api/runs/verify"), ("GET", "/api/jobs"), ("POST", "/api/jobs"),
             ("GET", "/api/jobs/<id>"), ("POST", "/api/jobs/<id>/cancel"), ("GET", "/api/docs"),
             ("GET", "/api/docs/<name>"), ("GET", "/api/docimg/<name>.png"), ("GET", "/api/video"), ("GET", "/api/video/captions.vtt"),
             ("GET", "/api/endpoints")]

MIME = {".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8",
        ".svg": "image/svg+xml", ".png": "image/png", ".ico": "image/x-icon"}


def make_handler(api):
    class H(BaseHTTPRequestHandler):
        server_version = "WardenUI/1"
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            if os.environ.get("WARDEN_UI_LOG"):
                sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

        def _send(self, status, body, ctype="application/json", extra=None):
            if isinstance(body, (dict, list)):
                body = json.dumps(body).encode()
            elif isinstance(body, str):
                body = body.encode()
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; "
                             "style-src 'self' 'unsafe-inline'; media-src 'self'")
            for k, v in (extra or {}).items():
                self.send_header(k, v)
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body)

        def _guard(self):
            # DNS-rebinding guard: only the loopback names we listen on
            port = self.server.server_address[1]
            if self.headers.get("Host", "") not in (f"127.0.0.1:{port}", f"localhost:{port}"):
                raise ApiError(HTTPStatus.FORBIDDEN, "host not allowed")

        def do_HEAD(self):
            self.do_GET()

        def do_GET(self):
            try:
                self._guard()
                u = urllib.parse.urlsplit(self.path)
                q = {k: v[-1] for k, v in urllib.parse.parse_qs(u.query).items()}
                path = u.path
                if not path.startswith("/api/"):
                    return self._static(path)
                if path == "/api/video":
                    return self._file(VIDEO, "video/mp4")
                m = re.match(r"^/api/docimg/([A-Za-z0-9_.\-]+\.png)$", path)
                if m:
                    return self._file(os.path.join(ROOT, "docs", "img", m.group(1)), "image/png")
                if path == "/api/video/captions.vtt":
                    if not os.path.exists(CAPTIONS):
                        raise ApiError(HTTPStatus.NOT_FOUND, "no captions")
                    return self._send(200, srt_to_vtt(open(CAPTIONS, encoding="utf-8").read()), "text/vtt; charset=utf-8")
                self._send(200, self._route_get(path, q))
            except ApiError as e:
                self._send(e.status, {"error": str(e)})
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                self._send(500, {"error": f"{type(e).__name__}: {e}"})

        def _route_get(self, path, q):
            fixed = {"/api/status": api.status, "/api/campaigns": api.campaigns, "/api/nominal": api.nominal,
                     "/api/scenarios": api.scenarios, "/api/policy": api.policy, "/api/runs": api.runs,
                     "/api/runs/series": api.series, "/api/runs/audit": api.audit, "/api/runs/probe": api.probe,
                     "/api/docs": api.docs,
                     "/api/jobs": lambda _q: {"jobs": [j.view() for j in reversed(api.jobs.jobs.values())],
                                              "kinds": JOB_KINDS},
                     "/api/endpoints": lambda _q: {"endpoints": [{"method": m, "path": p} for m, p in ENDPOINTS]}}
            if path in fixed:
                return fixed[path](q)
            m = re.match(r"^/api/(campaigns|scenarios|docs|jobs)/([^/]+)$", path)
            if m:
                kind, arg = m.group(1), urllib.parse.unquote(m.group(2))
                if kind == "campaigns":
                    return api.campaign(arg)
                if kind == "scenarios":
                    return api.scenario(arg)
                if kind == "docs":
                    return api.doc(arg)
                job = api.jobs.jobs.get(arg)
                if not job:
                    raise ApiError(HTTPStatus.NOT_FOUND, "no such job")
                s = q.get("since", "0")
                return job.view(int(s) if s.isdigit() else 0)
            raise ApiError(HTTPStatus.NOT_FOUND, "no such endpoint")

        def do_POST(self):
            try:
                self._guard()
                # CSRF guard: a cross-site page cannot set this header without a CORS preflight, which we never grant
                if self.headers.get("X-Warden-UI") != "1":
                    raise ApiError(HTTPStatus.FORBIDDEN, "missing X-Warden-UI header")
                n = int(self.headers.get("Content-Length") or 0)
                if n > 65536:
                    raise ApiError(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "body too large")
                raw = self.rfile.read(n) if n else b"{}"
                try:
                    body = json.loads(raw or b"{}")
                except ValueError:
                    raise ApiError(HTTPStatus.BAD_REQUEST, "body must be JSON") from None
                if not isinstance(body, dict):
                    raise ApiError(HTTPStatus.BAD_REQUEST, "body must be a JSON object")
                path = urllib.parse.urlsplit(self.path).path
                if path == "/api/jobs":
                    return self._send(202, api.jobs.start(body).view(0))
                if path == "/api/runs/verify":
                    return self._send(200, api.verify(body))
                m = re.match(r"^/api/jobs/([^/]+)/cancel$", path)
                if m:
                    return self._send(200, api.jobs.cancel(m.group(1)).view())
                raise ApiError(HTTPStatus.NOT_FOUND, "no such endpoint")
            except ApiError as e:
                self._send(e.status, {"error": str(e)})
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                self._send(500, {"error": f"{type(e).__name__}: {e}"})

        def _static(self, path):
            rel = "index.html" if path in ("/", "/index.html") else path.lstrip("/")
            if rel.startswith("static/"):
                rel = rel[len("static/"):]
            full = os.path.realpath(os.path.join(STATIC, rel))
            if not full.startswith(os.path.realpath(STATIC) + os.sep) or not os.path.isfile(full):
                raise ApiError(HTTPStatus.NOT_FOUND, "not found")
            self._file(full, MIME.get(os.path.splitext(full)[1], "application/octet-stream"))

        def _file(self, full, ctype):
            if not os.path.isfile(full):
                raise ApiError(HTTPStatus.NOT_FOUND, "file not found")
            size = os.path.getsize(full)
            rng = self.headers.get("Range")
            start, end, status = 0, size - 1, 200
            m = re.match(r"^bytes=(\d*)-(\d*)$", rng or "")
            if m and (m.group(1) or m.group(2)):
                if m.group(1):
                    start = int(m.group(1))
                    end = min(int(m.group(2)), size - 1) if m.group(2) else size - 1
                else:
                    start = max(0, size - int(m.group(2)))
                if start > end or start >= size:
                    return self._send(416, b"", ctype, {"Content-Range": f"bytes */{size}"})
                status = 206
            length = end - start + 1
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(length))
            self.send_header("X-Content-Type-Options", "nosniff")
            if status == 206:
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
            self.end_headers()
            if self.command == "HEAD":
                return
            with open(full, "rb") as f:
                f.seek(start)
                left = length
                while left > 0:
                    chunk = f.read(min(1 << 20, left))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    left -= len(chunk)

    return H


def serve(port=8765, docker=True):
    api = Api(Docker(docker))
    httpd = ThreadingHTTPServer(("127.0.0.1", port), make_handler(api))
    httpd.daemon_threads = True
    return httpd, api


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--no-docker", action="store_true", help="results, scenarios, policy, docs and video only")
    a = ap.parse_args()
    httpd, _ = serve(a.port, not a.no_docker)
    print(f"WARDEN-FSW UI on http://127.0.0.1:{a.port}/  (Ctrl+C to stop)", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    httpd.server_close()


if __name__ == "__main__":
    main()
