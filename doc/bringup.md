MicroFlo: board/microcontroller bringup
=================================

MicroFlo is portable and can run bare-metal on microcontroller families from multiple vendors, and on standard desktop operating systems. This document describes the process of porting MicroFlo to a new device. If you have issues, [file one](../README.md#contact).

Minimally useful support for a new board needs three things:

* An I/O backend
* A firmware entry point
* A default program graph

You can also add:

* Device-specific components
* A transport adapter for the FBP 2.0 runtime (see `RnsTransport`/`UdpTransport`)

Future work can add UI components for the interactive simulator.

Supported
----------------

* [Embedded Linux](./linux-getstarted.md), including desktop Linux and Raspberry Pi
* ESP32-S3 (Tier 1) and Nordic nRF52840 (Tier 2) through PlatformIO, with compile checks in CI
* The native host build doubles as the simulator: the same engine and components run on the desktop with a mock `IO` backend (see `doc/how-it-works.md`)

MicroFlo 2.0 dropped the 0.6.x-era targets (AVR8, ESP8266, mbed) and the Emscripten web browser build. See `doc/modernization.md` §5 for the platform tiers.

Planned devices
----------------
See the [platform wishlist](https://github.com/jonnor/microflo/issues/24). Add your wishes and plans there.

Getting started
---------------
Before you port MicroFlo, build it, install it, and run it on one of the existing platforms. The hello world in the README runs the whole graph chain natively. `examples/embedding.cpp` shows the C++ API path. The [ESP32-S3 getting started guide](./esp32-getstarted.md) covers the PlatformIO library setup.

Read the platform implementations that come with MicroFlo (`src/microflo/linux.hpp`, and the `IO` base class in `src/microflo/io.hpp`).

Program graph
---------------
Graphs are data in MicroFlo 2.0: the engine loads an FBP JSON graph at runtime through the GraphLoader, and the GraphLoader validates it against the compiled-in component registry. Author the graph in the .fbp DSL and convert it to FBP JSON with `tools/fbp2json.mjs` (or with the self-hosted parser, `build/fbpparse`, which is itself a MicroFlo graph). See `doc/modernization.md` §6.4. `examples/blink.fbp` runs on any board with one GPIO (the engine tick polls the io/Timer, so you need no poll loop). Firmware that builds its graph in code can use the programmatic C++ API (`Network::addNode`/`connect`) instead, as in `examples/embedding.cpp`.

I/O backend
------------
The I/O backend is the main platform abstraction layer in MicroFlo. It gives access to common peripherals.

Add a file `$PLATFORM.hpp` with an implementation of the *IO* base class. See `src/microflo/linux.hpp` for a host-side example. On embedded boards, the IO backend ships with the firmware project (see `examples/embedding.cpp` for the wiring).

Start with digital write, timer, and digital read. Add the more advanced I/O functions later. Add serial support early: the FBP 2.0 runtime can then communicate with clients over a serial transport.

You can define the numeric pin identifiers in the `IO` interface in any way that you like. Map them to the natural pin numbers of your platform.

Firmware entry point
---------------
The firmware entry point is the function that sets up and runs MicroFlo: `main()` (native), or `setup()` and `loop()` (Arduino framework on ESP32). It must:

* Set up the IO backend, a Network, and a FixedMessageQueue
* Register the components that the firmware provides (stock library and custom ones)
* Load the program: FBP JSON through the GraphLoader (`examples/hello/hello.cpp`), or built in code with the C++ API (`examples/embedding.cpp`)
* Call runTick() on the network once per iteration of the main loop
* Optionally: run the FBP 2.0 runtime (`src/fbpruntime/`) alongside the network for live programming over the mesh or IP

Tips
----

TODO: document

Upstream a port
---------------
We encourage you to send your port upstream. The main criterion for inclusion, besides usefulness: CI ([GitHub Actions](https://github.com/microflo/microflo/actions)) must build the firmware automatically. This gives all supported hardware a basic level of testing. The toolchain license must permit redistribution and automatic installation.

File a [pull request](https://github.com/microflo/microflo/pulls).
