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
    if(test_dir STREQUAL "test_fbpspec")
        continue() # built separately below with the suite directory argument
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
# snapshot (volvelle rev 7703d09, 2026-12) so conformance runs in CI,
# where the volvelle checkout (an rns:// mesh remote) is not reachable.
# Refresh the copy when the volvelle suites change; point
# FBP_FBPSPEC_SUITE_DIR at a volvelle checkout to test against the live
# suites during shared-contract iteration.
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
add_executable(test_fbpparse test/test_fbpparse/test_fbpparse.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/fbpparse_graph.cpp")
target_link_libraries(test_fbpparse PRIVATE MicroFlo unity)
target_include_directories(test_fbpparse PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/test_fbpparse")
target_compile_definitions(test_fbpparse PRIVATE
    PIO_UNIT_TESTING
    # The parser graph (~115 nodes, ~270 edges, per-tick bursts over 250)
    # exceeds the embedded defaults; the host build raises the limits.
    MICROFLO_NODE_LIMIT=255
    MICROFLO_EDGE_LIMIT=512
    MICROFLO_MESSAGE_LIMIT=1024)
add_test(NAME test_fbpparse COMMAND test_fbpparse)

if(IS_DIRECTORY "${FBP_FBPSPEC_SUITE_DIR}")
    add_executable(test_fbpspec test_fbpspec/test_fbpspec.cpp)
    target_include_directories(test_fbpspec PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/test_fbpspec")
    target_link_libraries(test_fbpspec PRIVATE MicroFlo)
    add_test(NAME test_fbpspec
             COMMAND test_fbpspec "${FBP_FBPSPEC_SUITE_DIR}")
endif()
