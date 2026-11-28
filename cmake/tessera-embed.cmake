# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# Embeds Tessera's source into your own CMake project (ROADMAP 13.2). Builds the library only: no tests, no tool, no Java, no
# install rules, no packaging, nothing global.
#
#   include(path/to/tessera/cmake/tessera-embed.cmake)   # after project(... C CXX)
#   target_link_libraries(my_app PRIVATE Tessera::tessera)
#
# The result is a static library, `Tessera::tessera` (real target name: tessera), built from cmake/sources.json for the platform
# you are building for. Its language level (C++17), PIC and hidden-symbol settings are properties of that one target; your own
# CMAKE_* settings are neither read nor changed.
#
# Variables you may set before the include:
#   TESSERA_EMBED_WARNINGS   ON = build with Tessera's own warning flags (default OFF: your build log stays yours)
#   TESSERA_WITH_WGL, TESSERA_WITH_GLX, TESSERA_WITH_EGL, TESSERA_WITH_CGL, TESSERA_WITH_SOFTWARE
#                            ON/OFF: which backends to build. Default: what the platform has (WGL+EGL on Windows, GLX+EGL on
#                            Linux/BSD, CGL on macOS); SOFTWARE follows EGL. A backend you leave out is simply not there:
#                            tesseraGetBuildInfo() says so and a request only it could serve fails with UNSUPPORTED.
#   TESSERA_NO_ENV           ON = no TESSERA_* environment variable has any effect (docs/environment.md)
#
# Requirements: CMake 3.21, a C++17 compiler, languages C and CXX enabled by the calling project (CXX is needed to build, C by
# consumers of the header).
#
# Prefer `add_subdirectory(path/to/tessera)` (or FetchContent) if you want the shared library, the tests or the tool; the root
# CMakeLists.txt is safe to add as a subdirectory (nothing is installed, tested or packaged unless you ask).

if(TARGET Tessera::tessera)
    return()
endif()

if(NOT CMAKE_CXX_COMPILER_LOADED)
    message(FATAL_ERROR "tessera-embed.cmake: enable C++ in your project() before including it (project(<name> C CXX))")
endif()

get_filename_component(TESSERA_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

include("${CMAKE_CURRENT_LIST_DIR}/TesseraSources.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/TesseraOptions.cmake")
tessera_resolve_switches() # TESSERA_WITH_WGL/GLX/EGL/CGL/SOFTWARE and TESSERA_NO_ENV, if you set them; else the platform's defaults
tessera_switch_definitions(_tessera_switch_definitions)
tessera_load_manifest("${TESSERA_SOURCE_ROOT}")

# The cgl component is "separate" in the manifest (built on every platform for the tests); an embedder links it only where it applies.
set(_tessera_embed_sources ${TESSERA_CORE_SOURCES})
if(TESSERA_CGL_LINKED)
    list(APPEND _tessera_embed_sources ${TESSERA_CGL_SOURCES})
endif()

add_library(tessera STATIC ${_tessera_embed_sources})
add_library(Tessera::tessera ALIAS tessera)
target_include_directories(tessera
    PUBLIC  "$<BUILD_INTERFACE:${TESSERA_SOURCE_ROOT}/include>"
    PRIVATE "${TESSERA_SOURCE_ROOT}/src")
target_compile_definitions(tessera
    PUBLIC  TESSERA_STATIC
    PRIVATE TESSERA_BUILDING ${_tessera_switch_definitions})

find_package(Threads REQUIRED)
target_link_libraries(tessera PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(tessera PRIVATE gdi32 user32)
endif()
# The library is C++ behind a C API: a C-only consumer linking the static archive has no C++ runtime unless we say so.
target_link_libraries(tessera INTERFACE "$<$<PLATFORM_ID:Linux>:stdc++>" "$<$<PLATFORM_ID:Darwin>:c++>")

if(TESSERA_EMBED_WARNINGS)
    tessera_apply_options(tessera)
else()
    tessera_apply_target_defaults(tessera)
endif()
