Getting started on (Embedded) Linux
====================================

MicroFlo runs natively on desktop Linux, and on embedded Linux boards like the
Raspberry Pi (sysfs-based GPIO backend, see `src/microflo/linux.hpp`).

Supported boards
-----------------

* Desktop Linux (Arch, Ubuntu, ...)
* Raspberry Pi
* add-your-board-here

Prerequisites
-----------------

1. A C++ toolchain: g++ or clang with C++17 support
2. CMake 3.15 or later
3. GNU make (or another CMake backend)

Building MicroFlo
------------------

    git clone https://github.com/microflo/microflo.git
    cd microflo
    cmake -B build
    cmake --build build

This builds the engine + component library (`build/libMicroFlo.a`), the
native test suites, the `fbpparse` .fbp compiler and the `hello` example.

Compiling and running a graph
------------------------------

Graphs are authored in the .fbp DSL and compiled to FBP JSON documents that
the engine loads at runtime. The hello world (see the README) walks through
the full chain, with no Node.js involved:

    ./build/fbpparse graphs/fbpparse.fbp.json examples/hello/hello.fbp > examples/hello/hello.fbp.json
    ./build/hello examples/hello/hello.fbp.json
    # prints: Hello, World!

`examples/blink.fbp` is the GPIO equivalent: a timer pulses, a toggle flips
state, and a digital pin follows. Wire it to real pins on your board via the
sysfs GPIO backend and run it as a firmware binary.

Live programming
-----------------

The FBP Protocol 2.0 runtime runs in-process on the device
(`src/fbpruntime/`). A native runtime process for interop testing exists
under `test/interop/`; on embedded Linux boards the same runtime speaks
over microReticulum links or plain UDP. See `doc/how-it-works.md` for the
protocol surface and `doc/modernization.md` §7 for the design.

Open code, make changes, GOTO "Compiling and running a graph".
