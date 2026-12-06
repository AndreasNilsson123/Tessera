# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# ctest driver for modules/context/tests/embed: configure the stand-in parent project against this checkout, build it, run its consumer, and
# check that `cmake --install` of the parent installs nothing of Tessera's.
#   cmake -DMODE=... -DTESSERA_ROOT=... -DSRC=... -DBIN=... [-DPARENT_STD=17|20 -DCONFIGURE_ARGS=a|b -DEXPECT_BACKENDS=n -DEXPECT_NO_ENV=0|1 -DEXTRA_ENV=NAME=value|NAME=value -DPYTHON=... -DABI_CHECK=... -DGENERATOR=... -DCONFIG=... -DCC=... -DCXX=... -DPLATFORM=...] -P run.cmake
# TESSERA_ROOT may be a full checkout or an unpacked source SDK (scripts/sdk-smoke.py does the latter).
foreach(_v MODE TESSERA_ROOT SRC BIN)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "run.cmake: ${_v} is not set")
    endif()
endforeach()

# A Windows path with backslashes ends up inside strings that CMake parses again (generated files, target properties): forward slashes only.
file(TO_CMAKE_PATH "${TESSERA_ROOT}" TESSERA_ROOT)

# A single-configuration generator (Makefiles, Ninja) built without CMAKE_BUILD_TYPE has no configuration name.
if(NOT CONFIG)
    set(CONFIG Debug)
endif()

file(REMOVE_RECURSE "${BIN}")
set(_args -S "${SRC}" -B "${BIN}" -DTESSERA_ROOT=${TESSERA_ROOT} -DMODE=${MODE} -DCMAKE_BUILD_TYPE=${CONFIG})
if(GENERATOR)
    list(APPEND _args -G ${GENERATOR})
endif()
if(CC)
    list(APPEND _args -DCMAKE_C_COMPILER=${CC})
endif()
if(CXX)
    list(APPEND _args -DCMAKE_CXX_COMPILER=${CXX})
endif()
if(PARENT_STD)
    list(APPEND _args -DPARENT_STD=${PARENT_STD})
endif()
# Extra configure arguments for the parent project, separated by '|' (the backend switches, TESSERA_NO_ENV).
if(CONFIGURE_ARGS)
    string(REPLACE "|" ";" _extra "${CONFIGURE_ARGS}")
    list(APPEND _args ${_extra})
endif()
# What the consumer must find in the library it was linked with (see consumer.c).
if(DEFINED EXPECT_BACKENDS)
    set(ENV{TESSERA_EXPECT_BACKENDS} "${EXPECT_BACKENDS}")
endif()
if(DEFINED EXPECT_NO_ENV)
    set(ENV{TESSERA_EXPECT_NO_ENV} "${EXPECT_NO_ENV}")
endif()
# More variables for the consumer, NAME=value pairs separated by '|' (TESSERA_EXPECT_PINNED, TESSERA_EXPECT_LOG, ...).
if(EXTRA_ENV)
    string(REPLACE "|" ";" _pairs "${EXTRA_ENV}")
    foreach(_pair ${_pairs})
        string(FIND "${_pair}" "=" _eq)
        if(_eq LESS 1)
            message(FATAL_ERROR "run.cmake: EXTRA_ENV entry '${_pair}' is not NAME=value")
        endif()
        string(SUBSTRING "${_pair}" 0 ${_eq} _name)
        math(EXPR _from "${_eq} + 1")
        string(SUBSTRING "${_pair}" ${_from} -1 _value)
        set(ENV{${_name}} "${_value}")
    endforeach()
endif()
if(PLATFORM)
    list(APPEND _args -A ${PLATFORM})
endif()

function(run what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${what} failed (${_rc}):\n${_out}\n${_err}")
    endif()
    set(RUN_OUTPUT "${_out}" PARENT_SCOPE)
endfunction()

run("configure (${MODE})" "${CMAKE_COMMAND}" ${_args})
run("build (${MODE})" "${CMAKE_COMMAND}" --build "${BIN}" --config ${CONFIG})

file(READ "${BIN}/consumer_path_${CONFIG}.txt" _consumer)
string(STRIP "${_consumer}" _consumer)
run("consumer (${MODE})" "${_consumer}")
message(STATUS "${RUN_OUTPUT}")

# A parent that builds a shared library of its own with Tessera inside (modules/context/tests/reexport) says so: its exports must be exactly the
# header's functions.
if(PYTHON AND ABI_CHECK AND EXISTS "${BIN}/shared_lib_path_${CONFIG}.txt")
    file(READ "${BIN}/shared_lib_path_${CONFIG}.txt" _shared)
    string(STRIP "${_shared}" _shared)
    run("abi-check of ${_shared}" "${PYTHON}" "${ABI_CHECK}" --lib "${_shared}")
    message(STATUS "${RUN_OUTPUT}")
endif()

# The parent's own `install` must not pick up Tessera's headers, library or CMake package.
set(_prefix "${BIN}/install-prefix")
run("install (${MODE})" "${CMAKE_COMMAND}" --install "${BIN}" --config ${CONFIG} --prefix "${_prefix}")
file(GLOB_RECURSE _installed "${_prefix}/*")
foreach(_f ${_installed})
    if(_f MATCHES "[Tt]essera")
        message(FATAL_ERROR "embedding Tessera put '${_f}' into the parent's install tree")
    endif()
endforeach()
# And CPack must not have been configured by a subproject.
if(EXISTS "${BIN}/tessera/CPackConfig.cmake" OR EXISTS "${BIN}/CPackConfig.cmake")
    message(FATAL_ERROR "embedding Tessera configured CPack in the parent's build tree")
endif()
message(STATUS "embed check (${MODE}) passed")
