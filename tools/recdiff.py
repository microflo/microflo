#!/usr/bin/env python3
"""Structural parity diff between a recparse GOT (possibly malformed) and a
fixture WANT (valid JSON).

Repairs common malformations in GOT before parsing:
  - missing commas between array elements / object members
  - unclosed braces/brackets at the end
Then prints a per-case MATCH/DIFF with a compact first-difference pointer.

Usage: python3 tools/recdiff.py GOT_FILE WANT_JSON
"""
import json
import re
import sys


def repair(s: str) -> str:
    # insert a comma between } or ] and { or [ when directly adjacent
    s = re.sub(r"([}\]])\s*(?=[\{\[])", r"\1,", s)
    # insert a comma between "..." and { or [ (missing key-value separator)
    s = re.sub(r'("\])\s*(?=[\{\[])', r"\1,", s)
    # balance braces/brackets by appending what is missing
    stack = []
    pairs = {"}": "{", "]": "["}
    in_str = False
    esc = False
    for ch in s:
        if esc:
            esc = False
            continue
        if ch == "\\":
            esc = True
            continue
        if ch == '"':
            in_str = not in_str
            continue
        if in_str:
            continue
        if ch in "{[":
            stack.append(ch)
        elif ch in "}]" and stack and stack[-1] == pairs[ch]:
            stack.pop()
    s = s + "".join(reversed([{v: k for k, v in pairs.items()}[c] for c in stack]))
    return s


def load(path: str, want: bool):
    raw = open(path).read()
    if want:
        return json.loads(raw)
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        return json.loads(repair(raw))


def main():
    got = load(sys.argv[1], want=False)
    want = load(sys.argv[2], want=True)
    print(f"cases: got={len(got.get('cases', []))} want={len(want.get('cases', []))}")
    if got.get("topic") != want.get("topic"):
        print(f"topic: got={got.get('topic')!r} want={want.get('topic')!r}")
    wg, ww = got.get("cases", []), want.get("cases", [])
    for i in range(max(len(wg), len(ww))):
        g = wg[i] if i < len(wg) else None
        w = ww[i] if i < len(ww) else None
        if g is None:
            print(f"case {i}: MISSING in got (want: {json.dumps(w)[:90]})")
            continue
        if w is None:
            print(f"case {i}: EXTRA in got: {json.dumps(g)[:90]}")
            continue
        same = json.dumps(g, sort_keys=True) == json.dumps(w, sort_keys=True)
        if same:
            print(f"case {i}: MATCH")
        else:
            gs, ws = json.dumps(g, sort_keys=True), json.dumps(w, sort_keys=True)
            for p in range(min(len(gs), len(ws))):
                if gs[p] != ws[p]:
                    print(f"case {i}: DIFF at {p}:")
                    print(f"  got : ...{gs[max(0,p-40):p+40]}...")
                    print(f"  want: ...{ws[max(0,p-40):p+40]}...")
                    break
            else:
                print(f"case {i}: LENGTH differs: got {len(gs)} want {len(ws)}")
    # fixture key check
    for k in want:
        if k not in got:
            print(f"missing top-level key: {k}")


if __name__ == "__main__":
    main()
