#!/usr/bin/env python3
"""Static health checks over a compiled .fbp.json graph.

Defect classes (each has bitten us at least once):

  BOOL2BANG   a Bool-emitting out-port feeds a Bang-only trigger port
              (Const.trigger, Gate.in, Count... trigger). Bool sources fire
              on EVERY evaluation including false, so the target fires
              spuriously. Correct idiom: a Gate(open=<same Bool>) filters
              it — only true values fire the downstream trigger.

  NOKEY       msg/Get* / msg/SetField without a key IIP -> silent stall.

  NORECORD    msg/SetField without a record source edge -> emits garbage.

  DANGLING    Merge out not consumed anywhere (dead machinery that masks
              missing completion signals).

  TYPE2BOOL   an out-port whose declared wire type is not Bool/any feeding
              a Bool inport (Gate.open, logic/*.in, Compare.value, ...).
              Under the inport-only Bang model no outport emits Bang, so a
              Bool inport must be fed by a Bool outport — a payload-less
              or wrong-typed source latches garbage into the Bool state.

Usage: python3 tools/grapheck.py graphs/recparse2.fbp.json
"""
import json
import sys

BOOL_OUTS = {"equal", "above", "below", "match", "out"}  # out = Not/And/Or/Toggle
BOOL_COMPS = ("math/Compare", "math/StrEqual", "logic/Not", "logic/And", "logic/Or", "logic/Toggle")
BANG_ONLY_IN = {
    "flow/Const": {"trigger"},
    "flow/Gate": {"in"},
    "msg/Count": {"reset"},
}

def port_tables():
    """component -> {port name: (kind, wireType)} from the PortMeta tables."""
    import re
    hpp = "".join(open(f).read() for f in [
        "src/components/flow.hpp", "src/components/logic.hpp",
        "src/components/math.hpp", "src/components/msg.hpp",
        "src/components/text.hpp", "src/components/format.hpp",
        "src/components/io.hpp"])
    var2comp = {}
    for m in re.finditer(r'const ComponentMeta (\w+)Meta = \{', hpp):
        mc = re.search(r'"([a-z]+/[A-Za-z]+)"', hpp[m.start():m.start() + 400])
        if mc:
            var2comp[m.group(1)] = mc.group(1)
    tables = {}
    for m in re.finditer(r'const PortMeta (\w+)Ports\[\] = \{(.*?)\n\};', hpp, re.S):
        mm = re.search(r'const ComponentMeta (\w+)Meta = \{(.*?)\n\};', hpp[m.start():], re.S)
        if not (mm and mm.group(1) in var2comp):
            continue
        comp = var2comp[mm.group(1)]
        nin = int(re.search(r'(\d+), (\d+)', mm.group(2)).group(1))
        rows = re.findall(r'\{\s*"(\w+)",\s*WireType::(\w+),\s*PortDisposition::(\w+)', m.group(2))
        ports = {}
        for i, (pn, wt, disp) in enumerate(rows):
            ports[pn] = ("in" if i < nin else "out", wt)
        tables[comp] = ports
    return tables

PORTS = port_tables()
TYPE_IN = {c: {pn for pn, (k, w) in p.items() if k == "in" and w == "Bool"} for c, p in PORTS.items()}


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

    print("\n== TYPE2BOOL: non-Bool source outport -> Bool inport ==")
    for node, ports in outs.items():
        comp = name2comp.get(node, "")
        for port, targets in ports.items():
            src = PORTS.get(comp, {}).get(port)
            if src is None or src[1] in ("Bool", "Any"):
                continue
            for t, tp in targets:
                tcomp = name2comp.get(t, "")
                if tp in TYPE_IN.get(tcomp, {}):
                    print(f"  {node}.{port} -> {t}.{tp}  ({tcomp}: {src[1]} source)")
                    problems += 1

    print(f"\ntotal findings: {problems}")


if __name__ == "__main__":
    main()
