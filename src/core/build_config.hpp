// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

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
