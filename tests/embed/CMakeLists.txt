# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# A stand-in for somebody else's project that vendors Tessera (ROADMAP 13.2). It has its own opinions (C++20, default symbol
# visibility, no CTest) and checks, at configure time, that bringing Tessera in changes none of them and adds nothing it was not
# asked for; then it builds and links a C consumer against Tessera::tessera.
#
#   -DTESSERA_ROOT=<checkout>  -DMODE=subdirectory | embed
cmake_minimum_required(VERSION 3.21)
project(TesseraEmbedCheck C CXX)

if(NOT TESSERA_ROOT OR NOT MODE)
    message(FATAL_ERROR "usage: -DTESSERA_ROOT=<tessera checkout> -DMODE=subdirectory|embed")
endif()

# The parent's own choices.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_VISIBILITY_PRESET default)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)

if(MODE STREQUAL "subdirectory")
    add_subdirectory("${TESSERA_ROOT}" tessera)
elseif(MODE STREQUAL "embed")
    include("${TESSERA_ROOT}/cmake/tessera-embed.cmake")
else()
    message(FATAL_ERROR "MODE must be subdirectory or embed")
endif()

# ---- what bringing Tessera in must not have done -----------------------------------------------------------------------
function(embed_assert message)
    # The condition is the remaining arguments, so that if() sees them as separate tokens.
    if(NOT (${ARGN}))
        message(SEND_ERROR "embedding Tessera: ${message}")
    endif()
endfunction()

embed_assert("the parent's CMAKE_CXX_STANDARD changed" CMAKE_CXX_STANDARD EQUAL 20)
embed_assert("the parent's visibility preset changed" CMAKE_C_VISIBILITY_PRESET STREQUAL default)
embed_assert("the parent's CMAKE_POSITION_INDEPENDENT_CODE changed" NOT CMAKE_POSITION_INDEPENDENT_CODE)
embed_assert("BUILD_TESTING appeared in the cache (include(CTest) ran inside Tessera)" NOT DEFINED CACHE{BUILD_TESTING})
foreach(_t test_core test_abi test_wgl test_glx test_egl tessera-diag tessera_jni)
    embed_assert("target '${_t}' exists: tests/tools/Java must be off in a subproject" NOT TARGET ${_t})
endforeach()
embed_assert("Tessera::tessera was not defined" TARGET Tessera::tessera)

# Tessera's own target keeps Tessera's settings, whatever the parent says.
get_target_property(_std tessera CXX_STANDARD)
embed_assert("tessera is not built as C++17 (got ${_std})" _std EQUAL 17)
get_target_property(_type tessera TYPE)
embed_assert("an embedded Tessera must default to a static library (got ${_type})" _type STREQUAL STATIC_LIBRARY)

# The parent's own targets keep the parent's C++20.
add_library(parent_lib STATIC parent.cpp)
get_target_property(_pstd parent_lib CXX_STANDARD)
embed_assert("the parent's own target is not C++20 (got ${_pstd})" _pstd EQUAL 20)

add_executable(consumer consumer.c)
target_link_libraries(consumer PRIVATE Tessera::tessera parent_lib)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/consumer_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:consumer>")
