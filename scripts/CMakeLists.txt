# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# The checks of the repository itself rather than of one module: the module layout, the SDK generator, the release scripts, what an
# exported subset of each module does from an empty directory, and the generated compatibility page. Added by the top-level
# CMakeLists.txt when it is the top-level project; not part of any archive (scripts/ is not).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    message(STATUS "Python 3 not found: the repository checks are not registered")
    return()
endif()

# modules/*/module.json: the building blocks, their layers and dependencies (docs/engine-plan.md).
add_test(NAME modules_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-modules.py)
add_test(NAME modules_check_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-modules.py --self-test)
# An exported subset stands alone: archive of the math module only, built and tested from an empty directory (math + context is run by CI's sdk job).
add_test(NAME module_export_math COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/module-smoke.py --modules math)
set_tests_properties(module_export_math PROPERTIES TIMEOUT 300)

# Culling: exported with the math module it needs, from an empty directory; and its C API against the recorded baseline.
add_test(NAME module_export_culling COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/module-smoke.py --modules culling)
set_tests_properties(module_export_culling PROPERTIES TIMEOUT 300)
add_test(NAME abi_check_culling COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/abi-check.py
         --header ${PROJECT_SOURCE_DIR}/modules/culling/include/tcull/tcull.h --baseline ${PROJECT_SOURCE_DIR}/docs/abi/culling.json
         --api-prefix TCULL --symbols tcull)
# Draw: exported with the math and context modules it needs; and its C API against the recorded baseline.
add_test(NAME module_export_draw COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/module-smoke.py --modules draw)
set_tests_properties(module_export_draw PROPERTIES TIMEOUT 600)
add_test(NAME abi_check_draw COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/abi-check.py
         --header ${PROJECT_SOURCE_DIR}/modules/draw/include/tdraw/tdraw.h --baseline ${PROJECT_SOURCE_DIR}/docs/abi/draw.json
         --api-prefix TDRAW --symbols tdraw)
# The source SDK generator: byte-identical rebuilds, contents and hashes, LF-normalised, refuses unlisted/binary/missing files.
add_test(NAME sdk_make_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/make-sdk.py --self-test)
add_test(NAME release_check_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/release-check.py --self-test)
add_test(NAME package_provider_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/package-provider.py --self-test)
add_test(NAME release_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/release-check.py)
# The compatibility-table generator runs on two real tessera-diag outputs (a stored sample per file).
file(GLOB TESSERA_DIAG_SAMPLES ${PROJECT_SOURCE_DIR}/docs/compat-samples/*.json)
# The generated block of docs/compat.md must be what the two current stored runs generate (never hand-edited).
add_test(NAME compat_doc COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/compat-from-diag.py
         ${PROJECT_SOURCE_DIR}/docs/compat-samples/windows-nvidia-rtx3060-0.18.0.json
         ${PROJECT_SOURCE_DIR}/docs/compat-samples/wsl2-mesa-d3d12-0.18.0.json
         --label "Windows 11, NVIDIA GeForce RTX 3060 Laptop (driver 546.30)"
         --label "WSL2 Ubuntu 22.04, Mesa 23.2 over Direct3D 12 (RTX 3060)"
         --check-doc ${PROJECT_SOURCE_DIR}/docs/compat.md)
add_test(NAME compat_generator COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/compat-from-diag.py
         ${TESSERA_DIAG_SAMPLES})
