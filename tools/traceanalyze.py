#!/usr/bin/env python3
"""Analyze an MF_EDGE=1 delivery trace from the recparse driver.

Usage: python3 tools/traceanalyze.py /tmp/trace.txt [--top N] [--period N]

Reports:
  - hottest edges (firing counts) -- runaway edges float to the top
  - hottest nodes (fan-in + fan-out of deliveries)
  - automatic loop detection: finds the shortest period p such that the
    tail of the edge sequence repeats with that period (>=3 reps)
"""
import sys
import re
from collections import Counter

EDGE = re.compile(r"\[edge\] (\S+)\.(\S+) -> (\S+)\.(\S+) (.*)")

def main():
    path = sys.argv[1]
    top = 10
    if "--top" in sys.argv:
        top = int(sys.argv[sys.argv.index("--top") + 1])
    lines = open(path, errors="replace").read().splitlines()
    edges = []  # (src, sport, tgt, tport)
    for ln in lines:
        m = EDGE.match(ln)
        if m:
            edges.append((m.group(1), m.group(2), m.group(3), m.group(4)))
    total = len(edges)
    print(f"total deliveries: {total}")

    ec = Counter((s, sp, t, tp) for s, sp, t, tp in edges)
    print(f"\n== hottest edges (top {top}) ==")
    for (s, sp, t, tp), n in ec.most_common(top):
        print(f"{n:6d}  {s}.{sp} -> {t}.{tp}")

    nc = Counter()
    for (s, sp, t, tp), n in ec.items():
        nc[s] += n
        nc[t] += n
    print(f"\n== hottest nodes (top {top}) ==")
    for name, n in nc.most_common(top):
        print(f"{n:6d}  {name}")

    # loop detection: shortest period whose tail repeats >= 3 times
    seq = [f"{s}.{sp}->{t}.{tp}" for s, sp, t, tp in edges]
    best = None
    for p in range(1, min(600, len(seq) // 3) + 1):
        tail = seq[-p:]
        reps = 0
        i = len(seq) - p
        while i - p >= 0 and seq[i - p:i] == tail:
            reps += 1
            i -= p
        if reps >= 3:
            best = (p, reps)
            break
    if best:
        p, reps = best
        print(f"\n== LOOP: period {p}, repeats {reps}x at end of trace ==")
        for e in seq[-p:]:
            print(f"   {e}")
    else:
        print("\nno repeating tail detected (periods 1..600)")

if __name__ == "__main__":
    main()
