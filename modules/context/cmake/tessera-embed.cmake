# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# Embeds Tessera's source into your own CMake project (ROADMAP 13.2). Builds the library only: no tests, no tool, no Java, no
# install rules, no packaging, nothing global.
#
#   include(path/to/tessera/modules/context/cmake/tessera-embed.cmake)   # after project(... C CXX)
#   target_link_libraries(my_app PRIVATE Tessera::tessera)
#
# The result is a static library, `Tessera::tessera` (real target name: tessera), built from modules/context/cmake/sources.json for the platform
# you are building for. Its language level (C++17), PIC and hidden-symbol settings are properties of that one target; your own
# CMAKE_* settings are neither read nor changed.
#
# Variables you may set before the include:
#   TESSERA_EMBED_WARNINGS   ON = build with Tessera's own warning flags (default OFF: your build log stays yours)
#   TESSERA_WITH_WGL, TESSERA_WITH_GLX, TESSERA_WITH_EGL, TESSERA_WITH_CGL, TESSERA_WITH_SOFTWARE
#                            ON/OFF: which backends to build. Default: what the platform has (WGL+EGL on Windows, GLX+EGL on
#                            Linux/BSD, CGL on macOS); SOFTWARE follows EGL. A backend you leave out is simply not there:
#                            tesseraGetBuildInfo() says so and a request only it could serve fails with UNSUPPORTED.
#   TESSERA_WITH_POOL, TESSERA_WITH_WINDOW_ATTACH, TESSERA_WITH_TRACE, TESSERA_WITH_QUIRKS, TESSERA_WITH_DXGI
#                            ON/OFF: optional parts of the library, all ON by default (DXGI: Windows only). One that is left out
#                            keeps its entry points, which return UNSUPPORTED; tesseraGetBuildInfo() says what is in.
#   TESSERA_DEFAULT_BACKENDS, TESSERA_DEFAULT_EGL_LIBRARY, TESSERA_DEFAULT_GLX_LIBRARY, TESSERA_DEFAULT_CGL_LIBRARY
#                            strings: a backend list and library paths baked into the build; they apply when the matching
#                            environment variable is not set (always, with TESSERA_NO_ENV). Paths with forward slashes.
#   TESSERA_EXTRA_BACKENDS_HEADER, TESSERA_EXTRA_SOURCES, TESSERA_EXTRA_INCLUDE_DIRS
#                            backends of your own, built into the library (docs/porting.md): the header (a file name found through the
#                            include directories) declares tessera::context::registerExtraBackends(), the sources implement it.
#   TESSERA_NO_ENV           ON = no TESSERA_* environment variable has any effect (docs/environment.md)
#   TESSERA_SYMBOL_PREFIX    a C identifier fragment (e.g. acme_): every exported function is then called <prefix>tesseraInit and so
#                            on, and the library's C++ namespace is renamed, so a second copy built with another prefix can live in
#                            the same process (and the same executable). The code that uses the library gets the same prefix
#                            through the target. Default: none.
#   TESSERA_EMBED_REEXPORT   ON = the library's C API is to be exported by a shared library of yours that links this one in (defines
#                            TESSERA_REEXPORT; link the archive whole, see docs/sdk.md "Linking modes"). Default OFF.
#   TESSERA_EMBED_TARGET     the name of the target to create (default: tessera, alias Tessera::tessera). Needed to embed two copies
#                            (each with its own prefix): include() this file once per copy, setting both variables before each.
#
# Requirements: CMake 3.21, a C++17 compiler, languages C and CXX enabled by the calling project (CXX is needed to build, C by
# consumers of the header).
#
# Prefer `add_subdirectory(path/to/tessera)` (or FetchContent) if you want the shared library, the tests or the tool; the root
# CMakeLists.txt is safe to add as a subdirectory (nothing is installed, tested or packaged unless you ask).

if(NOT TESSERA_EMBED_TARGET)
    set(TESSERA_EMBED_TARGET tessera)
endif()
if(TARGET Tessera::${TESSERA_EMBED_TARGET})
    return()
endif()
if(TARGET ${TESSERA_EMBED_TARGET})
    message(FATAL_ERROR "tessera-embed.cmake: there is already a target called '${TESSERA_EMBED_TARGET}' (set TESSERA_EMBED_TARGET to another name)")
endif()
if(NOT "${TESSERA_SYMBOL_PREFIX}" STREQUAL "" AND NOT "${TESSERA_SYMBOL_PREFIX}" MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
    message(FATAL_ERROR "tessera-embed.cmake: TESSERA_SYMBOL_PREFIX '${TESSERA_SYMBOL_PREFIX}' is not a C identifier fragment (letters, digits, underscore; not starting with a digit)")
endif()

if(NOT CMAKE_CXX_COMPILER_LOADED)
    message(FATAL_ERROR "tessera-embed.cmake: enable C++ in your project() before including it (project(<name> C CXX))")
endif()

get_filename_component(TESSERA_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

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

set(_tessera_target ${TESSERA_EMBED_TARGET})
add_library(${_tessera_target} STATIC ${_tessera_embed_sources})
add_library(Tessera::${_tessera_target} ALIAS ${_tessera_target})
target_include_directories(${_tessera_target}
    PUBLIC  "$<BUILD_INTERFACE:${TESSERA_SOURCE_ROOT}/modules/context/include>"
    PRIVATE "${TESSERA_SOURCE_ROOT}/modules/context/src")
if(NOT "${TESSERA_EXTRA_SOURCES}" STREQUAL "")
    target_sources(${_tessera_target} PRIVATE ${TESSERA_EXTRA_SOURCES})
endif()
if(NOT "${TESSERA_EXTRA_INCLUDE_DIRS}" STREQUAL "")
    target_include_directories(${_tessera_target} PRIVATE ${TESSERA_EXTRA_INCLUDE_DIRS})
endif()
target_compile_definitions(${_tessera_target}
    PUBLIC  TESSERA_STATIC
    PRIVATE TESSERA_BUILDING ${_tessera_switch_definitions})
if(TESSERA_EMBED_REEXPORT)
    target_compile_definitions(${_tessera_target} PUBLIC TESSERA_REEXPORT)
endif()
if(NOT "${TESSERA_SYMBOL_PREFIX}" STREQUAL "")
    # Public: the code that calls the library must see the same names (tessera_prefix.h). Private: the C++ namespace is renamed too,
    # so two static copies in one program never define the same internal symbol.
    target_compile_definitions(${_tessera_target}
        PUBLIC  TESSERA_SYMBOL_PREFIX=${TESSERA_SYMBOL_PREFIX}
        PRIVATE tessera=${TESSERA_SYMBOL_PREFIX}tessera)
endif()

find_package(Threads REQUIRED)
target_link_libraries(${_tessera_target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(${_tessera_target} PRIVATE gdi32 user32)
endif()
# The library is C++ behind a C API: a C-only consumer linking the static archive has no C++ runtime unless we say so.
target_link_libraries(${_tessera_target} INTERFACE "$<$<PLATFORM_ID:Linux>:stdc++>" "$<$<PLATFORM_ID:Darwin>:c++>")

if(TESSERA_EMBED_WARNINGS)
    tessera_apply_options(${_tessera_target})
else()
    tessera_apply_target_defaults(${_tessera_target})
endif()
