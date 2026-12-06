# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# tcull (docs/culling.md): CPU visibility culling, layer 2 of the engine. Needs tmath (the math module) and nothing else.
include(${CMAKE_CURRENT_LIST_DIR}/../ModuleOptions.cmake)

option(TCULL_WITH_BVH "Include the bounding volume hierarchy (off: its entry points answer TCULL_ERROR_UNSUPPORTED)" ON)
option(TCULL_WITH_OCCLUSION "Include the software occlusion rasterizer (off: its entry points answer TCULL_ERROR_UNSUPPORTED)" ON)

# A static library; the C API and its export macros are already those of a shared one (TCULL_STATIC says which this is).
# shortcut: no shared build yet, so no export check of a built library (scripts/abi-check.py --lib); add both with the first consumer
# that needs a DLL.
function(tcull_add_library name with_bvh with_occlusion)
    add_library(${name} STATIC ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/tcull.cpp)
    target_include_directories(${name} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include>)
    target_link_libraries(${name} PUBLIC Tmath::tmath)
    target_compile_definitions(${name} PUBLIC TCULL_STATIC PRIVATE TCULL_BUILDING TCULL_WITH_BVH=${with_bvh} TCULL_WITH_OCCLUSION=${with_occlusion})
    set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    tessera_module_options(${name})
endfunction()

if(NOT TARGET tcull)
    set(_bvh 0)
    set(_occlusion 0)
    if(TCULL_WITH_BVH)
        set(_bvh 1)
    endif()
    if(TCULL_WITH_OCCLUSION)
        set(_occlusion 1)
    endif()
    tcull_add_library(tcull ${_bvh} ${_occlusion})
    add_library(Tcull::tcull ALIAS tcull)
endif()

tessera_module_tests_default(_tcull_default_tests)
option(TCULL_BUILD_TESTS "Build the tcull tests" ${_tcull_default_tests})

if(TCULL_BUILD_TESTS)
    find_package(Threads REQUIRED)
    add_executable(tcull_test tests/test_culling.cpp)
    target_link_libraries(tcull_test PRIVATE tcull Threads::Threads)
    tessera_module_options(tcull_test)
    add_test(NAME culling COMMAND tcull_test)

    # The same sources with the hierarchy left out: the entry points stay and say so.
    tcull_add_library(tcull_nobvh 0 1)
    add_executable(tcull_test_nobvh tests/test_culling_nobvh.cpp)
    target_link_libraries(tcull_test_nobvh PRIVATE tcull_nobvh)
    tessera_module_options(tcull_test_nobvh)
    add_test(NAME culling_nobvh COMMAND tcull_test_nobvh)

    # The same with the occlusion rasterizer left out (and the hierarchy in).
    tcull_add_library(tcull_noocc 1 0)
    add_executable(tcull_test_noocc tests/test_culling_noocc.cpp)
    target_link_libraries(tcull_test_noocc PRIVATE tcull_noocc)
    tessera_module_options(tcull_test_noocc)
    add_test(NAME culling_noocc COMMAND tcull_test_noocc)

    # Software occlusion against a brute-force reference (needs the rasterizer: the full library).
    add_executable(tcull_test_occlusion tests/test_occlusion.cpp)
    target_link_libraries(tcull_test_occlusion PRIVATE tcull Threads::Threads)
    tessera_module_options(tcull_test_occlusion)
    add_test(NAME culling_occlusion COMMAND tcull_test_occlusion)

    # A micro-benchmark that reports against a recorded baseline; it never fails (timing on shared machines is noisy).
    add_executable(tcull_bench bench/bench_culling.cpp)
    target_link_libraries(tcull_bench PRIVATE tcull)
    tessera_module_options(tcull_bench)
    target_compile_definitions(tcull_bench PRIVATE TCULL_BASELINE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/bench/baseline.txt")
    add_test(NAME culling_bench COMMAND tcull_bench)
endif()
