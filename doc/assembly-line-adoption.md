# Assembly Line adoption in MicroFlo — assessment

Status: assessment record. The recparse compiler graph was later rebuilt on the record convention (items 1 and 2 of the plan); see `doc/assembly-message.md` and `graphs/recparse2.fbp`.

An evaluation of the NoFlo Assembly Line pattern (`@noflo/assembly`, message-relay conventions: shared `errors` envelope, `relay()`/`processMessage()` hooks, fail-forward semantics, fork/merge for parallel branches, IP scoping, schema-guarded ports) for adoption in MicroFlo. Recorded before trying the pattern, after the recparse compiler-graph experience made the motivation concrete; revisit once the recparse graph works.

## Why the pattern resonates

The recparse graph as it was then (`graphs/recparse.fbp`, since removed from the repository) spent roughly half of its ~200 nodes on pacing and error plumbing rather than parsing: kick `flow/Pipe` relays (the former kick `flow/ToBang`s), the gate patterns for every boolean decision (`Compare`/`StrEqual` emit bool packets, so each path needs open-latch/bang ordering), per-site error `flow/Const`s fanned into the error merge, and per-branch completion `flow/Merge` cascades. This is exactly the boilerplate the Assembly Line rationale lists: verbose component wiring, kitchen-sink error handling, hard-to-debug failure points. The fbpparse element records (`{"1".."7"}` from `text/Format`) are a positional poor-man's assembly message.

## What maps to MicroFlo

1. **Fail-forward relay as a C++ base class** — highest value, lowest cost. A `TriggeredComponent` variant whose trigger pre-hook checks whether the packet is a standard error envelope and, if so, forwards it unchanged; otherwise it runs the component's transform and relays the result. The error envelope ([code, source, message] as MsgPack, `packet.hpp`) is already the standard value-model carrier; only the forwarding convention and the base class are missing. Removes per-stage error plumbing from pipeline graphs.
2. **A bounded pipeline-message record** — a MsgPack map with a reserved `errors` array field plus named payload fields, carried in a Bytes packet, accessed via the existing `msg/GetStr`/`SetField`/`GetInt` accessors. The 512-byte packet bound forces explicit field budgets rather than free-form growth; compiler-graph stages carry ≤255-byte text, which fits. Bounded the same way every other MicroFlo data structure is.
3. **Terser graphs via default ports** — the .fbp shorthand `A -> B` relies on an IN/OUT port convention; the volvelle component set uses lowercase `in`/`out`. Either align the port names with the convention or teach the native fbpparse parser the lowercase default. Cheap, and would shrink the wiring noise in `graphs/*.fbp` visibly (every edge there is currently explicitly named).

## What does not map

- **fork/merge with a shared `errors[]`** — needs JS object aliasing and GC. MicroFlo packets are copied values; there is no shared mutable state between branches. The deterministic engine also never has two branches in flight on one edge, so the distributed-failure problem the convention solves does not arise.
- **IP scoping** — no per-IP metadata or heap; graph-level isolation is already served by the ephemeral planes (doc/modernization.md §7.7).
- **The schema layer** — deliberately deferred past 2.0.0 (doc/modernization.md §7.4); the schema-guarding half of Assembly Line would conflict with that deferral. Revisit with the schema-layer work.

## Where it pays off, and where not

Compiler/parser graphs (recparse, fbpparse) and similar pipelines of small stages are the target; control-heavy graphs (the fbp-spec runner, the FBP 2.0 runtime) are not. The proof of value: a relay-record rewrite of one compiler-graph stage family, compared against the hand-wired version for node count and debuggability.

## Plan

1. Land recparse first (see doc/recparse-stage2-design.md); do not derail it for this.
2. Prototype (1): the relay base class in C++, plus (2): the record convention, exercised by rewriting a recparse stage.
3. Evaluate (3) with the fbpparse/recparse graphs.
4. Skip fork/merge, scoping and schemas until the schema-layer work reopens that question.
