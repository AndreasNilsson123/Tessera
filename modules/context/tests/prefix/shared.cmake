# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# ctest driver for the other half of the symbol prefix (ROADMAP 13.3): the ROOT CMakeLists.txt, built as a shared library with
# -DTESSERA_SYMBOL_PREFIX=acme_, must export exactly the header's functions under that prefix and nothing under the plain names
# (modules/context/tests/prefix covers the static copies made through tessera-embed.cmake). The same check must fail when told the wrong prefix,
# which proves it can see the difference.
#   cmake -DTESSERA_ROOT=... -DBIN=... -DPYTHON=... [-DABI_CHECK=<abi-check.py; default: the checkout's> -DGENERATOR=... -DCONFIG=... -DCC=... -DCXX=... -DPLATFORM=...] -P shared.cmake
foreach(_v TESSERA_ROOT BIN PYTHON)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "shared.cmake: ${_v} is not set")
    endif()
endforeach()
if(NOT CONFIG)
    set(CONFIG Debug)
endif()
file(TO_CMAKE_PATH "${TESSERA_ROOT}" TESSERA_ROOT)
if(NOT ABI_CHECK)
    # An unpacked source SDK has no scripts: scripts/sdk-smoke.py passes the checkout's.
    set(ABI_CHECK "${TESSERA_ROOT}/scripts/abi-check.py")
endif()

file(REMOVE_RECURSE "${BIN}")
set(_args -S "${TESSERA_ROOT}" -B "${BIN}" -DCMAKE_BUILD_TYPE=${CONFIG}
    -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_TOOLS=OFF -DTESSERA_INSTALL=OFF -DTESSERA_BUILD_SHARED=ON
    -DTESSERA_SYMBOL_PREFIX=acme_)
if(GENERATOR)
    list(APPEND _args -G ${GENERATOR})
endif()
if(CC)
    list(APPEND _args -DCMAKE_C_COMPILER=${CC})
endif()
if(CXX)
    list(APPEND _args -DCMAKE_CXX_COMPILER=${CXX})
endif()
if(PLATFORM)
    list(APPEND _args -A ${PLATFORM})
endif()

function(run what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    set(RUN_RC ${_rc} PARENT_SCOPE)
    set(RUN_OUTPUT "${_out}\n${_err}" PARENT_SCOPE)
endfunction()

run("configure" "${CMAKE_COMMAND}" ${_args})
if(NOT RUN_RC EQUAL 0)
    message(FATAL_ERROR "configure failed:\n${RUN_OUTPUT}")
endif()
run("build" "${CMAKE_COMMAND}" --build "${BIN}" --config ${CONFIG})
if(NOT RUN_RC EQUAL 0)
    message(FATAL_ERROR "build failed:\n${RUN_OUTPUT}")
endif()

# The file name carries the prefix too, so a second copy can sit next to the first.
file(GLOB_RECURSE _libs "${BIN}/*acme_tessera.dll" "${BIN}/libacme_tessera.so" "${BIN}/libacme_tessera.*.dylib"
     "${BIN}/libacme_tessera.dylib")
list(LENGTH _libs _n)
if(_n EQUAL 0)
    message(FATAL_ERROR "the shared library 'acme_tessera' was not built (the file name must carry the prefix)")
endif()
list(GET _libs 0 _lib)

run("abi-check (right prefix)" "${PYTHON}" "${ABI_CHECK}" --lib "${_lib}" --prefix acme_)
if(NOT RUN_RC EQUAL 0)
    message(FATAL_ERROR "the prefixed library's exports are not <prefix>tessera*:\n${RUN_OUTPUT}")
endif()
run("abi-check (no prefix)" "${PYTHON}" "${ABI_CHECK}" --lib "${_lib}")
if(RUN_RC EQUAL 0)
    message(FATAL_ERROR "abi-check accepted a prefixed library without being told the prefix: the check cannot see the difference")
endif()
run("abi-check (wrong prefix)" "${PYTHON}" "${ABI_CHECK}" --lib "${_lib}" --prefix other_)
if(RUN_RC EQUAL 0)
    message(FATAL_ERROR "abi-check accepted the wrong prefix")
endif()
message(STATUS "prefixed shared library ${_lib}: exports are exactly acme_tessera*")
