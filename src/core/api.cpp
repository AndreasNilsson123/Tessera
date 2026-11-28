// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// extern "C" entry points for lifecycle and contexts. Everything goes through guarded().
#include <tessera/tessera.h>

#include <cstddef>
#include <cstring>
#include <vector>

#include "boundary.hpp"
#include "build_config.hpp"
#include "config.hpp"
#include "runtime.hpp"
#include "trace.hpp"

using namespace tessera;

extern "C" {

TESSERA_API TesseraResult TESSERA_CALL tesseraInit(void) {
    return guarded([] { return Runtime::instance().init(); });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraTerminate(void) {
    return guarded([] { return Runtime::instance().terminate(); });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraCreateContext(const TesseraContextConfig* config,
                                                            TesseraContext* outContext) {
    return guarded([&]() -> TesseraResult {
        if (!outContext)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outContext is NULL");
        *outContext = TESSERA_NULL_HANDLE;
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        return Runtime::instance().createContext(normalized, *outContext);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraDestroyContext(TesseraContext context) {
    return guarded([&] { return Runtime::instance().destroyContext(context); });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetContextInfo(TesseraContext context,
                                                             TesseraContextInfo* outInfo) {
    return guarded([&]() -> TesseraResult {
        if (!outInfo)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo is NULL");
        const uint32_t callerSize = outInfo->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo->structSize not set");
        TesseraContextInfo full;
        std::memset(&full, 0, sizeof full);
        if (TesseraResult r = Runtime::instance().describeContext(context, full); r != TESSERA_SUCCESS)
            return r;
        // Write at most what the caller's (possibly older/newer) struct can hold.
        full.structSize = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        std::memcpy(outInfo, &full, full.structSize);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraMakeCurrent(TesseraContext context) {
    return guarded([&] { return Runtime::instance().makeCurrent(context); });
}

TESSERA_API TesseraContext TESSERA_CALL tesseraGetCurrentContext(void) {
    try {
        return Runtime::instance().currentContext();
    } catch (...) {
        return TESSERA_NULL_HANDLE;
    }
}

TESSERA_API void* TESSERA_CALL tesseraGetProcAddress(const char* name) {
    try {
        return Runtime::instance().getProcAddress(name);
    } catch (...) {
        return nullptr;
    }
}

TESSERA_API TesseraResult TESSERA_CALL tesseraSwapBuffers(TesseraContext context) {
    return guarded([&] { return Runtime::instance().swapBuffers(context); });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraSetSwapInterval(TesseraContext context, int32_t interval) {
    return guarded([&] { return Runtime::instance().setSwapInterval(context, interval); });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetSwapControl(TesseraContext context,
                                                             TesseraSwapControl* outInfo) {
    return guarded([&]() -> TesseraResult {
        if (!outInfo)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo is NULL");
        const uint32_t callerSize = outInfo->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo->structSize not set");
        TesseraSwapControl full = tesseraDefaultSwapControl();
        if (TesseraResult r = Runtime::instance().getSwapControl(context, full); r != TESSERA_SUCCESS)
            return r;
        // Write at most what the caller's (possibly older/newer) struct can hold.
        const uint32_t n = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        full.structSize = callerSize;
        std::memcpy(outInfo, &full, n);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraEnumerateAdapters(TesseraAdapterInfo* out, int32_t capacity,
                                                                int32_t* outCount) {
    return guarded([&]() -> TesseraResult {
        if (!outCount)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outCount is NULL");
        *outCount = 0;
        if (capacity < 0)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "capacity is negative");
        if (capacity > 0 && !out)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "out is NULL but capacity is not zero");
        return Runtime::instance().enumerateAdapters(out, capacity, outCount);
    });
}

TESSERA_API void TESSERA_CALL tesseraSetContextLostCallback(TesseraContextLostCallback callback,
                                                            void* userData) {
    guarded([&] {
        Runtime::instance().setContextLostCallback(callback, userData);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraIsContextLost(TesseraContext context, int32_t* outLost,
                                                            int32_t* outStatus) {
    return guarded([&]() -> TesseraResult {
        if (!outLost)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outLost is NULL");
        *outLost = 0;
        if (outStatus)
            *outStatus = TESSERA_RESET_NONE;
        int32_t status = TESSERA_RESET_NONE;
        const TesseraResult r = Runtime::instance().isContextLost(context, *outLost, status);
        if (outStatus)
            *outStatus = status;
        return r;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetResetStatus(TesseraContext context, int32_t* outStatus) {
    return guarded([&]() -> TesseraResult {
        if (!outStatus)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outStatus is NULL");
        *outStatus = TESSERA_RESET_NONE;
        return Runtime::instance().getResetStatus(context, *outStatus);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraRecreateContext(TesseraContext context, TesseraContext* outNew,
                                                              uint32_t* outFlags) {
    return guarded([&]() -> TesseraResult {
        if (!outNew)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outNew is NULL");
        *outNew = TESSERA_NULL_HANDLE;
        if (outFlags)
            *outFlags = 0;
        uint32_t flags = 0;
        const TesseraResult r = Runtime::instance().recreateContext(context, *outNew, flags);
        if (outFlags)
            *outFlags = flags;
        return r;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraRecreateContextWithPolicy(TesseraContext context,
                                                                        uint32_t policy,
                                                                        TesseraContext* outNew,
                                                                        uint32_t* outFlags) {
    return guarded([&]() -> TesseraResult {
        if (!outNew)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outNew is NULL");
        *outNew = TESSERA_NULL_HANDLE;
        if (outFlags)
            *outFlags = 0;
        uint32_t flags = 0;
        const TesseraResult r =
            Runtime::instance().recreateContextWithPolicy(context, policy, *outNew, flags);
        if (outFlags)
            *outFlags = flags;
        return r;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetLossCause(TesseraContext context, int32_t* outCause) {
    return guarded([&]() -> TesseraResult {
        if (!outCause)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outCause is NULL");
        return Runtime::instance().lossCause(context, *outCause);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraCanShare(const TesseraContextConfig* config,
                                                       TesseraContext parent, int32_t* outReason) {
    return guarded([&]() -> TesseraResult {
        if (!outReason)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outReason is NULL");
        *outReason = TESSERA_SHARE_OK;
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        return Runtime::instance().canShare(normalized, parent, *outReason);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetShareGroup(TesseraContext context,
                                                            TesseraShareGroupInfo* outInfo) {
    return guarded([&]() -> TesseraResult {
        if (!outInfo)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo is NULL");
        const uint32_t callerSize = outInfo->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outInfo->structSize not set");
        TesseraShareGroupInfo full = tesseraDefaultShareGroupInfo();
        if (TesseraResult r = Runtime::instance().shareGroupInfo(context, full); r != TESSERA_SUCCESS)
            return r;
        const uint32_t n = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        full.structSize = callerSize;
        std::memcpy(outInfo, &full, n);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetNativeHandles(TesseraContext context,
                                                               TesseraNativeHandles* outHandles) {
    return guarded([&]() -> TesseraResult {
        if (!outHandles)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outHandles is NULL");
        const uint32_t callerSize = outHandles->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outHandles->structSize not set");
        TesseraNativeHandles full = tesseraDefaultNativeHandles();
        if (TesseraResult r = Runtime::instance().getNativeHandles(context, full); r != TESSERA_SUCCESS)
            return r;
        // Write at most what the caller's (possibly older/newer) struct can hold.
        full.structSize = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        std::memcpy(outHandles, &full, full.structSize);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraPrewarmContexts(const TesseraContextConfig* config,
                                                              int32_t count) {
    return guarded([&]() -> TesseraResult {
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        return Runtime::instance().prewarm(normalized, count);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraPoolTopUp(const TesseraContextConfig* config, int32_t target,
                                                        int32_t* outCreated) {
    return guarded([&]() -> TesseraResult {
        if (outCreated)
            *outCreated = 0;
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        if (normalized.shareWith != TESSERA_NULL_HANDLE)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                        "pre-warmed contexts cannot share with a specific context");
        int32_t created = 0;
        const TesseraResult r = Runtime::instance().topUp(normalized, target, created);
        if (outCreated)
            *outCreated = created;
        return r;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetPooledCount(const TesseraContextConfig* config,
                                                             int32_t* outCount) {
    return guarded([&]() -> TesseraResult {
        if (!outCount)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outCount is NULL");
        *outCount = 0;
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        *outCount = static_cast<int32_t>(Runtime::instance().pooledContextsFor(normalized));
        return TESSERA_SUCCESS;
    });
}

TESSERA_API int32_t TESSERA_CALL tesseraPoolClear(void) {
    try {
        return static_cast<int32_t>(Runtime::instance().clearPool());
    } catch (...) {
        return 0;
    }
}

TESSERA_API int32_t TESSERA_CALL tesseraPooledContextCount(void) {
    try {
        return static_cast<int32_t>(Runtime::instance().pooledContexts());
    } catch (...) {
        return 0;
    }
}

TESSERA_API TesseraResult TESSERA_CALL tesseraCreateContextForWindow(const TesseraContextConfig* config,
                                                                     uint64_t nativeWindow, uint32_t flags,
                                                                     TesseraContext* outContext) {
    return guarded([&]() -> TesseraResult {
        if (!outContext)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outContext is NULL");
        *outContext = TESSERA_NULL_HANDLE;
        if (!(compiledFeatures() & TESSERA_FEATURE_WINDOW_ATTACH))
            return fail(TESSERA_ERROR_UNSUPPORTED,
                        "this build of Tessera cannot attach to a window (TESSERA_WITH_WINDOW_ATTACH=0)");
        if (!config)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "config is NULL");
        // The surface of an attached context is the window: accept DEFAULT or WINDOW, validate the rest as
        // usual. Only `structSize` bytes of the caller's struct may be read (it can be older and smaller than
        // ours).
        TesseraContextConfig copy;
        std::memset(&copy, 0, sizeof copy);
        const uint32_t claimed = config->structSize;
        std::memcpy(&copy, config, claimed < sizeof copy ? claimed : sizeof copy);
        constexpr std::size_t kSurfaceEnd = offsetof(TesseraContextConfig, surface) + sizeof(TesseraEnum);
        if (claimed >= kSurfaceEnd) {
            if (copy.surface == TESSERA_SURFACE_WINDOW)
                copy.surface = TESSERA_SURFACE_DEFAULT;
            else if (copy.surface != TESSERA_SURFACE_DEFAULT)
                return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                            "the surface of a context for a window must be TESSERA_SURFACE_DEFAULT or "
                            "TESSERA_SURFACE_WINDOW");
        }
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(&copy, normalized); r != TESSERA_SUCCESS)
            return r;
        return Runtime::instance().createContextForWindow(normalized, nativeWindow, flags, *outContext);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraCreateContextForNativeWindow(const TesseraContextConfig* config,
                                                                           const TesseraNativeWindow* window,
                                                                           uint32_t flags,
                                                                           TesseraContext* outContext) {
    return guarded([&]() -> TesseraResult {
        if (!outContext)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outContext is NULL");
        *outContext = TESSERA_NULL_HANDLE;
        if (!(compiledFeatures() & TESSERA_FEATURE_WINDOW_ATTACH))
            return fail(TESSERA_ERROR_UNSUPPORTED,
                        "this build of Tessera cannot attach to a window (TESSERA_WITH_WINDOW_ATTACH=0)");
        if (!config)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "config is NULL");
        if (!window)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "window is NULL");
        // Only the caller's structSize bytes of each struct may be read (they can be older and smaller than
        // ours).
        TesseraNativeWindow w = tesseraDefaultNativeWindow();
        const uint32_t wsize = window->structSize;
        constexpr std::size_t kMinWindow = offsetof(TesseraNativeWindow, display);
        if (wsize < kMinWindow)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "window->structSize is too small");
        std::memcpy(&w, window, wsize < sizeof w ? wsize : sizeof w);
        for (uint64_t r : w.reserved)
            if (r != 0)
                return fail(TESSERA_ERROR_INVALID_ARGUMENT, "reserved fields must be zero");
        TesseraContextConfig copy;
        std::memset(&copy, 0, sizeof copy);
        const uint32_t claimed = config->structSize;
        std::memcpy(&copy, config, claimed < sizeof copy ? claimed : sizeof copy);
        constexpr std::size_t kSurfaceEnd = offsetof(TesseraContextConfig, surface) + sizeof(TesseraEnum);
        if (claimed >= kSurfaceEnd) {
            if (copy.surface == TESSERA_SURFACE_WINDOW)
                copy.surface = TESSERA_SURFACE_DEFAULT;
            else if (copy.surface != TESSERA_SURFACE_DEFAULT)
                return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                            "the surface of a context for a window must be TESSERA_SURFACE_DEFAULT or "
                            "TESSERA_SURFACE_WINDOW");
        }
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(&copy, normalized); r != TESSERA_SUCCESS)
            return r;
        return Runtime::instance().createContextForNativeWindow(normalized, w, flags, *outContext);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraResizeWindow(TesseraContext context, int32_t width,
                                                           int32_t height) {
    return guarded([&]() -> TesseraResult {
        if (!(compiledFeatures() & TESSERA_FEATURE_WINDOW_ATTACH))
            return fail(TESSERA_ERROR_UNSUPPORTED,
                        "this build of Tessera cannot attach to a window (TESSERA_WITH_WINDOW_ATTACH=0)");
        return Runtime::instance().resizeWindow(context, width, height);
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraProbe(const TesseraContextConfig* config,
                                                    TesseraProbeReport* outReport) {
    return guarded([&]() -> TesseraResult {
        if (!outReport)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outReport is NULL");
        const uint32_t callerSize = outReport->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outReport->structSize not set");
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        TesseraProbeReport full = tesseraDefaultProbeReport();
        const TesseraResult result = Runtime::instance().probe(normalized, full);
        // Write at most what the caller's (possibly older/newer) struct can hold.
        full.structSize = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        std::memcpy(outReport, &full, full.structSize);
        return result;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraEnumerateConfigs(const TesseraContextConfig* config,
                                                               TesseraConfigInfo* out, int32_t capacity,
                                                               int32_t* outCount) {
    return guarded([&]() -> TesseraResult {
        if (!outCount)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outCount is NULL");
        *outCount = 0;
        if (capacity < 0)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "capacity is negative");
        if (capacity > 0 && !out)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "out is NULL but capacity is not zero");
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        std::vector<TesseraConfigInfo> all;
        if (TesseraResult r = Runtime::instance().enumerateConfigs(normalized, all); r != TESSERA_SUCCESS)
            return r;
        *outCount = static_cast<int32_t>(all.size());
        if (!out || capacity <= 0)
            return TESSERA_SUCCESS;
        const uint32_t stride = out[0].structSize;
        if (stride < offsetof(TesseraConfigInfo, flags))
            return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                        "out[0].structSize is not set (or smaller than the first fields)");
        const std::size_t n =
            all.size() < static_cast<std::size_t>(capacity) ? all.size() : static_cast<std::size_t>(capacity);
        for (std::size_t i = 0; i < n; ++i) {
            unsigned char* slot = reinterpret_cast<unsigned char*>(out) + i * stride;
            TesseraConfigInfo full = all[i];
            full.structSize = stride;
            std::memcpy(slot, &full, stride < sizeof full ? stride : sizeof full);
        }
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraChooseWindowFormat(const TesseraContextConfig* config,
                                                                 uint32_t windowKind,
                                                                 TesseraWindowFormat* outFormat) {
    return guarded([&]() -> TesseraResult {
        if (!(compiledFeatures() & TESSERA_FEATURE_WINDOW_ATTACH))
            return fail(TESSERA_ERROR_UNSUPPORTED,
                        "this build of Tessera cannot attach to a window (TESSERA_WITH_WINDOW_ATTACH=0)");
        if (!outFormat)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outFormat is NULL");
        const uint32_t callerSize = outFormat->structSize;
        if (callerSize < sizeof(uint32_t) * 2)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outFormat->structSize not set");
        TesseraContextConfig normalized;
        if (TesseraResult r = normalizeConfig(config, normalized); r != TESSERA_SUCCESS)
            return r;
        TesseraWindowFormat full = tesseraDefaultWindowFormat();
        if (TesseraResult r = Runtime::instance().chooseWindowFormat(normalized, windowKind, full);
            r != TESSERA_SUCCESS)
            return r;
        full.structSize = callerSize < sizeof full ? callerSize : static_cast<uint32_t>(sizeof full);
        std::memcpy(outFormat, &full, full.structSize);
        return TESSERA_SUCCESS;
    });
}

TESSERA_API TesseraResult TESSERA_CALL tesseraGetAttempts(TesseraAttempt* out, int32_t capacity,
                                                          int32_t* outCount) {
    return guarded([&]() -> TesseraResult {
        if (!outCount)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "outCount is NULL");
        *outCount = 0;
        if (!(compiledFeatures() & TESSERA_FEATURE_TRACE))
            return fail(TESSERA_ERROR_UNSUPPORTED,
                        "this build of Tessera has no attempt trace (TESSERA_WITH_TRACE=0)");
        const int total = traceCount();
        *outCount = total;
        if (capacity < 0)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "capacity is negative");
        if (capacity > 0 && !out)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "out is NULL but capacity is not zero");
        if (!out || capacity <= 0 || total == 0)
            return TESSERA_SUCCESS;
        const uint32_t stride = out[0].structSize;
        if (stride < offsetof(TesseraAttempt, backend))
            return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                        "out[0].structSize is not set (or smaller than the first fields)");
        std::vector<TesseraAttempt> steps(static_cast<std::size_t>(total));
        traceCopy(steps.data(), total);
        const int n = total < capacity ? total : capacity;
        for (int i = 0; i < n; ++i) {
            unsigned char* slot =
                reinterpret_cast<unsigned char*>(out) + static_cast<std::size_t>(i) * stride;
            TesseraAttempt full = steps[static_cast<std::size_t>(i)];
            full.structSize = stride;
            std::memcpy(slot, &full, stride < sizeof full ? stride : sizeof full);
        }
        return TESSERA_SUCCESS;
    });
}

} // extern "C"
