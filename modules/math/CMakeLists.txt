# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# tmath (docs/math.md): a header-only INTERFACE library, layer 1 of the engine (no GPU, no GL, no Tessera). It builds and tests on
# its own, as a subdirectory of Tessera, or from an exported subset of modules.

if(NOT TARGET tmath)
    add_library(tmath INTERFACE)
    add_library(Tmath::tmath ALIAS tmath)
    target_include_directories(tmath INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
    if(UNIX)
        target_link_libraries(tmath INTERFACE m)
    endif()
endif()

# Tests: on by default only when this is the top-level build (the repository's own, or an exported archive's).
if(DEFINED TESSERA_BUILD_TESTS)
    set(_tmath_default_tests ${TESSERA_BUILD_TESTS})
elseif(PROJECT_IS_TOP_LEVEL)
    set(_tmath_default_tests ${BUILD_TESTING})
else()
    set(_tmath_default_tests OFF)
endif()
option(TMATH_BUILD_TESTS "Build the tmath tests" ${_tmath_default_tests})

if(TMATH_BUILD_TESTS)
    # shortcut: the warning set is repeated here (not shared with cmake/TesseraOptions.cmake) so that the module builds alone;
    # fold the two together when a second module needs it.
    function(tmath_test_options target)
        set_target_properties(${target} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
                                                   CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
            if(TESSERA_WARNINGS_AS_ERRORS)
                target_compile_options(${target} PRIVATE /WX)
            endif()
        else()
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
            if(TESSERA_WARNINGS_AS_ERRORS)
                target_compile_options(${target} PRIVATE -Werror)
            endif()
            if(TESSERA_SANITIZE)
                target_compile_options(${target} PRIVATE -fsanitize=${TESSERA_SANITIZE} -fno-omit-frame-pointer)
                target_link_options(${target} PRIVATE -fsanitize=${TESSERA_SANITIZE})
                set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
            endif()
        endif()
    endfunction()

    add_executable(tmath_test_c tests/test_math.c)
    target_link_libraries(tmath_test_c PRIVATE tmath)
    tmath_test_options(tmath_test_c)
    add_test(NAME math_c COMMAND tmath_test_c)

    add_executable(tmath_test_cpp tests/test_math_cpp.cpp)
    target_link_libraries(tmath_test_cpp PRIVATE tmath)
    tmath_test_options(tmath_test_cpp)
    add_test(NAME math_cpp COMMAND tmath_test_cpp)
endif()
