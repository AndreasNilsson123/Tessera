# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# Recipe 13.7 (a): bring Tessera in with FetchContent, exactly as docs/sdk.md says. TESSERA_ROOT is either
#   - the source archive (a .zip or .tar.gz): FetchContent unpacks it, like a release download would (scripts/sdk-smoke.py does this), or
#   - a directory: FETCHCONTENT_SOURCE_DIR_TESSERA points FetchContent at it, so nothing is downloaded (the checkout, in ctest).
# The consumer is the embed test's (consumer.c + parent.cpp), linked against Tessera::tessera.
cmake_minimum_required(VERSION 3.21)
project(TesseraFetchContentCheck C CXX)

if(NOT TESSERA_ROOT)
    message(FATAL_ERROR "usage: -DTESSERA_ROOT=<source archive or directory>")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
file(TO_CMAKE_PATH "${TESSERA_ROOT}" TESSERA_ROOT) # a Windows path with backslashes is not a valid CMake string
if(IS_DIRECTORY "${TESSERA_ROOT}")
    set(FETCHCONTENT_SOURCE_DIR_TESSERA "${TESSERA_ROOT}")
    FetchContent_Declare(tessera URL "https://example.invalid/tessera-sdk-src.zip") # never used: the directory above wins
else()
    FetchContent_Declare(tessera URL "${TESSERA_ROOT}")
endif()
FetchContent_MakeAvailable(tessera)

set(_embed "${CMAKE_CURRENT_SOURCE_DIR}/../embed")
add_library(parent_lib STATIC "${_embed}/parent.cpp")
target_compile_definitions(parent_lib PRIVATE PARENT_EXPECTED_CPLUSPLUS=202002L)
target_link_libraries(parent_lib PRIVATE Tessera::tessera)
add_executable(consumer "${_embed}/consumer.c")
target_link_libraries(consumer PRIVATE Tessera::tessera parent_lib)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/consumer_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:consumer>")
