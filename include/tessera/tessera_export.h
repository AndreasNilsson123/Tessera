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

#if defined(TESSERA_STATIC)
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
