// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera.h>

#include <atomic>
#include <memory>
#include <vector>

#include "boundary.hpp"
#include "thread_affinity.hpp"

/*
 * The version of this C++ interface (ContextObject, Backend, and the helpers a backend uses: format_rank.hpp,
 * foreign_state.hpp, trace.hpp, error.hpp). It is a source interface for backends that live in an embedder's
 * tree (ROADMAP 13.5, docs/porting.md), NOT part of the C ABI: it is not exported from shared builds and may
 * change in any release, in which case this number goes up. A backend written for another number does not
 * compile (`static_assert(TESSERA_BACKEND_API_VERSION == 1)` at the top of its header says what it was
 * written for).
 */
#define TESSERA_BACKEND_API_VERSION 1

namespace tessera::context {

/* A native context owned by a backend. Destruction releases the native resources. */
class ContextObject {
  public:
    virtual ~ContextObject() = default;
    /* Fill everything except structSize handling (done by the caller). Must not throw. */
    virtual TesseraResult describe(TesseraContextInfo& out) const noexcept = 0;

    /* Native make-current / release. Thread ownership is tracked by the core (see `affinity`); these only
     * talk to the driver. unbindCurrent must leave the thread alone if this context is not the native
     * current one (some other library may have changed it since). A native "context lost" condition should
     * be reported as TESSERA_ERROR_CONTEXT_LOST so the core can mark the context lost. */
    virtual TesseraResult bindCurrent() noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    virtual void unbindCurrent() noexcept {}
    virtual TesseraResult swapBuffers() noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    /* Called only while the context is current on the calling thread. */
    virtual TesseraResult setSwapInterval(int32_t /*interval*/) noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }

    /* The window this context renders into changed size (Wayland). Called with the context current.
     * UNSUPPORTED = nothing to do or no window; kinds that follow the window by themselves return SUCCESS. */
    virtual TesseraResult resizeWindow(int32_t /*width*/, int32_t /*height*/) noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }

    /* Fills caps / applied / maxInterval of `out` (pre-set to "nothing known" by the core, which also fills
     * `requested`). Called with the context current on the calling thread. The default reports no swap
     * control. */
    virtual TesseraResult getSwapControl(TesseraSwapControl& /*out*/) noexcept {
        return TESSERA_SUCCESS;
    }

    /* Polls the driver for a GPU reset (glGetGraphicsResetStatus). Called with the context current on the
     * calling thread. `out` is a TESSERA_RESET_* value. UNSUPPORTED if the context has no reset notification.
     */
    virtual TesseraResult queryResetStatus(int32_t& /*out*/) noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }

    /* Fills `out` (kind and handles; structSize is handled by the caller). Borrowed objects, see tessera.h.
     */
    virtual TesseraResult nativeHandles(TesseraNativeHandles& /*out*/) const noexcept {
        return TESSERA_ERROR_UNSUPPORTED;
    }

    /* Which C++ class this object is, without RTTI (Tessera builds with -fno-rtti too, ROADMAP 13.4). A
     * backend's context class says TESSERA_CONTEXT_CLASS_TAG; contextCast<T>() then recovers it from a
     * ContextObject, or says "not mine" (a context of another backend). Classes that do not say it (test
     * fakes) are never cast to. */
    virtual const void* classTag() const noexcept {
        return nullptr;
    }

    ContextAffinity affinity;

    // ---- bookkeeping owned by the core (set by Runtime right after creation; backends leave it alone)
    // -------
    TesseraContextConfig request = {}; // what this context was created from, for tesseraRecreateContext
    uint64_t shareGroup = 0;           // contexts sharing objects have the same group id
    std::atomic<int32_t> requestedInterval{TESSERA_SWAP_UNKNOWN}; // last successful tesseraSetSwapInterval
    std::atomic<int32_t> lossCause{TESSERA_LOSS_NONE};            // why it was lost (TESSERA_LOSS_*)
    const char* backendName = ""; // the backend that created it (a literal), for share preflight
    std::atomic<bool> lost{false};
    std::atomic<int32_t> lostStatus{TESSERA_RESET_NONE};
};

/* In the body of a context class that backends downcast to (see ContextObject::classTag). The tag is the
 * address of a variable that only this class has. */
#define TESSERA_CONTEXT_CLASS_TAG                                                                            \
    static const void* classTagValue() noexcept {                                                            \
        static const char tag = 0;                                                                           \
        return &tag;                                                                                         \
    }                                                                                                        \
    const void* classTag() const noexcept override {                                                         \
        return classTagValue();                                                                              \
    }

/* The context as a T, or null if it is not one (it belongs to another backend). T has
 * TESSERA_CONTEXT_CLASS_TAG. */
template <class T> std::shared_ptr<T> contextCast(const std::shared_ptr<ContextObject>& p) noexcept {
    if (!p || p->classTag() != T::classTagValue())
        return std::shared_ptr<T>();
    return std::static_pointer_cast<T>(p);
}
template <class T> const T* contextCast(const ContextObject& p) noexcept {
    return p.classTag() == T::classTagValue() ? static_cast<const T*>(&p) : nullptr;
}

/* `shareWith` as a backend's own context class: null when there is nothing to share with, UNSUPPORTED when it
 * belongs to another backend (so the creation falls through to that one). */
template <class T>
TesseraResult shareParent(const std::shared_ptr<ContextObject>& shareWith, std::shared_ptr<T>& parent) {
    parent = contextCast<T>(shareWith);
    if (shareWith && !parent)
        return fail(TESSERA_ERROR_UNSUPPORTED, "cannot share objects with a context from another backend");
    return TESSERA_SUCCESS;
}

/*
 * A platform backend (WGL, GLX, EGL, CGL, ...). Implementations must:
 *  - save/restore the caller's native current context (ForeignContextGuard) around everything they do,
 *  - return TESSERA_ERROR_UNSUPPORTED (without side effects) if they cannot serve the request at all,
 *    so the next backend gets a chance,
 *  - report any other failure with a specific code and last-error message.
 */
class Backend {
  public:
    virtual ~Backend() = default;
    virtual const char* name() const noexcept = 0;
    virtual TesseraResult createContext(const TesseraContextConfig& config,
                                        const std::shared_ptr<ContextObject>& shareWith,
                                        std::shared_ptr<ContextObject>& out) = 0;
    /* Can this backend honour the GPU this request names (adapterLuid, gpuPreference or the `adapter` id)?
     * Backends that cannot are skipped for such a request (so it fails with UNSUPPORTED instead of silently
     * using whatever GPU the backend picks). Never called for a request that names no GPU. */
    virtual bool supportsAdapterSelection(const TesseraContextConfig& /*config*/) const noexcept {
        return false;
    }
    /* May an OpenGL and an OpenGL ES context of this backend share objects? (WGL's and GLX's drivers accepted
     * it in testing; the EGL backend refuses, as the spec leaves it undefined.) Used by tesseraCanShare. */
    virtual bool sharesAcrossApis() const noexcept {
        return false;
    }
    /* Sharing preflight (tesseraCanShare): a reason this backend knows why `config` cannot share objects with
     * `parent` (a context of THIS backend), or TESSERA_SHARE_OK. The generic checks (API, lost, adapter,
     * backend) are the core's; this is for what only the backend knows (CGL: a core context cannot share with
     * a legacy one). Must not touch the driver. */
    virtual int32_t shareProblem(const TesseraContextConfig& /*config*/,
                                 const ContextObject& /*parent*/) const noexcept {
        return TESSERA_SHARE_OK;
    }
    /* The framebuffer formats this backend offers for `config`, best first, with `relaxed` set against the
     * request (tesseraEnumerateConfigs). `index` and `backend` are filled in by the caller. UNSUPPORTED =
     * this backend cannot serve the request at all (the next one is asked), NO_MATCHING_CONFIG is not an
     * error here: an empty list is a valid answer. */
    virtual TesseraResult enumerateConfigs(const TesseraContextConfig& /*config*/,
                                           std::vector<TesseraConfigInfo>& /*out*/) {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    /* The best-ranked format as the number a host creates its own window with (tesseraChooseWindowFormat).
     * UNSUPPORTED for a kind of window this backend does not serve. */
    virtual TesseraResult chooseWindowFormat(const TesseraContextConfig& /*config*/, uint32_t /*kind*/,
                                             TesseraWindowFormat& /*out*/) {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    /* Appends the GPUs this backend can use (tesseraEnumerateAdapters). `backend` is filled in by the caller.
     */
    virtual void enumerateAdapters(std::vector<TesseraAdapterInfo>& /*out*/) {}
    /* Renders into a caller-owned window; see tesseraCreateContextForWindow. UNSUPPORTED by default (without
     * side effects). */
    virtual TesseraResult createContextForWindow(const TesseraContextConfig& /*config*/,
                                                 uint64_t /*nativeWindow*/, uint32_t /*flags*/,
                                                 const std::shared_ptr<ContextObject>& /*shareWith*/,
                                                 std::shared_ptr<ContextObject>& /*out*/) {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    /* Renders into a caller-owned window of any kind (see tesseraCreateContextForNativeWindow). The default
     * serves the kinds the integer form already covers (Win32 and X11) through createContextForWindow;
     * anything else is UNSUPPORTED. */
    virtual TesseraResult createContextForNativeWindow(const TesseraContextConfig& config,
                                                       const TesseraNativeWindow& window, uint32_t flags,
                                                       const std::shared_ptr<ContextObject>& shareWith,
                                                       std::shared_ptr<ContextObject>& out) {
        if (window.kind == nativeWindowKind())
            return createContextForWindow(config, window.window, flags, shareWith, out);
        return fail(TESSERA_ERROR_UNSUPPORTED, "this backend cannot attach to that kind of window");
    }
    /* The TESSERA_WINDOW_* kind whose handle createContextForWindow takes (0 = none). */
    virtual uint32_t nativeWindowKind() const noexcept {
        return 0;
    }
    /* Null if unknown. May be called with or without a context current. */
    virtual void* getProcAddress(const char* /*name*/) noexcept {
        return nullptr;
    }
};

} // namespace tessera::context
