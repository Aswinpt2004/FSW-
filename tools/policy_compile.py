#!/usr/bin/env python3
"""Compile policy/policy.yaml (schema-validated) into the strict line format parsed by the guard.

Format (ASCII, LF, max 128 lines x 200 chars), parsed by guard/src/core/policy.cpp:
  WARDEN-POLICY 1
  version <u32>
  identity <name> user=<u> tags=<a,b> heartbeat=<0|1> critical=<0|1>
  cap <tag> <CMD> modes=<M,..> rate=<f> kind=<cont|disc> twostage=<0|1> lo=<f,f,f,f> hi=<f,f,f,f>
  param <id> <lo> <hi>
  limit <name> <value>
  end
"""
import json
import os
import sys

import jsonschema
import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
SCHEMA = os.path.join(HERE, "..", "policy", "policy.schema.json")


def _f(x):
    return repr(float(x))


def compile_obj(p):
    jsonschema.validate(p, json.load(open(SCHEMA)))
    lines = ["WARDEN-POLICY 1", f"version {int(p['version'])}"]
    tags = {}
    for name, ident in p["identities"].items():
        for t in ident["tags"]:
            if t in tags:
                raise ValueError(f"tag {t} owned by two identities")
            tags[t] = name
        lines.append(f"identity {name} user={ident['user']} tags={','.join(ident['tags'])} "
                     f"heartbeat={int(ident['heartbeat'])} critical={int(ident['critical'])}")
    seen = set()
    for c in p["capabilities"]:
        if c["tag"] not in tags:
            raise ValueError(f"capability for unknown tag {c['tag']}")
        if (c["tag"], c["cmd"]) in seen:
            raise ValueError(f"duplicate capability {c['tag']} {c['cmd']}")
        seen.add((c["tag"], c["cmd"]))
        if any(l > h for l, h in zip(c["lo"], c["hi"])):
            raise ValueError(f"lo > hi in {c}")
        lines.append(f"cap {c['tag']} {c['cmd']} modes={','.join(c['modes'])} rate={_f(c['rate'])} "
                     f"kind={c['kind']} twostage={int(c.get('twostage', False))} "
                     f"lo={','.join(_f(v) for v in c['lo'])} hi={','.join(_f(v) for v in c['hi'])}")
    for pid, (lo, hi) in sorted(p["params"].items(), key=lambda kv: int(kv[0])):
        if lo > hi:
            raise ValueError(f"param {pid}: lo > hi")
        lines.append(f"param {int(pid)} {_f(lo)} {_f(hi)}")
    for k, v in p["limits"].items():
        lines.append(f"limit {k} {_f(v)}")
    lines.append("end")
    out = "\n".join(lines) + "\n"
    assert len(lines) <= 128 and all(len(l) <= 200 for l in lines)
    return out.encode("ascii")


def compile_file(path):
    return compile_obj(yaml.safe_load(open(path)))


if __name__ == "__main__":
    sys.stdout.write(compile_file(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "policy", "policy.yaml")).decode())
