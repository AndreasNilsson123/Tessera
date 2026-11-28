// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
/* Symbol visibility for the Tessera C ABI. Hand-written on purpose: no build-time generation. */
#ifndef TESSERA_EXPORT_H
#define TESSERA_EXPORT_H

/*
 * Compiling the library itself needs C++17, and nothing newer is used: every compile unit reaches this
 * header, so a build that forgot the language level (a hand-written compiler command, a build system that
 * defaults to C++14) fails here with one clear message instead of with an unrelated error in some <optional>
 * use. Programs that merely include the C header are not affected: it is plain C99 and compiles as C++ of any
 * standard.
 */
#if defined(TESSERA_BUILDING) && defined(__cplusplus)
#if defined(_MSVC_LANG)
#if _MSVC_LANG < 201703L
#error "Tessera's own source needs C++17: compile it with /std:c++17 (or later)"
#endif
#elif __cplusplus < 201703L
#error "Tessera's own source needs C++17: compile it with -std=c++17 (or later)"
#endif
#endif

/*
 * TESSERA_SYMBOL_PREFIX (ROADMAP 13.3): renames every exported function (tessera_prefix.h), so two copies of
 * Tessera can live in one process. Define it the same way for the library and for the code that uses it.
 *
 * Building the library with a prefix must also rename its C++ namespace, so that two static copies linked
 * into one program do not define the same internal symbols. The build does that on the command line
 * (-Dtessera=<prefix>tessera; CMake does it for you): a header cannot, because some internal headers open
 * `namespace tessera` before they reach this file. Code that merely uses the C header is not affected.
 */
#include "tessera_prefix.h"

#if defined(TESSERA_SYMBOL_PREFIX) && defined(TESSERA_BUILDING) && defined(__cplusplus) && !defined(tessera)
#error                                                                                                       \
    "Building Tessera with TESSERA_SYMBOL_PREFIX also needs -Dtessera=<prefix>tessera (the C++ namespace); CMake adds it"
#endif

/*
 * TESSERA_REEXPORT: a static copy of Tessera whose C API is to be exported by the shared library it is linked
 * into (an engine or SDK of your own that offers tessera* functions to its users). Define it, together with
 * TESSERA_STATIC, for the library and for the code of that shared library; programs that use the shared
 * library see a normal header. The archive members must be pulled in whole (docs/sdk.md, "Linking modes").
 */
#if defined(TESSERA_STATIC) && defined(TESSERA_REEXPORT)
#if defined(_WIN32)
#define TESSERA_API __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define TESSERA_API __attribute__((visibility("default")))
#else
#define TESSERA_API
#endif
#elif defined(TESSERA_STATIC)
#define TESSERA_API
#elif defined(_WIN32)
#if defined(TESSERA_BUILDING)
#define TESSERA_API __declspec(dllexport)
#else
#define TESSERA_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define TESSERA_API __attribute__((visibility("default")))
#else
#define TESSERA_API
#endif

#if defined(_WIN32)
#define TESSERA_CALL __cdecl
#else
#define TESSERA_CALL
#endif

#endif /* TESSERA_EXPORT_H */
