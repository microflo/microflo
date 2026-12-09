#!/usr/bin/env python3
"""Static health checks over a compiled .fbp.json graph.

Defect classes (each has bitten us at least once):

  BOOL2BANG   a Bool-emitting out-port feeds a Bang-only trigger port
              (ToBang.in, Const.trigger, Gate.in, Count... trigger).
              Bool sources fire on EVERY evaluation including false, so the
              target fires spuriously. Correct idiom: ToBang fires on the
              Bool AND a Gate(open=<same Bool>) filters it.

  NOKEY       msg/Get* / msg/SetField without a key IIP -> silent stall.

  NORECORD    msg/SetField without a record source edge -> emits garbage.

  DANGLING    Merge out not consumed anywhere (dead machinery that masks
              missing completion signals).

  BANG2BOOL   a Bang-only port (ToBang.out, Const.out-on-trigger...) feeding
              a Bool input (Gate.open, logic/*.in, Compare.value).

Usage: python3 tools/grapheck.py graphs/recparse2.fbp.json
"""
import json
import sys

BOOL_OUTS = {"equal", "above", "below", "match", "out"}  # out = Not/And/Or/Toggle
BOOL_COMPS = ("math/Compare", "math/StrEqual", "logic/Not", "logic/And", "logic/Or", "logic/Toggle")
BANG_TRIGGERS = {"in"}  # context-sensitive: resolved per target component below
BANG_ONLY_IN = {
    "flow/ToBang": {"in"},
    "flow/Const": {"trigger"},
    "flow/Gate": {"in"},
    "msg/Count": {"reset"},
}
BOOL_INPUTS = {"open"}  # Gate.open takes Bool
LOGIC_IN = {"a", "b"}   # logic/* inputs take Bool


def main():
    g = json.load(open(sys.argv[1]))
    name2comp = {n: p["component"] for n, p in g.get("processes", {}).items()}
    conns = g.get("connections", [])
    # map node -> {inport: [src...], outport: [tgt...]}
    ins = {}
    outs = {}
    iips = {}
    for c in conns:
        if "src" not in c:
            tgt = c["tgt"]["process"]
            iips.setdefault(tgt, []).append(c["tgt"]["port"])
            continue
        s, sp = c["src"]["process"], c["src"]["port"]
        t, tp = c["tgt"]["process"], c["tgt"]["port"]
        outs.setdefault(s, {}).setdefault(sp, []).append((t, tp))
        ins.setdefault(t, {}).setdefault(tp, []).append(s)

    problems = 0

    print("== BOOL2BANG: Bool out -> Bang-only trigger ==")
    for node, ports in outs.items():
        comp = name2comp.get(node, "")
        if not any(comp.startswith(bc) for bc in BOOL_COMPS):
            continue
        for port, targets in ports.items():
            if port not in BOOL_OUTS:
                continue
            for t, tp in targets:
                tcomp = name2comp.get(t, "")
                if tp in BANG_ONLY_IN.get(tcomp, {}):
                    print(f"  {node}.{port} -> {t}.{tp}  ({tcomp})")
                    problems += 1

    print("\n== NOKEY: Get*/SetField missing key IIP ==")
    for node, comp in name2comp.items():
        if comp.startswith("msg/Get") or comp.startswith("msg/SetField"):
            ports = {c["tgt"]["port"] for c in conns if c.get("tgt", {}).get("process") == node}
            if "key" not in ports:
                print(f"  {node} ({comp}) has no key IIP")
                problems += 1

    print("\n== NORECORD: SetField missing record in-edge ==")
    for node, comp in name2comp.items():
        if comp.startswith("msg/SetField"):
            r = ins.get(node, {}).get("record", [])
            if not r:
                print(f"  {node} has no record source")
                problems += 1

    print("\n== DANGLING: Merge out unconsumed ==")
    for node, comp in name2comp.items():
        if comp == "flow/Merge":
            for port, targets in outs.get(node, {}).items():
                if not targets:
                    print(f"  {node}.{port} unconsumed")
                    problems += 1

    print("\n== BANG2BOOL: suspicious Bang source -> Bool input ==")
    for node, ports in outs.items():
        comp = name2comp.get(node, "")
        if comp not in ("flow/ToBang",):
            continue
        for port, targets in ports.items():
            for t, tp in targets:
                tcomp = name2comp.get(t, "")
                if tp in BOOL_INPUTS or (tcomp.startswith("logic/") and tp in LOGIC_IN):
                    print(f"  {node}.{port} -> {t}.{tp}  ({tcomp})")
                    problems += 1

    print(f"\ntotal findings: {problems}")


if __name__ == "__main__":
    main()
