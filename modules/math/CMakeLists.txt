# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# tmath (docs/math.md): a header-only INTERFACE library, layer 1 of the engine (no GPU, no GL, no Tessera). It builds and tests on
# its own, as a subdirectory of Tessera, or from an exported subset of modules.
include(${CMAKE_CURRENT_LIST_DIR}/../ModuleOptions.cmake)

if(NOT TARGET tmath)
    add_library(tmath INTERFACE)
    add_library(Tmath::tmath ALIAS tmath)
    target_include_directories(tmath INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
    if(UNIX)
        target_link_libraries(tmath INTERFACE m)
    endif()
endif()

tessera_module_tests_default(_tmath_default_tests)
option(TMATH_BUILD_TESTS "Build the tmath tests" ${_tmath_default_tests})

if(TMATH_BUILD_TESTS)
    add_executable(tmath_test_c tests/test_math.c)
    target_link_libraries(tmath_test_c PRIVATE tmath)
    tessera_module_options(tmath_test_c)
    add_test(NAME math_c COMMAND tmath_test_c)

    add_executable(tmath_test_cpp tests/test_math_cpp.cpp)
    target_link_libraries(tmath_test_cpp PRIVATE tmath)
    tessera_module_options(tmath_test_cpp)
    add_test(NAME math_cpp COMMAND tmath_test_cpp)
endif()
