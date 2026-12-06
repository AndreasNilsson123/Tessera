# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
# Warning / sanitizer configuration shared by all Tessera targets.

# Language level, PIC and symbol visibility of one of Tessera's targets. Per target, never per directory.
function(tessera_apply_target_defaults target)
    # Language level, PIC and symbol visibility are properties of Tessera's own targets, not of the directory: a parent project
    # that embeds Tessera keeps its own settings for its own targets, and Tessera does not depend on the parent's.
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
endfunction()

function(tessera_apply_options target)
    tessera_apply_target_defaults(${target})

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
    endif()

    if(TESSERA_SANITIZE)
        if(MSVC)
            if(TESSERA_SANITIZE STREQUAL "address")
                target_compile_options(${target} PRIVATE /fsanitize=address)
            else()
                message(WARNING "MSVC only supports TESSERA_SANITIZE=address")
            endif()
        else()
            target_compile_options(${target} PRIVATE -fsanitize=${TESSERA_SANITIZE} -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=${TESSERA_SANITIZE})
            # Clang links the UBSan C++ runtime (vptr / function checks) only when the C++ driver does the final link; a plain-C
            # executable that loads our instrumented library would otherwise fail with undefined __ubsan_* references.
            set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
        endif()
    endif()
endfunction()
