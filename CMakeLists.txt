# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# The top level of the engine repository and of every source archive made from it (scripts/make-sdk.py): it adds each module that is
# present under modules/ and nothing else. What a module builds, installs and tests is in its own CMakeLists.txt (docs/engine-plan.md).
cmake_minimum_required(VERSION 3.21)

# The version of the whole is the context module's, Tessera's own (modules/context/include/tessera/tessera.h); an archive that
# was made without that module has none.
set(_tessera_context_header "${CMAKE_CURRENT_SOURCE_DIR}/modules/context/include/tessera/tessera.h")
if(EXISTS "${_tessera_context_header}")
    file(READ "${_tessera_context_header}" _tessera_header)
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
else()
    project(Tessera LANGUAGES C CXX)
endif()

# What every module shares. Tests are on by default only when this is the top-level project (never when it is vendored into
# someone else's).
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
    set(_tessera_default_tests ${BUILD_TESTING})
else()
    set(_tessera_default_tests OFF)
endif()
option(TESSERA_BUILD_TESTS "Build the tests of every module" ${_tessera_default_tests})
option(TESSERA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(TESSERA_SANITIZE "Sanitizer to enable: address, undefined, thread (or empty)" "")

# The modules (docs/engine-plan.md); an archive holds only the ones it was asked for. Targets are linked by name, so the order does
# not matter.
file(GLOB _tessera_module_dirs LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/modules/*")
foreach(_dir IN LISTS _tessera_module_dirs)
    if(EXISTS "${_dir}/CMakeLists.txt")
        get_filename_component(_name "${_dir}" NAME)
        add_subdirectory("${_dir}" "modules/${_name}")
    endif()
endforeach()

# The checks of the repository itself (scripts/): not in an archive.
if(PROJECT_IS_TOP_LEVEL AND TESSERA_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/CMakeLists.txt")
    add_subdirectory(scripts)
endif()

# ---- binary packages (cpack -G ZIP / TGZ) ----------------------------------
# CPack is configured from the top level. Off in a subproject, so that CPack stays the parent's; the install rules are the modules'.
if(TESSERA_INSTALL)
    include(GNUInstallDirs)
    install(FILES LICENSE NOTICE THIRD_PARTY_NOTICES.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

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
