# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# Four copies of Tessera in one process (ROADMAP 13.3, TESSERA_SYMBOL_PREFIX), built the way an embedder would build them:
#
#   plain  no prefix              static, linked into the executable (the host application's own copy)
#   alpha  TESSERA_SYMBOL_PREFIX=alpha_   static, in the executable
#   beta   TESSERA_SYMBOL_PREFIX=beta_    static, in the executable
#   gamma  TESSERA_SYMBOL_PREFIX=gamma_   static, inside a shared library (a plugin with its own copy)
#
# The parent project has its own opinions (C++20, default visibility), like modules/context/tests/embed. main.c drives the copies against each
# other; the executable only links if no symbol is defined twice.
#
#   -DTESSERA_ROOT=<checkout or unpacked SDK>
cmake_minimum_required(VERSION 3.21)
project(TesseraPrefixCheck C CXX)

if(NOT TESSERA_ROOT)
    message(FATAL_ERROR "usage: -DTESSERA_ROOT=<tessera checkout or unpacked source SDK>")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_VISIBILITY_PRESET default)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

# One copy per include(): the target name and the prefix are set before each (the first has none).
set(TESSERA_EMBED_TARGET tessera_plain)
include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")

set(TESSERA_EMBED_TARGET tessera_alpha)
set(TESSERA_SYMBOL_PREFIX alpha_)
include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")

set(TESSERA_EMBED_TARGET tessera_beta)
set(TESSERA_SYMBOL_PREFIX beta_)
include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")

set(TESSERA_EMBED_TARGET tessera_gamma)
set(TESSERA_SYMBOL_PREFIX gamma_)
include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")

foreach(_t tessera_plain tessera_alpha tessera_beta tessera_gamma)
    if(NOT TARGET ${_t})
        message(SEND_ERROR "symbol prefix: ${_t} was not defined")
    endif()
endforeach()
get_target_property(_plain_defs tessera_plain INTERFACE_COMPILE_DEFINITIONS)
get_target_property(_alpha_defs tessera_alpha INTERFACE_COMPILE_DEFINITIONS)
# (a list of definitions: compared as one string, so the macro below cannot split it)
if(_plain_defs MATCHES "TESSERA_SYMBOL_PREFIX")
    message(SEND_ERROR "symbol prefix: the unprefixed copy carries a prefix: ${_plain_defs}")
endif()
if(NOT _alpha_defs MATCHES "TESSERA_SYMBOL_PREFIX=alpha_")
    message(SEND_ERROR "symbol prefix: the prefixed copy does not hand its prefix to its users: ${_alpha_defs}")
endif()

# One source file, compiled once per copy.
function(add_user name expect_prefixed)
    add_library(user_${name} STATIC user.c)
    target_compile_definitions(user_${name} PRIVATE COPY_NAME=${name} COPY_EXPECT_PREFIXED=${expect_prefixed})
    target_link_libraries(user_${name} PUBLIC tessera_${name})
endfunction()
add_user(plain 0)
add_user(alpha 1)
add_user(beta 1)

# The plugin: its own copy inside a shared library whose own symbols are hidden except the test steps.
add_library(plugin SHARED user.c)
target_compile_definitions(plugin PRIVATE COPY_NAME=gamma COPY_EXPECT_PREFIXED=1 USER_EXPORT_SHARED)
target_link_libraries(plugin PRIVATE tessera_gamma)
set_target_properties(plugin PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden)

add_executable(consumer main.c)
target_link_libraries(consumer PRIVATE user_plain user_alpha user_beta plugin)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/consumer_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:consumer>")
