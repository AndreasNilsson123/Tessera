// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

/*
 * The slice of EGL the backend needs, declared by hand (see x11_types.hpp for why): libEGL is loaded at run
 * time, so building needs no EGL headers and a machine without libEGL just reports "unsupported".
 */

#include <cstdint>

namespace tessera::context::egl {

using EGLint = int32_t;
using EGLBoolean = unsigned int;
using EGLenum = unsigned int;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;

// ---- constants ----------------------------------------------------------------------------------
constexpr EGLint kNone = 0x3038;
constexpr EGLint kAlphaSize = 0x3021, kBlueSize = 0x3022, kGreenSize = 0x3023, kRedSize = 0x3024;
constexpr EGLint kDepthSize = 0x3025, kStencilSize = 0x3026;
constexpr EGLint kSamples = 0x3031, kSampleBuffers = 0x3032;
constexpr EGLint kSurfaceType = 0x3033, kRenderableType = 0x3040;
constexpr EGLint kPbufferBit = 0x0001, kWindowBit = 0x0004;
constexpr EGLint kOpenGlEsBit = 0x0001, kOpenGlEs2Bit = 0x0004, kOpenGlBit = 0x0008, kOpenGlEs3Bit = 0x0040;
constexpr EGLint kWidth = 0x3057, kHeight = 0x3056;
constexpr EGLint kColorComponentType = 0x3339, kColorComponentFloat = 0x333B; // EGL_EXT_pixel_format_float
constexpr EGLint kGlColorspace = 0x309D, kGlColorspaceSrgb = 0x3089;          // EGL_KHR_gl_colorspace
constexpr EGLint kVendor = 0x3053, kVersion = 0x3054, kExtensions = 0x3055, kClientApis = 0x308D;
constexpr EGLint kDraw = 0x3059, kRead = 0x305A;
constexpr EGLenum kOpenGlEsApi = 0x30A0, kOpenGlApi = 0x30A2;

constexpr EGLint kContextMajorVersion = 0x3098, kContextMinorVersion = 0x30FB;
constexpr EGLint kContextProfileMask = 0x30FD;
constexpr EGLint kContextDebug = 0x31B0, kContextForwardCompatible = 0x31B1, kContextRobustAccess = 0x31B2;
constexpr EGLint kContextNoError = 0x31B3;
constexpr EGLint kContextResetStrategy = 0x31BD, kLoseContextOnReset = 0x31BF;
constexpr EGLint kContextReleaseBehavior = 0x2097, kContextReleaseFlush = 0x2098;
constexpr EGLint kProfileCore = 0x1, kProfileCompat = 0x2;

constexpr EGLint kRenderBuffer = 0x3086, kBackBuffer = 0x3084;
constexpr EGLint kMinSwapInterval = 0x303B, kMaxSwapInterval = 0x303C;
constexpr EGLenum kPlatformX11 = 0x31D5;         // EGL_EXT_platform_x11 / EGL_KHR_platform_x11
constexpr EGLenum kPlatformWayland = 0x31D8;     // EGL_EXT_platform_wayland / EGL_KHR_platform_wayland
constexpr EGLenum kPlatformDevice = 0x313F;      // EGL_EXT_platform_device
constexpr EGLenum kPlatformSurfaceless = 0x31DD; // EGL_MESA_platform_surfaceless

// EGL_ANGLE_platform_angle: ANGLE (OpenGL ES over D3D11, Vulkan, ...) as an EGL platform. A client library,
// not a driver.
constexpr EGLenum kPlatformAngle = 0x3202;
constexpr EGLint kAngleType = 0x3203, kAngleTypeD3D11 = 0x3208, kAngleTypeVulkan = 0x3450;
constexpr EGLint kAngleDeviceType = 0x3209, kAngleDeviceWarp = 0x320B, kAngleDeviceSwiftShader = 0x3487;

constexpr EGLint kBadAlloc = 0x3003, kBadMatch = 0x3009, kBadAccess = 0x3002;
constexpr EGLint kContextLost = 0x300E; // EGL 1.1: a power management event or GPU reset lost the context

// ---- function tables ----------------------------------------------------------------------------
struct EglFns {
    const char* (*eglQueryString)(EGLDisplay, EGLint) = nullptr;
    EGLint (*eglGetError)() = nullptr;
    EGLDisplay (*eglGetDisplay)(void*) = nullptr;
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint*, EGLint*) = nullptr;
    EGLBoolean (*eglBindAPI)(EGLenum) = nullptr;
    EGLenum (*eglQueryAPI)() = nullptr;
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
    EGLBoolean (*eglGetConfigAttrib)(EGLDisplay, EGLConfig, EGLint, EGLint*) = nullptr;
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
    EGLBoolean (*eglDestroyContext)(EGLDisplay, EGLContext) = nullptr;
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    EGLContext (*eglGetCurrentContext)() = nullptr;
    EGLDisplay (*eglGetCurrentDisplay)() = nullptr;
    EGLSurface (*eglGetCurrentSurface)(EGLint) = nullptr;
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*) = nullptr;
    EGLBoolean (*eglDestroySurface)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*eglQuerySurface)(EGLDisplay, EGLSurface, EGLint, EGLint*) = nullptr;
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*eglSwapInterval)(EGLDisplay, EGLint) = nullptr;
    EGLSurface (*eglCreateWindowSurface)(EGLDisplay, EGLConfig, void*, const EGLint*) = nullptr;
    void* (*eglGetProcAddress)(const char*) = nullptr;

    // Resolved through eglGetProcAddress; may be null.
    EGLDisplay (*eglGetPlatformDisplayEXT)(EGLenum, void*, const EGLint*) = nullptr;
    EGLBoolean (*eglQueryDevicesEXT)(EGLint, void**, EGLint*) = nullptr;
    const char* (*eglQueryDeviceStringEXT)(void*, EGLint) = nullptr;
    EGLBoolean (*eglQueryContext)(EGLDisplay, EGLContext, EGLint, EGLint*) = nullptr; // optional
    // The native window object is a wl_egl_window*, or a pointer to an X11 Window. The EXT entry point takes
    // EGLint attributes; the EGL 1.5 core one takes EGLAttrib (pointer-sized) attributes, so the two must not
    // be mixed up.
    EGLSurface (*eglCreatePlatformWindowSurfaceEXT)(EGLDisplay, EGLConfig, void*, const EGLint*) = nullptr;
    EGLSurface (*eglCreatePlatformWindowSurface)(EGLDisplay, EGLConfig, void*, const intptr_t*) = nullptr;
    EGLBoolean (*eglQueryDeviceBinaryEXT)(void*, EGLint, EGLint, void*,
                                          EGLint*) = nullptr; // EGL_EXT_device_persistent_id
};

} // namespace tessera::context::egl
