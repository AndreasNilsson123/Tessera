# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# Reads cmake/sources.json (the one list of Tessera's source files, ROADMAP 13.1).
#
#   tessera_load_manifest(<root>)
#
# sets, in the caller's scope:
#   TESSERA_CORE_SOURCES   absolute paths of the compile units of every component that applies to this platform and is not
#                          "separate" (core, the native backends)
#   TESSERA_CGL_SOURCES    the compile units of the "separate" component(s) (CGL), built on every platform, linked on Apple only
#   TESSERA_COMPONENTS     names of the components that apply to this platform
#   TESSERA_ALL_FILES      every file of the manifest (public headers, sources, private files), for IDEs and the SDK archive
#
# The manifest is re-read (CMake re-configures) whenever it changes.

function(_tessera_manifest_applies out)
    set(_applies FALSE)
    foreach(_when ${ARGN})
        if(_when STREQUAL "any")
            set(_applies TRUE)
        elseif(_when STREQUAL "windows" AND WIN32)
            set(_applies TRUE)
        elseif(_when STREQUAL "unix" AND UNIX AND NOT APPLE)
            set(_applies TRUE)
        elseif(_when STREQUAL "apple" AND APPLE)
            set(_applies TRUE)
        elseif(NOT _when MATCHES "^(any|windows|unix|apple)$")
            message(FATAL_ERROR "cmake/sources.json: unknown 'when' value '${_when}'")
        endif()
    endforeach()
    set(${out} ${_applies} PARENT_SCOPE)
endfunction()

# The elements of a JSON array of strings as a CMake list (a missing array is an empty list).
function(_tessera_json_strings out json)
    set(_items "")
    string(JSON _type ERROR_VARIABLE _err TYPE "${json}" ${ARGN})
    if(NOT _err AND _type STREQUAL "ARRAY")
        string(JSON _n LENGTH "${json}" ${ARGN})
        if(_n GREATER 0)
            math(EXPR _last "${_n} - 1")
            foreach(_i RANGE ${_last})
                string(JSON _item GET "${json}" ${ARGN} ${_i})
                list(APPEND _items "${_item}")
            endforeach()
        endif()
    endif()
    set(${out} "${_items}" PARENT_SCOPE)
endfunction()

function(tessera_load_manifest root)
    set(_manifest "${root}/cmake/sources.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest}")
    file(READ "${_manifest}" _json)

    string(JSON _version GET "${_json}" manifest_version)
    if(NOT _version EQUAL 1)
        message(FATAL_ERROR "cmake/sources.json: manifest_version ${_version} is not understood by this CMake code (expects 1)")
    endif()

    set(_core "")
    set(_separate "")
    set(_components "")
    set(_all "")

    _tessera_json_strings(_public "${_json}" public_headers)
    foreach(_f ${_public})
        list(APPEND _all "${root}/${_f}")
    endforeach()

    string(JSON _count LENGTH "${_json}" components)
    math(EXPR _last "${_count} - 1")
    foreach(_i RANGE ${_last})
        string(JSON _name GET "${_json}" components ${_i} name)
        _tessera_json_strings(_when "${_json}" components ${_i} when)
        _tessera_json_strings(_sources "${_json}" components ${_i} sources)
        _tessera_json_strings(_files "${_json}" components ${_i} files)
        string(JSON _sep ERROR_VARIABLE _err GET "${_json}" components ${_i} separate)
        if(_err)
            set(_sep OFF)
        endif()

        set(_abs_sources "")
        foreach(_s ${_sources})
            list(APPEND _abs_sources "${root}/${_s}")
        endforeach()
        foreach(_f ${_sources} ${_files})
            list(APPEND _all "${root}/${_f}")
        endforeach()

        _tessera_manifest_applies(_applies ${_when})
        if(_sep)
            # Built everywhere; the caller decides whether to link it.
            list(APPEND _separate ${_abs_sources})
        elseif(_applies)
            list(APPEND _core ${_abs_sources})
        endif()
        if(_applies)
            list(APPEND _components "${_name}")
        endif()
    endforeach()

    set(TESSERA_CORE_SOURCES ${_core} PARENT_SCOPE)
    set(TESSERA_CGL_SOURCES ${_separate} PARENT_SCOPE)
    set(TESSERA_COMPONENTS ${_components} PARENT_SCOPE)
    set(TESSERA_ALL_FILES ${_all} PARENT_SCOPE)
endfunction()
