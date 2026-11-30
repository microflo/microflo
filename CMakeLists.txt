cmake_minimum_required(VERSION 3.15)
project(MicroFlo LANGUAGES C CXX VERSION 2.0.0)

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

target_link_libraries(MicroFlo PUBLIC ArduinoJson MicroFloCrypto)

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
