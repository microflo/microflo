#ifndef MICROFLO_VERSION_HPP
#define MICROFLO_VERSION_HPP

// MicroFlo release version, the committed source of truth. The FBP 2.0
// runtime announces it in the AUTH_RESPONSE handshake (src/fbpruntime/Runtime.cpp).
// Bumped in lockstep with library.json and CMakeLists.txt by `make release`
// (scripts/release.sh). Both build systems (CMake and PlatformIO) compile
// this header, so neither needs a generated file or a second literal.

#define MICROFLO_VERSION "2.0.0-alpha.1"

#endif
