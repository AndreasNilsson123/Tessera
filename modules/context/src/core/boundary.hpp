// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera.h>

#include <cstddef>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <vector>

#include "error.hpp"

namespace tessera::context {

/*
 * Every extern "C" entry point that can fail runs its body through guarded(), so no C++ exception can
 * ever cross the ABI boundary. The body returns a TesseraResult.
 */
template <class F> TesseraResult guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const std::bad_alloc&) {
        setLastError("out of memory");
        return TESSERA_ERROR_OUT_OF_MEMORY;
    } catch (const std::exception& e) {
        setLastError(e.what());
        return TESSERA_ERROR_UNKNOWN;
    } catch (...) {
        setLastError("unknown C++ exception");
        return TESSERA_ERROR_UNKNOWN;
    }
}

/* Records `message` and returns `code`, for compact failure returns. */
inline TesseraResult fail(TesseraResult code, std::string_view message) noexcept {
    setLastError(message);
    return code;
}

/* The size checks of a versioned out-struct `out` (named `name` in the message). */
template <class T> TesseraResult checkOut(const T* out, const char* name, uint32_t& callerSize) {
    if (!out)
        return fail(TESSERA_ERROR_INVALID_ARGUMENT, std::string(name) + " is NULL");
    callerSize = out->structSize;
    if (callerSize < sizeof(uint32_t) * 2)
        return fail(TESSERA_ERROR_INVALID_ARGUMENT, std::string(name) + "->structSize not set");
    return TESSERA_SUCCESS;
}

/* Writes at most what the caller's (possibly older/newer) struct can hold. The structSize written back is the
 * number of bytes written, or with `reportCallerSize` the caller's own value. */
template <class T>
void copyOut(T* out, T& full, uint32_t callerSize, bool reportCallerSize = false) noexcept {
    const uint32_t n = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
    full.structSize = reportCallerSize ? callerSize : n;
    std::memcpy(out, &full, n);
}

/* Writes up to `capacity` of `all` into the caller's array, whose stride is out[0].structSize (at least
 * `minStride`). Nothing is written without an array. */
template <class T>
TesseraResult copyArray(T* out, int32_t capacity, const std::vector<T>& all, std::size_t minStride) {
    if (!out || capacity <= 0)
        return TESSERA_SUCCESS;
    const uint32_t stride = out[0].structSize;
    if (stride < minStride)
        return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                    "out[0].structSize is not set (or smaller than the first fields)");
    for (std::size_t i = 0; i < all.size() && i < static_cast<std::size_t>(capacity); ++i) {
        T full = all[i];
        full.structSize = stride;
        std::memcpy(reinterpret_cast<unsigned char*>(out) + i * stride, &full,
                    stride < sizeof full ? stride : sizeof full);
    }
    return TESSERA_SUCCESS;
}

} // namespace tessera::context
