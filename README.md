MicroFlo: Live dataflow programming for microcontrollers
========================================================
[![CI](https://github.com/microflo/microflo/actions/workflows/ci.yml/badge.svg)](https://github.com/microflo/microflo/actions/workflows/ci.yml)

Unlike most other [dataflow](https://en.wikipedia.org/wiki/Dataflow_programming) runtimes for constrained devices,
MicroFlo runs _standalone_ on the microcontroller, can be introspected and reconfigured at runtime,
and has built-in support for automated testing.

One can program with MicroFlo either:

* Visually, using [Flowhub](https://flowhub.io), live over the FBP protocol
* Textually, using the declarative [.fbp DSL](http://noflojs.org/documentation/fbp)
or [.json definition](http://noflojs.org/documentation/json) — see the hello world below
* Programatically, by embedding it and building a graph using the C++ API (`examples/embedding.cpp`)

MicroFlo is very portable, written in C++17 with a bounded, statically allocated engine core (no heap in the data path).
It supports multiple platforms: ESP32-S3 and nRF52840 Arduino-framework boards (PlatformIO) and desktop/embedded Linux (CMake, sysfs GPIO).
It has historically been used on many different devices, from Atmel AVR8 to ARM Cortex M0/M1/M3/M4 devices (LPC mbed, TI Tiva/Stellaris), ESP8266 and Raspberry PI.
The 2.0 modernization dropped the 8-bit tiers (AVR8, ESP8266, mbed): if you target those, stay on MicroFlo 0.6.x or move to a 32-bit board — see `doc/modernization.md` §5 for the platform tiers.

MicroFlo is designed to integrate with other data-driven programming tools, including
[msgflo](https://msgflo.org) for easy building of distributed systems (IoT).

Hello world
-------------
A MicroFlo program is a `.fbp` graph source: nodes instantiated from components wired by named ports, with `'quoted'` initial packets feeding data in. This is `examples/hello/hello.fbp`, the repository's hello world:

```
'Hello, World!' -> in say(example/Say)
```

The quoted literal is an initial packet (IIP): it targets a _latch_ inport, and is delivered when the network starts. `example/Say` prints every string it receives — it is defined and registered by the firmware itself (`examples/hello/hello.cpp`), next to the stock pure component library (`src/components/`: flow routing, logic, math, text, MessagePack accessors and embedded I/O). In MicroFlo the component set of a program is whatever the firmware registers; the graph is data loaded at runtime.

Building and running it is a handful of commands, all POSIX (CMake, g++ — no Node.js):

```
cmake -B build
cmake --build build --target fbpparse hello
./build/fbpparse graphs/fbpparse.fbp.json examples/hello/hello.fbp > examples/hello/hello.fbp.json
./build/hello examples/hello/hello.fbp.json          # prints: Hello, World!
```

The hello firmware loads the compiled graph at runtime through the GraphLoader, which validates it against the compiled-in component registry (component ids, port names, wire types), builds the network and runs it to quiescence. This runtime-load path is what makes live programming and installable bundles possible: a graph can be installed or changed without a reflash.

From .fbp to a running firmware
---------------------------------

The compile chain is plain C++ tooling:

1. **Author** the `.fbp` source. Comments with `#`, initial packets with `'quoted'` literals, connections as `source outport -> target inport`. `examples/blink.fbp` is a multi-node example that blinks an LED on any board with one GPIO.
2. **Compile** it to an FBP JSON graph document with `build/fbpparse` (`tools/fbpparse.cpp`). The .fbp parser is itself implemented as a MicroFlo graph (`graphs/fbpparse.fbp`): the driver feeds the source through the parser graph and prints the FBP JSON the graph emits. The engine itself never parses `.fbp` — it only consumes FBP JSON.
3. **Build** the firmware with CMake: the engine and the component library compile into a static library (`build/libMicroFlo.a`), and firmware targets link it and register the components they make available.
4. **Run**: the firmware loads the graph JSON via the GraphLoader and drives the network to quiescence (`hello`), or serves it over the FBP protocol for live programming (`test/interop/runtime_process.cpp`).

Authoring a new program is therefore: write the `.fbp`, use components from the stock library (or define and register your own in the firmware), compile with `fbpparse`, and load it in your firmware. For firmware that builds its graph in code instead of loading one, use the programmatic C++ API (`Network::addNode`/`connect`/`sendMessageTo`), as in `examples/embedding.cpp`.

Using
-----------------
For visual programming your Arduino, follow the [microflo-example-arduino](https://github.com/microflo/microflo-example-arduino).

Support
---------
[![Flowhub logo](https://flowhub.io/assets/banner-github.png)](https://flowhub.io)

MicroFlo is a part of [Flowhub](https://flowhub.io), a platform for building robust [IoT systems](https://flowhub.io/iot) and web services.<br>
We offer an [Integrated Development Environment](https://app.flowhub.io) and [consulting services](https://flowhub.io/consulting).

Status
-------
**Minimally useful**.

* Works fine for simple programs
* Components exists for standard I/O on Arduino devices
* Live programming supported for most changes
* Basic support for automated testing

MicroFlo in the wild:

* [Jon's fridge thermostat](http://www.jonnor.com/2013/09/microflo-0-1-0-and-an-arduino-powered-fridge/)
has been running uninterrupted since September 2013.
* The [Ingress table](http://bergie.iki.fi/blog/ingress-table/) at [c-base station](http://en.wikipedia.org/wiki/C-base), Berlin uses MicroFlo
to control the lights. One major upgrade/bugfix since March 2014.
* The lights on the CNC-milled Christmas tree at [Bitraf](http://bitraf.no),
Oslo ran for 4 weeks during Christmas 2013.

Contact
----------
When you find issues: [file bugs](https://github.com/microflo/microflo/issues)
and/or submit [pull requests](https://github.com/microflo/microflo/pulls)!

Changelog
-----------
[Past milestones](./CHANGELOG.md)


## Extending
For porting MicroFlo to other microcontrollers, see [how-microflo-works](./doc/how-it-works.md) and [target bringup](./doc/bringup.md).


License
-------
MicroFlo is released under the [MIT license](./LICENSE).

Note that the platform MicroFlo runs on (like Arduino), and MicroFlo components may be under other licenses!
