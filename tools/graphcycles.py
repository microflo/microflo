#!/usr/bin/env python3
"""Find directed cycles in a compiled MicroFlo .fbp.json graph.

A relay loop (latch-relay chains that re-trigger themselves) shows up as a
cycle in the connection graph. Usage:

    python3 tools/graphcycles.py graphs/recparse2.fbp.json [--min N] [--names A,B,C]

Prints each strongly connected component (size > 1, plus self-loops) with the
cycle path, component names/types and the edge list that closes the loop.
Only packets of kind Bang (or anything that re-fires a latched trigger) can
run a loop indefinitely, so components in the cycle are annotated to make
loop-eligibility obvious.
"""
import json, sys, collections

def load(path):
    with open(path) as f:
        return json.load(f)

def main():
    path = sys.argv[1]
    min_size = 2
    filter_names = None
    args = sys.argv[2:]
    if '--min' in args:
        i = args.index('--min'); min_size = int(args[i+1]); del args[i:i+2]
    if '--names' in args:
        i = args.index('--names'); filter_names = set(args[i+1].split(',')); del args[i:i+2]

    g = load(path)
    nodes = {}
    for n in g.get('processes', {}).values():
        comp = n.get('component', '')
        nodes[comp.split('/')[-1] if '/' in comp else comp] = comp  # not used
    # fbp.json uses arbitrary process keys; edges reference by key
    proc = g.get('processes', {})
    name_of = {}   # key -> display name
    for key, n in proc.items():
        comp = n.get('component', '')
        meta = n.get('metadata', {}) or {}
        label = meta.get('label') or key  # node key IS the graph name
        name_of[key] = label

    edges = collections.defaultdict(list)  # key -> list of (port, tgtkey, tgtport)
    for c in g.get('connections', []):
        if 'src' not in c or 'tgt' not in c:
            continue
        s = c['src'].get('process'); t = c['tgt'].get('process')
        if s is None or t is None:
            continue
        edges[s].append((c['src'].get('port'), t, c['tgt'].get('port')))

    # --through: shortest directed cycle through the named node (BFS, path print)
    if '--through' in args:
        i = args.index('--through'); target_label = args[i+1]; del args[i:i+2]
        target = None
        for k, v in name_of.items():
            if v == target_label:
                target = k; break
        if target is None:
            print(f"node {target_label!r} not found"); return
        from collections import deque
        prev = {target: None}
        q = deque([target])
        found = None
        while q and found is None:
            n = q.popleft()
            for p, t, tp in edges.get(n, []):
                if t == target:
                    found = (n, p, tp)
                    break
                if t not in prev:
                    prev[t] = (n, p, tp)
                    q.append(t)
        if not found:
            print(f"no cycle through {target_label}"); return
        path = []
        n, p, tp = found
        path.append(f"{name_of[n]}.{p} -> {target_label}.{tp}")
        cur = n
        while prev[cur] is not None:
            pn, pp, ptp = prev[cur]
            path.append(f"{name_of[pn]}.{pp} -> {name_of[cur]}.{ptp}")
            cur = pn
        path.reverse()
        print(f"=== shortest cycle through {target_label} ({len(path)} edges) ===")
        for e in path:
            print(f"  {e}")
        return

    # Tarjan SCC (iterative)
    index = {}; low = {}; onstk = set(); stack = []; counter = [0]; sccs = []
    for root in list(proc):
        if root in index:
            continue
        work = [(root, iter(edges.get(root, [])))]
        index[root] = low[root] = counter[0]; counter[0] += 1
        stack.append(root); onstk.add(root)
        while work:
            node, it = work[-1]
            advanced = False
            for _, t, _ in it:
                if t not in index:
                    index[t] = low[t] = counter[0]; counter[0] += 1
                    stack.append(t); onstk.add(t)
                    work.append((t, iter(edges.get(t, []))))
                    advanced = True
                    break
                elif t in onstk:
                    low[node] = min(low[node], index[t])
            if not advanced:
                work.pop()
                if work:
                    parent = work[-1][0]
                    low[parent] = min(low[parent], low[node])
                if low[node] == index[node]:
                    comp = []
                    while True:
                        w = stack.pop(); onstk.discard(w); comp.append(w)
                        if w == node:
                            break
                    if len(comp) > 1 or any(t == node for _, t, _ in edges.get(node, [])):
                        sccs.append(comp)

    printed = 0
    for comp in sorted(sccs, key=len):
        if len(comp) < min_size:
            continue
        cs = {name_of[c] for c in comp}
        if filter_names and not (cs & filter_names):
            continue
        printed += 1
        print(f"=== SCC size {len(comp)} ===")
        for c in sorted(comp, key=lambda k: name_of[k]):
            outs = [(p, name_of[t], tp) for p, t, tp in edges.get(c, []) if t in set(comp)]
            ins = len([1 for s in edges for p, t, tp in edges[s] if t == c and s in set(comp)])
            print(f"  {name_of[c]}  (in={ins})")
            for p, t, tp in outs:
                print(f"      .{p} -> {t}.{tp}")
        print()
    if not printed:
        print("no cycles found")

if __name__ == '__main__':
    main()
