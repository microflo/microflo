Understanding how MicroFlo is built
======================================

It may seem like magic, but in reality it is unicorns. All the way down.

Build & graph loading
---------------------

The MicroFlo engine + a set of components (all standard C++17) are compiled into a binary,
using a normal compiler toolchain: CMake for the native build, PlatformIO for embedded boards.

Graphs are data. The engine loads a graph from an FBP JSON document at runtime via the GraphLoader,
which validates it against the compiled-in component registry (component ids, port names and wire types)
and builds the network. This is what makes live programming and installable bundles possible:
a graph can be installed or changed without a reflash.

Graphs can also be built programatically with the C++ API (`Network::addNode`/`connect`/`sendMessageTo`),
for standalone firmware that builds its graph in code. See `examples/embedding.cpp`.

For authoring, the .fbp DSL is the human-facing surface. For example,
`examples/blink.fbp` blinks an LED on any board with one GPIO:

    timer(io/Timer) out -> in toggle(logic/Toggle)
    toggle out -> in led(io/DigitalWrite)
    500 -> interval timer()
    13 -> pin led()

It is converted to FBP JSON by host tooling before the engine sees it.
`tools/fbp2json.mjs` does that using the reference @noflo/fbp parser,
and `build/fbpparse` does it with the .fbp parser that is itself implemented as a MicroFlo graph
(`graphs/fbpparse.fbp`). The engine itself never parses .fbp — it only consumes FBP JSON.
See `doc/modernization.md` §6.4 for the graph-definition design.

The minimal end-to-end example is the README hello world (`examples/hello/`):
`build/fbpparse` compiles `hello.fbp`, and `examples/hello/hello.cpp` loads
the FBP JSON at runtime through the GraphLoader and runs the network to quiescence.

Packet
-------

Message sent between nodes in a graph are encapsulated into `Packet`s.
It is a simple implementation of an "any-type" (type-erasure).

Packets can contain

* *primitive data*: bang, bool, int32, string (UTF-8, 255 bytes max) or bytes (length-delimited)
* *brackets*: start/end framing packets used to group primitive data
* an *error envelope*: a bytes packet carrying error code, source and message
* special non-data packets (tick) used to delegate execution time — these are engine-internal and never appear on the wire

Component API
-------------

The nodes in a MicroFlo graph are instances of `Component`.
Components declare their ports and implement their behavior against a small base class set
in `src/microflo/component.hpp`. The main convenience is `TriggeredComponent<IN_PORTS>`,
which implements the latch/trigger contract: latch inports store control values,
trigger inports fire the action.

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

Components are registered into the compiled-in registry with a factory lambda:

        ok &= registry.add(&PipeMeta, []() -> Component * { return new Pipe(); });

A latch inport stores its latest packet in the component (`latched(port)`/`hasLatched(port)` to read it).
When a value arrives on a latch inport, `onLatched()` runs — override it to re-evaluate
emissions from the updated state (as `logic/And` and `logic/Or` do).
Components needing tick/bracket handling override `process()` instead of `onTrigger()`.

Apart from adhering to this interface, components can essentially do what they want.
However, well behaved components should follow these guidelines:

* Be *inert* when constructed: do not execute anything (besides member initialization) until `process()` is called
* Do not access or store state outside of what is receives on input ports
I/O should preferrably be done using the `IO` abstraction provided by MicroFlo.
* Do not block the `process()` call for long amounts of time:
Long-running tasks should be split up across multiple invocations or done asyncronously if possible.
* Stay within the component contract: sending on invalid ports or with malformed payloads
produces error envelopes, and bounded internal storage must report overflow the same way
rather than dropping data silently.

Component metadata
--------------------

The component metadata, like ports, of a Component is declared in C++ right next to the class,
as `PortMeta`/`ComponentMeta` tables (see the example above). This is the single source of truth:
there is no codegen step and no separate description file to keep in sync.

The metadata drives everything: the GraphLoader validates graphs against it (unknown components,
unknown ports and wrong wire types are rejected), the FBP 2.0 component registry serves it to clients,
and `Network::inPortIndex()`/`outPortIndex()` resolve port names at load time.
Component ids are case-sensitive strings (`group/Name`), so the human-readable names are what
travel on the wire and in graph files — there are no numeric ids to map back.

I/O abstraction
-----------------

Components have access to an instance of an `IO` class, which abstracts away common hardware *I/O pheripherals*.
This includes GPIO (analog, digital), serial, timers, etc

This allows common component implementations to be used on most platforms,
and can act as as a testing surface for automated tests.

Components can of course opt to do their own I/O if desired.

Network execution
------------------

The scheduling semantics of MicroFlo are simple, deterministic and dataflow-shaped.
Each tick drains one message-queue buffer and then broadcasts a tick packet to all nodes:

    for each iteration of the main loop
        for each message queued since the previous tick
            deliver message to target through process()
        broadcast a tick packet to every node

The queue is double-buffered per tick: messages emitted during a tick are delivered in the next one,
so long chains of nodes progress deterministically, one hop per tick.

It is expected that scheduling will grow more sophisticated over time:

* Per-connection limitations on number of packets
* Asyncronous input events/interrupts
* Time-deterministic execution of an entire flow (for real-time use)
* (possibly) Ensuring fair division of processing time between components


Host<->device communication
------------------------

In MicroFlo 2.0 there is no separate host half: the FBP Protocol 2.0 runtime is implemented in C++
(`src/fbpruntime/`) and runs in-process on the device itself, speaking over microReticulum links.

The runtime:

* Announces itself under the `fbp.runtime` destination so clients can discover it on the mesh
* Negotiates a handshake and evaluates a capability mask (via Dacar) that scopes what a given link may do
* Syncs graph state as CRDT operations, serving the baseline graph as a Reticulum Resource
* Serves ephemeral fixture planes for remote fbp-spec conformance runs
* Streams telemetry (packets on exported outports, errors) to subscribed clients
* Accepts packet injection and run control (start/stop) on the served planes

Transports are implemented as small adapters (`RnsTransport`, `UdpTransport` in `src/fbpruntime/`),
so the same protocol surface runs over the mesh or plain IP.

The protocol details live in `doc/modernization.md` §7 and the FBP Protocol 2.0 specification.
Interop against the reference JS clients (`@noflo/fbp-protocol`, `@noflo/fbp-client`) is tested
in CI over real RNS/UDP.

Interactive programming with FBP 2.0 clients
---------------------------------------------

Because the device speaks FBP Protocol 2.0 directly, standard clients — `noflo-ui`,
`@noflo/fbp-client`, or any conformant IDE — can discover the runtime over the mesh,
inspect the running graph, reprogram it, and observe the packets flowing on exported ports.
There is no bridge process or translated protocol in between.

Simulator and testing
--------------------------

The native build with a mock `IO` *is* the simulator: the same engine and components run on the host,
with scripted pin levels and a recorded I/O log standing in for hardware.

Automated testing comes in three layers, all running in CI:

* Unity unit suites (`test/test_*`) covering the engine, the components and the loaders one C++ class at a time
* The in-process fbp-spec runner (`test/test_fbpspec`), which executes the shared FBP conformance suites
  against the components with single-activation semantics
* Interop tests (`test/interop/`) that drive the real FBP 2.0 runtime process over RNS/UDP
  with the reference JS clients, and run device-level fbp-spec suites through the protocol's
  ephemeral-plane mechanism
