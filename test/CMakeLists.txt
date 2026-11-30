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
    if(test_dir STREQUAL "test_fbpspec" OR test_dir STREQUAL "test_fbpinterop")
        continue() # built separately (fbpspec takes the suite dir; fbpinterop is two-process)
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
if(IS_DIRECTORY "${PROJECT_SOURCE_DIR}/../volvelle/platform/web/noflo/spec")
    add_executable(test_fbpspec test_fbpspec/test_fbpspec.cpp)
    target_include_directories(test_fbpspec PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/test_fbpspec")
    target_link_libraries(test_fbpspec PRIVATE MicroFlo)
    add_test(NAME test_fbpspec
             COMMAND test_fbpspec "${PROJECT_SOURCE_DIR}/../volvelle/platform/web/noflo/spec")
endif()
