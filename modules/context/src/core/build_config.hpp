// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <cstdint>

// What this build of Tessera contains (ROADMAP 13.3). Whoever compiles the source decides, with preprocessor
// definitions that CMake sets from its options (TESSERA_WITH_WGL ... TESSERA_WITH_SOFTWARE, TESSERA_NO_ENV)
// or that a hand-written build passes with -D. A definition is 0 or 1; one that is absent takes the
// platform's default below.
//
//   TESSERA_WITH_WGL       the Windows WGL backend                  default: Windows
//   TESSERA_WITH_GLX       the X11 GLX backend                      default: Linux/BSD
//   TESSERA_WITH_EGL       the EGL backend (surfaceless, device,    default: Windows, Linux/BSD
//                          windows; ANGLE on Windows)
//   TESSERA_WITH_CGL       the macOS CGL backend                    default: macOS
//   TESSERA_WITH_SOFTWARE  the CPU renderer, through EGL            default: on wherever EGL is on
//   TESSERA_NO_ENV         (defined, no value) no TESSERA_* environment variable changes anything
//
// Features of the library that a build can leave out (each 0 or 1, default 1; DXGI: Windows only):
//
//   TESSERA_WITH_POOL           pre-warmed contexts: tesseraPrewarmContexts / tesseraPoolTopUp return
//   UNSUPPORTED, the
//                               pool functions that return a count return 0, and the pool's code is not built
//   TESSERA_WITH_WINDOW_ATTACH  contexts for somebody else's window: tesseraCreateContextForWindow,
//   ...ForNativeWindow,
//                               tesseraChooseWindowFormat and tesseraResizeWindow return UNSUPPORTED (a
//                               policy switch: the backends' window code is still compiled)
//   TESSERA_WITH_DXGI           Windows: adapter enumeration and selection through DXGI. Without it dxgi1_6.h
//   is not needed,
//                               tesseraEnumerateAdapters lists nothing on WGL and a request that names a GPU
//                               cannot be served
//   TESSERA_WITH_TRACE          the attempt trace: tesseraGetAttempts returns UNSUPPORTED and nothing is
//   recorded TESSERA_WITH_QUIRKS         the driver quirk table: no workaround applies (TESSERA_QUIRKS then
//   has nothing to act on)
//
// A build can add backends of its own, without editing any file of Tessera (docs/porting.md):
//
//   TESSERA_EXTRA_BACKENDS_HEADER  a header, found through the include directories the build gives, that
//   declares
//                                    void
//                                    tessera::context::registerExtraBackends(std::vector<std::shared_ptr<tessera::context::Backend>>&
//                                    out);
//                                  and whose definition (in sources the build adds) appends the backends.
//                                  They come after the built-in ones in the default order and can be named in
//                                  TESSERA_BACKEND / TESSERA_DEFAULT_BACKENDS.
//
// A build can also bake in defaults for what the environment would otherwise choose (string literals; absent
// or empty = none). They apply when the matching environment variable is not set, or always under
// TESSERA_NO_ENV:
//
//   TESSERA_DEFAULT_BACKENDS      the backend list, as TESSERA_BACKEND would give it ("egl", "wgl,software")
//   TESSERA_DEFAULT_EGL_LIBRARY   the libEGL to load, as TESSERA_EGL_LIBRARY would name it (a vendored ANGLE
//   or
//                                 Mesa). Windows: an absolute path, as always (ADR 0015)
//   TESSERA_DEFAULT_GLX_LIBRARY   the libGL the GLX backend loads, instead of libGL.so.1 then libGLX.so.0
//   TESSERA_DEFAULT_CGL_LIBRARY   the library the CGL backend loads, as TESSERA_CGL_LIBRARY would name it
//
// A named library that cannot be loaded is not replaced by the system's: the backend is then unavailable,
// which is what pinning a library means.
//
// The C API is the same in every configuration: a backend that is left out simply is not registered, so
// asking for what only it could give returns TESSERA_ERROR_UNSUPPORTED. tesseraGetBuildInfo() reports which
// ones are in.

#if defined(_WIN32)
#define TESSERA_DEFAULT_WGL 1
#define TESSERA_DEFAULT_GLX 0
#define TESSERA_DEFAULT_EGL 1
#define TESSERA_DEFAULT_CGL 0
#elif defined(__APPLE__)
#define TESSERA_DEFAULT_WGL 0
#define TESSERA_DEFAULT_GLX 0
#define TESSERA_DEFAULT_EGL 0
#define TESSERA_DEFAULT_CGL 1
#elif defined(__unix__)
#define TESSERA_DEFAULT_WGL 0
#define TESSERA_DEFAULT_GLX 1
#define TESSERA_DEFAULT_EGL 1
#define TESSERA_DEFAULT_CGL 0
#else
#define TESSERA_DEFAULT_WGL 0
#define TESSERA_DEFAULT_GLX 0
#define TESSERA_DEFAULT_EGL 0
#define TESSERA_DEFAULT_CGL 0
#endif

#ifndef TESSERA_WITH_WGL
#define TESSERA_WITH_WGL TESSERA_DEFAULT_WGL
#endif
#ifndef TESSERA_WITH_GLX
#define TESSERA_WITH_GLX TESSERA_DEFAULT_GLX
#endif
#ifndef TESSERA_WITH_EGL
#define TESSERA_WITH_EGL TESSERA_DEFAULT_EGL
#endif
#ifndef TESSERA_WITH_CGL
#define TESSERA_WITH_CGL TESSERA_DEFAULT_CGL
#endif
#ifndef TESSERA_WITH_SOFTWARE
#define TESSERA_WITH_SOFTWARE TESSERA_WITH_EGL
#endif

// A backend needs its platform's libraries: say so at once, not through an unrelated error deep inside a
// backend.
#if TESSERA_WITH_WGL && !defined(_WIN32)
#error "TESSERA_WITH_WGL needs Windows"
#endif
#if TESSERA_WITH_GLX && (defined(_WIN32) || defined(__APPLE__))
#error "TESSERA_WITH_GLX needs X11 (Linux/BSD)"
#endif
#if TESSERA_WITH_EGL && defined(__APPLE__)
#error "TESSERA_WITH_EGL is not available on macOS in this version"
#endif
#if TESSERA_WITH_SOFTWARE && !TESSERA_WITH_EGL
#error "TESSERA_WITH_SOFTWARE needs TESSERA_WITH_EGL: the CPU renderer is reached through EGL"
#endif

// Feature switches (see above).
#ifndef TESSERA_WITH_POOL
#define TESSERA_WITH_POOL 1
#endif
#ifndef TESSERA_WITH_WINDOW_ATTACH
#define TESSERA_WITH_WINDOW_ATTACH 1
#endif
#ifndef TESSERA_WITH_DXGI
#if defined(_WIN32)
#define TESSERA_WITH_DXGI 1
#else
#define TESSERA_WITH_DXGI 0
#endif
#endif
#ifndef TESSERA_WITH_TRACE
#define TESSERA_WITH_TRACE 1
#endif
#ifndef TESSERA_WITH_QUIRKS
#define TESSERA_WITH_QUIRKS 1
#endif
#if TESSERA_WITH_DXGI && !defined(_WIN32)
#error "TESSERA_WITH_DXGI needs Windows"
#endif

// Loader defaults: empty when the build bakes in nothing.
#ifndef TESSERA_DEFAULT_BACKENDS
#define TESSERA_DEFAULT_BACKENDS ""
#endif
#ifndef TESSERA_DEFAULT_EGL_LIBRARY
#define TESSERA_DEFAULT_EGL_LIBRARY ""
#endif
#ifndef TESSERA_DEFAULT_GLX_LIBRARY
#define TESSERA_DEFAULT_GLX_LIBRARY ""
#endif
#ifndef TESSERA_DEFAULT_CGL_LIBRARY
#define TESSERA_DEFAULT_CGL_LIBRARY ""
#endif

namespace tessera::context {

// The TESSERA_FEATURE_* bits of the features this build contains (modules/context/src/core/build_info.cpp). A
// function, not a constant, on purpose: an entry point that returns UNSUPPORTED for a missing feature asks
// it, and the compiler must not see through it into "unreachable code" warnings.
uint32_t compiledFeatures();

constexpr bool isSet(const char* s) {
    return s != nullptr && s[0] != '\0';
}

// True if this build registers backends of its own.
#if defined(TESSERA_EXTRA_BACKENDS_HEADER)
constexpr bool hasExtraBackends() {
    return true;
}
#else
constexpr bool hasExtraBackends() {
    return false;
}
#endif

// True if any loader default is baked into this build (reported as TESSERA_BUILD_FLAG_PINNED_DEFAULTS).
constexpr bool hasPinnedDefaults() {
    // Summed rather than or-ed: with nothing baked in all four operands are the same constant, which static
    // analysers call "redundant code" (C6287).
    return (isSet(TESSERA_DEFAULT_BACKENDS) ? 1 : 0) + (isSet(TESSERA_DEFAULT_EGL_LIBRARY) ? 1 : 0) +
               (isSet(TESSERA_DEFAULT_GLX_LIBRARY) ? 1 : 0) + (isSet(TESSERA_DEFAULT_CGL_LIBRARY) ? 1 : 0) >
           0;
}

} // namespace tessera::context
