#!/usr/bin/env python3
"""Count code lines (non-blank, non-comment) of the trusted components. Reported at each phase."""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GROUPS = {
    "guard core (pure logic)": ["guard/src/core"],
    "guard I/O loop": ["guard/src/main.cpp"],
    "wire header": ["guard/include"],
    "safe controller": ["safe_controller"],
    "recovery": ["recovery"],
    "launcher (wlaunch)": ["tools/wlaunch"],
}


def sloc(path):
    txt = open(path, errors="replace").read()
    txt = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
    n = 0
    for ln in txt.splitlines():
        s = ln.strip()
        if s and not s.startswith("//"):
            n += 1
    return n


def files(p):
    full = os.path.join(ROOT, p)
    if os.path.isfile(full):
        return [full]
    out = []
    for r, _, fs in os.walk(full):
        out += [os.path.join(r, f) for f in fs if f.endswith((".c", ".h", ".cpp", ".hpp"))]
    return out


tot = 0
for g, ps in GROUPS.items():
    n = sum(sloc(f) for p in ps for f in files(p))
    tot += n if g.startswith("guard") or g == "wire header" else 0
    print(f"{g:28s} {n:6d}")
print(f"{'guard total (TCB of the guard)':28s} {tot:6d}")
sys.exit(0)
