# recparse stage 2 design — the datasheet compiler graph's Send/Expect machinery

Status: historical. The repository dropped the pre-pattern recparse graph and rebuilt the datasheet compiler on the assembly-message pattern (`graphs/recparse2.fbp`, see `doc/assembly-message.md`). This document records the stage 2+ design of the abandoned graph, and the graph idioms below still apply to recparse2.

Stage 1 (line loop,
`%rec:`, `Topic:`, unknown-field tolerance, topic-only assembly) is committed
and green in `graphs/recparse.fbp`. This document records the worked-out
stage 2+ design so the build resumes from here.

## The compiled model (the parity contract)

Semantic JSON equality against `@noflo/fbp-spec-runner`'s `parseDatasheet`
output (the conformance vectors: `spec/fixtures/datasheets/{repeat,accumulate,graph,approx}.rec|.json`).
Since the NoFlo update, the compiled shape is always the step-array form:

```json
{
  "topic": "...",
  "fixture": {"type": "fbp", "data": "..."},
  "skip": "...", "timeout": N,
  "cases": [
    {"name": "...", "skip": "...", "timeout": N,
     "inputs": [{"port": v}, ...],
     "expect": [{"port": expectation | [expectations]}, ...]}
  ]
}
```

- `inputs` is always the array of step port-maps; a value inside a step is a
  packet payload (never a packet list).
- `expect` is present when the case asserts: single-step only when the step's
  map is non-empty; multi-step always (possibly all-empty maps).
- A port's expectation: single entry → the object; 2+ entries → the AND-list
  array; `[]` → silence.

## Component vocabulary in use

text/Lines (Src), text/Trim, text/Dispatch (three-stage key tables:
`%rec:|Case:|Send-|Expect-` / `#|Skip:|Timeout:` / `Topic:|Fixture:`),
flow/Demux (4 outs), text/Split (paced loops), text/Join (streaming
accumulators + flush), text/StartsWith, text/Concat, text/Scan (lexical
tokens: kind/value/bin records), text/JsonQuote, text/Format (~1..~9
templates), text/Fields, text/Replace, msg/GetStr (record fields),
msg/Count (per-key counters — the flag primitive), flow/Const, flow/Gate,
flow/Latch, flow/Merge, flow/Toggle, logic/Or/Not, math/StrEqual (expected
latch + value trigger + match/yes/no outs), math/Compare (threshold latch;
emits below/equal/above bools on EVERY trigger).

## Pacing patterns (validated in stage 1)

- **Latch-before-trigger**: within one delivery pass, edges deliver in .fbp
  declaration order. Feed a component's latch ports before its trigger port.
- **Gating a bool decision**: `Compare`/`StrEqual` emit bool *packets*; a
  `flow/Pipe` on a bool forwards the packet regardless of the value. The canonical gate
  pattern: `SE match -> open Gate`, `SE yes -> in Tb`, `Tb out -> in Gate`,
  `Gate out -> <action>` — the bang arrives one pass after the open settles.
- **Delaying data behind a decision**: route the data through a `flow/Latch`
  released by the decision's bang (`SE no -> in TbX`, `TbX out -> release
  DataL`, `DataL out -> in Gate`) when the decision is more passes deep than
  the data.
- **Release/value race**: when a latch is both written (value edge) and
  released (release edge) in the same pass, declare the value edge first.
- **Numeric IIPs are bare**: `'1'` (quoted) arrives as a Str packet and
  `asInt()` reads garbage; `1` (unquoted) arrives as an Int. Boolean IIPs
  are impossible (bareword true/false parse as process names) — use msg/Count
  (per-key counter, count ≥ 1 = seen; reset per scope) or logic/Toggle
  (flips per trigger; start latch defaults false) as flag primitives.
- **`#` cannot be an IIP** (the .fbp parser treats it as a comment); it works
  inside a quoted string, hence the `#` entry in the B1 dispatch table.
- **text/Join** streams 255-byte chunks (auto-flushing at the
  `MICROFLO_TEXT_JOIN_CAPACITY` buffer) and emits `done` on flush — chunked
  assembly means bracket pieces are fed as Consts around flushed chunk runs,
  never re-latched (a 255-byte Str cap forbids holding assembled text).
- **Last-write-wins**: per-token/per-step piece streams into a Joiner can
  fire repeatedly during paced loops; the final write before the consumer
  reads is the one that matters.

## Stage 2 pieces

### Send/Expect port+value split (per branch, two Split instances)

`Split(':')` loop; first field = port name (latched per line via the
flag-latch release pattern: field → TbF → releases FlagL + FieldL; FlagL
gates port-vs-value routing; the port-taken event flips the flag). Value
fields join with `:` (a Join accumulator), the joined text then passes one
`StartsWith(' ')` strip (the one-space rule; no-match = error, empty value
passes as `''`). Presence is carried by the pre-latched `''` reset per line,
so an empty value flows into the VP as `''` and the VP's zero-token branch
errors (`requires a value`). `Split.done` triggers the Join flush and then
the VP go.

### Value pipeline (shared, one instance)

`VRawL` (value ← the source latch's out edge declared before the go) →
`Trim` → `Scan` pump loop. Per token: `msg/Count` increments; `GetStr('value')`
and `GetStr('kind')` latch; the `StrEqual(kind, 'end')` no-path releases the
per-token latches (their outs feed the piece latch, last write wins) and
pumps; the yes-path ends the loop. End decision on the token count:
0 → error; 1 → kind dispatch (`json` → verbatim through a Trim bridge with
`chars=''` (Bytes→Str); `ident` → true/false/null StrEqual chain, else
quote; anything else → quote); 2+ → quote the whole raw. Piece lands in
`VOutL`; consumers release it. Completion Merge for all out paths.

### Send branch

After the split: membership over `StepPortsL` (a `'|'`-joined accumulator):
a `Split('|')` loop with `StrEqual` against the port and an `Or` accumulate
(the Or's b-latch settles before each a-trigger; the final seen value is
read only at Split.done). Decision: seen OR `StepHasExpectL` → the
step-close chain kick, else the append. Append pieces into `SendsJ` (sep
''): `[',']` (skip first, per-step flag), `JsonQuote(port)`, `Const(': ')`,
the VP piece. Then `stepPortsL := acc + '|' + port` (two Concat stages:
left-latch release → Concat.left, `'|'`+port Concat → Concat.right, declared
in that order), `stepHasExpectL := false`, the first-send flag := false.
Completion → M1.

### Expect branch and the group machinery

Payload → three Dispatch stages for the operator vocabulary:
`equals |approx |above |below ` / `type |contains |haveKeys |includeKeys ` /
`noterror|envelope |path ` (space-suffixed where the operand follows), none →
the default: StrEqual `'[]'` → the silence piece, else `{"equals": <vp>}`.

Group machinery (consecutive same-port groups within a step): `GroupPortL`
(the open group's port, `''` when closed), `GroupJ` (the open group's
pieces, sep ''), `GroupSecondL` (bool), `FirstGroupL` (per-step comma flag).
Event: StrEqual(port, groupPort) → match: continuation (`, ` Const + the op
pieces; GroupSecondL := true); no-match: close the open group (see below),
then open: `Format('"~1": ')` fed by JsonQuote(port) + the op pieces;
`GroupPortL := port`; `GroupSecondL := false`. Op pieces: shared
`GenOpFmt` (`{"~1": ~2}`) for equals/above/below/contains (op-name Const in
v1, the VP piece in v2); `ApproxFmt` (split the rest at ` +/- `);
`NotErrorC`; `EnvFmt`; haveKeys/includeKeys: open Const, a
Split(' ')-quoted-keys Join (sep ', '), close Const; `path` → error text.
Any Expect event: `stepHasExpectL := true`.

### Step close chain (kick sources: send boundary, Case:, EOF)

A kick-entry Merge with a `KickModeL` selector (true = continue with the
case-close, false = resume M1), set by the source before the chain runs.
Chain: `[',']` per-case flag → `{` Const → SendsJ flush (chunks → InputsJ)
→ `}` Const → (the open-group close: `[',']` per-step flag → (`[` if
second) → GroupJ flush → (`]` if second)) → `{` Const → ExpectsJ flush
(chunks → ExpectsJ2) → `}` Const → reset step state (stepPortsL := '',
stepHasExpectL := false, first flags) → step counter increment → route by
KickModeL. Single-bracket-vs-AND-list: at group close, read GroupSecondL →
gates select the bracketed vs bare GroupJ flush.

### Case machinery

Case open (`Case:` line): if a case is open, run the step close (kick mode
true) then the case-close chain; then reset case state (name latch, Toggle
flip to open, counters reset, step machinery reset, first-step flag := true).

Case close: assemble the case object into CaseObjJ (sep ''): `{` Const,
`"name": ` Const, JsonQuote(name), optional `,"skip": ` + JsonQuote(skip),
optional `,"timeout": ` + timeout, `,"inputs": [` Const, InputsJ flush,
`]` Const, the expect piece when (step count > 1 OR the case asserted):
`,"expect": [` Const, ExpectsJ2 flush, `]` Const, `}` Const. Flush into
CasesJ with a per-suite comma flag; reset case state.

### EOF

If a case is open: the case close (kick mode true). Then the suite assembly
into DocJoin (sep ''): `{` Const, the topic piece (`Format('"topic": ~1')`,
v1 = JsonQuote(topic latch), gated on the topic-seen count; absent → error
text), optional fixture piece (the fixture expansion pipeline:
Split(';') → Trim each → Join('\n') → the degenerate `Name(Component)`
expansion via Cut+Replace+Format when single-statement and not
INPORT/OUTPORT-prefixed), optional skip/timeout pieces, `,"cases": [` Const,
CasesJ flush, `]` Const, `}` Const, DocJoin flush → done.

Error fan-in: every error site's text Const → ErrM (Merge) → the errorText
export; error sites also feed their branch's completion Merge.

## Estimated remaining build

~130 further nodes and ~350 further edges beyond stage 1, then the driver
debug loop, then the parity test (test/test_recparse, the four vectors,
semantic JSON compare via ArduinoJson), then CMake wiring and the runner-side
`.rec` consumption (stage 3: the test driver feeds .rec to the compiler graph
and runs the compiled model through the M1 runner in one process).

## Addendum: hard-won graph idioms (recparse2 build)

Recorded so they are not re-derived:

- **Record reads**: the `msg/Get*` components take the record on their
  `record` trigger port and must receive the actual record packet — a bang
  into a Bytes trigger is a component error. The canonical read pattern:
  `StateL out -> record GetX`, `GetX value -> open Gate`, `GetX value -> in TbX`,
  `TbX out -> in Gate` — the value settles one pass before the kick bang.
- **Flag values**: a `flow/Const` with no value IIP emits nothing
  (`hasLatched(0)` guards), so a Const cannot serve as a bool constant.
  Real bool packets come only from StartsWith/StrEqual `match`, Compare outs,
  Not, And/Or and Toggle outs. The SetField relays the record through the
  chain, so chains like `SetTopic record -> record SetHasTopic` work.
- **Routing**: per-dispatch-stage record/rest latches released by that
  table's index bang, so only the matching branch fires per line.
- **Port validator**: `python3 /tmp/portcheck.py` (session scratch) lists
  every edge whose port name is not in the target component's PortMeta —
  run it after every wiring pass instead of debugging load errors one at a
  time.

Status: the recparse2 graph is 310 nodes, parse-clean, loads and produces
the correct compiled model for topic-only datasheets; the Send/Expect
machinery is wired. Remaining: the Case branch (D1.out1), the step-close
chain and its kick routing, the case-close assembly into CasesJ, the
suite-level skip/timeout/fixture pieces, then the parity vectors.
