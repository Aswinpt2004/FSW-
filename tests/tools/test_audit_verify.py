"""Audit verifier against logs written by the guard's C++ AuditChain (REQ-AUD-002..004)."""
import hashlib
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import audit_verify as AV  # noqa: E402

BUILD = os.environ.get("WARDEN_BUILD", os.path.join(ROOT, "build"))
SAMPLE = os.path.join(BUILD, "tests", "audit_sample")


@pytest.fixture()
def log(tmp_path):
    if not os.path.exists(SAMPLE):
        pytest.skip("audit_sample not built")
    lp, hp = tmp_path / "audit.log", tmp_path / "audit.head"
    subprocess.run([SAMPLE, str(lp), str(hp), "50"], check=True)
    lines = lp.read_bytes().splitlines(keepends=True)
    s, h = hp.read_text().split()
    return lines, (int(s), h)


def test_intact(log):
    lines, head = log
    r = AV.verify(lines, head)
    assert r["ok"], r["errors"]
    assert r["records"] == 50


def test_edit_detected(log):
    lines, head = log
    lines[20] = lines[20].replace(b"sample record", b"sample recorD")
    r = AV.verify(lines, head)
    assert not r["ok"] and any("edited" in e for e in r["errors"])


def test_arg_edit_detected(log):
    lines, head = log
    assert b",-1.5," in lines[7]
    lines[7] = lines[7].replace(b",-1.5,", b",-1.4,")
    assert not AV.verify(lines, head)["ok"]


def test_delete_detected(log):
    lines, head = log
    del lines[10]
    r = AV.verify(lines, head)
    assert not r["ok"] and any("deleted" in e for e in r["errors"])


def test_reorder_detected(log):
    lines, head = log
    lines[3], lines[4] = lines[4], lines[3]
    assert not AV.verify(lines, head)["ok"]


def test_truncation_detected_by_head(log):
    lines, head = log
    r = AV.verify(lines[:45], head)
    assert not r["ok"] and any("truncated" in e for e in r["errors"])


def test_partial_last_record_detected(log):
    lines, head = log
    lines[-1] = lines[-1][:30]
    assert not AV.verify(lines, head)["ok"]


def _rechain(lines):
    """What an attacker with write access can do: recompute the unkeyed chain after editing."""
    prev, out = bytes(32), []
    for ln in lines:
        p = ln[:-1].split(b"|")
        p[8] = prev.hex().encode()
        body = b"|".join(p[:9]) + b"|"
        h = hashlib.blake2b(prev + body, digest_size=32).digest()
        out.append(body + h.hex().encode() + b"\n")
        prev = h
    return out, prev


def test_truncate_log_and_head_needs_external_anchor(log):
    lines, head = log
    cut = lines[:40]
    _, h40 = _rechain(cut)
    # attacker truncates the log and rewrites the head consistently: standalone verification passes ...
    assert AV.verify(cut, (40, h40.hex()))["ok"]
    # ... but the seq + hash prefix the ground received in authenticated STATUS telemetry does not
    r = AV.verify(cut, (40, h40.hex()), anchor=(head[0], head[1][:16]))
    assert not r["ok"] and any("anchor" in e for e in r["errors"])


def test_full_rewrite_needs_external_anchor(log):
    lines, head = log
    forged = list(lines)
    forged[5] = forged[5].replace(b"REJECT", b"ALLOW!")
    forged, hf = _rechain(forged)
    assert AV.verify(forged, (50, hf.hex()))["ok"]  # an unkeyed chain cannot stop this on its own
    r = AV.verify(forged, (50, hf.hex()), anchor=(50, head[1][:16]))
    assert not r["ok"]


def test_cli(log, tmp_path):
    lines, head = log
    p = tmp_path / "x.log"
    p.write_bytes(b"".join(lines))
    hp = tmp_path / "x.head"
    hp.write_text(f"{head[0]} {head[1]}\n")
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "audit_verify.py"), str(p), "--head", str(hp)],
                       capture_output=True, text=True)
    assert r.returncode == 0 and r.stdout.startswith("OK")
    p.write_bytes(b"".join(lines[:-2]))
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "audit_verify.py"), str(p), "--head", str(hp)],
                       capture_output=True, text=True)
    assert r.returncode == 1
