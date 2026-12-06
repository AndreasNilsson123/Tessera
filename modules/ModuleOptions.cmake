# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# What every engine module's CMakeLists.txt shares: the language levels and warning set of its own targets, and when its tests are on.
# Each module includes this file by its own path, so an exported subset of modules needs only this one file besides its own.

# Language level, warnings (errors with TESSERA_WARNINGS_AS_ERRORS) and sanitizers (TESSERA_SANITIZE) of one of a module's targets.
function(tessera_module_options target)
    set_target_properties(${target} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
                                               CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(TESSERA_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
        # No fused multiply-add behind our back: the same input gives the same bits on every compiler and CPU (docs/engine-plan.md).
        target_compile_options(${target} PRIVATE -ffp-contract=off)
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

# Sets <out> to ON when a module's tests should be built by default: in the repository's own build (TESSERA_BUILD_TESTS) or at the top
# level of an exported archive (BUILD_TESTING); never when a module is vendored into someone else's project.
function(tessera_module_tests_default out)
    if(DEFINED TESSERA_BUILD_TESTS)
        set(${out} ${TESSERA_BUILD_TESTS} PARENT_SCOPE)
    elseif(PROJECT_IS_TOP_LEVEL)
        set(${out} ${BUILD_TESTING} PARENT_SCOPE)
    else()
        set(${out} OFF PARENT_SCOPE)
    endif()
endfunction()
