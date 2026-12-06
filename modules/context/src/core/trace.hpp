// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera.h>

#include <cstdint>
#include <string_view>

namespace tessera::context {

/*
 * The attempt trace (ROADMAP 12.8, ADR 0019): every step a create, probe or attach took, in order, on the
 * calling thread. Recording is a bounded append to a thread-local buffer (no driver call, no allocation after
 * the first use), so the backends record every step unconditionally and nobody pays for it unless they read
 * it.
 */

/* Starts a new trace (a public entry point does this before it calls a backend). */
void traceBegin() noexcept;

/* The backend name the following steps belong to (a literal, or null for none). */
void traceBackend(const char* name) noexcept;

/* A note for the NEXT step recorded without a detail of its own (a version rung learns what the driver said
 * only after the ladder code has recorded the rung). */
void traceNote(std::string_view detail) noexcept;

/* Appends a step; ignored once TESSERA_MAX_ATTEMPTS are recorded. `detail` is truncated. */
void traceAdd(uint32_t kind, int32_t result, uint64_t configId, uint32_t relaxed, int versionMajor,
              int versionMinor, std::string_view detail) noexcept;

inline void traceConfig(int32_t result, uint64_t configId, uint32_t relaxed,
                        std::string_view detail) noexcept {
    traceAdd(TESSERA_ATTEMPT_CONFIG, result, configId, relaxed, 0, 0, detail);
}
inline void traceVersion(int32_t result, int major, int minor, std::string_view detail) noexcept {
    traceAdd(TESSERA_ATTEMPT_VERSION, result, 0, 0, major, minor, detail);
}
inline void traceSurface(int32_t result, uint64_t configId, std::string_view detail) noexcept {
    traceAdd(TESSERA_ATTEMPT_SURFACE, result, configId, 0, 0, 0, detail);
}

/* Number of recorded steps, and a copy of them (up to `capacity`, each with structSize set). */
int traceCount() noexcept;
int traceCopy(TesseraAttempt* out, int capacity) noexcept;

} // namespace tessera::context
