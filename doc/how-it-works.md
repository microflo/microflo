Understanding how MicroFlo is built
======================================

This document describes how MicroFlo works: the build and graph loading flow, the packet model, the component API, network execution, the FBP protocol runtime, and the test layers. Read it before you write components or port MicroFlo to a new board.

Build and graph loading
-----------------------

The build compiles the MicroFlo engine and a set of components (all standard C++17) into a binary. The toolchain is CMake for the native build, and PlatformIO for embedded boards.

Graphs are data. The engine loads a graph from an FBP JSON document at runtime through the GraphLoader. The GraphLoader validates the graph against the compiled-in component registry (component ids, port names, and wire types) and builds the network. This runtime-load path makes live programming and installable bundles possible: the firmware can load a new graph without a reflash.

The firmware can also build the graph in code with the C++ API (`Network::addNode`/`connect`/`sendMessageTo`). See `examples/embedding.cpp`.

You author graphs in the .fbp DSL. It is the human-facing surface. For example, `examples/blink.fbp` blinks an LED on any board with one GPIO:

    timer(io/Timer) out -> in toggle(logic/Toggle)
    toggle out -> in led(io/DigitalWrite)
    500 -> interval timer()
    13 -> pin led()

Host tooling converts the .fbp source to FBP JSON before the engine sees it. `tools/fbp2json.mjs` uses the reference @noflo/fbp parser, and `build/fbpparse` uses the .fbp parser that is itself a MicroFlo graph (`graphs/fbpparse.fbp`). The engine never parses .fbp. It consumes only FBP JSON. See `doc/modernization.md` §6.4 for the graph-definition design.

The minimal end-to-end example is the README hello world (`examples/hello/`): `build/fbpparse` compiles `hello.fbp`, and `examples/hello/hello.cpp` loads the FBP JSON at runtime through the GraphLoader and runs the network to quiescence.

Packet
-------

The engine wraps each message between nodes in a `Packet`. `Packet` is a simple any-type container (type erasure).

A packet can contain:

* *primitive data*: bang, bool, int32, string (UTF-8, 255 bytes max), or bytes (length-delimited)
* *brackets*: start and end framing packets that group primitive data
* an *error envelope*: a bytes packet that carries an error code, a source, and a message
* special non-data packets (ticks) that delegate execution time: ticks are engine-internal and never appear on the wire

Component API
-------------

The nodes in a MicroFlo graph are instances of `Component`. Components declare their ports and implement their behavior against a small set of base classes in `src/microflo/component.hpp`. The main convenience is `TriggeredComponent<IN_PORTS>`, which implements the latch/trigger contract: latch inports store control values, and trigger inports fire the action.

        // flow/Pipe: forwards any arriving packet unchanged. Its outport
        // declares Any — the payload it emits is exactly the payload it
        // received. A Bang port type is only legal on inports: an outport
        // must declare the payload it emits.
        const PortMeta PipePorts[] = {
            { "in",  WireType::Any,  PortDisposition::Trigger },
            { "out", WireType::Any,  PortDisposition::Trigger },
        };
        const ComponentMeta PipeMeta = {
            "flow/Pipe", "Forwards any arriving packet unchanged",
            1, 1, PipePorts
        };
        class Pipe : public TriggeredComponent<1> {
        public:
            Pipe() : TriggeredComponent<1>(PipeMeta) {}
            virtual void onTrigger(Packet in, MicroFlo::PortId port) {
                send(in, outPortIndex("out"));
            }
        };

Components register into the compiled-in registry with a factory lambda:

        ok &= registry.add(&PipeMeta, []() -> Component * { return new Pipe(); });

A latch inport stores its latest packet in the component (`latched(port)` and `hasLatched(port)` read it). When a value arrives on a latch inport, `onLatched()` runs. Override `onLatched()` to emit again from the updated state, as `logic/And` and `logic/Or` do. Components that handle ticks or brackets override `process()` instead of `onTrigger()`.

Apart from this interface, the component code is unrestricted. However, components must follow these guidelines:

* Stay *inert* when constructed: do nothing (besides member initialization) until the network calls `process()`
* Do not access or store state outside what it receives on input ports. Use the `IO` abstraction for I/O where you can.
* Do not block the `process()` call for a long time. Split long tasks into many small steps of work.
* Stay within the component contract. A send on an invalid port, or with a malformed payload, produces an error envelope. Bounded internal storage must report overflow the same way, not drop data silently.

Component metadata
--------------------

A component declares its metadata (for example its ports) in C++ next to the class, as `PortMeta`/`ComponentMeta` tables (see the example above). These tables are the single source of truth. There is no codegen step and no separate description file to keep in sync.

The metadata drives everything. The GraphLoader validates graphs against it (unknown components, unknown ports, and wrong wire types are rejected). The FBP 2.0 component registry serves it to clients. `Network::inPortIndex()`/`outPortIndex()` resolve port names at load time. Component ids are case-sensitive strings (`group/Name`), so the human-readable names travel on the wire and in graph files. There are no numeric ids to map back.

I/O abstraction
-----------------

Components can access an instance of an `IO` class, which abstracts common hardware peripherals: GPIO (analog and digital), serial links, and timers.

One component implementation can then run on most platforms. The mock `IO` of the native build also acts as a testing surface for automated tests. A component can also do its own I/O directly.

Network execution
------------------

MicroFlo scheduling is simple, deterministic, and dataflow-shaped. Each tick drains one message-queue buffer and then broadcasts a tick packet to all nodes:

    for each iteration of the main loop
        for each message queued since the previous tick
            deliver message to target through process()
        broadcast a tick packet to every node

The queue is double-buffered per tick: the engine delivers the messages that nodes send during one tick in the next tick. Long chains of nodes therefore progress deterministically, one hop per tick.

The scheduling can grow over time:

* Limits on the packets per connection
* Asynchronous input from events and interrupts
* Time-deterministic execution of a whole flow (for real-time use)
* Fair division of processing time between components

Host<->device communication
------------------------

MicroFlo 2.0 has no separate host half. The FBP Protocol 2.0 runtime is C++ (`src/fbpruntime/`) and runs in the device process itself, over microReticulum links.

The runtime:

* Announces itself under the `fbp.runtime` destination, so clients can discover it on the mesh
* Negotiates a handshake and evaluates a capability mask (with Dacar) that scopes what a given link may do
* Syncs graph state as CRDT operations, and serves the baseline graph as a Reticulum Resource
* Serves ephemeral fixture planes for remote fbp-spec conformance runs
* Streams telemetry (packets on exported outports, errors) to subscribed clients
* Accepts packet injection and run control (start and stop) on the served planes

Small adapters implement the transports (`RnsTransport`, `UdpTransport` in `src/fbpruntime/`), so the same protocol surface runs over the mesh or plain IP.

The protocol details live in `doc/modernization.md` §7 and in the FBP Protocol 2.0 specification. CI tests interop against the reference JS clients (`@noflo/fbp-protocol`, `@noflo/fbp-client`) over real RNS/UDP.

Interactive programming with FBP 2.0 clients
---------------------------------------------

The device speaks FBP Protocol 2.0 directly. Standard clients (`noflo-ui`, `@noflo/fbp-client`, or any conformant IDE) can discover the runtime over the mesh, inspect the live graph, reprogram it, and observe the packets that flow on exported ports. There is no bridge process or translated protocol between them.

Simulator and testing
--------------------------

The native build with a mock `IO` is the simulator: the same engine and components run on the host, with scripted pin levels and a recorded I/O log instead of hardware.

Automated testing has three layers, and all run in CI:

* Unity unit suites (`test/test_*`) cover the engine, the components, and the loaders, one C++ class at a time
* The in-process fbp-spec runner (`test/test_fbpspec`) executes the shared FBP conformance suites against the components, with single-activation semantics
* Interop tests (`test/interop/`) drive the real FBP 2.0 runtime process over RNS/UDP with the reference JS clients, and run device-level fbp-spec suites through the ephemeral-plane mechanism of the protocol
