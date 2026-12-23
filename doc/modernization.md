# MicroFlo 2.0: Modernization Specification and Plan

Status: draft, developed on the `modernize` branch. This document specifies the target state for MicroFlo 2.0 and the plan for getting there. It is the reference for the modernization pull request(s). Individual milestones may refine details, but deviations from decisions recorded here must be surfaced and agreed first.

Related documents:

- FBP Protocol 2.0 specification: `../noflo/packages/fbp-protocol/SPEC.md` (draft, tracked as work document #4 on the noflo rngit board)
- Volvelle platform component set: `../volvelle/docs/components.md` (normative for the shared component contract)
- Volvelle utility profile: `../volvelle/docs/utility.md`
- microReticulum: https://github.com/attermann/microReticulum (Apache-2.0)
- Dacar C++ implementation: `../dacar/cpp` (EUPL-1.2), https://github.com/bergie/dacar

## 1. Why

MicroFlo 0.6.x is a 2018-era system: a C++03 engine with a CoffeeScript/Node.js host implementing the Flowhub-era FBP protocol 1.x over serial/MQTT/WebSocket, graph definitions baked into firmware at build time by a code generator, components spread over four npm-distributed repositories, and a home-grown 10-byte command-stream protocol between host and device.

None of this matches how the target users build today. Volvelle needs a firmware-resident dataflow engine on the LilyGO T-Deck Max (ESP32-S3) that loads graphs as data at runtime, talks the decentralized FBP Protocol 2.0 over Reticulum with Dacar-governed capabilities, and passes the same fbp-spec conformance suites as the NoFlo variant, with no JavaScript anywhere on the device path. Standalone embedded users need a normal, dependency-managed PlatformIO library rather than a bespoke Makefile/Grunt pipeline.

## 2. Goals

1. Distribute MicroFlo as a normal PlatformIO library (with a CMake native build), primary target ESP32-S3, secondary the other 32-bit+ boards microReticulum and Dacar support.
2. Remove the JavaScript host entirely. Runtime introspection, live graph modification, and interactive programming happen over FBP Protocol 2.0 on Reticulum, implemented in C++ on top of microReticulum, with Dacar C++ supplying the capability plane.
3. Load graphs at runtime from FBP JSON files (volvelle bundles install without reflash). Retain a programmatic C++ graph-building API for standalone firmware.
4. Implement the volvelle platform component set's pure half, byte-compatible with the shared fbp-spec conformance suites.
5. Make the volvelle T-Deck Max firmware buildable on MicroFlo 2.0, as a fully working Volvelle platform per `../volvelle/docs/utility.md`. This is the success criterion.

## 3. Non-goals

- Backwards compatibility with the 0.6.x command-stream protocol, the FBP 1.x host, the `microflo generate` code generator, or the CoffeeScript tooling. All are removed.
- Support for 8-bit targets (AVR8), ESP8266, mbed-era boards. Cut. See §5.
- Uxn/Varvara firmware, the ROM-facing File device, launcher, and bundle installation: volvelle-repo work, outside the MicroFlo boundary. MicroFlo 2.0 defines the integration surface (adapters, boot contract, spool directory contract) they plug into.
- LXMF store-and-forward telemetry (FBP 2.0 §9), breakpoints, the schema layer, and component source write/read: FBP 2.0 features deliberately deferred past 2.0.0 (see §7.4). Ephemeral planes were originally deferred too, but are promoted into 2.0.0 scope (§7.7): they are the remote fbp-spec runner's fixture mechanism, so device-level conformance suites depend on them. Subgraph planes were also deferred at first and have since landed (§7.8). Subgraph support is reimplemented, so the deviation recorded at the M2 milestone no longer stands.

## 4. Target architecture

```
┌──────────────────────────────────────────────────────────────────┐
│ volvelle firmware (volvelle repo, EUPL-1.2)                      │
│  Varvara VM + File device │ hosted components (mailbox/…, rns/…,  │
│  rrcp/…, dacar/…, factotum/…, storage/…, clock/…) │ adapters      │
│  (FS, NVS/KV, radio, keystore) │ Dacar capability evaluation      │
├──────────────────────────────────────────────────────────────────┤
│ MicroFlo 2.0 (this repo, MIT)                                    │
│  engine core │ graph loader (FBP JSON) │ pure components         │
│  (flow/…, logic/…, math/…, msg/…, format/…, io/…)                │
│  FBP 2.0 runtime (announce, CRDT sync, registry, telemetry,      │
│  run control) over microReticulum │ CapabilityEvaluator interface │
├──────────────────────────────────────────────────────────────────┤
│ microReticulum (Apache-2.0) │ MsgPack │ Crypto │ ArduinoJson     │
└──────────────────────────────────────────────────────────────────┘
```

Clients (noflo-ui, `@noflo/fbp-client`, future FBP 2.0 IDEs) connect over Reticulum links, discover runtimes via `fbp.runtime` announces, and are governed by Dacar-evaluated capability masks.

## 5. Distribution and platform targets

- **Library layout**: one PlatformIO library, `microflo`, with `library.json` at the repo root declaring `platforms` (espressif32, nordicnrf52, rpipico, native) and `lib_deps` pins matching the Dacar C++ and microReticulum stack: microReticulum, hideakitai/MsgPack, ArduinoJson, and (transitively) attermann/Crypto and microStore. Dependency pins are kept in lockstep with `../dacar/cpp` so a firmware can use both libraries without revision conflicts.
- **Native build**: CMake ≥ 3.15, C++17, used for development, unit tests, the in-process fbp-spec runner, and interop tests. This replaces the old Makefile/Grunt pipeline and the JS simulator: the native build with a mock `IO` *is* the simulator.
- **Tier 1 (supported, CI-gated)**: ESP32-S3 (T-Deck Max first), native Linux/macOS.
- **Tier 2 (compile-green, best effort)**: other espressif32 boards, nRF52, RP2040. This is anything microReticulum supports with the same dependency stack.
- **Tier 3**: AVR8, ESP8266, mbed. These are dropped. The engine core keeps bounded, static allocation (no heap in the data path), but the C++17 baseline and the Str/Bytes value model make 8-bit targets unreasonable. README documents the migration path (stay on 0.6.x, or move to a 32-bit board).
- The npm packages (`microflo`, `microflo-core`, `microflo-arduino`, `microflo-contrib`) are eventually tombstoned: deprecated on npm pointing at the PlatformIO distribution. Publishing and deprecating are maintainer release actions (§12).

## 6. Core engine changes

### 6.1 Value model

The `Packet` type moves from the 0.6.x union (bool/byte/long/float/pointer/error) to five wire-safe payload types, a strict subset of the FBP Protocol 2.0 core datatype vocabulary (`bang`, `boolean`, `int`, `string`, `buffer`, see `fbp-protocol/schemas/catalog-std.json`), plus framing:

| Type | C++ representation | Notes |
| --- | --- | --- |
| Bang | tag only | stateless pulse |
| Bool | `bool` | |
| Int | `int32_t` | fixes the `long` parity bug (64-bit on Linux hosts). The former volvelle `Byte` type is dropped, and bounded numeric ports are Int with an explicit range in the port contract (FBP Protocol's `guard` vocabulary: `min`/`max`, for example 0..255), checked as ERR_BAD_INPUT |
| Str | fixed inline buffer, ≤ 255 bytes | static C++ slot, no allocation. The shared value-model contract caps Str at 255 B (uint8 length prefix). Individual components may declare tighter caps (msg/GetStr field values are capped at 64 B per the shared suite) |
| Bytes | fixed inline buffer, ≤ 512 bytes on the wire | components may hold up to 2048-byte slots at the mailbox boundary |
| Brackets | start/end tags | retained for stream framing. The volvelle component set does not use them |
| Error | standard error envelope | `[uint8 code, str source, str message]` as a Bytes packet, ≤ 96 bytes |

Float and pointer packets are removed from the public model. Buffer sizes are compile-time constants (`MICROFLO_MAX_STR_BYTES`, `MICROFLO_MAX_PACKET_BYTES`) so Tier 2 boards can trade down. A `Message` (packet + routing) is therefore ~530 bytes. At the volvelle limit of 128 queued messages the queue costs ≈ 68 KB, acceptable on ESP32-S3 (512 KB SRAM + PSRAM) and native.

### 6.2 Network limits and scheduling

- Limits match `../volvelle/docs/components.md` §1: `MICROFLO_MAX_NODES = 64`, `MICROFLO_MAX_EDGES = 128`, `MICROFLO_MAX_MESSAGES = 128` (all compile-time overridable).
- Connections move from per-component outport arrays to a bounded global edge table (this is what `MICROFLO_MAX_EDGES` requires, and it is also what FBP 2.0 telemetry needs for edge-identification).
- Scheduling stays the single cooperative `Network::runTick()` loop: drain the message queue, then deliver ticks. All I/O source components are poll-driven (a `poll` Bang inport fired by the main loop or a `clock/Tick`) per the volvelle set. No threads, no ISRs entering the engine.
- Subgraph support (graphs as components) is reimplemented after having been removed earlier in the 2.0 work: subgraph definitions register as components, the GraphLoader expands instances recursively with boundary re-targeting through exported ports (§7.8), and the FBP 2.0 subgraph-plane surface is served. The volvelle set still does not use subgraphs. The surface serves standalone users and nested-graph authoring.

### 6.3 Component model

- Component ids are strings in `group/Name` form (`flow/Gate`, `math/Add`), case-sensitive, matching the NoFlo variant exactly. Numeric component ids and the JSON-sidecar id allocation are gone.
- Port metadata (names, wire types, latch/trigger disposition, descriptions) is declared in C++ next to the component class via a small declaration macro/table, so there is a single source of truth in the header and no codegen step. The table drives both graph validation and the FBP 2.0 component registry.
- Latch/trigger semantics (volvelle §1): base classes provide latched-value storage for control ports. Trigger ports fire `process()`. Defaults are implemented in the component per the shared conventions (IIP targets a latch port at network start).
- Component registration is a static table compiled into the firmware: no dynamic loading, matching volvelle decision D7 ("fixed platform component set, no dynamic component loading").
- Saturating Int32 arithmetic is explicit in `math/*` per the shared conventions.

### 6.4 Graph definition

- **Primary**: the runtime loads FBP JSON graphs (nodes, edges, IIPs, exported ports as far as the engine supports them) from a file/byte source via ArduinoJson, validates against the compiled-in component registry, and builds the network at runtime. This is what volvelle bundles need. Graphs are data, installed without a reflash.
- **Standalone**: the programmatic C++ API (`Network::addNode/connect/sendMessageTo`, as in the current `examples/embedding.cpp`) remains for firmware that builds its graph in code.
- The 10-byte command stream, `commandformat.h`, the magic-string handshake, and `microflo generate` are all removed. There is no on-device command-stream parser left. The FBP 2.0 runtime is the only live-programming surface.
- The `.fbp` DSL is not parsed on-device. Authoring tooling for it lives in the host/IDE ecosystem (NoFlo toolchain), not in MicroFlo. (Supplemented by `graphs/fbpparse.fbp`, a .fbp→FBP-JSON parser implemented as a MicroFlo graph for the native host build, see the CHANGELOG. It is a host-side utility, not an on-device surface.)
- `.fbp` is now the preferred graph format: author graphs in `.fbp`, and treat FBP JSON as the build artifact the engine consumes. `.fbp` is the compact, human-editable surface (and the format MicroFlo's own graphs are written in). FBP JSON is what the GraphLoader, volvelle bundles and the FBP 2.0 protocol carry. In-repo graphs are stored as both (`graphs/fbpparse.fbp` + `graphs/fbpparse.fbp.json`, the latter generated by `tools/fbp2json.mjs` and committed so the graph loads without the Node.js toolchain).

## 7. FBP Protocol 2.0 runtime

A new C++ module (in-tree, `src/fbpruntime/`) implements the runtime side of the FBP Protocol 2.0 specification over microReticulum links. It is the replacement for the removed JavaScript host, in-process on the device. Version 2.0.0 implements a spec-conformant subset surface. Unknown opcodes and commands outside the surface are answered with `0x17` (`UNKNOWN_COMMAND` / `UNSUPPORTED`) per §1 of the protocol. Silence never carries semantics.

### 7.1 Value model declaration

`0x02 CMD_AUTH_RESPONSE`'s `runtime_metadata` declares `value_model` as the five-type volvelle profile (bang, bool, int, str, bytes, plus bracket framing), a declared subset of the FBP-Protocol core datatypes, with `float`, `number`, `object`, `array`, `color`, `date`, `function` explicitly unsupported. The exact profile name is pinned in the cross-document alignment work (§11). Payloads outside the declared model are rejected with `0x17`/`REASON.PAYLOAD_UNSUPPORTED`, never crash the runtime. This is the protocol's explicit constrained-runtime contract.

### 7.2 Transport and identity

- Announce under the `fbp.runtime` destination aspect with `app_data = msgpack([PROTOCOL_VERSION, destination_hash_raw16, node_name])`.
- One Reticulum instance per firmware, shared between the FBP runtime and application-level `rns/*` components (volvelle firmware wires both).
- Identity is transport-level: the runtime sends `0x02` immediately on `link_established` with a verified identity. `granted_mask` and `limitation_code` come from the `CapabilityEvaluator`. `advertised_mask` is the runtime's compiled-in surface.

### 7.3 Capability plane (Dacar boundary)

```cpp
class CapabilityEvaluator {
public:
    // Given a verified peer identity, produce the granted capability mask
    // and a limitation code. Synchronous, bounded, called on link establishment.
    virtual void evaluate(const Identity &peer,
                          uint8_t &grantedMask, uint8_t &limitationCode) = 0;
};
```

MicroFlo 2.0 ships a permissive default evaluator (full access, for development). The volvelle firmware supplies the Dacar-backed evaluator: link identities are mapped through Dacar grants to FBP 2.0 capability bits (GRAPH_READ…ADMIN). The identity→role→mask mapping is volvelle policy, defined in the volvelle docs. This is the license boundary: MIT MicroFlo contains no EUPL code and no Dacar dependency. It depends only on microReticulum (Apache-2.0).

### 7.4 v1 opcode surface

Implemented in 2.0.0:

| Block | Opcodes | Notes |
| --- | --- | --- |
| Handshake | `0x02` | auth response with masks, `runtime_metadata` (`planes: "ephemeral"`, `source: false`, value model) |
| CRDT graph sync | `0x10`, `0x11`, `0x12`, `0x14`, `0x15`, `0x16`, `0x17` | main plane + ephemeral fixture planes (§7.7) + subgraph planes (§7.8). `sg/` plane ids are runtime-minted and never materialized from client traffic. epoch id = SHA-256 of canonical graph state. Main-plane and subgraph baselines are served as a Reticulum Resource (graph JSON), and ephemeral baselines use the `"ephemeral"` sentinel |
| Component registry | `0x20`, `0x21`, `0x22`, `0x23`, `0x24` | two-step cache over the compiled-in registry. `sig_hash` = SHA-256 of the canonical signature JSON, computed at boot (SHA-256 via the Crypto dependency). `source: false` |
| Telemetry | `0x30`, `0x32` | pub/sub with runtime-chosen flush cadence. DATA/ERROR/LIFECYCLE events. Edge/connection/activation events additive later |
| Execution control | `0x40`, `0x48` | pause/resume/start/stop, status |
| Packet injection | `0x47` | send a packet into a running network's exported inport |

Deferred (answer `0x17 UNSUPPORTED`): client-minted `sg/`-prefixed plane ids (the namespace is runtime-reserved. Unknown ids answer `UNSUPPORTED`), live-editing ops addressed to a runtime-minted subgraph plane (`0x14`, because subgraph definitions are runtime-owned), packet injection into a subgraph plane's own exports (`0x47`, §12 of the protocol, because remote-subgraph packets are a planned follow-on. Parent-plane injection re-targets through instance boundaries), component write/read (`0x25`–`0x27`), schema layer (`0x28`–`0x2a`), breakpoints (`0x41`/`0x42`), process control/listing (`0x43`–`0x45`), HWM set (`0x46`), streams (`0x49`/`0x4a`), LXMF drops, tracefile. Ephemeral and subgraph planes are not in this list. They are served, see §7.7 and §7.8. The opcode registry is additive, so these land later without a version bump.

### 7.5 Graph mutation semantics

`0x14` ops (insert node/edge/IIP, tombstone) are applied as: stop network → mutate graph state → rebuild → start (returning to the pre-op run state). MicroFlo graphs are tiny; a full rebuild is simple, deterministic, and honest about live-edit limits. The runtime rejects ops it cannot serve structurally (unknown component id, over-limit node/edge counts, value-model violations in IIP data) with `0x17` and the standard reason codes. The op log and epoch model is the protocol's concern. MicroFlo keeps canonical graph state and derives epochs from it.

### 7.6 Messaging codec

All frames are flat positional MsgPack arrays. Frame encoding/decoding uses the engine's bounded MsgPack subset codec (`src/microflo/msgpack.hpp`, header-only, no heap, bounded recursion) rather than the hideakitai/MsgPack dependency originally named here, a deliberate deviation recorded per the doc's governance rule: the frames are flat positional arrays of value-model scalars, which the bounded codec serves without heap use on the data path, without coupling the engine core to the microReticulum dependency stack (§15), and with a decode API that fits the defensive rules above. hideakitai/MsgPack stays in the dependency set because microReticulum itself requires it (its Bytes/Link/Resource/Transport serialization). The two codecs coexist without overlap. MicroFlo's own code touches only the bounded one, and hideakitai only serves microReticulum internally. If that proves annoying in practice, the engine codec is a drop-in replaceable module.

### 7.7 Ephemeral planes (fbp-spec fixtures)

MicroFlo 2.0 advertises `planes: "ephemeral"` (FBP 2.0 §4) and serves client-minted ephemeral planes alongside the main graph. They are the remote fbp-spec runner's fixture mechanism, and the reason this surface is in 2.0.0 scope rather than deferred. Mechanics per FBP 2.0 §5: a client-minted plane id (never `sg/`-prefixed, because that namespace is reserved for the runtime-minted subgraph planes, §7.8) materializes a fresh graph model on the first `0x14` op addressed to it. `0x15` stops the plane's network and discards its state wholesale (fixture teardown, requires `LIFECYCLE_CTRL`, and removes the plane's subgraph descendants with it). `0x16` lists main + ephemera + the subgraph tree. Run control (`0x40`) with a plane id starts/stops an ephemeral plane's network. `0x47` injects case inputs into the plane's fixture inports. Expectations observe the plane's exported outports through the telemetry stream (`0x30`/`0x32` DATA events). A stale-epoch reply for an op-built plane carries the `"ephemeral"` sentinel resource hash (§5 `0x12`), so clients re-sync from their op log instead of fetching a baseline.

Implementation shape: an ephemeral plane is a second, independent Network built from the same compiled-in component registry, rebuilt on op like the main plane (§7.5). Concurrency is bounded by `MICROFLO_MAX_EPHEMERAL_PLANES` (compile-time, default 1. The fbp-spec runner holds one suite plane at a time, raise for other uses). Ephemeral planes live only in RAM: never persisted, dropped on restart.

### 7.8 Subgraph planes (graphs as components)

Subgraph support is reimplemented on the 2.0 engine. A subgraph is a graph definition wired as a component: definitions are authored in `.fbp` (§6.4, the preferred graph format) and register at boot (`GraphLoader::registerSubgraph`) from the compiled FBP JSON artifact, with the exported-port metadata parsed into the component registry, so the registry, graph validation and the catalog treat them like any other component. The catalog reports kind `subgraph` (§6). Wire types and latch/trigger dispositions derive from the wired child component ports.

Expansion happens at network build, in the GraphLoader and at every runtime rebuild: a subgraph node in a graph expands recursively into the same flat network (children of instance `inst1` of `subgraph/Math` are ordinary nodes, with one message queue, one tick loop, and no per-instance engines). Parent-graph ports touching the instance re-target through the instance's exported ports, so edges, IIPs, graph exports and `0x47` injection all flow through boundaries transparently. Budgets are compile-time: `MICROFLO_MAX_SUBGRAPHS` (definitions, default 8), `MICROFLO_MAX_SUBGRAPH_INSTANCES` per build (default 16), `MICROFLO_MAX_SUBGRAPH_DEPTH` (default 4. Definition cycles are cut by the depth limit and reported as load errors), plus the node/edge pools every expansion draws from.

Per FBP 2.0 §5, every live subgraph instance is a plane registered at build with a deterministic `sg/<parent>/<node_id>` id (`main` standing in for the nil parent), reconciled per rebuild so the tree follows the component's presence in the built graph: instances that appear in a graph mint their planes, and instances that disappear (or an ephemeral plane that is dropped) drop them. `0x16` lists the tree (kind `subgraph`, parent plane, instance node id, component name). `0x10` sync on a subgraph plane serves the definition's canonical model read-only. The baseline rides the regular Resource path. Ops and lifecycle commands addressed to a subgraph plane answer `0x17` (the definition is runtime-owned, lifecycle follows the parent, and drops are refused).

Telemetry uses effective-plane attribution (§7 flowtrace): a packet sent inside a subgraph instance is attributed to the instance's plane, and additionally to each ancestor plane whose model edge carries it across the instance boundary. The child's internal sends appear on the subgraph plane, and the parent-graph edge on the parent plane. Subgraph planes are views over the root plane's network (no second engine, no second message queue), so a plane budget (`MICROFLO_MAX_SUBGRAPH_PLANES`, default 8) bounds introspection, not execution: over-budget instances still run, without a plane surface.

## 8. Component set and conformance

### 8.1 Split

- **MicroFlo repo (MIT)**: the pure half of the volvelle set (`flow/*` (Gate, Switch, Demux, Merge, Split, Latch, Once, DropRepeat, Const, Pipe), `logic/*` (Not, And, Or, Xor), `math/*` (Compare, InRange, StrEqual, Add, Sub, Clamp, Count), `msg/*` (GetInt, GetStr, GetBool, GetBytes, SetField, PackList), `format/*` (Record, Table), plus microflo-specific embedded I/O components (`io/*`: DigitalRead/Write, AnalogRead, PwmWrite, Timer) retained from microflo-core for standalone use. Where old names overlap the volvelle set (Gate, Split…), the volvelle names, semantics, and port types win. `flow/Pipe` is a MicroFlo-only pass-through relay: the recparse/fbpparse compiler graphs lean on its one-hop pacing, which the NoFlo event loop provides for free (the former `flow/ToBang` Bang relay was dropped when Bang became inport-only).
- **Volvelle repo (EUPL)**: the hosted half (`mailbox/*`, `storage/*`, `clock/*`, `rns/*`, `rrcp/*`, `fbp/*`, `dacar/*`, `factotum/*`), implemented against injected adapters (filesystem, KV store, radio, keystore), mirroring how the NoFlo variant env-loads them. The future heavy codec set (`codec/*`, `xml/*`, `doc/*`, `text/*`, `image/*`, `data/*`) lands in whichever repo matches its half when that section is implemented.
- 0.6.x microflo-arduino/-contrib components (NeoPixel, MAX7219, SR04, Dallas…) are not ported in this effort. They can return as microflo extensions once the 2.0 component API is stable.

### 8.2 Conformance

The fbp-spec suites in `../volvelle/platform/web/noflo/spec/` are the shared conformance contract (volvelle components.md §10). MicroFlo 2.0 ships a native, in-process fbp-spec runner: it loads the same JSON suite files (YAML-subset form), instantiates components directly, posts inputs in port order with single-activation semantics, and evaluates the same expectation expressions (`equals`, `subset`, `[]`, `envelope` with code+source). The shared suites are copied into `test/fbpspec/suites/` as a pinned snapshot (volvelle rev 7703d09, 2026-12. Refresh the copy when the volvelle suites change, and point `FBP_FBPSPEC_SUITE_DIR` at a volvelle checkout to iterate against the live suites) so conformance runs in CI, where the volvelle checkout (an rns:// mesh remote) is not reachable. Device-level suites run over the protocol's ephemeral-plane mechanism (§7.7): one plane per suite, sequenced case inputs via `0x47`, expectations on telemetry DATA events, teardown via `0x15`. The runner-side driver is host-ecosystem tooling. MicroFlo's contribution is the served ephemeral-plane surface and the in-process suites that exercise it.

Status (2026-12): both paths green, both in CI, at the §7 frame carriage. Coverage: all 34 components have fbp-spec suites: the 29 shared volvelle suites through both runners, plus the five microflo-local io/* suites (116 cases total) exercising a deterministic TestIO (scripted pin levels, a recorded write log asserted via the `__io` expectation, and a `__wait` clock directive for io/Timer) in the in-process runner. The io suites are excluded from the device-level smoke. They address the TestIO fixture, not the wire surface. The runtime serves over-MDU replies (manifests, detail replies, plane listings) as `0x33 CMD_FRAME_REF` carriers over content-addressed, capability-gated Resources, telemetry flushes split into MDU-sized chunks chronologically (single oversized events ride the carriage), and the `noflo/upload` path receives over-MDU client payloads (`0x47` case inputs) content-addressed per link, single-use. The interop deps pin the reference packages at 2.0.0-alpha.16 (the carriage release). The runner-remote package is vendored as a tarball until it publishes. The in-process runner passes all 29 suites (102 cases) in the ctest job from the pinned snapshot. The device-level path is proven end-to-end by `test/interop/fbpspec_remote_test.mjs`, run in the interop CI job: the shared suites driven through the protocol-capable runner (`@noflo/fbp-spec-runner-remote`) over real RNS/UDP against the runtime process. 101/102 passed, with one documented wire-path limitation (msg/SetField's 600-byte value exceeds the 255-byte Str wire bound, so the value model correctly answers PAYLOAD_UNSUPPORTED even though the upload carriage delivers the bytes. The case exercises the component's limit check and is covered by the in-process runner until the suite is rewritten for the wire). The smoke carries a small semantics-adapter implementing the volvelle dialect alignment (the deprecated array-input/sequence-equals deviations the current suites rely on, per the volvelle runner's documented deviations pending suite rewrite). The runner-remote package is unpublished upstream and is vendored as a tarball under `test/interop/vendor/`. Switch to the npm dependency when it publishes.

## 9. Testing and CI

- **Unit tests**: Unity (same framework as Dacar C++ and microReticulum), driven from CMake on native, and `pio test` on espressif32 where feasible. The 2.0 API receives the substance of the current `test/*.cpp` host suites (network, packet, pointers, errors).
- **Conformance**: the in-process fbp-spec runner over the shared volvelle suites (§8.2), plus microflo's own suites for `io/*` components.
- **Interop**: a test job runs the native MicroFlo FBP 2.0 runtime against the JS reference clients (`@noflo/fbp-protocol` codecs, `@noflo/runtime-client`, `@noflo/fbp-client`) over a local Reticulum transport, covering announce discovery, handshake, registry sync, graph ops, run control, and packet injection. This is the guard against wire-format drift between the C++ runtime and the (still draft) protocol implementation. Status (2026-12): green over real RNS/UDP against `@reticulum/node`: announce discovery, link establishment, the 0x02 handshake gated on LINKIDENTIFY, the chunked registry manifest, graph sync with the baseline served over RNS request/response + Resource, run control, and unknown-opcode rejection all pass (`test/interop/interop_rns_test.mjs`, its own CI job). One upstream microReticulum fix rides along as a FetchContent patch (`patches/apply-microreticulum-patch.sh`, PR branch `fix/pkcs7-standard-padding`, drop when it lands): standard PKCS7 padding bytes. The pin moved to `7aae4e6` for the resource-watchdog deadlock fix (#103: a watchdog retry send inside the Transport jobs section spins on `_jobs_running` and hangs the cooperative loop, the CI interop failure mode) and link proof validation (#99). The link RESPONSE envelope needed no library change. The mR callback contract (the callback returns the msgpack encoding of the response value, byte-identical to Python RNS's packb([request_id, response])) is correct as-is. The baseline request handler bin-wraps its raw bytes to meet it. The RNS transport chunks oversized frames as msgpack `[chunk_index, chunk_count, bytes]` envelopes (a transport-level convention the reference protocol does not yet define. The SPEC has no fragmentation mechanism, and the fbp-spec smoke reassembles them at the link boundary). When the protocol gains a fragmentation mechanism, MicroFlo migrates the chunking to it. The full analysis and the proposed noflo-side fixes (interface hwMtu exposure for link MTU negotiation, client-side detail batching, the spec-level oversized-frame decision) are written up for the noflo implementer in `doc/noflo-oversized-frames.md`.
- **CI**: GitHub Actions. CMake native build + Unity + fbp-spec + interop on Linux. `pio run` for ESP32-S3 (Tier 1) and compile-only for Tier 2 boards. CI configuration changes are made explicitly with maintainer approval (this plan is that approval). The workflow is kept as close as practical to microReticulum's and Dacar's CI so the three projects read alike.

## 10. Repository restructure

Target layout:

```
microflo/
  library.json          PlatformIO manifest (deps pinned to the Dacar/microReticulum stack)
  platformio.ini        board environments + test environments
  CMakeLists.txt        native build, tests, interop
  src/
    microflo/           engine core (Packet, Network, component base, graph loader)
    components/         pure components (flow/, logic/, math/, msg/, format/, io/)
    fbpruntime/         FBP 2.0 runtime over microReticulum + CapabilityEvaluator
  examples/             blink, embedding-API, graph-from-file, fbp-announce
  test/                 Unity suites, fbp-spec runner, interop harness
  doc/                  this plan. README/bringup rewrites happen per milestone
  LICENSE               MIT (unchanged)
```

Removed: `lib/*.coffee` (the JS host: runtime, protocol, serial, mqtt, simulator, generate), `microflo.js`/`microflo.coffee`, `Gruntfile.coffee`, `Makefile`/`Makefile.mbed`, `fbp-config.json`, `microflo/arduino*.hpp`, `mbed*`, `linux_mqtt*`, `esp_main.hpp`, `commandformat*`, `components/null.json`, `tools/`, `thirdparty/`, and the CoffeeScript test suites (superseded by §9). `git mv`/`git rm` so history stays traceable.

## 11. Cross-document alignment

Three documents must not drift. The alignment lands as one coordinated change set early (see M0):

1. FBP 2.0 SPEC §8's example MicroFlo value model (`bang, boolean, int, float, buffer, bracket`) is updated to the actual five-type volvelle profile (`bang, bool, int, str, bytes` + brackets), and the profile's declared `value_model` name is pinned in all three places. Change goes through the noflo rngit board's FBP protocol work document, since that document owns the spec.
2. The volvelle component set drops its `Byte` wire type: ports previously typed Byte are `Int` with an explicit 0..N range in the port contract (FBP Protocol `guard` vocabulary), which makes every volvelle wire type a native FBP-Protocol datatype. This lands as a `docs/components.md` (and `docs/utility.md`) edit in the volvelle repo, together with the NoFlo variant's port descriptions. The NoFlo implementations already fold Byte to `int`, so no behavioral change is involved.
3. `../volvelle/docs/components.md` remains normative for component semantics. MicroFlo implementation notes (Str/Bytes slot sizes, edge table, rebuild-on-op) that are device-specific details are recorded here, not by editing the volvelle spec.
4. Capability-mask ↔ Dacar mapping and the `io/*` component conventions are recorded in the volvelle docs by the firmware work, with pointers from here.

## 12. Versioning, release, maintenance

- Target version: **2.0.0**. The modernization lands as a pull request against master and is not merged imminently. The plan assumes review and landing are separate decisions.
- CHANGES.md is reformatted to keep-a-changelog CHANGELOG.md, with an Unreleased → 2.0.0 entry describing the breaking changes (protocol removal, value model, component ids, distribution) and the M4 runtime work.
- npm tombstoning (deprecating `microflo`, `microflo-core`, `microflo-arduino`, `microflo-contrib` with a pointer to PlatformIO) and PlatformIO registry publishing are maintainer release actions, performed manually when 2.0.0 is judged ready. They are not part of the implementation milestones.
- Open maintenance question (recorded for the maintainer, outside this plan's scope): who maintains MicroFlo going forward, and at what cadence. The dependency policy (follow microReticulum/Dacar pins, minimal direct deps: microReticulum, MsgPack, ArduinoJson) is chosen partly to minimize that burden.

## 13. Milestones

Each milestone is a coherent, reviewable slice. Verification is part of the definition of done.

**M0: Spec alignment.** The volvelle repo drops the `Byte` wire type (done: `docs/components.md`, `docs/utility.md`, and the NoFlo port descriptions now type those ports as Int with explicit ranges). FBP 2.0 SPEC §8's value-model example updated to the five-type volvelle profile (via the noflo protocol work document). Profile name pinned. Done when all three documents state the same value model.

**M1: Repo skeleton, host removal.** New layout per §10, library.json/platformio.ini/CMakeLists, Unity scaffolding, old files removed. CI green on native (engine smoke tests with the legacy core still in place) and ESP32-S3 compile. Done when `pio run` + CMake tests pass and the repo contains no CoffeeScript.

**M2: Engine 2.0.** Value model (§6.1) with int32 fix, bounded edge table, limits 64/128/128, string-id component registry with in-header metadata tables, latch/trigger base classes, command-stream and SubGraph removal, runtime FBP JSON graph loader, C++ embedding API example. Unity suites for Packet/Network/loader. Done when the ported C++ tests plus new suites pass natively and blink-class graphs run on ESP32-S3 from both an embedded build and a loaded JSON file.

**M3: Pure component set.** flow/logic/math/msg/format per the volvelle tables, io/* components. Shared volvelle fbp-spec suites run green through the native runner. Done when every pure suite passes unmodified against the MicroFlo components.

**M4: FBP 2.0 runtime.** Announce + handshake + capability evaluation interface (§7.3), registry two-step cache, CRDT sync + ops with rebuild semantics for the main plane and ephemeral fixture planes (§7.7), run control, `0x47`, telemetry subset. Interop tests run against `@noflo/fbp-client`. Done when the interop suite passes from both a native runtime and an ESP32-S3 build, device-level fbp-spec suites run over ephemeral planes against the native runtime, and the volvelle demo spool graph is inspectable/editable from a JS client over Reticulum.

**M5: Volvelle bring-up (volvelle repo, EUPL).** Firmware skeleton wiring MicroFlo + microReticulum + Dacar + the hosted component set with adapters. Per-bundle `graphs/device.json` boot. Spool ping/pong parity with the PWA. Then storage, clock, format, blobs, RRCP sync, the full platform per volvelle docs. Done when the T-Deck Max runs volvelle bundles as specced (§14).

## 14. Success criteria

The modernization is successful when the volvelle T-Deck Max firmware is a fully working Volvelle platform per `../volvelle/docs/utility.md`:

- Bundles (ROM + graphs) install and run without a reflash. Per-app/device graphs load into MicroFlo at runtime and behave identically to the NoFlo variant (same component ids, port types, and shared fbp-spec suites passing on both).
- The spool round trip (mailbox drain → reply), durable KV storage, clock, formatting, and blob handling work on-device as on the PWA.
- Reticulum networking (announce, paths, links, packets, resources), RRCP sync with a companion node, Dacar-gated access, and Factotum operations work on-device through MicroFlo graphs.
- The device is introspectable and live-programmable from FBP 2.0 clients (noflo-ui / fbp-client) over the mesh, within its declared capability surface, including device-level fbp-spec suites that run as ephemeral-plane fixtures.

## 15. Risks and open questions

- **Protocol draft churn**: FBP Protocol 2.0 is a draft. Wire details may move before freeze. Mitigation: the interop suite pins behavior against the reference implementation, and the runtime isolates codecs per opcode so changes are local.
- **Dependency churn**: microReticulum moves fast (Dacar pins a specific commit). Mitigation: pin as Dacar does, and re-pin deliberately. Keep the engine core free of these dependencies so a microReticulum bump never touches the engine.
- **Memory budget on Tier 2**: 128 × ~530 B messages plus component state is ESP32-S3-class. Tier 2 boards compile with reduced limits. Mitigation: sizes stay compile-time constants. CI compiles a reduced-limit variant. Ephemeral planes (§7.7) add a second concurrent graph and message queue. They are bounded by `MICROFLO_MAX_EPHEMERAL_PLANES` (default 1) so the budget stays flat.
- **Value-model naming and profile registry**: the declared `value_model` name must be coordinated (M0) so clients can rely on it.
- **Subgraph reimplementation**: landed after the M2 removal deviation (§7.8). The volvelle set does not exercise it, so device-level validation rides the engine suites and the runtime tests only.
- **Single-library packaging**: FBP runtime lives in-tree behind a build guard rather than as a second PlatformIO library, so plain embedded users still pull microReticulum as a dependency. If that proves annoying in practice, a separate `MicroFloFbpRuntime` package is a packaging-only change.
- **Maintenance model** (§12): unresolved. It blocks the merge/landing decision, not the implementation.
