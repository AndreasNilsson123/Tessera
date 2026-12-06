# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# ctest driver for `cxx_standard`: each target in TARGETS (separated by '|') compiles one Tessera unit as C++14 and must FAIL with
# the message from modules/context/include/tessera/tessera_export.h.
#   cmake -DBUILD_DIR=... -DCONFIG=... -DTARGETS=a|b|c -P cxx14_probe.cmake
if(NOT CONFIG)
    set(CONFIG Debug)
endif()
string(REPLACE "|" ";" _targets "${TARGETS}")
set(_n 0)
foreach(_t ${_targets})
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${BUILD_DIR}" --target ${_t} --config ${CONFIG}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(_rc EQUAL 0)
        message(FATAL_ERROR "${_t}: a Tessera compile unit was accepted as C++14; it must be refused")
    endif()
    if(NOT "${_out}${_err}" MATCHES "needs C[+][+]17")
        message(FATAL_ERROR "${_t}: refused, but not with the C++17 message from tessera_export.h:\n${_out}\n${_err}")
    endif()
    math(EXPR _n "${_n} + 1")
endforeach()
message(STATUS "cxx_standard: all ${_n} compile units are refused as C++14 with the clear message")
