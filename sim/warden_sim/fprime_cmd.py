"""Encode F' v4 command packets from the generated JSON dictionary (big-endian F' serialization).

Packet: FwPacketDescriptorType (U16) = 0 (FW_PACKET_COMMAND), FwOpcodeType (U32) opcode, arguments.
Verified against lib/fprime Fw/Cmd/CmdPacket.cpp and default/config/ComCfg.fpp (v4.4.2).
"""
import json
import struct

_FMT = {("integer", 8, False): "B", ("integer", 16, False): "H", ("integer", 32, False): "I",
        ("integer", 64, False): "Q", ("integer", 8, True): "b", ("integer", 16, True): "h",
        ("integer", 32, True): "i", ("integer", 64, True): "q", ("float", 32, None): "f",
        ("float", 64, None): "d"}


class Dictionary:
    def __init__(self, path):
        d = json.load(open(path))
        self.cmds = {c["name"]: c for c in d["commands"]}
        self.types = {t["qualifiedName"]: t for t in d["typeDefinitions"]}

    def _short(self, name):
        if name in self.cmds:
            return self.cmds[name]
        hits = [c for n, c in self.cmds.items() if n.endswith("." + name)]
        if len(hits) != 1:
            raise KeyError(f"command {name!r}: {len(hits)} matches")
        return hits[0]

    def _enc(self, t, v):
        k = t.get("kind")
        if k == "bool":
            return struct.pack(">?", bool(v))
        if k == "qualifiedIdentifier":
            td = self.types[t["name"]]
            if td["kind"] != "enum":
                raise TypeError(f"unsupported type {t['name']}")
            if isinstance(v, str):
                v = next(c["value"] for c in td["enumeratedConstants"] if c["name"] == v)
            return self._enc(td["representationType"], v)
        key = (k, t["size"], t.get("signed") if k == "integer" else None)
        return struct.pack(">" + _FMT[key], v)

    def encode(self, name, *args):
        c = self._short(name)
        params = c["formalParams"]
        if len(params) != len(args):
            raise ValueError(f"{c['name']} takes {len(params)} args, got {len(args)}")
        body = b"".join(self._enc(p["type"], a) for p, a in zip(params, args))
        return struct.pack(">HI", 0, c["opcode"]) + body
