# Unity-based test suites — mirrors Dacar's/microReticulum's test layout.

include(FetchContent)

if(MICROFLO_UNITY_SOURCE_DIR AND IS_DIRECTORY "${MICROFLO_UNITY_SOURCE_DIR}")
    message(STATUS "Using local Unity from ${MICROFLO_UNITY_SOURCE_DIR}")
    FetchContent_Declare(unity SOURCE_DIR "${MICROFLO_UNITY_SOURCE_DIR}")
else()
    FetchContent_Declare(unity
        GIT_REPOSITORY https://github.com/ThrowTheSwitch/Unity.git
        GIT_TAG        v2.6.0
    )
endif()
FetchContent_MakeAvailable(unity)

# Discover every test/test_* directory and build each as its own executable.
file(GLOB MICROFLO_TEST_DIRS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*")

foreach(test_dir IN LISTS MICROFLO_TEST_DIRS)
    set(abs_dir "${CMAKE_CURRENT_SOURCE_DIR}/${test_dir}")
    if(NOT IS_DIRECTORY "${abs_dir}")
        continue()
    endif()
    if(test_dir STREQUAL "test_fbpspec" OR test_dir STREQUAL "test_fbpparse")
        continue() # both are built separately below with suite-specific setup
    endif()

    file(GLOB suite_sources CONFIGURE_DEPENDS "${abs_dir}/*.cpp")
    if(NOT suite_sources)
        continue()
    endif()

    add_executable(${test_dir} ${suite_sources})
    target_link_libraries(${test_dir} PRIVATE MicroFlo unity)
    target_include_directories(${test_dir} PRIVATE "${abs_dir}")
    # Same define PIO sets for test builds; disables the library stub main.
    target_compile_definitions(${test_dir} PRIVATE PIO_UNIT_TESTING)

    add_test(NAME ${test_dir} COMMAND ${test_dir})
endforeach()

# The in-process fbp-spec runner (doc/modernization.md §8.2). Runs the
# shared volvelle suites from a sibling checkout when available; CTest
# passes the suite dir so both layouts work.
#
# The shared suites are copied into test/fbpspec/suites/ as a pinned
# snapshot (volvelle rev c4d6aa1, 2026-12 — the Bang-port-type contract:
# Bang is inport-only, fact outports emit Bool, flow/ToBang dropped) so
# conformance runs in CI, where the volvelle checkout (an rns:// mesh
# remote) is not reachable. Refresh the copy when the volvelle suites
# change; point FBP_FBPSPEC_SUITE_DIR at a volvelle checkout to test
# against the live suites during shared-contract iteration. The snapshot
# carries the microflo-only suites (io/*, logic/Toggle, suites/microflo)
# and omits volvelle suites for components MicroFlo does not implement
# yet (math/Mul, math/Div).
set(FBP_FBPSPEC_SUITE_DIR "${PROJECT_SOURCE_DIR}/test/fbpspec/suites" CACHE PATH
    "fbp-spec suite directory (default: the pinned snapshot)")
# The .fbp parser graph (graphs/fbpparse.fbp) run in-process: the graph's
# own FBP JSON is generated from the .fbp source with the reference
# @noflo/fbp parser at tools/fbp2json.mjs (dev-time bootstrap, checked in)
# and embedded into the test binary as a C string.
set(FBPPARSE_GRAPH_JSON "${PROJECT_SOURCE_DIR}/graphs/fbpparse.fbp.json")
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fbpparse_graph.cpp"
    COMMAND python3 "${PROJECT_SOURCE_DIR}/tools/fbpparse_graph_cpp.py"
            "${FBPPARSE_GRAPH_JSON}"
            "${CMAKE_CURRENT_BINARY_DIR}/fbpparse_graph.cpp"
    DEPENDS "${FBPPARSE_GRAPH_JSON}"
            "${PROJECT_SOURCE_DIR}/tools/fbpparse_graph_cpp.py"
    COMMENT "Embedding graphs/fbpparse.fbp.json for test_fbpparse")
add_executable(test_fbpparse test_fbpparse/test_fbpparse.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/fbpparse_graph.cpp")
target_link_libraries(test_fbpparse PRIVATE MicroFlo unity)
target_include_directories(test_fbpparse PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/test_fbpparse")
target_compile_definitions(test_fbpparse PRIVATE PIO_UNIT_TESTING)
# Engine limits come from the PUBLIC definitions on the MicroFlo library
# (CMakeLists.txt, mirroring platformio.ini [env:native]) — both this TU
# and the library must agree on the engine layout.
add_test(NAME test_fbpparse COMMAND test_fbpparse)

# The .rec datasheet compiler (graphs/recparse2.fbp) runs in-process in
# test_fbpspec: the runner feeds .rec component datasheets through the
# compiler graph and runs the compiled model in one process (doc/
# modernization.md §8.2, work document #56 stage 3). The graph's FBP JSON
# is generated from the .fbp source with tools/fbp2json.mjs and embedded
# the same way as the parser graph above.
set(RECPARSE_GRAPH_JSON "${PROJECT_SOURCE_DIR}/graphs/recparse2.fbp.json")
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/recparse_graph.cpp"
    COMMAND python3 "${PROJECT_SOURCE_DIR}/tools/recparse_graph_cpp.py"
            "${RECPARSE_GRAPH_JSON}"
            "${CMAKE_CURRENT_BINARY_DIR}/recparse_graph.cpp"
    DEPENDS "${RECPARSE_GRAPH_JSON}"
            "${PROJECT_SOURCE_DIR}/tools/recparse_graph_cpp.py"
    COMMENT "Embedding graphs/recparse2.fbp.json for test_fbpspec")

if(IS_DIRECTORY "${FBP_FBPSPEC_SUITE_DIR}")
    add_executable(test_fbpspec test_fbpspec/test_fbpspec.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/recparse_graph.cpp")
    target_include_directories(test_fbpspec PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/test_fbpspec"
        "${PROJECT_SOURCE_DIR}/tools")
    target_link_libraries(test_fbpspec PRIVATE MicroFlo)
    add_test(NAME test_fbpspec
             COMMAND test_fbpspec "${FBP_FBPSPEC_SUITE_DIR}")
endif()
