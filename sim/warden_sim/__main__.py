"""Entry point: python -m warden_sim <config.json>"""
import json
import sys

from .fprime_cmd import Dictionary
from .ground import Ground
from .server import SimServer


def main():
    cfg = json.load(open(sys.argv[1]))
    key = bytes.fromhex(open(cfg["ground_key_path"]).read().strip()) if cfg.get("ground_key_path") else b"\0" * 32
    dictionary = Dictionary(cfg["dictionary"])

    def gf(sc, log):
        return Ground(cfg.get("ground_plan", []), dictionary, key, sc, log)

    SimServer(cfg, gf).serve()


if __name__ == "__main__":
    main()
