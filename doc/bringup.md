
MicroFlo: board/microcontroller bringup
=================================

MicroFlo is very portable and can run bare-metal on microcontroller
families from multiple vendors, as well as in standard desktop OSes and in a web browser.
This document describes the overall process of porting MicroFlo to run on a new device.
If you have any issues, [get in touch](../README.md#contact).

Minimally useful support for a new hardware requires adding
* An I/O backend
* Firmware entry point
* Default program graph

Optionally, you may want to add
* Device-specific components
* A transport adapter for the FBP 2.0 runtime (see RnsTransport/UdpTransport)

In the future, one may also include UI components for the interactive simulator.

Supported
----------------

* [Embedded Linux](./linux-getstarted.md), including desktop Linux and Raspberry Pi
* ESP32-S3 (Tier 1), Nordic nRF52840 (Tier 2) — PlatformIO compile checks in CI
* The native host build doubles as the simulator: the same engine and components
run on the desktop with a mock `IO` backend (see `doc/how-it-works.md`)

The 0.6.x-era targets (AVR8, ESP8266, mbed) and the Emscripten/web browser build were
dropped in the 2.0 modernization — see `doc/modernization.md` §5 for the platform tiers.

Planned devices
----------------
See [platform wishlist](https://github.com/jonnor/microflo/issues/24).
Feel free to share your wishes and plans there.


Getting started
---------------
Highly recommended: build, install and run MicroFlo on one of the existing
platforms before attempting a port. The hello world in the README runs the
whole graph chain natively; `examples/embedding.cpp` shows the C++ API path.

Have a look at the platform implementations that come included with MicroFlo
(`src/microflo/linux.hpp`, and the `IO` base class in `src/microflo/io.hpp`).

Program graph
-------------------
Graphs are data in MicroFlo 2.0: the engine loads an FBP JSON graph at
runtime via the GraphLoader, validated against the compiled-in component
registry. Author the graph in the .fbp DSL and convert it to FBP JSON with `tools/fbp2json.mjs` (or with the self-hosted parser, `build/fbpparse`, which is itself a MicroFlo graph) — see `doc/modernization.md` §6.4. `examples/blink.fbp` is a small example that runs on any board with one GPIO (the io/Timer is polled by the engine tick, so no poll loop is needed). Firmware that builds its graph in code can use the programmatic C++ API (`Network::addNode`/`connect`) instead, as in `examples/embedding.cpp`.

I/O backend
------------
The I/O backend is the main platform abstraction layer in MicroFlo, and gives
access to common pheripirals.

Add a file `$PLATFORM.hpp`, with an implementation of the *IO* base class.
See `src/microflo/linux.hpp` for a host-side example; on Arduino the IO backend
ships with the firmware project (see `examples/embedding.cpp` for the wiring).

Recommended: Start with digital write, timer and digital read before continuing
to more advanced I/O functions. Implementing serial support early is useful, because
it lets the FBP 2.0 runtime communicate with clients over a serial transport.

Note: the numeric identifiers used for pins in the IO interface can be defined any way
you like. On Arduino these map to the pin numbers used by the Arduino interface, or for
AVR pin 0 is PORTA.0, 1 is PORTA.1, 8 is PORTB.0 and so on.

Firmware entry point
---------------
The firmware entry point is the function which sets up and runs MicroFlo, typically by providing `main()` (native) or `setup()`/`loop()` (Arduino).
It should:

* Set up the IO backend, a Network and a FixedMessageQueue
* Register the components the firmware makes available (stock library and/or custom ones)
* Load the program: FBP JSON via the GraphLoader (`examples/hello/hello.cpp`), or built in code with the C++ API (`examples/embedding.cpp`)
* For each iteration of the main loop, call runTick() on the network
* Optionally: run the FBP 2.0 runtime (`src/fbpruntime/`) alongside the network for live programming over the mesh or IP

Tips & Tricks
-------------

TODO: document

Upstreaming
------------
Getting your port into mainline MicroFlo is highly encouraged.
The primary criteria for inclusion, besides being useful, is that the firmware can be automatically
built in [CI](https://github.com/microflo/microflo/actions) (GitHub Actions). This ensures that all
supported hardware has basic level of testing. This requires the toolchain to be freely redistributable
and automatically installable.

File a [pullrequest](https://github.com/microflo/microflo/pulls).

