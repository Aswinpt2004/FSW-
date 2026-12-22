#!/usr/bin/env python3
"""Verify a WARDEN hash-chained audit log (REQ-AUD-001..004).

Record: seq|tick|ident|cmd|verdict|rule|a0,a1,a2,a3|detail|prevhex|hashhex
hash = BLAKE2b-256(prev_hash || record text up to and including the '|' before hashhex)

Detects: edited records (hash mismatch), deleted or reordered records (seq gap / prev mismatch),
truncation of the newest records (head file, or an external anchor such as the audit seq + hash prefix
the ground received in authenticated STATUS telemetry). Truncation of log *and* head together by an
attacker who can write the guard directory is only detectable with the external anchor.

Usage: audit_verify.py audit.log [--head audit.head] [--anchor SEQ:HEXPREFIX] [--json]
Exit: 0 ok, 1 verification failed, 2 usage/IO error.
"""
import argparse
import hashlib
import json
import sys


def blake(prev, text):
    return hashlib.blake2b(prev + text, digest_size=32).digest()


def verify(lines, head=None, anchor=None):
    errors = []
    prev = bytes(32)
    seq = 0
    hashes = {}
    for n, raw in enumerate(lines, 1):
        if not raw.endswith(b"\n"):
            errors.append(f"line {n}: incomplete record (no newline)")
            break
        line = raw[:-1]
        parts = line.split(b"|")
        if len(parts) != 10:
            errors.append(f"line {n}: {len(parts)} fields, expected 10")
            break
        try:
            rseq = int(parts[0])
        except ValueError:
            errors.append(f"line {n}: bad seq")
            break
        if rseq != seq + 1:
            errors.append(f"line {n}: seq {rseq} after {seq} (records deleted, reordered or inserted)")
        if parts[8] != prev.hex().encode():
            errors.append(f"line {n}: prev hash does not match record {seq}")
        body = line[: len(line) - 64]
        h = blake(prev, body)
        if h.hex().encode() != parts[9]:
            errors.append(f"line {n}: record hash mismatch (record edited)")
        prev = bytes.fromhex(parts[9].decode()) if len(parts[9]) == 64 else h
        seq = rseq
        hashes[seq] = prev
        if len(errors) > 20:
            break
    if head is not None:
        hseq, hhex = head
        if hseq > seq:
            errors.append(f"head says {hseq} records, log has {seq} (truncated)")
        elif hseq < seq:
            # the head is written after appends; at most a few records may be newer than the last head flush
            if hseq in hashes and hashes[hseq].hex() != hhex:
                errors.append(f"head hash does not match record {hseq}")
        elif prev.hex() != hhex:
            errors.append("head hash does not match last record")
    if anchor is not None:
        aseq, apre = anchor
        if aseq > seq:
            errors.append(f"ground anchor reports {aseq} records, log has {seq} (truncated)")
        elif aseq in hashes and not hashes[aseq].hex().startswith(apre.lower()):
            errors.append(f"record {aseq} does not match the ground anchor")
    return {"ok": not errors, "records": seq, "head_hash": prev.hex(), "errors": errors}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--head")
    ap.add_argument("--anchor", help="SEQ:HEXPREFIX from authenticated ground telemetry")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()
    try:
        with open(a.log, "rb") as f:
            lines = f.readlines()
        head = None
        if a.head:
            s, h = open(a.head).read().split()
            head = (int(s), h)
        anchor = None
        if a.anchor:
            s, p = a.anchor.split(":")
            anchor = (int(s), p)
    except (OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    r = verify(lines, head, anchor)
    if a.json:
        print(json.dumps(r, indent=1))
    else:
        print(("OK" if r["ok"] else "FAIL") + f": {r['records']} records")
        for e in r["errors"]:
            print("  " + e)
    return 0 if r["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
