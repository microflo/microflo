# Changelog

## [Unreleased]

### Added

* Subgraph support, reimplemented on the 2.0 engine, graphs as components. Subgraph definitions register at boot with their FBP JSON (`GraphLoader::registerSubgraph`), authored in `.fbp` (now the recorded preferred graph format) and registered from the compiled FBP JSON artifact, and the exported-port metadata (names, wire types, latch/trigger dispositions derived from the wired child component ports) is parsed into the component registry, so graph validation and the FBP 2.0 component catalog treat a subgraph like any other component, with the catalog reporting kind `subgraph`. The GraphLoader expands subgraph nodes recursively into the same flat network (bounded by `MICROFLO_MAX_SUBGRAPHS`/`MICROFLO_MAX_SUBGRAPH_INSTANCES`/`MICROFLO_MAX_SUBGRAPH_DEPTH`, and definition cycles are reported as load errors), re-targeting parent-graph edges, IIPs, exports and packet injection through the instance's exported ports, with no second message queue or tick loop per instance. The FBP 2.0 runtime serves the subgraph-plane surface per protocol §5: one runtime-minted `sg/<parent>/<node_id>` plane per live instance, reconciled at every rebuild so the tree follows the component's presence in the graph (instances that appear mint planes, and instances that disappear, or a dropped ephemeral plane, remove them). `0x16` lists the tree. `0x10` sync serves the definition's canonical model read-only over the regular baseline Resource path. Ops and lifecycle commands addressed to a subgraph plane answer `0x17` (definitions are runtime-owned, lifecycle follows the parent, and drops are refused). Telemetry uses effective-plane attribution: a packet sent inside an instance is attributed to the instance's plane, and additionally to each ancestor plane whose model edge carries it across the boundary. Engine- and protocol-level unit tests cover registration, expansion (including nesting), plane-tree reconciliation, command guards, listing, sync, boundary injection and attribution.
* `cmake`: the version carrier moves to a `MICROFLO_VERSION_SEMVER` `set()` line so pre-release ids (for example `2.0.0-alpha.1`) configure again. `project(VERSION)` only accepts numeric components, and the release tooling bumps the carrier in lockstep with library.json and version.hpp (`scripts/release.sh` readers/bumpers updated, and the fixture smoketest covers the new shape).

### Changed

* Documentation: the Arduino getting-started doc is replaced by an ESP32-S3 guide (`doc/esp32-getstarted.md`, PlatformIO library workflow: `pio run -e esp32s3`, firmware project with MicroFlo in `lib_deps`, IO backend + entry-point checklist). The README and `doc/bringup.md` drop the Arduino-board pointers (the Arduino framework remains the ESP32 build framework), and the documentation set was brought to the project style guide, with stale claims corrected (references to the removed `graphs/recparse.fbp` marked historical, recparse2/fbpparse graph sizes in build comments updated to the measured counts, the oversized-frames stopgap section marked superseded). A second pass brings the code comments across the engine, runtime, components, tools and tests to the same rules, and unwraps the hard-wrapped prose in the handoff and design records.
* `Network::addNode(componentId)` on a registered subgraph answers `ErrorInvalidArgument` (subgraphs have no runtime instance, expansion is the graph loader's job) instead of the misleading `ErrorUnknownComponent`.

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

## [0.6.4] - 2018-02-25

### Added

* Support multiple `--prepend-file` for `microflo generate`. Can be useful to separate config from secrets, or common config from device-specific.

## [0.6.3] - 2018-02-24

### Added

* `microflo runtime` can connect to device via MQTT instead of USB/serial, useful in Internet-of-Things scenarios.  Pass option `--serial mqtt://mqtt.example.net/prefix/mything/microflo/`
* `linux-mqtt` target supports MQTT host transport. Run with `MSGFLO_BROKER=mqtt://mqtt.example.net ./thing prefix/mything`

### Fixed

* Fixed invalid exported port declarations if using `--enable-maps` and having multiple exported ports

## [0.6.2] - 2018-01-05

### Added

* `--prepend-file FILE` option for `microflo generate`, includes contents of FILE in generated output. Useful for configuration data, like Arduino library includes, defines for MicroFlo settings etc.

## [0.6.0] - 2017-12-31

There is now basic support for components coming from multiple sources, including libraries. Components provided by MicroFlo project are now split into 3:

* microflo-core: Generally useful, non-platform-specific components
* microflo-arduino: Ardunio-specific components
* microflo-contrib: Everything else
* ./components: Application-specific components
### Changed

* Filenames output by `microflo generate graph.fbp OUTPUT` has changed. All output files now have the prefix `OUTPUT`, for instance `OUTPUT.graph.h` or `OUTPUT.component.ports.h`. Uses of `microflo runtime --componentmap ` should now be `OUTPUT.component.map.json`. Build system that only use the main.cpp/ino file should not need to change. Code embedding MicroFlo and including the intermediate outputs *must change*, see `examples/embedding.cpp` for details.
* "Setup" packets are no longer sent on network start. All components must wait for a regular packet/IIP before sending outputs.
* Default baudrate is now `115200` instead of `9600`. Code that relies on the old default should specify `--baudrate` and/or define `MICROFLO_ARDUINO_BAUDRATE` accordingly.
* The `--library ` option for `microflo generate` has been replaced with `--components`, which specify directories/files to search for components. Users must update to the new method. Also provided are `--ignore-component` and `--ignore-component-file`, to exclude components. All these options can be specified multiple times. Default is to automatically include components under `./components`.

### Removed

* Removed `microflo main`, `microflo component`, `microflo graph` subcommands from the CLI. These were experimental possible replacements for `generate`, that did not quite work out. Instead `microflo generate` has been improved, for instance via the `--mainfile` option. 
* Removed `microflo upload` subcommand from the CLI. Should instead use `microflo runtime` and
* Removed `MsgSetup` and `Packet::isSetup()`

### Fixed

* Fixed initial graph not loading on AVR-based Arduinos when using `--target arduino` instead of `--target arduino:avr`
* Network no longer stops executing when Flowhub goes from live mode to edit/project mode.
* microflo-core 0.6.0: Components no longer resets state on network:start (thanks to removal of Setup messages). Affected components included `Timer`,`DigitalWrite`, `AnalogWrite` etc

Internal changes

* `generate` output uses `#include` to gather together the different parts, instead of inlining
* The `Reset` FBCS message has been renamed to `ClearNodes`, and no longer affects network state. The response `NetworkReset` is now `NodesCleared`.

## [0.5.1] - 2017-12-30

### Fixed

* Fix `microflo runtime` crashing when sending/receiving 'bang' packets (`null`)
Was supposed to be released on 17.11.2017, but the NPM package was never published.

## [0.5.0] - 2017-11-08

### Changed

* Requires ES6 support, meaning Node.js 6+ or a modern browser. Older environments are not supported. 
* AVR: Remove dedicated backend. Users should either use Arduino, or ship their own backend.

Platform support

* Linux-MQTT: Send Msgflo discovery messages periodically

Internal changes

* Now uses CoffeeScript 2

## [0.4.4] - 2017-10-12

### Fixed

* Avoid exception and crash if on protocol errors

### Added

* microflo generate `--mainfile file.hpp`, allows chosing which file to include to the firmware entrypoint (`main()` or similar). Defaults value is based on the existing `--target ` option.
* microflo generate `--enable-maps` option, allows enabling arrays used with component/node/port/command name strings.

Platform support

* ESP8266: Experimental support for MQTT/Msgflo, by automatically exposing exported in/outports of the graph

## [0.4.2] - 2017-08-02

### Fixed

* Fix exception after removing node/edge

Platform support

* ESP32: Avoid using unimplemented `analogWrite` in Arduino backend on ESP32 devices

## [0.4.1] - 2017-07-24

### Fixed

* Support `--wait-connect 3` option for `microflo runtime`, needed devices like Arduino Uno that reset upon serial connection.

Internal changes

* Bumped most NPM dependencies to latest version

## [0.4.0] - 2017-07-11

Documentation

* New Arduino tutorial available at [microflo-example-arduino](https://github.com/microflo/microflo-example-arduino#microflo-example-arduino)
* Updated README and CHANGES to reflect progress in 2015-2016

Platform support

* ESP8266: Dedicated backend removed in favor of the Arduino, with the [ESP8266 Arduino core](https://github.com/esp8266/Arduino)

## [0.3.55] - 2017-06-02

### Removed

* No longer include Arduino libraries under `thirdparty/`. These are not used, since the components have moved out to `microflo-core`. Users of such components are now responsible for including the libraries themselves.
* `microflo flash`. Never worked well, and uploading/flashing device is out-of-scope. Instead users should use the upload tools included with their platform (Arduino etc).
* No longer produces Arduino library .zip. Instead users should install microflo via NPM, and use `microflo generate` to create the Arduino sketch to open/upload.

## [0.3.54] - 2017-06-01

### Fixed

* `microflo runtime`: No longer hangs if engine does not reply on serialport, instead times out and exits.
* `microflo runtime`: Fix live url missing host/port defaults

### Removed

* component.json file for component.io package manager. Instead use `microflo` package from `NPM`, which supports both browser and Node.js.

## [0.3.53] - 2017-05-16

### Added

* `microflo runtime` outputs a Flowhub live URL for opening IDE
* Opt-in support in `microflo runtime` for signalling aliveness to Flowhub registry. Specify a runtime id using `--id UUID` (or `MICROFLO_RUNTIME_ID` envvar), and enable using `--ping-interval SECONDS`.

### Removed

* `microflo register`. Instead Flowhub IDE will do registration when opening live URL, or one can use the `flowhub-registry-register` CLI tool from [flowhub-registry](http://github.com/flowhub/flowhub-registry).

## [0.3.52] - 2017-05-07

Platform support

* Arduino: Baudrate used is configurable via `MICROFLO_ARDUINO_BAUDRATE`
* Tiva/Stellaris: Dedicated backend removed in favor of using Arduino, with Tiva core from Energia project
* Arduino: Implement `TimerMicros()`, used by `core/PseudoPWM`

## [0.3.50] - 2017-05-10

### Added

* Added a `Error` Packet type, with a set of pre-defined errors: `ComponentBug`, `UnsupportedType`, `UnsupportedValue`,`InvalidInput`, `OperationFailed`, `OperationTimeout` and `Other`. Used to signal errors in components, and for error handling components.

### Fixed

* Fix crash if attempting to remove non-existing node
* Fix exception when used with NoFlo `RemoteSubgraph` due to unsupported `connect` event

## [0.3.48] - 2017-03-17

### Added

* Added a `Pointer` Packet type, a tagged boxed pointer. Used when embedding MicroFlo and wishing to pass non-trivial datastructures through graph. Not copyable, so packet lifetime must be (carefully!) handled by the embedding code. Not serialize/deserializable either.

Platform support

* MQTT: Support de/serializing `float` and `byte` packets
* Linux: Serial transport working, creates a device which `microflo runtime --serial` can connect to

Testing

* Added C++ unit test setup for engine, and new packet types
* Tests now run against the native Linux backend (with serial) instead of microflo-emscripten
* Tests now have their own components under `test/components` instead of depending on microflo-core

## [0.3.47] - 2017-03-17

### Fixed

* Fixed edge data subscriptions. Would crash with newer Flowhub version which started sending these messages again.

## [0.3.45] - 2017-03-16

### Added

* Live programming now default. Changes in Flowhub applies immediately, no need to hit start/stop to activate the new graph.
* `microflo generate` can output `.ino` sketch which can be opened and uploaded using the standard Arduino IDE.

Internal changes

* Removed separate `componentlib` build, was unused.
* `microflo generate` outputs absolute file paths for includes, makes resolving them work regardless of build setup.

## [0.3.44] - 2017-01-16

### Added

* *Opt-in* support for live programming, graph changes applied automatically when made

Internal changes

* Protocol commands now stored in a dispatch object
* Support start/stop command separately from network reset
* Support removing/deleting individual nodes

Platform support

* Linux

## [0.3.42] - 2017-01-09

### Fixed

* Fix wrong format in MsgFlo discovery message. Now compatible with `msgflo 0.7+`

Internal changes

* Use Arduino IDE 1.8+ with official `arduino-builder` instead of third-party `ino` tool
* Reworked protocol handling to map FBP/FBCS messages more 1-1. Needed for future live programming support.

## [0.3.39] - 2016-12-18

### Added

* More shorthand syntax in `.fbp` DSL, see [fbp 1.4 changelog](https://github.com/flowbased/fbp/blob/master/CHANGES.md#fbp-140---released-17062016)

Internal changes

* Updated to `serialport 4.x.x`

## [0.3.38] - 2016-06-10

Platform support:

* Emscripten/browser support moved to [microflo-emscripten](https://github.com/microflo/microflo-emscripten)

## [0.3.36] - 2016-04-19

Testing

* Added tests for roundtripping data to microcontroller and back (using fbp-spec)
* Run Msgflo testa against MQTT Linux support

## [0.3.34] - 2016-04-19

Platform support

* MQTT on Linux supports send/receive on exported ports

## [0.3.32] - 2016-04-17

### Added

* Support define `MICROFLO_MESSAGE_LIMIT` for specifying max number of messages.
* Added `MessageQueue` API, allows to customize how messages are stored.

### Fixed

* Fix exporting of outports which are not connected to an inport. Previously needed to workaround by sending to a `Forward`.

Platform support

* Initial Linux backend for MQTT with [Msgflo](http://msgflo.org) discovery protocol.

## [0.3.29] - 2015-05-12

*Experimental* support for ESP8266, using a custom backend.

## [0.3.21] - 2015-03-03

All host-side code converted to CoffeeScript.

## [0.3.18] - 2015-01-04

Initial support for Texas Instruments Stellaris/Tiva

## [0.3.14] - 2014-12-16

Project moved to [MicroFlo Github organization](https://github.com/microflo)

## [0.3.3] - 2014-10-12

Serial support has now been integrated in Flowhub Chrome app, starting with version 0.1.12. [Download](https://chrome.google.com/webstore/detail/flowhub/aacpjichompfhafnciggfpfdpfododlk)
The simulator and automated tests are now using Emscripten to compile to JavaScript instead of the node.js C++ addon, and can run also in web browser.
Several program size optimations have been made, which lets MicroFlo fit in devices with 16kB memory. One can now specify which component set to include using `make build LIBRARY=arduino-minimal`.
A new `PureFunctionComponent2` component base-class simplifies implementation of components which are pure functions with 2 arguments.

## [0.3.2] - 2014-07-05

Removed MicroFlo Chrome app in favor of integrated MicroFlo serial support in NoFlo UI. A release of NoFlo UI is bundled with this release.

## [0.3.1] - 2014-06-30

TODO: document

## [0.3.0] - 2014-05-08

**"Node in a Node, to infinity"**

The IDE used is now the officially supported app.flowhub.io, and there is basic support for several non-Arduino platforms. A Chrome app can act as the communications adapter between IDE and runtime on device, making running node.js in the terminal no longer neccesary.
### Added

* One can now introspect data flowing along edges in NoFlo UI
* Upload output is now shown in NoFlo UI
* _Experimental_ Atmel AVR8 backend, without any Arduino dependencies. Tested on AT90USB1287 w/ AT90USBKEY
* Basic mbed backed, tested on mbed LPC 1768
* Basic Tiva/Stellaris backed, tested on Tiva-C TM4C123G
* _Experimental_ Embedded Linux backend, using standard sysfs GPIO interface.
* Makefile now has additional variables for overriding: ARDUINO, SERIALPORT
* Host/simulator API has been extended to also cover HostCommunication/commandstream
* Programs can be automatically tested when running in simulator, driven from JavaScript/CoffeeScript
Added components:
* LedMatrixMax, LedChainWS, LedChainNeoPixel, PseudoPwmWrite, NumberEquals, BooleanAnd

## [0.2.1] - 2013-12-21

Installing on Mac OSX and Windows no longer requires a C++ compiler, as node-serialport binaries for those platforms are included.
### Added

* Documentation extended to cover persisting graphs on device, and creating custom components.
* Message and node capacity is now configurable at compiletime, to adapt to different devices Example: -DMICROFLO_NODE_LIMIT=10 -DMICROFLO_MESSAGE_LIMIT=10 reduces SRAM usage to ~350 bytes
Added components:
* ReadCapacitivePin

## [0.2.0] - 2013-11-27

**"The start of something visual"**

Visually programmmable. When using NoFlo UI, one can create MicroFlo graphs visually and upload to an Arduino while running.

### Added

* Releases now contains both an pre-made Arduino library and a customized NoFlo UI IDE.
* Added support for running on Mac OSX and Windows, in addition to GNU/Linux.
* Added a tutorial documenting how to get started with MicroFlo on Arduino devices.
* Added commandline options for configuring debug levels, serial port and WebSocket port
In addition many improvements were made to host<->microcontroller communication and runtime scalability. Basic Node.JS bindings were added to be able to run MicroFlo programs and tests also in the host (temporarily disabled for release).
Added components:
* AnalogRead, MonitorPin, PwmWrite, MapLinear, Split, Gate, Route, BooleanOr
Modified components:
* ToggleBoolean (added reset port), Timer (added reset port)
Removed components:
* ToString (being replaced by graph introspection/debug tools)
Known issues:
* [Upload command fails on Windows](https://github.com/jonnor/microflo/issues/14)
* [No good way to communicate with host on devices with only one serial](https://github.com/jonnor/microflo/issues/15)

## [0.1.0] - 2013-09-22

**"The Fridge"**

Minimally useful. Can write a .fbp program implementing the thermostat and cooler control for a fridge, without any hardcoding or hacks. [Link](http://www.jonnor.com/2013/09/microflo-0-1-0-and-an-arduino-powered-fridge)

### Added

* Added IIP support in .fbp for configuring pins, timer intervals etc.
Added components:
* DigitalRead, InvertBoolean, ReadDallasTemperature, HysteresisLatch, BreakBeforeMake, ArduinoUno, ToString, Delimit

## [0.0.2] - 2013-09-09

**"A blink, an echo"**

Proof-of-concept working on an Arduino Uno. Can write .fbp program which echos back communication on the serial port, or blinks an LED at a hardcoded interval and pin.
Added components:
* SerialIn, SerialOut, DigitalWrite, Timer, Forward
