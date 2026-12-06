// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include <tessera/tessera.h>

#include <cstdio>
#include <cstring>

#include "boundary.hpp"
#include "build_config.hpp"

namespace tessera::context {
namespace {

uint32_t compiledBackends() {
    uint32_t mask = 0;
    if (TESSERA_WITH_WGL)
        mask |= TESSERA_BACKEND_WGL;
    if (TESSERA_WITH_GLX)
        mask |= TESSERA_BACKEND_GLX;
    if (TESSERA_WITH_EGL)
        mask |= TESSERA_BACKEND_EGL;
    if (TESSERA_WITH_CGL)
        mask |= TESSERA_BACKEND_CGL;
    if (TESSERA_WITH_SOFTWARE)
        mask |= TESSERA_BACKEND_SOFTWARE;
    return mask;
}

} // namespace

uint32_t compiledFeatures() {
    uint32_t features = 0;
    if (TESSERA_WITH_POOL)
        features |= TESSERA_FEATURE_POOL;
    if (TESSERA_WITH_WINDOW_ATTACH)
        features |= TESSERA_FEATURE_WINDOW_ATTACH;
    if (TESSERA_WITH_DXGI)
        features |= TESSERA_FEATURE_DXGI;
    if (TESSERA_WITH_TRACE)
        features |= TESSERA_FEATURE_TRACE;
    if (TESSERA_WITH_QUIRKS)
        features |= TESSERA_FEATURE_QUIRKS;
    return features;
}

namespace {

uint32_t buildFlags() {
    uint32_t flags = 0;
#if defined(TESSERA_NO_ENV)
    flags |= TESSERA_BUILD_FLAG_NO_ENV;
#endif
#if defined(TESSERA_STATIC)
    flags |= TESSERA_BUILD_FLAG_STATIC;
#endif
#if defined(TESSERA_TEST_HOOKS)
    flags |= TESSERA_BUILD_FLAG_TEST_HOOKS;
#endif
#if defined(TESSERA_SYMBOL_PREFIX)
    flags |= TESSERA_BUILD_FLAG_SYMBOL_PREFIX;
#endif
    if (hasPinnedDefaults())
        flags |= TESSERA_BUILD_FLAG_PINNED_DEFAULTS;
    if (hasExtraBackends())
        flags |= TESSERA_BUILD_FLAG_EXTRA_BACKENDS;
    return flags;
}

int32_t cxxStandard() {
#if defined(_MSVC_LANG)
    return static_cast<int32_t>(_MSVC_LANG);
#else
    return static_cast<int32_t>(__cplusplus);
#endif
}

void describeCompiler(char (&out)[64]) {
#if defined(__clang__)
    std::snprintf(out, sizeof out, "clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#elif defined(__GNUC__)
    std::snprintf(out, sizeof out, "gcc %d.%d.%d", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#elif defined(_MSC_VER)
    std::snprintf(out, sizeof out, "msvc %d", _MSC_VER);
#else
    std::snprintf(out, sizeof out, "unknown");
#endif
}

void describeTarget(char (&out)[32]) {
#if defined(_WIN32)
    const char* os = "windows";
#elif defined(__APPLE__)
    const char* os = "macos";
#elif defined(__linux__)
    const char* os = "linux";
#elif defined(__FreeBSD__)
    const char* os = "freebsd";
#elif defined(__unix__)
    const char* os = "unix";
#else
    const char* os = "unknown";
#endif
#if defined(__x86_64__) || defined(_M_X64)
    const char* arch = "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    const char* arch = "x86";
#elif defined(__aarch64__) || defined(_M_ARM64)
    const char* arch = "arm64";
#elif defined(__arm__) || defined(_M_ARM)
    const char* arch = "arm";
#else
    const char* arch = "unknown";
#endif
    std::snprintf(out, sizeof out, "%s-%s", os, arch);
}

} // namespace
} // namespace tessera::context

extern "C" {

TESSERA_API TesseraResult TESSERA_CALL tesseraGetBuildInfo(TesseraBuildInfo* outInfo) {
    return tessera::context::guarded([&]() -> TesseraResult {
        if (!outInfo)
            return tessera::context::fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo is NULL");
        const uint32_t callerSize = outInfo->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return tessera::context::fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo->structSize not set");
        TesseraBuildInfo full = tesseraDefaultBuildInfo();
        full.versionMajor = TESSERA_VERSION_MAJOR;
        full.versionMinor = TESSERA_VERSION_MINOR;
        full.versionPatch = TESSERA_VERSION_PATCH;
        full.abiVersion = TESSERA_ABI_VERSION;
        full.backends = tessera::context::compiledBackends();
        full.flags = tessera::context::buildFlags();
        full.features = tessera::context::compiledFeatures();
        full.cxxStandard = tessera::context::cxxStandard();
        tessera::context::describeCompiler(full.compiler);
        tessera::context::describeTarget(full.target);
        // Write at most what the caller's (possibly older or newer) struct can hold.
        const uint32_t n = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        full.structSize = callerSize;
        std::memcpy(outInfo, &full, n);
        return TESSERA_SUCCESS;
    });
}

} // extern "C"
