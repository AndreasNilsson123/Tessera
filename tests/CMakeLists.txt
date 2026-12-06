# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
add_executable(test_abi test_abi.cpp)
target_link_libraries(test_abi PRIVATE Tessera::tessera)
tessera_apply_options(test_abi)
add_test(NAME abi COMMAND test_abi)

# docs/abi-policy.md made executable: the header against docs/abi/baseline.json, and the library's exports against the header.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME abi_check_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/abi-check.py --self-test)
    if(TESSERA_BUILD_SHARED)
        add_test(NAME abi_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/abi-check.py
                 --lib $<TARGET_FILE:tessera>)
    else()
        add_test(NAME abi_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/abi-check.py)
    endif()
    add_test(NAME sources_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-sources.py)
    add_test(NAME sources_check_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-sources.py --self-test)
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
    # The source SDK generator: byte-identical rebuilds, contents and hashes, LF-normalised, refuses unlisted/binary/missing files.
    add_test(NAME sdk_make_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/make-sdk.py --self-test)
    # Every TESSERA_* environment variable is read through one function, so TESSERA_NO_ENV can switch them all off.
    add_test(NAME offline_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-offline.py)
    add_test(NAME offline_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-offline.py --self-test)
    add_test(NAME env_policy COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-env-policy.py)
    add_test(NAME env_policy_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-env-policy.py --self-test)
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
    # The quirk table: every entry has evidence and a test, ids are unique, docs/quirks.md is exactly what the table generates.
    add_test(NAME quirks_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-quirks.py
             --check-doc ${PROJECT_SOURCE_DIR}/docs/quirks.md)
    add_test(NAME compat_generator COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/compat-from-diag.py
             ${TESSERA_DIAG_SAMPLES})
else()
    message(STATUS "Python 3 not found: the ABI baseline and compat generator checks are not registered")
endif()

# Embedding (ROADMAP 13.2): a stand-in parent project vendors this checkout through add_subdirectory and through
# cmake/tessera-embed.cmake, keeps its own C++ level / visibility / CTest / install, and links a C consumer. Needs no GPU.
# The parent is on C++20 when it add_subdirectory()s and on C++17 when it include()s the embed file: both must work, and Tessera is
# C++17 in each. The consumer also checks that the library says what it contains (tesseraGetBuildInfo) and that the environment is
# honoured (TESSERA_BACKEND=bogus is logged), for the platform's default backends.
if(WIN32)
    set(_embed_default_backends 21) # WGL + EGL + SOFTWARE
    set(_embed_native_only 1)       # WGL
elseif(APPLE)
    set(_embed_default_backends 8)  # CGL
    set(_embed_native_only 8)
else()
    set(_embed_default_backends 22) # GLX + EGL + SOFTWARE
    set(_embed_native_only 2)       # GLX
endif()
set(_embed_std_subdirectory 20)
set(_embed_std_embed 17)
function(tessera_add_embed_test name mode parent_std configure_args expect_backends expect_no_env)
    # An optional seventh argument names another stand-in parent project under tests/ (tests/prefix); an optional eighth is more
    # environment for the consumer, NAME=value pairs separated by '|' (see tests/embed/consumer.c).
    set(_src embed)
    if(ARGC GREATER 6)
        set(_src ${ARGV6})
    endif()
    set(_extra_env "")
    if(ARGC GREATER 7)
        set(_extra_env "${ARGV7}")
    endif()
    add_test(NAME ${name}
        COMMAND ${CMAKE_COMMAND}
            -DMODE=${mode}
            -DPARENT_STD=${parent_std}
            "-DCONFIGURE_ARGS=${configure_args}"
            -DEXPECT_BACKENDS=${expect_backends}
            -DEXPECT_NO_ENV=${expect_no_env}
            "-DEXTRA_ENV=${_extra_env}"
            -DPYTHON=${Python3_EXECUTABLE}
            -DABI_CHECK=${PROJECT_SOURCE_DIR}/scripts/abi-check.py
            -DTESSERA_ROOT=${PROJECT_SOURCE_DIR}
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/${_src}
            -DBIN=${CMAKE_CURRENT_BINARY_DIR}/${name}
            -DGENERATOR=${CMAKE_GENERATOR}
            -DCONFIG=$<CONFIG>
            -DCC=${CMAKE_C_COMPILER}
            -DCXX=${CMAKE_CXX_COMPILER}
            -DPLATFORM=${CMAKE_GENERATOR_PLATFORM}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed/run.cmake)
    set_tests_properties(${name} PROPERTIES TIMEOUT 600)
endfunction()
tessera_add_embed_test(embed_subdirectory subdirectory ${_embed_std_subdirectory} "" ${_embed_default_backends} 0)
tessera_add_embed_test(embed_embed embed ${_embed_std_embed} "" ${_embed_default_backends} 0)
# Backend switches (ROADMAP 13.3): EGL left out leaves only the platform's own backend (and no CPU renderer); with every backend
# out and TESSERA_NO_ENV on, the library still links and initialises, reports an empty build, refuses to create a context and
# ignores the environment. The second goes through the root CMakeLists.txt's options, the first through tessera-embed.cmake.
if(NOT APPLE)
    tessera_add_embed_test(embed_without_egl embed ${_embed_std_embed} "-DTESSERA_WITH_EGL=OFF" ${_embed_native_only} 0)
    # ... and the other way round: only EGL (+ the CPU renderer) without the platform's own backend, which is the other stand-in of
    # cross_api.hpp (no GLX / no WGL next to EGL).
    if(WIN32)
        tessera_add_embed_test(embed_egl_only embed ${_embed_std_embed} "-DTESSERA_WITH_WGL=OFF" 20 0)
    else()
        tessera_add_embed_test(embed_egl_only embed ${_embed_std_embed} "-DTESSERA_WITH_GLX=OFF" 20 0)
    endif()
    if(WIN32)
        set(_embed_all_off "-DTESSERA_WITH_WGL=OFF|-DTESSERA_WITH_EGL=OFF|-DTESSERA_NO_ENV=ON")
    else()
        set(_embed_all_off "-DTESSERA_WITH_GLX=OFF|-DTESSERA_WITH_EGL=OFF|-DTESSERA_NO_ENV=ON")
    endif()
else()
    set(_embed_all_off "-DTESSERA_WITH_CGL=OFF|-DTESSERA_NO_ENV=ON")
endif()
tessera_add_embed_test(embed_no_backends_no_env subdirectory ${_embed_std_subdirectory} "${_embed_all_off}" 0 1)

# A port, end to end (ROADMAP 13.5): a vendoring project adds the "null" backend (porting/null_backend) through TESSERA_EXTRA_BACKENDS_HEADER with
# every built-in backend switched off, and the conformance suite runs against it. See docs/porting.md.
if(WIN32)
    set(_extra_off "-DTESSERA_WITH_WGL=OFF|-DTESSERA_WITH_EGL=OFF")
elseif(APPLE)
    set(_extra_off "-DTESSERA_WITH_CGL=OFF")
else()
    set(_extra_off "-DTESSERA_WITH_GLX=OFF|-DTESSERA_WITH_EGL=OFF")
endif()
tessera_add_embed_test(extra_backend_null embed ${_embed_std_embed} "${_extra_off}" 0 0 extra_backend)
# ... and through the root CMakeLists.txt, in a build with the test hooks, so that the suite's context-loss check runs too.
tessera_add_embed_test(extra_backend_null_loss subdirectory ${_embed_std_subdirectory} "${_extra_off}|-DTESSERA_TEST_HOOKS=ON" 0 0 extra_backend)

# FetchContent (ROADMAP 13.7 a): the recipe of docs/sdk.md, with the checkout as the "download". scripts/sdk-smoke.py runs it on the archive.
tessera_add_embed_test(recipe_fetchcontent subdirectory ${_embed_std_subdirectory} "" ${_embed_default_backends} 0 fetchcontent)

# Feature switches (ROADMAP 13.3): the optional parts of the library. The default build has all of them (DXGI: Windows only); a build
# with every one left out reports none, and the consumer checks that the entry points of what is missing answer UNSUPPORTED.
if(WIN32)
    set(_embed_features_default 31) # POOL | WINDOW_ATTACH | DXGI | TRACE | QUIRKS
    set(_embed_features_off "-DTESSERA_WITH_POOL=OFF|-DTESSERA_WITH_WINDOW_ATTACH=OFF|-DTESSERA_WITH_TRACE=OFF|-DTESSERA_WITH_QUIRKS=OFF|-DTESSERA_WITH_DXGI=OFF")
    set(_embed_features_no_pool 30)
    set(_embed_features_no_trace 23)
else()
    set(_embed_features_default 27) # POOL | WINDOW_ATTACH | TRACE | QUIRKS
    set(_embed_features_off "-DTESSERA_WITH_POOL=OFF|-DTESSERA_WITH_WINDOW_ATTACH=OFF|-DTESSERA_WITH_TRACE=OFF|-DTESSERA_WITH_QUIRKS=OFF")
    set(_embed_features_no_pool 26)
    set(_embed_features_no_trace 19)
endif()
tessera_add_embed_test(features_default embed ${_embed_std_embed} "" ${_embed_default_backends} 0 embed
    "TESSERA_EXPECT_FEATURES=${_embed_features_default}")
tessera_add_embed_test(features_all_off subdirectory ${_embed_std_subdirectory} "${_embed_features_off}" ${_embed_default_backends} 0 embed
    "TESSERA_EXPECT_FEATURES=0")
tessera_add_embed_test(features_no_pool embed ${_embed_std_embed} "-DTESSERA_WITH_POOL=OFF" ${_embed_default_backends} 0 embed
    "TESSERA_EXPECT_FEATURES=${_embed_features_no_pool}")
tessera_add_embed_test(features_no_trace embed ${_embed_std_embed} "-DTESSERA_WITH_TRACE=OFF" ${_embed_default_backends} 0 embed
    "TESSERA_EXPECT_FEATURES=${_embed_features_no_trace}")

# Loader defaults (ROADMAP 13.3): a backend list and library paths baked into the build. TESSERA_BACKEND is still stronger than
# the baked-in list (the first leg: the consumer's environment check sets TESSERA_BACKEND=bogus and must see it honoured), and
# under TESSERA_NO_ENV only the baked-in list is left (the second). A library path that does not load is not replaced by the
# system's: the backend is unavailable and the request fails with UNSUPPORTED.
set(_embed_pinned_log "TESSERA_DEFAULT_BACKENDS: no backend named 'bogus_default'")
tessera_add_embed_test(defaults_backend_list embed ${_embed_std_embed} "-DTESSERA_DEFAULT_BACKENDS=bogus_default"
    ${_embed_default_backends} 0 embed
    "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=${_embed_pinned_log}|TESSERA_EXPECT_UNSUPPORTED=1")
tessera_add_embed_test(defaults_backend_list_no_env embed ${_embed_std_embed}
    "-DTESSERA_DEFAULT_BACKENDS=bogus_default|-DTESSERA_NO_ENV=ON" ${_embed_default_backends} 1 embed
    "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=${_embed_pinned_log}|TESSERA_EXPECT_UNSUPPORTED=1")
if(WIN32)
    tessera_add_embed_test(defaults_library_pinned embed ${_embed_std_embed}
        "-DTESSERA_DEFAULT_BACKENDS=egl|-DTESSERA_DEFAULT_EGL_LIBRARY=C:/tessera-test-nonexistent/libEGL.dll"
        ${_embed_default_backends} 0 embed
        "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=TESSERA_DEFAULT_EGL_LIBRARY=C:/tessera-test-nonexistent/libEGL.dll could not be loaded|TESSERA_EXPECT_UNSUPPORTED=1")
elseif(APPLE)
    tessera_add_embed_test(defaults_library_pinned embed ${_embed_std_embed}
        "-DTESSERA_DEFAULT_BACKENDS=cgl|-DTESSERA_DEFAULT_CGL_LIBRARY=/tessera-test-nonexistent/OpenGL"
        ${_embed_default_backends} 0 embed
        "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=CGL backend unavailable: cannot load /tessera-test-nonexistent/OpenGL|TESSERA_EXPECT_UNSUPPORTED=1")
else()
    tessera_add_embed_test(defaults_library_pinned embed ${_embed_std_embed}
        "-DTESSERA_DEFAULT_BACKENDS=egl|-DTESSERA_DEFAULT_EGL_LIBRARY=/tessera-test-nonexistent/libEGL.so.1"
        ${_embed_default_backends} 0 embed
        "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=TESSERA_DEFAULT_EGL_LIBRARY=/tessera-test-nonexistent/libEGL.so.1 could not be loaded|TESSERA_EXPECT_UNSUPPORTED=1")
    tessera_add_embed_test(defaults_glx_library_pinned embed ${_embed_std_embed}
        "-DTESSERA_DEFAULT_BACKENDS=glx|-DTESSERA_DEFAULT_GLX_LIBRARY=/tessera-test-nonexistent/libGL.so.1"
        ${_embed_default_backends} 0 embed
        "TESSERA_EXPECT_PINNED=1|TESSERA_EXPECT_LOG=X11 backend unavailable: TESSERA_DEFAULT_GLX_LIBRARY could not be loaded|TESSERA_EXPECT_UNSUPPORTED=1")
endif()

# Symbol prefix (ROADMAP 13.3): four copies of Tessera in one process, three static in the executable and one inside a plugin
# DLL/shared object, each with its own prefix (tests/prefix). On a machine with a driver the copies also make, use and destroy
# contexts against each other.
tessera_add_embed_test(prefix_four_copies embed ${_embed_std_embed} "" ${_embed_default_backends} 0 prefix)
set_tests_properties(prefix_four_copies PROPERTIES ENVIRONMENT "TESSERA_SMOKE_CONTEXT=1")
# The build without CMake (ROADMAP 13.2): cmake/build-recipe.py prints the compiler lines for the manifest, and tests/recipe/run.py runs
# exactly those (no CMake in between), links the embed test's consumer against the result and runs it. A compiler that is not installed
# skips the test (exit code 77) instead of failing it.
if(Python3_Interpreter_FOUND)
    add_test(NAME recipe_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/cmake/build-recipe.py --self-test)
    function(tessera_add_recipe_test name compiler expect_backends)
        add_test(NAME ${name}
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/recipe/run.py
                --root ${PROJECT_SOURCE_DIR} --compiler ${compiler}
                --work ${CMAKE_CURRENT_BINARY_DIR}/${name} --expect-backends ${expect_backends}
                --expect-features ${_embed_features_default} ${ARGN})
        set_tests_properties(${name} PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    endfunction()
    # The strict-warning sets (ROADMAP 13.4): what an embedder who builds Tessera under their own, stricter flags will see. Each is
    # spelled out (not -Weverything) so that a newer compiler does not break the build with a warning group that did not exist
    # yet. Left out on purpose: -Wc++98-compat* and -Wpre-c++17-compat (the source is C++17), -Wpadded, -Wweak-vtables,
    # -Wexit-time-destructors and -Wglobal-constructors (layout and start-up costs, not defects) and, for gcc, -Wuseless-cast (the
    # casts are needed on other targets: long is 32 bits on Windows and 64 on Linux).
    function(tessera_flag_args out)
        set(_args "")
        foreach(_f ${ARGN})
            list(APPEND _args "--cxxflag=${_f}")
        endforeach()
        set(${out} "${_args}" PARENT_SCOPE)
    endfunction()
    tessera_flag_args(_strict_gcc -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast -Wcast-align
        -Wcast-qual -Wnon-virtual-dtor -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
        -Wduplicated-cond -Wduplicated-branches -Wlogical-op -Wundef -Wzero-as-null-pointer-constant -Wextra-semi
        -Wmissing-declarations -Wredundant-decls -Wswitch-enum -Werror)
    tessera_flag_args(_strict_clang -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast -Wcast-align
        -Wcast-qual -Wnon-virtual-dtor -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
        -Wundef -Wzero-as-null-pointer-constant -Wextra-semi -Wmissing-prototypes -Wswitch-enum -Wcomma
        -Wunreachable-code-aggressive -Wthread-safety -Wunused-template -Wcovered-switch-default -Wdeprecated
        -Wmissing-variable-declarations -Wnewline-eof -Wshadow-all -Wconditional-uninitialized -Wloop-analysis
        -Wunused-exception-parameter -Wunused-member-function -Wrange-loop-analysis -Werror)
    tessera_flag_args(_strict_msvc /W4 /WX /analyze /external:anglebrackets /external:W0)
    if(WIN32)
        tessera_add_recipe_test(recipe_msvc_strict msvc ${_embed_default_backends} ${_strict_msvc})
        tessera_add_recipe_test(recipe_msvc_static msvc ${_embed_default_backends})
        tessera_add_recipe_test(recipe_msvc_unity msvc ${_embed_default_backends} --unity)
        tessera_add_recipe_test(recipe_msvc_shared msvc ${_embed_default_backends} --kind shared)
        tessera_add_recipe_test(recipe_msvc_deterministic msvc ${_embed_default_backends} --deterministic)
        # Without RTTI (/GR-): the backends no longer use dynamic_cast (ROADMAP 13.4)
        tessera_add_recipe_test(recipe_msvc_no_rtti msvc ${_embed_default_backends} --cxxflag=/GR- --cxxflag=/we4541)
        # Other targets (ROADMAP 13.4): 32-bit Windows is built and RUN (it works on a 64-bit Windows); ARM64 only built and linked.
        tessera_add_recipe_test(recipe_msvc_x86 msvc ${_embed_default_backends} --arch x86)
        tessera_add_recipe_test(recipe_msvc_arm64 msvc ${_embed_default_backends} --arch arm64 --no-run)
        tessera_add_recipe_test(recipe_msvc_without_egl msvc ${_embed_native_only} --define TESSERA_WITH_EGL=0 --define TESSERA_NO_ENV)
        # clang-cl takes MSVC's command lines; its /W4 is clang's warning set, which finds what cl's does not.
        tessera_add_recipe_test(recipe_clangcl_static msvc ${_embed_default_backends} --cxx clang-cl)
        tessera_add_recipe_test(recipe_clangcl_strict msvc ${_embed_default_backends} --cxx clang-cl --cxxflag=/W4 --cxxflag=/WX
            --cxxflag=-Wcast-function-type) # newer clang-cl has this in /W4; say it so that older ones check it too
        tessera_add_recipe_test(recipe_clangcl_shared msvc ${_embed_default_backends} --cxx clang-cl --kind shared)
    elseif(APPLE)
        tessera_add_recipe_test(recipe_clang_static clang ${_embed_default_backends})
        tessera_add_recipe_test(recipe_clang_unity clang ${_embed_default_backends} --unity)
        tessera_add_recipe_test(recipe_clang_shared clang ${_embed_default_backends} --kind shared)
        # One library for Apple Silicon and Intel; the consumer runs the host's half.
        tessera_add_recipe_test(recipe_clang_universal clang ${_embed_default_backends} --machine-flag=-arch
            --machine-flag=arm64 --machine-flag=-arch --machine-flag=x86_64)
    else()
        tessera_add_recipe_test(recipe_gcc_strict gcc ${_embed_default_backends} ${_strict_gcc})
        tessera_add_recipe_test(recipe_clang_strict clang ${_embed_default_backends} ${_strict_clang})
        tessera_add_recipe_test(recipe_gcc_static gcc ${_embed_default_backends})
        tessera_add_recipe_test(recipe_gcc_unity gcc ${_embed_default_backends} --unity)
        tessera_add_recipe_test(recipe_gcc_shared gcc ${_embed_default_backends} --kind shared)
        tessera_add_recipe_test(recipe_gcc_deterministic gcc ${_embed_default_backends} --deterministic)
        tessera_add_recipe_test(recipe_gcc_unity_deterministic gcc ${_embed_default_backends} --unity --deterministic)
        tessera_add_recipe_test(recipe_gcc_no_rtti gcc ${_embed_default_backends} --cxxflag=-fno-rtti)
        # Other targets (ROADMAP 13.4): built and linked, never run here. A target whose C++ library is not installed is skipped.
        tessera_add_recipe_test(recipe_gcc_aarch64 gcc ${_embed_default_backends} --cxx aarch64-linux-gnu-g++ --cc aarch64-linux-gnu-gcc
            --ar aarch64-linux-gnu-ar --no-run)
        tessera_add_recipe_test(recipe_gcc_m32 gcc ${_embed_default_backends} --machine-flag=-m32)
        tessera_add_recipe_test(recipe_gcc_without_egl gcc ${_embed_native_only} --define TESSERA_WITH_EGL=0 --define TESSERA_NO_ENV)
        tessera_add_recipe_test(recipe_clang_static clang ${_embed_default_backends})
        tessera_add_recipe_test(recipe_clang_unity clang ${_embed_default_backends} --unity)
        tessera_add_recipe_test(recipe_clang_deterministic clang ${_embed_default_backends} --deterministic)
        tessera_add_recipe_test(recipe_clang_no_rtti clang ${_embed_default_backends} --cxxflag=-fno-rtti)
    endif()
endif()

# Linking modes (ROADMAP 13.3): the third one, a static copy inside a shared library that re-exports the C API (the other two are
# tests/embed: static into a program, and prefix_four_copies: static into a plugin library with hidden symbols).
if(Python3_Interpreter_FOUND)
    tessera_add_embed_test(linking_reexport embed ${_embed_std_embed} "" ${_embed_default_backends} 0 reexport)
endif()
if(Python3_Interpreter_FOUND)
    # ... and the root CMakeLists.txt with a prefix: a shared library whose file name and exports carry it.
    add_test(NAME prefix_shared_exports
        COMMAND ${CMAKE_COMMAND}
            -DTESSERA_ROOT=${PROJECT_SOURCE_DIR}
            -DBIN=${CMAKE_CURRENT_BINARY_DIR}/prefix_shared_exports
            -DPYTHON=${Python3_EXECUTABLE}
            -DGENERATOR=${CMAKE_GENERATOR}
            -DCONFIG=$<CONFIG>
            -DCC=${CMAKE_C_COMPILER}
            -DCXX=${CMAKE_CXX_COMPILER}
            -DPLATFORM=${CMAKE_GENERATOR_PLATFORM}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/prefix/shared.cmake)
    set_tests_properties(prefix_shared_exports PROPERTIES TIMEOUT 600)
endif()

# The conformance suite (ROADMAP 13.5): what every backend must do, through the public C API only. One C file that a port compiles
# against its own library (docs/porting.md); here it runs against the backends this build contains, on this machine's drivers.
add_executable(tessera_conformance ${PROJECT_SOURCE_DIR}/porting/conformance/tessera_conformance.c)
target_link_libraries(tessera_conformance PRIVATE Tessera::tessera)
tessera_apply_options(tessera_conformance)
add_test(NAME conformance COMMAND tessera_conformance --json ${CMAKE_CURRENT_BINARY_DIR}/conformance.json)
set_tests_properties(conformance PROPERTIES LABELS gpu TIMEOUT 600 SKIP_RETURN_CODE 77)

# The public header must stay valid C99 (compiled as C, not C++).
add_executable(test_header_c header_c.c)
target_link_libraries(test_header_c PRIVATE Tessera::tessera)
tessera_apply_options(test_header_c)
add_test(NAME header_c COMMAND test_header_c)
if(WIN32 AND TESSERA_BUILD_SHARED)
    add_custom_command(TARGET test_header_c POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_header_c>)
endif()

# On Windows the test must find tessera.dll next to it.
if(WIN32 AND TESSERA_BUILD_SHARED)
    add_custom_command(TARGET test_abi POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_abi>)
endif()

# White-box core tests: compile against the core objects directly (internals are hidden in the DLL).
add_executable(test_core test_core.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_core PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
target_compile_definitions(test_core PRIVATE TESSERA_STATIC)
target_link_libraries(test_core PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_core PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_core)
add_test(NAME core COMMAND test_core)

# The framebuffer-format ranking, the relaxed/accelerated facts, the attempt trace and the enumeration entry points (ADR 0019),
# on a fake backend: white-box like test_core.
add_executable(test_formats test_formats.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_formats PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
target_compile_definitions(test_formats PRIVATE TESSERA_STATIC)
target_link_libraries(test_formats PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_formats PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_formats)
add_test(NAME formats COMMAND test_formats)

# The driver quirk table: invariants, matching, version ranges, TESSERA_QUIRKS switches (ADR 0020). White-box, no GPU.
add_executable(test_quirks test_quirks.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_quirks PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
target_compile_definitions(test_quirks PRIVATE TESSERA_STATIC)
target_link_libraries(test_quirks PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_quirks PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_quirks)
add_test(NAME quirks COMMAND test_quirks)

# Seeded fuzzing of config structs, handles, struct sizes, proc names and version strings (see the file header).
add_executable(test_fuzz test_fuzz.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_fuzz PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
target_compile_definitions(test_fuzz PRIVATE TESSERA_STATIC)
target_link_libraries(test_fuzz PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_fuzz PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_fuzz)
add_test(NAME fuzz COMMAND test_fuzz)
set_tests_properties(fuzz PROPERTIES TIMEOUT 300)

# WGL integration test: public API only, against the real DLL, with a raw WGL context as the "other library".
if(WIN32 AND TESSERA_BUILD_SHARED)
    add_executable(test_wgl test_wgl.cpp)
    target_link_libraries(test_wgl PRIVATE Tessera::tessera opengl32 gdi32 user32 dxgi)
    tessera_apply_options(test_wgl)
    add_custom_command(TARGET test_wgl POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_wgl>)
    add_test(NAME wgl COMMAND test_wgl)

    # OpenGL <-> Direct3D 11 shared texture through the native handles and proc addresses (WGL_NV_DX_interop2): proves the
    # interop primitives without Tessera having an interop API. Skips (77) where the extension or a matching adapter is missing.
    add_executable(test_dxinterop test_dxinterop.cpp)
    target_link_libraries(test_dxinterop PRIVATE Tessera::tessera opengl32 d3d11 dxgi)
    tessera_apply_options(test_dxinterop)
    add_custom_command(TARGET test_dxinterop POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_dxinterop>)
    add_test(NAME dxinterop COMMAND test_dxinterop)
    set_tests_properties(dxinterop PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
    # Needs a real OpenGL driver: excluded from the default (hosted-runner) test preset.
    set_tests_properties(wgl PROPERTIES LABELS "gpu" TIMEOUT 180)
endif()

# Fault injection against the real backends (the counterpart of the CGL fake-driver sweep): wraps the driver entry points the
# backends call, fails each one in turn, and checks error codes, leaks and the other library's context. White-box (links the core
# objects); needs a real driver, exits 77 without one. One backend per process on Linux.
if(WIN32 OR (UNIX AND NOT APPLE))
    add_executable(test_fault test_fault.cpp $<TARGET_OBJECTS:tessera_core>)
    target_include_directories(test_fault PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
    target_compile_definitions(test_fault PRIVATE TESSERA_STATIC)
    target_link_libraries(test_fault PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(test_fault PRIVATE gdi32 user32)
        add_test(NAME fault_wgl COMMAND test_fault)
        set_tests_properties(fault_wgl PROPERTIES LABELS "gpu;fault" TIMEOUT 1500 SKIP_RETURN_CODE 77)
    else()
        add_test(NAME fault_glx COMMAND test_fault glx)
        add_test(NAME fault_egl COMMAND test_fault egl)
        set_tests_properties(fault_glx fault_egl PROPERTIES LABELS "gpu;fault" TIMEOUT 1500 SKIP_RETURN_CODE 77)
    endif()
    tessera_apply_options(test_fault)
endif()

# Linux counterpart of dxinterop: an EGLImage handed from one Tessera context to another through the native handles and proc
# addresses (EGL_KHR_gl_texture_2D_image + GL_OES_EGL_image). Skips (77) where the extensions are missing.
if(UNIX AND NOT APPLE AND TESSERA_BUILD_SHARED)
    add_executable(test_eglimage test_eglimage.cpp)
    target_link_libraries(test_eglimage PRIVATE Tessera::tessera)
    tessera_apply_options(test_eglimage)
    # A host that initialised the EGL display first (a fresh process, so its own executable).
    add_executable(test_egl_host_first test_egl_host_first.cpp)
    target_link_libraries(test_egl_host_first PRIVATE Tessera::tessera ${CMAKE_DL_LIBS})
    tessera_apply_options(test_egl_host_first)
    add_test(NAME egl_host_first COMMAND test_egl_host_first)
    set_tests_properties(egl_host_first PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
    add_test(NAME eglimage COMMAND test_eglimage)
    set_tests_properties(eglimage PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# The software backend (ADR 0015): the CPU renderer by name, and on Windows EGL on ANGLE. Linux needs a Mesa with its software device
# (llvmpipe); Windows needs an ANGLE build: -DTESSERA_ANGLE_DIR=<folder with libEGL.dll, libGLESv2.dll, d3dcompiler_47.dll>
# (Chrome, Edge and Electron ship one). Exits 77 (skipped) where there is none.
set(TESSERA_ANGLE_DIR "" CACHE PATH "A folder with an ANGLE build (libEGL.dll and its dependencies) for the EGL-on-Windows tests")
if(TESSERA_BUILD_SHARED AND ((UNIX AND NOT APPLE) OR (WIN32 AND TESSERA_ANGLE_DIR)))
    add_executable(test_software test_software.cpp)
    target_link_libraries(test_software PRIVATE Tessera::tessera)
    tessera_apply_options(test_software)
    if(WIN32)
        add_custom_command(TARGET test_software POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_software>)
        add_test(NAME software COMMAND test_software software)
        add_test(NAME angle_egl COMMAND test_software egl)
        set_tests_properties(software angle_egl PROPERTIES LABELS "gpu" TIMEOUT 180 SKIP_RETURN_CODE 77
            ENVIRONMENT "TESSERA_EGL_LIBRARY=${TESSERA_ANGLE_DIR}/libEGL.dll")
    else()
        add_test(NAME software COMMAND test_software software)
        set_tests_properties(software PROPERTIES LABELS "gpu" TIMEOUT 180 SKIP_RETURN_CODE 77)
    endif()
endif()

# Version negotiation against the real driver of whichever backend this machine has (ADR 0016); exits 77 where none works.
if(TESSERA_BUILD_SHARED)
    add_executable(test_versions test_versions.cpp)
    target_link_libraries(test_versions PRIVATE Tessera::tessera)
    tessera_apply_options(test_versions)
    if(WIN32)
        add_custom_command(TARGET test_versions POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_versions>)
    endif()
    add_test(NAME versions COMMAND test_versions)
    set_tests_properties(versions PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# Coverage-guided fuzzing (libFuzzer). Needs clang: configure with the `fuzz` preset, which compiles everything with
# -fsanitize=fuzzer-no-link,address,undefined; the targets add the fuzzer runtime. Run: tests/fuzz/corpus/<target> holds the seeds.
if(TESSERA_BUILD_FUZZERS)
    foreach(_fuzz fuzz_api fuzz_glversion)
        add_executable(${_fuzz} fuzz/${_fuzz}.cpp $<TARGET_OBJECTS:tessera_core>)
        target_include_directories(${_fuzz} PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
        target_compile_definitions(${_fuzz} PRIVATE TESSERA_STATIC)
        target_link_libraries(${_fuzz} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
        target_compile_options(${_fuzz} PRIVATE -fsanitize=fuzzer-no-link)
        target_link_options(${_fuzz} PRIVATE -fsanitize=fuzzer)
        tessera_apply_options(${_fuzz})
    endforeach()
endif()

# Create/use/destroy loops with leak tracking (handles, GDI/USER objects, fds, memory). Real driver; exits 77 without one.
# Scale with TESSERA_SOAK_CYCLES / TESSERA_SOAK_SECONDS (see the file header); the default is a ~1 minute smoke run.
if(TESSERA_BUILD_SHARED AND (WIN32 OR (UNIX AND NOT APPLE)))
    add_executable(test_soak test_soak.cpp)
    target_link_libraries(test_soak PRIVATE Tessera::tessera Threads::Threads)
    tessera_apply_options(test_soak)
    if(WIN32)
        add_custom_command(TARGET test_soak POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:test_soak>)
    endif()
    add_test(NAME soak COMMAND test_soak)
    # The soak sets its own duration (TESSERA_SOAK_SECONDS, up to the 24 h run), so ctest must not cut it short.
    set_tests_properties(soak PROPERTIES LABELS "gpu;soak" TIMEOUT 100000 SKIP_RETURN_CODE 77)
endif()

# GLX integration test: public API only, against the real shared library, with a raw GLX context on its own X
# connection as the "other library". Needs an X server (Xvfb is enough); exits 77 = skipped without one.
if(UNIX AND NOT APPLE AND TESSERA_BUILD_SHARED)
    add_executable(test_glx test_glx.cpp)
    target_include_directories(test_glx PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src)
    target_link_libraries(test_glx PRIVATE Tessera::tessera Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_glx)
    add_test(NAME glx COMMAND test_glx)
    # Whether the host called XInitThreads first, in two fresh processes (see the comment in test_glx.cpp).
    add_test(NAME glx_xinitthreads_host COMMAND test_glx --xinitthreads=host)
    add_test(NAME glx_xinitthreads_none COMMAND test_glx --xinitthreads=none)
    set_tests_properties(glx_xinitthreads_host glx_xinitthreads_none PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
    set_tests_properties(glx PROPERTIES LABELS "gpu" TIMEOUT 180 SKIP_RETURN_CODE 77)
endif()

# EGL integration test: public API only (backend forced to EGL), with raw EGL contexts as the "other library".
# Needs an EGL implementation with a headless platform (Mesa surfaceless); exits 77 = skipped without one.
if(UNIX AND NOT APPLE AND TESSERA_BUILD_SHARED)
    add_executable(test_egl test_egl.cpp)
    target_include_directories(test_egl PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src)
    target_link_libraries(test_egl PRIVATE Tessera::tessera Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_egl)
    add_test(NAME egl COMMAND test_egl)
    set_tests_properties(egl PROPERTIES LABELS "gpu" TIMEOUT 180 SKIP_RETURN_CODE 77)

    # Windows of a caller's window system through EGL: an X11 window and a Wayland surface, both made by the test itself.
    add_executable(test_eglwindow test_eglwindow.cpp)
    target_link_libraries(test_eglwindow PRIVATE Tessera::tessera Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_eglwindow)
    add_test(NAME eglwindow_x11 COMMAND test_eglwindow x11)
    add_test(NAME eglwindow_wayland COMMAND test_eglwindow wayland)
    set_tests_properties(eglwindow_x11 eglwindow_wayland PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# macOS backend logic, run against a fake OpenGL.framework (tests/fake_cgl.cpp) on any POSIX platform. Verifies the
# backend's own behaviour, not Apple's: real-hardware behaviour needs a Mac.
if(UNIX)
    add_library(fake_cgl SHARED fake_cgl.cpp)
    tessera_apply_options(fake_cgl)

    add_executable(test_cgl_fake test_cgl_fake.cpp $<TARGET_OBJECTS:tessera_core> $<TARGET_OBJECTS:tessera_cgl>)
    add_dependencies(test_cgl_fake fake_cgl)
    target_include_directories(test_cgl_fake PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src ${PROJECT_SOURCE_DIR}/modules/context/include)
    target_compile_definitions(test_cgl_fake PRIVATE TESSERA_STATIC FAKE_CGL_PATH=\"$<TARGET_FILE:fake_cgl>\")
    target_link_libraries(test_cgl_fake PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_cgl_fake)
    add_test(NAME cgl_fake COMMAND test_cgl_fake)
    # The library is missing / is not OpenGL.framework: a clean UNSUPPORTED (each needs its own process: the framework
    # is loaded once per process).
    add_test(NAME cgl_missing_library COMMAND test_cgl_fake --missing-library)
    add_test(NAME cgl_wrong_library COMMAND test_cgl_fake --wrong-library)
    set_tests_properties(cgl_missing_library cgl_wrong_library PROPERTIES TIMEOUT 60)
    set_tests_properties(cgl_fake PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# Real OpenGL.framework smoke test (macOS only; never run so far - see the header of test_cgl.cpp).
if(APPLE AND TESSERA_BUILD_SHARED)
    add_executable(test_cgl test_cgl.cpp)
    target_include_directories(test_cgl PRIVATE ${PROJECT_SOURCE_DIR}/modules/context/src)
    target_link_libraries(test_cgl PRIVATE Tessera::tessera Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_cgl)
    add_test(NAME cgl COMMAND test_cgl)
    set_tests_properties(cgl PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

set_tests_properties(abi core header_c PROPERTIES TIMEOUT 60)
