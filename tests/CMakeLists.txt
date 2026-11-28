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
    # The source SDK generator: byte-identical rebuilds, contents and hashes, LF-normalised, refuses unlisted/binary/missing files.
    add_test(NAME sdk_make_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/make-sdk.py --self-test)
    # Every TESSERA_* environment variable is read through one function, so TESSERA_NO_ENV can switch them all off.
    add_test(NAME env_policy COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-env-policy.py)
    add_test(NAME env_policy_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-env-policy.py --self-test)
    add_test(NAME release_check_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/release-check.py --self-test)
    add_test(NAME package_provider_selftest COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/package-provider.py --self-test)
    add_test(NAME release_check COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/release-check.py)
    # The compatibility-table generator runs on two real tessera-diag outputs (a stored sample per file).
    file(GLOB TESSERA_DIAG_SAMPLES ${PROJECT_SOURCE_DIR}/docs/compat-samples/*.json)
    # The generated block of docs/compat.md must be what the two current stored runs generate (never hand-edited).
    add_test(NAME compat_doc COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/compat-from-diag.py
             ${PROJECT_SOURCE_DIR}/docs/compat-samples/windows-nvidia-rtx3060-0.16.0.json
             ${PROJECT_SOURCE_DIR}/docs/compat-samples/wsl2-mesa-d3d12-0.16.0.json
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
    add_test(NAME ${name}
        COMMAND ${CMAKE_COMMAND}
            -DMODE=${mode}
            -DPARENT_STD=${parent_std}
            "-DCONFIGURE_ARGS=${configure_args}"
            -DEXPECT_BACKENDS=${expect_backends}
            -DEXPECT_NO_ENV=${expect_no_env}
            -DTESSERA_ROOT=${PROJECT_SOURCE_DIR}
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/embed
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
target_include_directories(test_core PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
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
target_include_directories(test_formats PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(test_formats PRIVATE TESSERA_STATIC)
target_link_libraries(test_formats PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_formats PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_formats)
add_test(NAME formats COMMAND test_formats)

# The driver quirk table: invariants, matching, version ranges, TESSERA_QUIRKS switches (ADR 0020). White-box, no GPU.
add_executable(test_quirks test_quirks.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_quirks PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(test_quirks PRIVATE TESSERA_STATIC)
target_link_libraries(test_quirks PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(test_quirks PRIVATE gdi32 user32)
endif()
tessera_apply_options(test_quirks)
add_test(NAME quirks COMMAND test_quirks)

# Seeded fuzzing of config structs, handles, struct sizes, proc names and version strings (see the file header).
add_executable(test_fuzz test_fuzz.cpp $<TARGET_OBJECTS:tessera_core> ${TESSERA_PLATFORM_OBJECTS})
target_include_directories(test_fuzz PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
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
    target_include_directories(test_fault PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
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
        target_include_directories(${_fuzz} PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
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
    target_include_directories(test_glx PRIVATE ${PROJECT_SOURCE_DIR}/src)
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
    target_include_directories(test_egl PRIVATE ${PROJECT_SOURCE_DIR}/src)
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
    target_include_directories(test_cgl_fake PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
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
    target_include_directories(test_cgl PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(test_cgl PRIVATE Tessera::tessera Threads::Threads ${CMAKE_DL_LIBS})
    tessera_apply_options(test_cgl)
    add_test(NAME cgl COMMAND test_cgl)
    set_tests_properties(cgl PROPERTIES LABELS "gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

set_tests_properties(abi core header_c PROPERTIES TIMEOUT 60)
