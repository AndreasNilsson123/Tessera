// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "trace.hpp"

#include "build_config.hpp"

#include <cstring>
#include <vector>

namespace tessera::context {

#if TESSERA_WITH_TRACE

namespace {
struct Trace {
    std::vector<TesseraAttempt> steps;
    const char* backend = nullptr;
};
thread_local Trace t_trace;
thread_local char t_note[160] = {0};
} // namespace

void traceBegin() noexcept {
    t_note[0] = '\0';
    t_trace.steps.clear();
    t_trace.backend = nullptr;
}

void traceBackend(const char* name) noexcept {
    t_trace.backend = name;
}

void traceNote(std::string_view detail) noexcept {
    const std::size_t n = detail.size() < sizeof t_note - 1 ? detail.size() : sizeof t_note - 1;
    std::memcpy(t_note, detail.data(), n);
    t_note[n] = '\0';
}

void traceAdd(uint32_t kind, int32_t result, uint64_t configId, uint32_t relaxed, int versionMajor,
              int versionMinor, std::string_view detail) noexcept {
    if (detail.empty() && t_note[0] != '\0')
        detail = t_note;
    struct ClearNote {
        ~ClearNote() {
            t_note[0] = '\0';
        }
    } clearNote;
    if (t_trace.steps.size() >= TESSERA_MAX_ATTEMPTS)
        return;
    try {
        TesseraAttempt a;
        std::memset(&a, 0, sizeof a);
        a.structSize = static_cast<uint32_t>(sizeof a);
        a.kind = kind;
        a.result = result;
        a.relaxed = relaxed;
        a.versionMajor = versionMajor;
        a.versionMinor = versionMinor;
        a.configId = configId;
        if (t_trace.backend) {
            const std::size_t n = std::strlen(t_trace.backend);
            std::memcpy(a.backend, t_trace.backend, n < sizeof a.backend - 1 ? n : sizeof a.backend - 1);
        }
        const std::size_t n = detail.size() < sizeof a.detail - 1 ? detail.size() : sizeof a.detail - 1;
        std::memcpy(a.detail, detail.data(), n);
        t_trace.steps.push_back(a);
    } catch (...) { // out of memory: the trace is a convenience, never a failure
    }
}

int traceCount() noexcept {
    return static_cast<int>(t_trace.steps.size());
}

int traceCopy(TesseraAttempt* out, int capacity) noexcept {
    int n = 0;
    for (const TesseraAttempt& a : t_trace.steps) {
        if (n >= capacity)
            break;
        out[n++] = a;
    }
    return n;
}

#else

// Built without the attempt trace (TESSERA_WITH_TRACE=0): nothing is recorded, and tesseraGetAttempts says
// so.
void traceBegin() noexcept {}
void traceBackend(const char*) noexcept {}
void traceNote(std::string_view) noexcept {}
void traceAdd(uint32_t, int32_t, uint64_t, uint32_t, int, int, std::string_view) noexcept {}
int traceCount() noexcept {
    return 0;
}
int traceCopy(TesseraAttempt*, int) noexcept {
    return 0;
}

#endif // TESSERA_WITH_TRACE

} // namespace tessera::context
