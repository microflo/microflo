MicroFlo: Live dataflow programming for microcontrollers
========================================================
[![CI](https://github.com/microflo/microflo/actions/workflows/ci.yml/badge.svg)](https://github.com/microflo/microflo/actions/workflows/ci.yml)

MicroFlo is a dataflow runtime for constrained devices. It runs standalone on the microcontroller. You can inspect it and reconfigure it at runtime, and it supports automated testing.

Three ways to program with MicroFlo:

* With a visual IDE: [Flowhub](https://flowhub.io), live over the FBP protocol
* In text: the [.fbp DSL](http://noflojs.org/documentation/fbp) or the [.json graph format](http://noflojs.org/documentation/json), as in the hello world below
* In code: the C++ embedding API (`examples/embedding.cpp`)

MicroFlo is portable. The engine core is C++17, bounded, and statically allocated, with no heap in the data path. It runs on ESP32-S3 and nRF52840 boards through PlatformIO (Arduino framework), and on desktop and embedded Linux through CMake with sysfs GPIO. Earlier releases ran on more devices, from Atmel AVR8 to ARM Cortex M boards, ESP8266, and Raspberry Pi. MicroFlo 2.0 dropped the 8-bit tiers (AVR8, ESP8266, mbed). If you target those boards, stay on MicroFlo 0.6.x, or move to a 32-bit board. See `doc/modernization.md` §5 for the platform tiers.

MicroFlo integrates with other data-driven programming tools. For example, [msgflo](https://msgflo.org) helps you build distributed Internet of Things (IoT) systems.

Hello world
-------------
A MicroFlo program is a `.fbp` graph source. The graph instantiates nodes from components and wires them by named ports. `'quoted'` initial packets feed data into the graph. This is `examples/hello/hello.fbp`, the hello world of this repository:

```
'Hello, World!' -> in say(example/Say)
```

The quoted literal is an initial packet (IIP). It targets a _latch_ inport, and the network delivers it at start. `example/Say` prints each string that it receives. The firmware itself defines and registers this component (`examples/hello/hello.cpp`), next to the stock pure component library (`src/components/`: flow routing, logic, math, text, MessagePack accessors, and embedded I/O). In MicroFlo, the firmware determines the component set of a program. The graph is data that the runtime loads.

You build and run this program with a few commands. All commands are POSIX (CMake and g++, no Node.js):

```
cmake -B build
cmake --build build --target fbpparse hello
./build/fbpparse graphs/fbpparse.fbp.json examples/hello/hello.fbp > examples/hello/hello.fbp.json
./build/hello examples/hello/hello.fbp.json          # prints: Hello, World!
```

The hello firmware loads the compiled graph at runtime through the GraphLoader. The GraphLoader validates the graph against the compiled-in component registry (component ids, port names, and wire types), builds the network, and runs it to quiescence. This runtime-load path makes live programming and installable bundles possible: the firmware can load a new graph without a reflash.

The compile chain
------------------

The compile chain uses plain C++ tooling:

1. **Author** the `.fbp` source. Use `#` for comments, `'quoted'` literals for initial packets, and `source outport -> target inport` for connections. `examples/blink.fbp` blinks an LED on any board with one GPIO.
2. **Compile** the source to an FBP JSON graph document with `build/fbpparse` (`tools/fbpparse.cpp`). The .fbp parser is itself a MicroFlo graph (`graphs/fbpparse.fbp`). The driver feeds the source through the parser graph and prints the FBP JSON that the graph emits. The engine never parses `.fbp`. It consumes only FBP JSON.
3. **Build** the firmware with CMake. The engine and the component library compile into a static library (`build/libMicroFlo.a`). Firmware targets link this library and register the components that they provide.
4. **Run** the firmware. It loads the graph JSON through the GraphLoader and drives the network to quiescence (`hello`), or serves it over the FBP protocol for live programming (`test/interop/runtime_process.cpp`).

To write a new program, follow this procedure. Write the `.fbp` file. Use components from the stock library, or define and register your own in the firmware. Compile with `fbpparse`. Load the graph in your firmware. For firmware that builds its graph in code, use the programmatic C++ API (`Network::addNode`/`connect`/`sendMessageTo`), as in `examples/embedding.cpp`.

Using
------
For a board-level quick start, follow the [ESP32-S3 getting started guide](./doc/esp32-getstarted.md). For desktop Linux, follow the [Linux getting started guide](./doc/linux-getstarted.md).

Support
---------
[![Flowhub logo](https://flowhub.io/assets/banner-github.png)](https://flowhub.io)

MicroFlo is a part of [Flowhub](https://flowhub.io), a platform for [IoT systems](https://flowhub.io/iot) and web services. Flowhub offers an [Integrated Development Environment](https://app.flowhub.io) and [consulting services](https://flowhub.io/consulting).

Status
-------
**Minimally useful**.

* Simple programs work
* Components cover standard I/O on supported boards
* Live programming works for most changes
* Automated testing has basic support

MicroFlo in production:

* The [fridge thermostat](http://www.jonnor.com/2013/09/microflo-0-1-0-and-an-arduino-powered-fridge/) by Jon Nordby has run without interruption since September 2013.
* The [Ingress table](http://bergie.iki.fi/blog/ingress-table/) at [c-base station](http://en.wikipedia.org/wiki/C-base), Berlin uses MicroFlo to control the lights. It received one major upgrade since March 2014.
* The lights on the CNC-milled Christmas tree at [Bitraf](http://bitraf.no), Oslo ran for 4 weeks during Christmas 2013.

Contact
----------
When you find an issue, [file a bug](https://github.com/microflo/microflo/issues). You can also [open a pull request](https://github.com/microflo/microflo/pulls).

Changelog
-----------
[Past milestones](./CHANGELOG.md)


## Extending
To port MicroFlo to a new board, read [how MicroFlo is built](./doc/how-it-works.md) and the [target bringup guide](./doc/bringup.md).


License
-------
MicroFlo is released under the [MIT license](./LICENSE).

The platform that MicroFlo runs on (for example Arduino, as a framework), and MicroFlo components, can use other licenses.
