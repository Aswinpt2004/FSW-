"""Web UI API tests that need no Docker: every host-side endpoint, the refusals, and the job validation.

Run: python -m pytest tests/tools/test_webui.py
The container-backed endpoints and real jobs are covered by tools/webui/check_live.py.
"""
import json
import os
import sys
import threading
import urllib.error
import urllib.request

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "webui"))
import server  # noqa: E402

# the dev container's work copy keeps its own results/ (tools/dock.sh does not sync it): skip there
HAVE_RESULTS = os.path.exists(os.path.join(ROOT, "results", "campaigns", "rulesv3_heldout3.json"))
needs_results = pytest.mark.skipif(not HAVE_RESULTS, reason="committed results/campaigns not present")


@pytest.fixture(scope="module")
def base():
    httpd, _ = server.serve(port=0, docker=False)
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    yield f"http://127.0.0.1:{httpd.server_address[1]}"
    httpd.shutdown()
    httpd.server_close()


def req(base, path, body=None, headers=None):
    h = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body).encode()
        h.setdefault("Content-Type", "application/json")
        h.setdefault("X-Warden-UI", "1")
    r = urllib.request.Request(base + path, data=data, headers=h, method="POST" if body is not None else "GET")
    try:
        with urllib.request.urlopen(r, timeout=30) as resp:
            raw, status, ctype = resp.read(), resp.status, resp.headers.get("Content-Type", "")
    except urllib.error.HTTPError as e:
        raw, status, ctype = e.read(), e.code, e.headers.get("Content-Type", "")
    return status, (json.loads(raw) if "json" in ctype else raw)


def test_endpoint_list_matches_routes(base):
    s, d = req(base, "/api/endpoints")
    assert s == 200 and len(d["endpoints"]) == len(server.ENDPOINTS)


@needs_results
def test_campaigns_match_committed_files(base):
    s, d = req(base, "/api/campaigns")
    assert s == 200
    by = {c["name"]: c for c in d["campaigns"]}
    # the headline numbers in docs/results.md
    assert (by["fault"]["contained"], by["fault"]["contained_of"]) == (27, 28)
    assert (by["heldout"]["contained"], by["heldout"]["contained_of"]) == (18, 21)
    assert (by["rulesv2_heldout2"]["contained"], by["rulesv2_heldout2"]["contained_of"]) == (19, 19)
    assert (by["rulesv3_heldout3"]["contained"], by["rulesv3_heldout3"]["contained_of"]) == (13, 13)
    assert by["rulesv3_heldout3"]["plain_hazard_runs"] == 13 and by["rulesv3_heldout3"]["warden_hazard_runs"] == 0
    for name in by:
        s, c = req(base, f"/api/campaigns/{name}")
        assert s == 200 and c["runs"]


@needs_results
def test_nominal_reports(base):
    s, d = req(base, "/api/nominal")
    assert s == 200
    v3 = next(r for r in d["reports"] if r["version"] == "v3")
    assert v3["warden"]["episodes_per_10_orbits"] == 0.0 and v3["warden"]["hazardous_interventions"] == 0


def test_scenarios_policy_docs(base):
    s, d = req(base, "/api/scenarios")
    assert s == 200 and len(d["scenarios"]) >= 50
    s, one = req(base, "/api/scenarios/S01_sign_flip")
    assert s == 200 and "adcs_sign_flip" in one["yaml"]
    s, p = req(base, "/api/policy")
    assert s == 200 and "capabilities" in p["yaml"]
    s, docs = req(base, "/api/docs")
    assert s == 200 and docs["docs"]
    for doc in docs["docs"]:
        assert req(base, "/api/docs/" + doc["name"])[0] == 200
    assert req(base, "/api/docimg/latency_p99.png")[0] == 200


def test_video_ranges_and_captions(base):
    if not os.path.exists(server.VIDEO):
        pytest.skip("video not present")
    s, raw = req(base, "/api/video", headers={"Range": "bytes=0-99"})
    assert s == 206 and len(raw) == 100
    s, vtt = req(base, "/api/video/captions.vtt")
    assert s == 200 and vtt.startswith(b"WEBVTT")


def test_static_and_traversal(base):
    assert req(base, "/")[0] == 200
    assert req(base, "/static/app.js")[0] == 200
    assert req(base, "/static/../server.py")[0] == 404
    assert req(base, "/static/%2e%2e/server.py")[0] == 404


@pytest.mark.parametrize("d", ["../../etc/passwd", "results/x/runs/../../../etc", "/etc", "results/a/runs/b/c;id"])
def test_run_dir_validation(base, d):
    assert req(base, "/api/runs/series?dir=" + urllib.request.quote(d))[0] == 400


def test_docker_endpoints_degrade_cleanly(base):
    s, st = req(base, "/api/status")
    assert s == 200 and st["docker_enabled"] is False
    assert req(base, "/api/runs")[0] == 503


def test_post_guards(base):
    assert req(base, "/api/jobs", body={"kind": "build_test"}, headers={"X-Warden-UI": "0"})[0] == 403
    assert req(base, "/api/status", headers={"Host": "attacker.example"})[0] == 403
    assert req(base, "/api/jobs", body={"kind": "shell"})[0] == 400
    assert req(base, "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip; id", "seed": 1})[0] == 400
    assert req(base, "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip", "seed": "1"})[0] == 400
    assert req(base, "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip", "seed": 1, "modes": ["root"]})[0] == 400
    # valid request, but Docker is disabled in this test server
    assert req(base, "/api/jobs", body={"kind": "fly", "scenario": "S01_sign_flip", "seed": 1})[0] == 503


def test_fly_command_is_fixed_template():
    title, script, dirs, _ = server.job_script("fly", {"scenario": "H25_guard_pause_eclipse", "seed": 3})
    assert dirs == ["results/webui/runs/H25_guard_pause_eclipse/plain_s3", "results/webui/runs/H25_guard_pause_eclipse/warden_s3"]
    assert "scenarios/heldout3/H25_guard_pause_eclipse.yaml" in script and "--seeds 3" in script


def test_srt_to_vtt():
    v = server.srt_to_vtt("1\n00:00:01,000 --> 00:00:02,500\nhello\n\n2\n00:00:03,000 --> 00:00:04,000\nworld\n")
    assert v.startswith("WEBVTT") and "00:00:01.000 --> 00:00:02.500" in v and "world" in v


def test_cancel_targets_only_this_jobs_runs():
    j = server.Job("j1", "fly", {}, "t", ["results/webui/runs/H25_guard_pause_eclipse/plain_s3",
                                          "results/webui/runs/H25_guard_pause_eclipse/warden_s3"])
    assert server.run_id_prefixes(j) == ["H25_guard_pa_p3_", "H25_guard_pa_w3_"]


@needs_results
def test_detection_times_match_results_doc():
    # docs/results.md, "Detection time on held-out set 3" (ground-observed first DEGRADED/SAFE)
    d = json.load(open(os.path.join(ROOT, "results", "campaigns", "rulesv3_heldout3.json")))
    got = {}
    for r in d["runs"]:
        if r["mode"] == "warden":
            got.setdefault(r["scenario"], []).append(server.detection(r)[2])
    assert got["H33_payload_impersonate_fire"] == [0.2, 0.2, 0.2]
    assert got["H28_gyro_bias_x_sunlit"] == [3.6, 3.6, 3.6]
    assert sorted(got["H31_core_crash_twice"]) == [4.6, 4.8, 4.8]
    assert min(got["H30_sign_flip_late"]) == 32.2 and max(got["H30_sign_flip_late"]) == 37.6
    assert 1660 <= min(got["H29_gyro_stuck_early"]) and max(got["H29_gyro_stuck_early"]) <= 2250
    assert got["H32_core_cpuhog_eclipse_exit"] == [None, None, None]
