Getting started on (embedded) Linux
====================================

MicroFlo runs on desktop Linux and on embedded Linux boards, for example the Raspberry Pi (sysfs GPIO backend, see `src/microflo/linux.hpp`).

Supported boards
-----------------

* Desktop Linux (for example Arch or Ubuntu)
* Raspberry Pi
* Other embedded Linux boards with sysfs GPIO (add your board here)

Prerequisites
-----------------

1. A C++ toolchain: g++ or clang with C++17 support
2. CMake 3.15 or later
3. GNU make (or another CMake generator)

Build MicroFlo
---------------

    git clone https://github.com/microflo/microflo.git
    cd microflo
    cmake -B build
    cmake --build build

This command builds the engine and the component library (`build/libMicroFlo.a`), the native test suites, the `fbpparse` .fbp compiler, and the `hello` example.

Compile and run a graph
------------------------

You author graphs in the .fbp DSL. You compile them to FBP JSON documents, and the engine loads them at runtime. The hello world in the README walks through the full chain, with no Node.js involved:

    ./build/fbpparse graphs/fbpparse.fbp.json examples/hello/hello.fbp > examples/hello/hello.fbp.json
    ./build/hello examples/hello/hello.fbp.json
    # prints: Hello, World!

`examples/blink.fbp` is the GPIO equivalent: a timer pulses, a toggle flips state, and a digital pin follows. Wire it to real pins on your board through the sysfs GPIO backend, and run it as a firmware binary.

Live programming
-----------------

The FBP Protocol 2.0 runtime runs on the device (`src/fbpruntime/`). A native runtime process for interop testing exists under `test/interop/`. On embedded Linux boards, the same runtime speaks over microReticulum links or plain UDP. See `doc/how-it-works.md` for the protocol surface, and `doc/modernization.md` §7 for the design.

To change the program, edit the source. Then repeat the steps in "Compile and run a graph".
