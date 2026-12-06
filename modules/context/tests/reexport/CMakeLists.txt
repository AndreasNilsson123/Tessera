# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# The third way to link Tessera (ROADMAP 13.3, "Linking modes"): a static copy that is part of a shared library of yours, which
# then offers the tessera* functions to its own users (a game engine or SDK with Tessera inside). Here: the shared library
# `engine` contains the static copy, built with TESSERA_REEXPORT and pulled in whole; `consumer` is an ordinary program that links
# `engine` and calls the C API through it. run.cmake also checks the exports of `engine` against the ABI baseline.
#
#   -DTESSERA_ROOT=<checkout or unpacked SDK>
cmake_minimum_required(VERSION 3.21)
project(TesseraReexportCheck C CXX)

if(NOT TESSERA_ROOT)
    message(FATAL_ERROR "usage: -DTESSERA_ROOT=<tessera checkout or unpacked source SDK>")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

set(TESSERA_EMBED_REEXPORT ON)
include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")

add_library(engine SHARED engine.c)
target_link_libraries(engine PRIVATE tessera)
set_target_properties(engine PROPERTIES LINKER_LANGUAGE CXX)
# A static archive only contributes the members something refers to; the C API is meant for people who are not in this library,
# so every member must come in.
if(MSVC)
    target_link_options(engine PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:tessera>")
elseif(APPLE)
    target_link_options(engine PRIVATE "LINKER:-force_load,$<TARGET_FILE:tessera>")
else()
    target_link_options(engine PRIVATE "LINKER:--whole-archive,$<TARGET_FILE:tessera>,--no-whole-archive")
endif()

add_executable(consumer consumer.c)
target_include_directories(consumer PRIVATE "${TESSERA_ROOT}/modules/context/include") # the plain header: the program is not part of the engine
target_link_libraries(consumer PRIVATE engine)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/consumer_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:consumer>")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/shared_lib_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:engine>")
