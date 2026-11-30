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

# Dependency pins (microReticulum, MsgPack, ArduinoJson, ...) arrive with the
# FBP 2.0 runtime (doc/modernization.md M4); they will be fetched here in
# lockstep with ../dacar/cpp, mirroring its FetchContent setup. The engine
# core itself is dependency-free.

# -----------------------------------------------------------------------------
# MicroFlo library
# -----------------------------------------------------------------------------
file(GLOB_RECURSE MICROFLO_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.c)

add_library(MicroFlo ${MICROFLO_SOURCES})

target_include_directories(MicroFlo PUBLIC
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/src/microflo"
)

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
