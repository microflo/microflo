Getting started on ESP32-S3
============================

MicroFlo runs on ESP32-S3 boards through PlatformIO, with the Arduino framework as the build framework. The engine and the component library are a PlatformIO library. Your firmware project consumes the library, provides the I/O backend, and registers its components. This document gets a minimal firmware onto a board. See `doc/modernization.md` §5 for the platform tiers.

Supported boards
-----------------

* ESP32-S3 boards. The CI compile check uses `esp32-s3-devkitc-1`. The LilyGO T-Deck Max is the Tier 1 reference board (its firmware lives in the volvelle project).
* Other espressif32 boards are Tier 2: they compile, with best-effort support. The Nordic nRF52840 DK also compiles in CI.

Prerequisites
--------------

1. Python 3, with the PlatformIO CLI (`pip install -U platformio`)
2. `git`
3. An ESP32-S3 board and a USB data cable

Check the build
----------------

    git clone https://github.com/microflo/microflo.git
    cd microflo
    pio run -e esp32s3

This command compiles the engine, the component library, the FBP 2.0 runtime, and the test suites for ESP32-S3. It is the same compile check that CI runs.

Create a firmware project
--------------------------

MicroFlo ships as a library, not as a complete firmware. A firmware project is a PlatformIO project with MicroFlo in `lib_deps`:

    [env:esp32s3]
    platform = espressif32
    board = esp32-s3-devkitc-1
    framework = arduino
    lib_deps = https://github.com/microflo/microflo.git

Write the firmware
-------------------

The firmware does five things:

1. Provides an I/O backend: a class that implements the `IO` interface from `src/microflo/io.hpp`. Firmware projects conventionally name it `arduino_io.hpp` (see `examples/embedding.cpp`).
2. Registers its components: the stock library (`src/components/`) and any custom components.
3. Provides the graph: bundled FBP JSON loaded through the GraphLoader, or a graph built in code with the C++ API.
4. Starts the network.
5. Calls `runTick()` on the network once per `loop()` iteration.

`examples/embedding.cpp` shows the C++ API path, with a complete native `main()`. `doc/bringup.md` describes each step in detail.

Build, flash, and monitor
--------------------------

    pio run -e esp32s3 -t upload
    pio device monitor -e esp32s3

Set your upload port in `platformio.ini` if PlatformIO does not detect it.

Live programming
-----------------

The FBP Protocol 2.0 runtime runs in the firmware (`src/fbpruntime/`). Clients discover it through microReticulum announces, and speak the protocol over RNS links or plain UDP. See `doc/how-it-works.md` for the protocol surface, and `doc/modernization.md` §7 for the design.

Iterate on the desktop
------------------------

The native build runs the same engine and components on your computer. Use it for fast graph iteration before you flash. See the [Linux getting started guide](./linux-getstarted.md).
