# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# A port, end to end (ROADMAP 13.5, docs/porting.md): a project that vendors Tessera and adds a backend of its own WITHOUT editing a file
# of Tessera's, here the "null" backend of modules/context/porting/null_backend (the template a port starts from). Every built-in backend is switched
# off by the caller (-DTESSERA_WITH_...=OFF), so the null backend is the only one: what a platform Tessera does not ship looks like.
# The conformance suite then runs against it; it must pass.
#
#   -DTESSERA_ROOT=<checkout or unpacked SDK>  [-DMODE=embed|subdirectory]
cmake_minimum_required(VERSION 3.21)
project(TesseraExtraBackendCheck C CXX)

if(NOT TESSERA_ROOT)
    message(FATAL_ERROR "usage: -DTESSERA_ROOT=<tessera checkout or unpacked source SDK>")
endif()

set(TESSERA_EXTRA_BACKENDS_HEADER extra_backends.hpp)
set(TESSERA_EXTRA_SOURCES
    "${TESSERA_ROOT}/modules/context/porting/null_backend/null_backend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/extra_backends.cpp")
set(TESSERA_EXTRA_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}" "${TESSERA_ROOT}/modules/context/porting/null_backend")
if(MODE STREQUAL "subdirectory")
    add_subdirectory("${TESSERA_ROOT}" tessera) # the root build; -DTESSERA_TEST_HOOKS=ON then lets the suite provoke a context loss
else()
    include("${TESSERA_ROOT}/modules/context/cmake/tessera-embed.cmake")
endif()

add_executable(consumer "${TESSERA_ROOT}/modules/context/porting/conformance/tessera_conformance.c")
target_link_libraries(consumer PRIVATE Tessera::tessera)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/consumer_path_$<CONFIG>.txt" CONTENT "$<TARGET_FILE:consumer>")
