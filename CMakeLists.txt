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
# Dacar C++ / microReticulum stack. ArduinoJson is used by the FBP JSON
# graph loader; the microReticulum stack arrives with the FBP 2.0 runtime (M4).
include(FetchContent)

FetchContent_Declare(arduinojson
    GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
    GIT_TAG        v7.4.2
)
FetchContent_MakeAvailable(arduinojson)

# -----------------------------------------------------------------------------
# MicroFlo library
# -----------------------------------------------------------------------------
file(GLOB_RECURSE MICROFLO_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.c)

add_library(MicroFlo ${MICROFLO_SOURCES})

target_include_directories(MicroFlo PUBLIC
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/src/microflo"
)

target_link_libraries(MicroFlo PUBLIC ArduinoJson)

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
