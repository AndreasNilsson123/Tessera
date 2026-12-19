# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Tessera contributors
#
# tdraw (docs/draw.md): a thin device interface over OpenGL / OpenGL ES, layer 4 of the engine. Needs tmath and Tessera (the context
# module) and nothing else: no GL header, no GL library (functions come from Tessera's loader).
include(${CMAKE_CURRENT_LIST_DIR}/../ModuleOptions.cmake)

# A static library; the C API and its export macros are already those of a shared one (TDRAW_STATIC says which this is).
# shortcut: no shared build yet, so no export check of a built library (scripts/abi-check.py --lib); add both with the first consumer
# that needs a DLL.
if(NOT TARGET tdraw)
    add_library(tdraw STATIC src/tdraw.cpp src/fake_backend.cpp src/gl_backend.cpp)
    target_include_directories(tdraw PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> PRIVATE src)
    target_link_libraries(tdraw PUBLIC Tmath::tmath Tessera::tessera)
    target_compile_definitions(tdraw PUBLIC TDRAW_STATIC PRIVATE TDRAW_BUILDING)
    set_target_properties(tdraw PROPERTIES POSITION_INDEPENDENT_CODE ON)
    tessera_module_options(tdraw)
    add_library(Tdraw::tdraw ALIAS tdraw)
endif()

tessera_module_tests_default(_tdraw_default_tests)
option(TDRAW_BUILD_TESTS "Build the tdraw tests" ${_tdraw_default_tests})

if(TDRAW_BUILD_TESTS)
    # A test that links Tessera as a DLL needs it next to the executable on Windows.
    function(tdraw_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE tdraw)
        tessera_module_options(${name})
        if(WIN32 AND TARGET tessera)
            get_target_property(_type tessera TYPE)
            if(_type STREQUAL "SHARED_LIBRARY")
                add_custom_command(TARGET ${name} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tessera> $<TARGET_FILE_DIR:${name}>)
            endif()
        endif()
    endfunction()

    # Everything that needs no GPU: the fake device records every call, so each capability set and each fallback is tested exactly.
    tdraw_test(tdraw_test_fake tests/test_draw_fake.cpp)
    add_test(NAME draw_fake COMMAND tdraw_test_fake)

    # The OpenGL device on a real context (any backend Tessera has, a CPU renderer included). Skips (77) without a context.
    tdraw_test(tdraw_test_gl tests/test_draw_gl.cpp)
    add_test(NAME draw_gl COMMAND tdraw_test_gl)
    set_tests_properties(draw_gl PROPERTIES LABELS gpu TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()
