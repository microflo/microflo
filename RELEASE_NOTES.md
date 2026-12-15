## [2.0.0-alpha.1] - 2026-12-16

Work towards MicroFlo 2.0.0 — the modernization described in `doc/modernization.md`. Breaking changes vs 0.6.x.

### Added

* Release automation in the dacar/rrcp family style, in POSIX sh (no JS tooling): `make release V=x.y.z[-pre]` (scripts/release.sh) preflights semver + manifest lockstep + clean tree + untaken tag, runs `make test`, bumps library.json, CMakeLists.txt and the new MICROFLO_VERSION header in lockstep (targeted text edits — library.json keeps its tab formatting), stamps the `## [Unreleased]` changelog heading, writes RELEASE_NOTES.md as a paste buffer, and makes one `Release <version>` commit; tagging, pushing, the GitHub release (with `--prerelease` for pre-release identifiers) and `pio pkg publish` stay manual, printed as follow-ups. `make publish`/`publish-dry` wrap `pio pkg publish`. Smoketested by `make test-release` (scripts/release.test.sh) against a fixture repo: dry-run no-mutation, all bumps, the stamp, the notes extraction, the commit, and the failure paths.
* `src/microflo/version.hpp`: a committed `MICROFLO_VERSION` define compiled into both build systems — the single source of truth announced by the FBP 2.0 runtime handshake (AUTH_RESPONSE `version` field), replacing the hardcoded `"2.0.0"` literal that would have drifted from the manifests. Also a top-level `Makefile` (build/test/clean/test-release/release/publish targets).
* A .fbp → FBP JSON parser implemented as a MicroFlo graph itself
  (`graphs/fbpparse.fbp`, ~115 nodes): a line queue feeds a line classifier,
  export/default lines build the registers, connection chains are split into
  paired elements, and end-of-file sequencing assembles the FBP JSON document
  the GraphLoader consumes. All pacing is dataflow: strictly consuming
  completion feedback loops, one line/chain/element in flight at a time.
  Backed by a new generic bounded-memory `text/*` component group (Lines,
  Split, Scan, Trim, StartsWith, Concat, FromInt, Join, Cut, Dispatch, Pair,
  Fields, Pick, Format, Dequote, JsonQuote — 21 unit tests), the native
  `tools/fbpparse` driver, the `tools/fbp2json.mjs` bootstrap (the parser's
  own .fbp compiles via the reference `@noflo/fbp` parser), and an
  in-process `test_fbpparse` suite. Working today: declarations, exported
  ports, comments, empty inputs, multi-element connection chains, IIP edges
  (JSON literals parsed and re-encoded, string literals dequoted, other
  literals passed through raw), INPORT/OUTPORT and DEFAULT_INPORT/DEFAULT_OUTPORT
  lines, runtime and other annotations as comments — verified against the
  reference `@noflo/fbp` parser on a 65-case parity corpus (60 matching;
  known gaps: process metadata, multi-line JSON IIP literals, anonymous
  node redeclared with space before component) and by self-hosting: the
  parser graph parses its own source into a structurally identical graph.
  Sources of any length stream through: `tools/fbpparse` feeds 255-byte
  chunks and pumps the self-paced line queue per chunk, `text/Join` streams
  its concatenation instead of erroring on overflow, and its buffer capacity
  is compile-time configurable (`MICROFLO_TEXT_JOIN_CAPACITY`, 2048 default;
  the host driver raises it to assemble whole documents). Requires raised
  network limits in the host build (`MICROFLO_NODE_LIMIT=255`,
  `MICROFLO_EDGE_LIMIT=512`, `MICROFLO_MESSAGE_LIMIT=1024`).
* Engine fixes surfaced by the parser: `FixedMessageQueue` now double-buffers
  per tick with two swapped queues — the old single-ring implementation let
  the write index grow across the whole run and eventually overwrite
  still-undelivered messages; `done` emissions from `text/Split` and
  `text/Lines` are one-shot per latch so spurious pacing triggers cannot
  cascade; `msg/GetBytes` unwraps bin fields to their payload (wire parity
  with the NoFlo variant's decoded values); `GraphLoader`/`Runtime` read IIP
  payloads from the standard root-level `data` connection field instead of
  the internal `src.data` wrapper (fixtures updated).
* `logic/Toggle` component: flips a stored boolean on every trigger and
  emits it; the `start` latch sets (or re-arms) the state. Unit-tested and
  served with a microflo-local fbp-spec suite.
* `msg/Count` gets a fbp-spec suite, keeping the all-components-have-suites
  invariant.
* `io/Timer` is polled by the engine tick: standalone graphs no longer need
  to wire a poll loop (the tick broadcast polls it); explicit `poll`
  triggers keep working for driven tests.
* New `examples/blink.fbp`: blinks an LED on any board with one GPIO (the
  timer needs no poll loop thanks to tick polling), with the converted
  `blink.fbp.json` committed alongside and an end-to-end graph test driving
  a scripted clock in `test_graphloader`.
* PlatformIO library manifest and board environments (native, ESP32-S3 Tier 1, nRF52840 Tier 2), kept in lockstep with the Dacar C++/microReticulum dependency stack.
* CMake native build with Unity test suites under `test/test_*`, plus engine suites for Packet, Network, Component, MsgPack, components, msg, format, io, GraphLoader and the in-process fbp-spec runner.
* The in-process fbp-spec runner (`test/test_fbpspec/Runner.hpp`) adopts the recfile-datasheet suite model (`doc/modernization.md` §8.2, the `@noflo/fbp-spec-runner` compiled form): the datasheet step form — inputs as an array of port-map objects with a pairwise expect array, each step's expectations evaluated against that step's packet window (stateful sequences and per-step silence assertions); the full expectation-operator vocabulary (`equals`, `approx`, `above`, `below`, `type`, `contains`, `haveKeys`, `includeKeys`, `noterror`, the volvelle `envelope` operator) evaluated on the packet's payload (Bytes packets decode their MsgPack payload); AND-lists on a port applied to the same packet; and the reference runner's error-port rule (a packet on a port named `error` fails the case unless the step expects data on it). The legacy deviations the pinned snapshot relies on (array input values as packet lists, array `equals` values as packet sequences spanning the whole case) remain scoped to the bare-object and pair-sequence input forms. The `path` JSONPath modifier is not implemented — the evaluator fails loudly. A microflo-local suite (`test/fbpspec/suites/microflo/RunnerPredicates.json`) pins the new semantics; the pinned volvelle snapshot stays green.
* Engine 2.0: value model (bang/bool/int32/str/bytes + bracket framing, bounded error envelope), global edge table (64 nodes / 128 edges / 128 messages), string-id component registry with in-header port metadata tables and latch/trigger base classes, runtime FBP JSON graph loader with exported ports.
* Pure component set per the volvelle platform contract: flow/*, logic/*, math/* (saturating Int32), msg/* (MsgPack record codecs), format/* (schema-driven display formatting), io/* (poll-driven embedded I/O). All 102 shared volvelle fbp-spec conformance cases pass unmodified via the in-process runner.
* FBP Protocol 2.0 runtime in C++, over microReticulum: announce discovery with capability app_data, zero-trust link handshake, the Two-Step Cache component registry, CRDT graph sync with rebuild semantics, ephemeral fixture planes for device-level fbp-spec suites, run control, client streams (0x49/0x4A), plane listing and drop, and live telemetry as flowtrace chunks.
* §7 frame carriage: over-MDU replies (registry manifests, component details, plane listings) served as `0x33 CMD_FRAME_REF` carriers over content-addressed, capability-gated Reticulum Resources; the `noflo/upload` path for over-MDU client payloads; telemetry flushes split into MDU-sized chunks. Interop runs against the reference client stack (`@noflo/fbp-protocol` + `@noflo/runtime-client` + `@noflo/fbp-spec-runner-remote` at 2.0.0-alpha.16) over real RNS/UDP: 29 shared fbp-spec suites (102 cases, 101 pass; one case exceeds the value-model wire bounds) run in CI through the protocol-capable remote runner.
* GitHub Actions CI: CMake native build + tests, PlatformIO native tests, PlatformIO compile checks for Tier 1/Tier 2 boards, plus RNS/UDP interop and device-level fbp-spec jobs; SHA-pinned actions, least privilege, dependency caching, job timeouts.
* microReticulum interop fix carried as a FetchContent patch (standard PKCS7 padding bytes; PR attermann/microReticulum#114).
* Hello world example (`examples/hello/`, README): a graph-loaded firmware — `hello.fbp` compiles to FBP JSON with the self-hosted parser, the firmware (`examples/hello/hello.cpp`) loads it at runtime through the GraphLoader, registers the stock component library plus an `example/Say` latch-print component, and runs the network to quiescence. Built by the CMake `hello` target.
* CMake `fbpparse` target: the .fbp parser driver (`tools/fbpparse.cpp`) is now built by the CMake build as `build/fbpparse` (the path `doc/how-it-works.md` already documented), making the Node-free `.fbp → FBP JSON` chain reproducible from a clean checkout.

### Changed

* Distribution: PlatformIO library (`library.json`) with a CMake native build replaces the npm package, Makefile/Grunt pipeline and Arduino IDE flow.
* Runtime introspection and live programming happen over FBP Protocol 2.0 (implemented in C++, over microReticulum), not the 10-byte command stream.
* Graphs load at runtime from FBP JSON; graphs are no longer baked into firmware at build time.
* Engine: value model becomes Bang/Bool/Int32/Str/Bytes (+ bracket framing, error envelope) with the `long` parity bug fixed as `int32_t`; node/edge/message limits become 64/128/128; connections move to a bounded global edge table; component ids become strings (`group/Name`).
* Port contract: Bang is a port type only on trigger inports ("react to any arriving IP regardless of payload"); outports declare the payload they emit. `flow/ToBang` (a Bang outport) is removed — replaced by `flow/Pipe`, an Any pass-through relay with the same one-hop pacing the compiler graphs lean on. Fact outports now emit Bool instead of a Bang pulse: `math/StrEqual` `yes`/`no` (true/false), `msg/Get{Int,Str,Bool,Bytes}` `missing` (true), `text/{Lines,Split,Join}` `done`, `text/{Cut,Dequote}` `missing`, `text/Dispatch` `none`, `text/Pair` `first`, `io/Timer` `out` (true).

* `tools/fbpparse.cpp` no longer defines its own `MICROFLO_NODE_LIMIT`/`MICROFLO_EDGE_LIMIT` (256/512) over the PUBLIC definitions the `MicroFlo` library propagates: with the library compiled at the native limits, the TU-sized `Network` allocation disagreed with library code indexing the larger node/edge arrays — an ABI mismatch. Engine limits now propagate from the library target exactly as for `test_fbpparse`.
* Documentation refresh: the README gained a hello world (graph + compile/run chain, Node-free) and states the platform tiers and the 0.6.x migration path (doc/modernization.md §5); the CI badge points at GitHub Actions; `doc/linux-getstarted.md` was rewritten from the removed npm/`microflo generate` workflow to the CMake + `fbpparse` + GraphLoader chain; `doc/bringup.md` no longer references the removed `microflo/arduino.hpp`, `HostCommunicator`/`SerialHostTransport`, progmem-baked graphs or Travis CI.

### Removed

* 8-bit targets (AVR8), ESP8266 and mbed support.
* The JavaScript/CoffeeScript host and the `microflo generate` code generator.
* SubGraph support. The FBP 2.0 runtime serves ephemeral fixture planes (`planes: "ephemeral"`) for device-level fbp-spec suites; subgraph planes, breakpoints, the schema layer and component source write/read answer `0x17 UNSUPPORTED`.

### Fixed

* CI: the CMake build created the `test_fbpparse` target twice (the `test_*` glob loop and the suite-specific declaration below it), failing configuration; the suite now opts out of the glob loop. Its source path was also relative to the wrong directory, and the engine limits (`MICROFLO_NODE_LIMIT`/`EDGE_LIMIT`/`MESSAGE_LIMIT`) that the parser graph needs were applied only to the test TU while the `MicroFlo` library kept the embedded defaults — they are now PUBLIC on the library target, mirroring `platformio.ini [env:native]`. The PlatformIO native runner had no equivalent of the CMake custom command embedding the parser graph, so `test_fbpparse` failed to link on `FBPPARSE_GRAPH_JSON`; a `pre:` extra script (`tools/pio_fbpparse.py`) now generates and links the same translation unit for test builds.

