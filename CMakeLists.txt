cmake_minimum_required(VERSION 3.15)
# Version carrier bumped in lockstep by scripts/release.sh alongside
# library.json and version.hpp. project(VERSION) accepts numeric components
# only, so pre-release identifiers cannot ride it: the numeric part is
# derived for the project() declaration and the full semver stays compiled
# into the FBP runtime handshake through version.hpp.
set(MICROFLO_VERSION_SEMVER "2.0.0-alpha.1")
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" MICROFLO_VERSION_NUMERIC "${MICROFLO_VERSION_SEMVER}")
project(MicroFlo LANGUAGES C CXX VERSION ${MICROFLO_VERSION_NUMERIC})

# -----------------------------------------------------------------------------
# Defaults
# -----------------------------------------------------------------------------
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# GCC 15 (Ubuntu 26.04 CI) dropped the transitive <cstdint> includes the
# pinned microReticulum relies on (its Memory.h compiles without a stdint
# include under clang). Force-include the header into C++ compilations only,
# the same workaround the PlatformIO env applies (and Dacar's) — see
# platformio.ini [env] build_flags.
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -include cstdint")

# -----------------------------------------------------------------------------
# Options
# -----------------------------------------------------------------------------
option(MICROFLO_BUILD_TESTS "Build Unity test suites under test/" ON)

# Dependency pins (doc/modernization.md §5): kept in lockstep with the
# Dacar C++ / microReticulum stack. ArduinoJson serves the FBP JSON graph
# loader; Crypto serves the runtime's SHA-256 (epochs, sig hashes). The
# microReticulum stack arrives with the transport work.
include(FetchContent)

FetchContent_Declare(arduinojson
    GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
    GIT_TAG        v7.4.2
)
FetchContent_MakeAvailable(arduinojson)

# Same revision the PlatformIO pin resolves to (Crypto 0.4.0+sha.984dc89).
# The Crypto repo is an Arduino-style source library without its own CMake
# build; the runtime only needs the SHA-256 subset, compiled directly.
FetchContent_Declare(crypto
    GIT_REPOSITORY https://github.com/attermann/Crypto.git
    GIT_TAG        984dc891330986c302a86c4e312d4f5abcc28359
)
FetchContent_MakeAvailable(crypto)

add_library(MicroFloCrypto STATIC
    "${crypto_SOURCE_DIR}/Crypto.cpp"
    "${crypto_SOURCE_DIR}/Hash.cpp"
    "${crypto_SOURCE_DIR}/RNG.cpp"
    "${crypto_SOURCE_DIR}/SHA256.cpp"
)
target_include_directories(MicroFloCrypto PUBLIC "${crypto_SOURCE_DIR}")

# microReticulum: the FBP runtime's RNS transport (announces, links,
# resources) rides on it. Consumed via its own CMakeLists like Dacar does,
# with its own suites/examples/interop disabled; pins in lockstep with the
# PlatformIO manifest and ../dacar/cpp.
set(RNS_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(RNS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RNS_BUILD_INTEROP OFF CACHE BOOL "" FORCE)
set(RNS_USE_FS OFF CACHE BOOL "" FORCE)
set(RNS_PERSIST_PATHS OFF CACHE BOOL "" FORCE)
set(RNS_PERSIST_KNOWN_DESTINATIONS OFF CACHE BOOL "" FORCE)
set(RNS_PERSIST_HASHLIST OFF CACHE BOOL "" FORCE)
set(RNS_USE_PROVISIONING OFF CACHE BOOL "" FORCE)
set(RNS_ARDUINOJSON_SOURCE_DIR "${arduinojson_SOURCE_DIR}" CACHE PATH "" FORCE)
set(RNS_CRYPTO_SOURCE_DIR "${crypto_SOURCE_DIR}" CACHE PATH "" FORCE)
FetchContent_Declare(microreticulum
    GIT_REPOSITORY https://github.com/attermann/microReticulum.git
    GIT_TAG        7aae4e69d2dba270eb6188e7041d4b09fc7cbf19
    # Local interop fix: microReticulum's PKCS7::pad zero-fills the padding
    # instead of the standard pad-length bytes, which breaks decrypt on
    # reticulum-js/Python peers (doc/modernization.md §9 interop). Reported
    # upstream; drop the patch when the fix lands. The source dir must be
    # passed via FETCHCONTENT_BASE_DIR: the per-name variable is not defined
    # until after population, so it expands empty here and the script's
    # -f guard silently skipped the patch (the CI-only interop failure).
    PATCH_COMMAND  "${CMAKE_SOURCE_DIR}/patches/apply-microreticulum-patch.sh" "${FETCHCONTENT_BASE_DIR}/microreticulum-src"
)
FetchContent_MakeAvailable(microreticulum)
if(TARGET MicroFlo)
    target_link_libraries(MicroFlo PUBLIC MicroFloCrypto)
endif()

# -----------------------------------------------------------------------------
# MicroFlo library
# -----------------------------------------------------------------------------
file(GLOB_RECURSE MICROFLO_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.c)

add_library(MicroFlo ${MICROFLO_SOURCES})

target_include_directories(MicroFlo PUBLIC
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/src/microflo"
)

target_link_libraries(MicroFlo PUBLIC ArduinoJson MicroFloCrypto microReticulum)

# Host (native) engine limits — mirrors platformio.ini [env:native]: the
# .fbp parser graph (~165 nodes, ~390 edges; recparse2 ~730 nodes, ~1240 edges, per-tick bursts over 250)
# exceeds the embedded defaults. PUBLIC so every host target that links
# MicroFlo (tests, examples, interop) shares the same engine layout.
target_compile_definitions(MicroFlo PUBLIC
    MICROFLO_NODE_LIMIT=768
    MICROFLO_EDGE_LIMIT=1024
    MICROFLO_MESSAGE_LIMIT=8192)

target_compile_options(MicroFlo PRIVATE
    -Wall
    -Wno-missing-field-initializers
    -Wno-unused-parameter
)

# -----------------------------------------------------------------------------
# Tests
# -----------------------------------------------------------------------------
if(MICROFLO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()

# -----------------------------------------------------------------------------
# Examples (native build; embedded builds come from firmware projects)
# -----------------------------------------------------------------------------
option(MICROFLO_BUILD_EXAMPLES "Build the native examples" ON)

if(MICROFLO_BUILD_EXAMPLES AND MICROFLO_BUILD_TESTS)
    add_executable(example_embedding examples/embedding.cpp)
    target_link_libraries(example_embedding PRIVATE MicroFlo)
endif()

# .fbp → FBP JSON compiler driver: runs the self-hosted .fbp parser graph
# (graphs/fbpparse.fbp) on the native engine (doc/how-it-works.md). Engine
# limits propagate from the MicroFlo library's PUBLIC definitions — the TU
# and the library must agree on the engine layout (as test_fbpparse does).
add_executable(fbpparse tools/fbpparse.cpp)
target_link_libraries(fbpparse PRIVATE MicroFlo)

# Hello world (README): graph-loaded firmware. Reads an FBP JSON graph at
# runtime through the GraphLoader and runs it to quiescence.
add_executable(hello examples/hello/hello.cpp)
target_link_libraries(hello PRIVATE MicroFlo)

# Smoke test for the documented Node-free chain:
# .fbp --(self-hosted fbpparse)--> FBP JSON --(GraphLoader)--> running network
if(MICROFLO_BUILD_TESTS)
    add_test(NAME hello_chain
        COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello/smoketest.sh
                $<TARGET_FILE:fbpparse> $<TARGET_FILE:hello>)
endif()

# FBP 2.0 runtime process for native interop testing (§9): a second process
# drives the wire over UDP loopback, mirroring Dacar's interop pattern.
if(MICROFLO_BUILD_TESTS)
    add_executable(fbp_runtime_process test/interop/runtime_process.cpp)
    target_link_libraries(fbp_runtime_process PRIVATE MicroFlo)
    add_executable(test_fbpinterop test/interop/interop_udp_test.cpp)
    target_link_libraries(test_fbpinterop PRIVATE MicroFlo)
    target_compile_definitions(test_fbpinterop PRIVATE
        MICROFLO_RUNTIME_BINARY="$<TARGET_FILE:fbp_runtime_process>")
    add_test(NAME test_fbpinterop COMMAND test_fbpinterop)
endif()
