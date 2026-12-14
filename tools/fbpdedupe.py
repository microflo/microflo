#!/usr/bin/env python3
"""Canonicalize a .fbp graph: dedupe node declarations and connections.

The recparse2 build appends the genchains output to the graph file once per
run, so the committed file accumulates duplicated generations of the chain
machinery. fbp2json dedupes connections keeping the FIRST occurrence, so a
file deduped the same way compiles to a byte-identical .fbp.json.

Output layout: all unique node declarations first (first-occurrence order),
then all unique connections (IIPs and edges mixed) in first-occurrence file
order. Comments and blank lines are dropped.
"""
import re
import sys

NODE_RE = re.compile(r"^([A-Za-z0-9_]+)\([^)]+\)$")
CONN_RE = re.compile(r"^[^#\n].+->.+")
PORT_RE = re.compile(r"^(IN|OUT)PORT=\S+:\S+")

src = open(sys.argv[1]).read()
nodes, conns, ports = [], [], []
seen_n, seen_c, seen_p = set(), set(), set()
for line in src.splitlines():
    s = line.strip()
    if not s or s.startswith("#"):
        continue
    if PORT_RE.match(s):
        if s not in seen_p:
            seen_p.add(s)
            ports.append(s)
    elif NODE_RE.match(s):
        if s not in seen_n:
            seen_n.add(s)
            nodes.append(s)
    elif CONN_RE.match(s):
        if s not in seen_c:
            seen_c.add(s)
            conns.append(s)
    else:
        print(f"fbpdedupe: skipped line: {s}", file=sys.stderr)

out = "\n".join(ports) + "\n\n" + "\n".join(nodes) + "\n\n" + "\n".join(conns) + "\n"
open(sys.argv[2], "w").write(out)
print(f"fbpdedupe: {len(nodes)} nodes, {len(conns)} connections -> {sys.argv[2]}")
