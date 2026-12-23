# The assembly-message pattern in MicroFlo

A MicroFlo-native adaptation of the NoFlo Assembly Line pattern (`@noflo/assembly`): pipeline stages carry a shared state record through the graph as one message, mutating it in place with the `msg/*` record components instead of holding state in latches and coordinating with kick chains. The recfile datasheet compiler (`graphs/recparse2.fbp`) is the reference implementation.

## Background: the NoFlo Assembly Line

The pattern originates in NoFlo's Assembly Line conventions, documented upstream in the `@noflo/assembly` package (github.com/noflo/noflo, `packages/assembly/docs/`):

- [Introduction](https://github.com/noflo/noflo/tree/master/packages/assembly/docs/introduction.md): the rationale and the assembly-line mental model (stages as workers, the shared message as the product)
- [Message passing](https://github.com/noflo/noflo/tree/master/packages/assembly/docs/message-passing.md): the assembly-message conventions (the `errors` envelope, embedding request data, disposing of consumed fields)
- [Components and ports](https://github.com/noflo/noflo/tree/master/packages/assembly/docs/components-and-ports.md): the component types (source, relay, sink, split, merge) and the IN/OUT port convention
- [Error handling](https://github.com/noflo/noflo/tree/master/packages/assembly/docs/error-handling.md): fail-forward semantics and the distributed-failure argument
- [Concurrency](https://github.com/noflo/noflo/tree/master/packages/assembly/docs/concurrency.md): IP scoping for concurrent jobs

What carries over to MicroFlo is the relay discipline: uniform message shape, uniform mutation vocabulary, linear stage flow, errors as data. What deliberately does not carry over is the JavaScript-specific half (fork/merge with shared `errors[]` object aliasing, IP scoping, and the schema-guarding layer, deferred past 2.0.0, see doc/modernization.md §7.4). The full mapping is in doc/assembly-line-adoption.md.

## When to use it

Use it for pipeline graphs (compilers, codecs, line-oriented parsers) where the same state (counters, flags, an accumulator string, the current item) is read and updated by many stages. The pattern removes the three plumbing categories that dominate hand-wired graphs of this kind:

- **Flag circuits**: a `msg/Count`-based flag is a latch plus a compare plus gates. In the message it is a field, read with `msg/GetBool` and set with `msg/SetField`. Missing fields mean "default or absent", so no initial population is needed beyond the constructor.
- **Kick chains**: sequential processing (close a step, then the case, then assemble) becomes linear stage order. The message flows from stage to stage. There is no kick relay per hop and no completion fan-in `Merge` cascade. The queue restart is a single feedback edge from the last stage.
- **Per-branch dispatch races**: the record is routed once per line by the classifier. Per-dispatch-stage record latches released only by that table's index bang mean exactly one branch fires per line (no stale-index demux races).

Do not use it for control-heavy graphs (test runners, protocol handlers) or when the payload per stage exceeds the record bound (below).

## The message

The message is a MsgPack map carried in a Bytes packet, built by `msg/Record` (the empty map) and mutated by `msg/SetField` (one field per activation. Chains of `SetField` build up state). Fields are read with `msg/GetStr`, `msg/GetInt`, `msg/GetBool`, `msg/GetBytes`, which answer a `missing` bang when the field is absent. That bang is the default-value signal, so stages can treat absence as "not yet set" without an initialization phase.

Two records per pipeline, not one. The **state record** (flags, counts, the current item) must fit the 512-byte packet bound. Use short field names. The **streaming accumulators** (the assembled output) stay in `text/Join` components fed by piece-emitting stages. A record cannot hold more than 512 bytes, so anything that grows with input size lives in a joiner, never in the message.

## The message cycle

One record circulates through the graph for the lifetime of the run:

1. A `flow/Once`-gated `msg/Record` constructs the empty state record into the state latch (`StateL`) at the first line's arrival, before the latch releases it (the edge order guarantees the record is stored before the release fires).
2. Each line: the trimmed line bangs the state latch. The record releases. The classifier (`text/Dispatch`) routes both the record and the line's rest by line type through per-table record/rest latches. The branch does its work against the record, mutates fields, and relays the record back into the state latch.
3. The branch's completion relay (flow/Pipe) pumps the line queue (`next`). This is one feedback edge, with no merges.
4. Sub-loops (token scans, field splits) keep their internal pump feedback. The record re-enters the cycle at the loop exit.
5. End-of-input stages release the record through their own latch so per-line relays do not re-fire assembly.

## Reference implementation

`graphs/recparse2.fbp` is the reference implementation (the datasheet compiler on the assembly-message shape, 728 nodes and 1234 connections at the time of writing). The pre-pattern version (`graphs/recparse.fbp`, state in latches and kick chains) is removed from the repository. Read its shape from the git history. Read recparse2 for the working idioms: the cycle wiring, the per-table record latches, the Topic branch (strip, set, set flag, relay, pump), and the EOF assembly reading the record through its own latch.
