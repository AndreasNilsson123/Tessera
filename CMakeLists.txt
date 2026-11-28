# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
cmake_minimum_required(VERSION 3.21)

# Single source of truth for the version: include/tessera/tessera.h
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/tessera/tessera.h" _tessera_header)
foreach(_part MAJOR MINOR PATCH)
    string(REGEX MATCH "#define TESSERA_VERSION_${_part} ([0-9]+)" _m "${_tessera_header}")
    if(NOT _m)
        message(FATAL_ERROR "Could not parse TESSERA_VERSION_${_part} from tessera.h")
    endif()
    set(TESSERA_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()

project(Tessera
    VERSION ${TESSERA_VERSION_MAJOR}.${TESSERA_VERSION_MINOR}.${TESSERA_VERSION_PATCH}
    DESCRIPTION "OpenGL / OpenGL ES context creation library"
    LANGUAGES C CXX)

# Tessera is meant to be built on its own *and* vendored into someone else's project (add_subdirectory / FetchContent, see
# docs/sdk.md). Everything that would reach into a parent project (CTest, install and package rules, tests, tools) is therefore
# on by default only when Tessera is the top-level project.
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
    set(_tessera_default_tests ${BUILD_TESTING})
    set(_tessera_default_shared ON)
else()
    set(_tessera_default_tests OFF)
    # An embedded library follows the parent's BUILD_SHARED_LIBS (static when it says nothing).
    if(BUILD_SHARED_LIBS)
        set(_tessera_default_shared ON)
    else()
        set(_tessera_default_shared OFF)
    endif()
endif()

option(TESSERA_BUILD_SHARED "Build Tessera as a shared library" ${_tessera_default_shared})
option(TESSERA_BUILD_TESTS "Build Tessera tests" ${_tessera_default_tests})
option(TESSERA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(TESSERA_CLANG_TIDY "Run clang-tidy on the library sources during the build" OFF)
option(TESSERA_BUILD_FUZZERS "Build the libFuzzer targets (clang; use the fuzz preset)" OFF)
option(TESSERA_BUILD_TOOLS "Build the tessera-diag command-line tool" ${PROJECT_IS_TOP_LEVEL})
option(TESSERA_INSTALL "Generate install and package rules (headers, library, CMake package, CPack)" ${PROJECT_IS_TOP_LEVEL})
option(TESSERA_TEST_HOOKS "Compile test-only hooks into the library (never in a release): TESSERA_TEST_LOSE_ON_SWAP=1 makes swapBuffers report a lost context" OFF)
option(TESSERA_BUILD_JAVA "Build the Java bindings: JNI glue inside the library plus bindings/java (needs a JDK 11+)" OFF)
option(TESSERA_SANITIZE "Sanitizer to enable: address, undefined, thread (or empty)" "")

# What the library contains (docs/sdk.md, ROADMAP 13.3). Each backend defaults to what the platform has; turn one off to leave its
# source out of the build. The C API is the same either way: a backend that is not there simply never serves a request.
include(cmake/TesseraSources.cmake)
tessera_default_switches()
option(TESSERA_WITH_WGL "Build the Windows WGL backend" ${TESSERA_DEFAULT_WGL})
option(TESSERA_WITH_GLX "Build the X11 GLX backend" ${TESSERA_DEFAULT_GLX})
option(TESSERA_WITH_EGL "Build the EGL backend (and with it the CPU renderer's code)" ${TESSERA_DEFAULT_EGL})
option(TESSERA_WITH_CGL "Link the macOS CGL backend" ${TESSERA_DEFAULT_CGL})
option(TESSERA_WITH_SOFTWARE "Register the CPU renderer (reached through EGL, never in the default order)" ${TESSERA_WITH_EGL})
option(TESSERA_NO_ENV "Ignore every TESSERA_* environment variable (for products whose users' environment must not pick drivers)" OFF)
tessera_check_switches()
tessera_switches_are_custom(_tessera_custom_switches)
if(_tessera_custom_switches AND TESSERA_BUILD_TESTS)
    message(FATAL_ERROR "TESSERA_WITH_* / TESSERA_NO_ENV change what the library contains, and Tessera's own tests assume the "
                        "platform defaults: set TESSERA_BUILD_TESTS=OFF (tests/embed and the SDK smoke test cover the switches).")
endif()
tessera_switch_definitions(TESSERA_SWITCH_DEFINITIONS)

# The language level, PIC and visibility of Tessera's own targets are set per target (tessera_apply_options). These directory-wide
# defaults only serve the test and tool targets of a stand-alone build, and are never set when Tessera is a subproject.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_C_STANDARD 99)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
endif()

include(cmake/TesseraOptions.cmake)

# The list of source files is cmake/sources.json (also read by cmake/tessera-embed.cmake, scripts/check-sources.py and the SDK
# archive); nothing is listed here.
tessera_load_manifest("${CMAKE_CURRENT_SOURCE_DIR}")
message(STATUS "Tessera components: ${TESSERA_COMPONENTS}")

# Compiled once, shared by the public library and the white-box unit tests (which need internals that
# the shared library deliberately does not export).
add_library(tessera_core OBJECT ${TESSERA_CORE_SOURCES})
target_include_directories(tessera_core
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE src)
target_compile_definitions(tessera_core PRIVATE TESSERA_BUILDING ${TESSERA_SWITCH_DEFINITIONS})
if(TESSERA_TEST_HOOKS)
    target_compile_definitions(tessera_core PRIVATE TESSERA_TEST_HOOKS)
endif()
if(NOT TESSERA_BUILD_SHARED)
    target_compile_definitions(tessera_core PUBLIC TESSERA_STATIC)
endif()
tessera_apply_options(tessera_core)
if(TESSERA_CLANG_TIDY)
    find_program(TESSERA_CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
    set_target_properties(tessera_core PROPERTIES CXX_CLANG_TIDY "${TESSERA_CLANG_TIDY_EXE}")
endif()

# macOS backend (CGL). It uses only plain C++ and dlopen, no Apple headers, so it is compiled on every platform to
# keep it under the same warnings-as-errors rules everywhere and to let tests run it against a fake library; it is only
# linked into (and registered by) the library on Apple platforms.
add_library(tessera_cgl OBJECT ${TESSERA_CGL_SOURCES})
target_include_directories(tessera_cgl
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE src)
target_compile_definitions(tessera_cgl PRIVATE TESSERA_BUILDING)
if(NOT TESSERA_BUILD_SHARED)
    target_compile_definitions(tessera_cgl PUBLIC TESSERA_STATIC)
endif()
tessera_apply_options(tessera_cgl)

set(TESSERA_PLATFORM_OBJECTS "")
if(TESSERA_CGL_LINKED)
    set(TESSERA_PLATFORM_OBJECTS $<TARGET_OBJECTS:tessera_cgl>)
endif()

# JNI glue, compiled into the library itself so one native file serves both the JNI and the FFM binding.
if(TESSERA_BUILD_JAVA)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/bindings/java/CMakeLists.txt")
        message(FATAL_ERROR "TESSERA_BUILD_JAVA=ON, but the Java bindings are not part of this source distribution")
    endif()
    find_package(Java 11 REQUIRED COMPONENTS Development)
    find_package(JNI REQUIRED)
    add_library(tessera_jni OBJECT bindings/java/src/jni/tessera_jni.cpp)
    target_include_directories(tessera_jni PRIVATE include)
    target_include_directories(tessera_jni SYSTEM PRIVATE ${JNI_INCLUDE_DIRS})
    target_compile_definitions(tessera_jni PRIVATE TESSERA_BUILDING)
    tessera_apply_options(tessera_jni)
    list(APPEND TESSERA_PLATFORM_OBJECTS $<TARGET_OBJECTS:tessera_jni>)
endif()

if(TESSERA_BUILD_SHARED)
    add_library(tessera SHARED $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
else()
    add_library(tessera STATIC $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
    target_compile_definitions(tessera PUBLIC TESSERA_STATIC)
    # The library is C++ behind a C API: a C-only consumer linking the static archive has no C++ runtime unless we say so
    # (found by the vcpkg CI job: undefined std::__throw_system_error with `project(consumer C)`).
    target_link_libraries(tessera INTERFACE "$<$<PLATFORM_ID:Linux>:stdc++>" "$<$<PLATFORM_ID:Darwin>:c++>")
endif()
add_library(Tessera::tessera ALIAS tessera)
# The objects were compiled with Tessera's own settings; the final target carries them too, not the parent's defaults.
tessera_apply_target_defaults(tessera)

find_package(Threads REQUIRED)
target_link_libraries(tessera PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(tessera PRIVATE gdi32 user32)
endif()
target_include_directories(tessera
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
           $<INSTALL_INTERFACE:include>)

set_target_properties(tessera PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    OUTPUT_NAME tessera)

# The source SDK archive (scripts/make-sdk.py) carries only the library: these three parts are add-ons that may be missing.
if(TESSERA_BUILD_TESTS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        add_subdirectory(tests)
    else()
        message(STATUS "Tessera: the tests are not part of this source distribution, skipping them")
    endif()
endif()

if(TESSERA_BUILD_TOOLS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/diag/CMakeLists.txt")
        add_subdirectory(tools/diag)
    else()
        message(STATUS "Tessera: tessera-diag is not part of this source distribution, skipping it")
    endif()
endif()

if(TESSERA_BUILD_JAVA)
    add_subdirectory(bindings/java)
endif()

# ---- install / find_package ------------------------------------------------
# Off in a subproject: a parent that embeds Tessera must not find Tessera's headers and library in its own `cmake --install`, and
# CPack must stay the parent's.
if(TESSERA_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    install(TARGETS tessera EXPORT TesseraTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/tessera DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT TesseraTargets NAMESPACE Tessera:: FILE TesseraTargets.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)
    configure_package_config_file(cmake/TesseraConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/TesseraConfig.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)
    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/TesseraConfigVersion.cmake
        VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/TesseraConfig.cmake
                  ${CMAKE_CURRENT_BINARY_DIR}/TesseraConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)

    install(FILES LICENSE NOTICE THIRD_PARTY_NOTICES.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

    # Binary packages (cpack -G ZIP / TGZ): the library, headers, CMake package, tessera-diag and the license files.
    set(CPACK_PACKAGE_NAME tessera)
    set(CPACK_PACKAGE_VENDOR "Tessera contributors")
    set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "OpenGL / OpenGL ES context creation that coexists with other OpenGL users in the same process")
    set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/AndreasNilsson123/Tessera")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_PACKAGE_FILE_NAME "tessera-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
    set(CPACK_GENERATOR "ZIP;TGZ")
    include(CPack)
endif()
