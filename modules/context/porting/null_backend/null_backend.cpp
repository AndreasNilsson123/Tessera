// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "null_backend.hpp"

#include <tessera/tessera.h>

#include <cstring>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "core/foreign_state.hpp"
#include "core/log.hpp"
#include "core/trace.hpp"
#include "platform/common/format_rank.hpp"
#include "platform/common/gl_query.hpp"

// A backend that talks to no driver, written out in full so that a port can start from it (docs/porting.md
// walks through it). Every place where a real backend calls its platform's GL API is marked PORT:. Everything
// else - how a request is turned into a format, which error codes mean what, how a context is described - is
// what the conformance suite checks, and stays the same in a port.

namespace tessera_null {
namespace {

using tessera::context::Backend;
using tessera::context::ContextObject;

// ---- the "driver"
// -------------------------------------------------------------------------------------------------------------
// PORT: replace by what the platform reports: its list of framebuffer formats (EGL: eglChooseConfig +
// eglGetConfigAttrib; GLX: glXGetFBConfigs; WGL: wglChoosePixelFormatARB), as FormatCandidates with a native
// id each (unique within the list).
std::vector<tessera::context::FormatCandidate> offeredFormats() {
    std::vector<tessera::context::FormatCandidate> all;
    int64_t id = 1;
    for (int samples : {0, 4}) {
        for (bool srgb : {false, true}) {
            tessera::context::FormatCandidate c;
            c.id = id++;
            c.red = c.green = c.blue = c.alpha = 8;
            c.depth = 24;
            c.stencil = 8;
            c.samples = samples;
            c.srgb = srgb;
            c.doubleBuffer = true;
            all.push_back(c);
        }
    }
    tessera::context::FormatCandidate
        small; // a small one, so that a request for little is not answered with a lot
    small.id = id++;
    small.red = small.green = small.blue = 5;
    small.depth = 16;
    small.doubleBuffer = true;
    all.push_back(small);
    return all;
}

// PORT: the newest version the platform's GL offers for each API.
constexpr int kMaxDesktopMajor = 4, kMaxDesktopMinor = 6;
constexpr int kMaxEsMajor = 3, kMaxEsMinor = 2;
// PORT: the context flags the platform can honour. The others are refused (strict) or dropped (best effort,
// reported as relaxed).
constexpr uint32_t kSupportedFlags = TESSERA_FLAG_DEBUG | TESSERA_FLAG_FORWARD_COMPATIBLE |
                                     TESSERA_FLAG_SRGB | TESSERA_FLAG_DOUBLE_BUFFER |
                                     TESSERA_FLAG_RELEASE_FLUSH | TESSERA_FLAG_EXACT_VERSION |
                                     TESSERA_FLAG_NO_RESET_POLL | TESSERA_FLAG_REQUIRE_ACCELERATED;

// What is "current" on this thread in the platform's own terms (PORT: glXGetCurrentContext,
// wglGetCurrentContext, ...). The core tracks which Tessera context a thread holds; the backend only talks to
// the driver.
thread_local const void* t_nativeCurrent = nullptr;

template <std::size_t N> void copyText(char (&dst)[N], const char* src) {
    tessera::context::copyString(dst, N, src);
}

// ---- a context
// ----------------------------------------------------------------------------------------------------------------
class NullContext final : public ContextObject {
  public:
    // Lets the backend recover its own class from a ContextObject without RTTI (a share parent,
    // shareProblem).
    TESSERA_CONTEXT_CLASS_TAG

    NullContext(const TesseraContextConfig& request, const tessera::context::FormatCandidate& format,
                uint32_t grantedFlags, int versionMajor, int versionMinor)
        : request_(request), format_(format), flags_(grantedFlags), major_(versionMajor),
          minor_(versionMinor) {}

    // PORT: destroy the native context (and its surface). Must not throw; must tolerate being the current
    // context of another thread.
    ~NullContext() override = default;

    // Reports what was GRANTED, read back from the driver, never copied from the request (a driver may give
    // less in best-effort mode).
    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out.api = request_.api;
        out.versionMajor = major_;
        out.versionMinor = minor_;
        out.profile =
            request_.api == TESSERA_API_OPENGL
                ? (request_.profile == TESSERA_PROFILE_ANY ? TESSERA_PROFILE_CORE : request_.profile)
                : TESSERA_PROFILE_ANY;
        out.flags = flags_ | (format_.srgb ? TESSERA_FLAG_SRGB : 0u) |
                    (format_.doubleBuffer ? TESSERA_FLAG_DOUBLE_BUFFER : 0u);
        out.surface =
            request_.surface == TESSERA_SURFACE_DEFAULT ? TESSERA_SURFACE_PBUFFER : request_.surface;
        out.samples = format_.samples;
        out.redBits = format_.red;
        out.greenBits = format_.green;
        out.blueBits = format_.blue;
        out.alphaBits = format_.alpha;
        out.depthBits = format_.depth;
        out.stencilBits = format_.stencil;
        copyText(out.vendor, "Tessera");
        copyText(out.renderer, "Null (no GPU)");
        copyText(out.version, (std::to_string(major_) + "." + std::to_string(minor_) + " null").c_str());
        out.priority = TESSERA_PRIORITY_DEFAULT;
        out.adapterClass = TESSERA_ADAPTER_SOFTWARE;
        out.configId = static_cast<uint32_t>(format_.id);
        out.accelerated = TESSERA_ACCEL_SOFTWARE;
        out.relaxed = static_cast<uint16_t>(tessera::context::relaxedFrom(request_, out));
        return TESSERA_SUCCESS;
    }

    // PORT: make the native context current on the calling thread (glXMakeContextCurrent, wglMakeCurrent,
    // eglMakeCurrent). A lost context is reported as TESSERA_ERROR_CONTEXT_LOST so that the core can mark it
    // lost.
    TesseraResult bindCurrent() noexcept override {
        t_nativeCurrent = this;
        return TESSERA_SUCCESS;
    }
    // PORT: release it, but ONLY if it is still the native current context of this thread: some other library
    // may have changed it since.
    void unbindCurrent() noexcept override {
        if (t_nativeCurrent == this)
            t_nativeCurrent = nullptr;
    }
    // PORT: present the back buffer (a no-op for a pbuffer or surfaceless context).
    TesseraResult swapBuffers() noexcept override {
        return TESSERA_SUCCESS;
    }
    // PORT: the platform's swap-interval call; UNSUPPORTED where there is none.
    TesseraResult setSwapInterval(int32_t) noexcept override {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    // PORT: the platform's reset-status query (glGetGraphicsResetStatus); UNSUPPORTED when the context has no
    // reset notification.
    TesseraResult queryResetStatus(int32_t&) noexcept override {
        return TESSERA_ERROR_UNSUPPORTED;
    }
    // PORT: the native objects another library needs to interoperate (HGLRC/HDC, GLXContext/Display,
    // EGLContext/EGLDisplay, ...).
    TesseraResult nativeHandles(TesseraNativeHandles&) const noexcept override {
        return TESSERA_ERROR_UNSUPPORTED;
    }

  private:
    TesseraContextConfig request_;
    tessera::context::FormatCandidate format_;
    uint32_t flags_;
    int major_, minor_;
};

// ---- the backend
// --------------------------------------------------------------------------------------------------------------
class NullBackend final : public Backend {
  public:
    const char* name() const noexcept override {
        return "null"; // what TESSERA_BACKEND= names, what probe reports, what backendName of a context is
    }

    TesseraResult createContext(const TesseraContextConfig& c,
                                const std::shared_ptr<ContextObject>& shareWith,
                                std::shared_ptr<ContextObject>& out) override {
        // The rule of the contract: UNSUPPORTED, without side effects, means "this backend cannot serve the
        // request at all, ask the next one". Anything else is a specific failure of a backend that could have
        // served it.
        if (c.api != TESSERA_API_OPENGL && c.api != TESSERA_API_OPENGL_ES)
            return TESSERA_ERROR_UNSUPPORTED;

        // The caller's current context is theirs: capture it now and put it back on every path out. (PORT: a
        // real policy, see WglForeignOps / GlxForeignOps / EglForeignOps / CglForeignOps; this one has
        // nothing to capture.)
        tessera::context::ScopedForeignState<tessera::context::NullForeignOps> guest;
        tessera::context::traceBackend("null");

        // A parent has to be one of ours.
        std::shared_ptr<NullContext> parent;
        if (shareWith) {
            parent = tessera::context::contextCast<NullContext>(shareWith);
            if (!parent)
                return tessera::context::fail(TESSERA_ERROR_UNSUPPORTED,
                                              "cannot share objects with a context from another backend");
        }

        // The version: the requested one is a MINIMUM, never relaxed. 0 = any: take the newest.
        const bool es = c.api == TESSERA_API_OPENGL_ES;
        const int maxMajor = es ? kMaxEsMajor : kMaxDesktopMajor;
        const int maxMinor = es ? kMaxEsMinor : kMaxDesktopMinor;
        if (c.versionMajor > maxMajor || (c.versionMajor == maxMajor && c.versionMinor > maxMinor)) {
            tessera::context::traceVersion(TESSERA_ERROR_NO_MATCHING_CONFIG, c.versionMajor, c.versionMinor,
                                           "newer than the null backend offers");
            return tessera::context::fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                                          std::string("the null backend offers ") +
                                              (es ? "OpenGL ES " : "OpenGL ") + std::to_string(maxMajor) +
                                              "." + std::to_string(maxMinor) + " at most");
        }
        const int major =
            (c.flags & TESSERA_FLAG_EXACT_VERSION) && c.versionMajor ? c.versionMajor : maxMajor;
        const int minor =
            (c.flags & TESSERA_FLAG_EXACT_VERSION) && c.versionMajor ? c.versionMinor : maxMinor;
        tessera::context::traceVersion(TESSERA_SUCCESS, major, minor, "");

        // Context flags the platform cannot honour: strict fails, best effort drops them and says so
        // (RELAXED_FLAGS, computed by core).
        const uint32_t unsupported = c.flags & ~kSupportedFlags;
        if (unsupported && c.fallback == TESSERA_FALLBACK_STRICT)
            return tessera::context::fail(
                TESSERA_ERROR_NO_MATCHING_CONFIG,
                "the null backend cannot honour these context flags (robustness, no-error)");
        const uint32_t granted =
            c.flags & kSupportedFlags & ~(TESSERA_FLAG_SRGB | TESSERA_FLAG_DOUBLE_BUFFER);

        // The framebuffer format: ONE shared function ranks what the driver offers, so the same request
        // always gives the same format.
        const tessera::context::FormatWish wish = tessera::context::makeWish(
            c, c.samples, (c.flags & TESSERA_FLAG_SRGB) != 0, (c.flags & TESSERA_FLAG_DOUBLE_BUFFER) != 0);
        const std::vector<tessera::context::FormatCandidate> formats = offeredFormats();
        const std::vector<tessera::context::RankedFormat> ranked =
            tessera::context::rankFormats(wish, formats);
        if (ranked.empty()) {
            const std::string why = tessera::context::explainNoFormat(wish, formats);
            tessera::context::traceConfig(TESSERA_ERROR_NO_MATCHING_CONFIG, 0, 0, why);
            return tessera::context::fail(
                TESSERA_ERROR_NO_MATCHING_CONFIG,
                "no framebuffer configuration matches the requested configuration: " + why);
        }
        const std::size_t at =
            c.configIndex != 0 ? c.configIndex - 1 : 0; // configIndex is 1-based; 0 = the best
        if (at >= ranked.size())
            return tessera::context::fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                                          "configIndex is beyond the formats that serve the request");
        tessera::context::traceConfig(TESSERA_SUCCESS, static_cast<uint64_t>(ranked[at].format.id),
                                      ranked[at].missing, "");

        // PORT: create the native context here (with `parent`'s native context as the share list) and a
        // surface if the request needs one. Failures: out of memory -> OUT_OF_MEMORY, anything the platform
        // refuses -> PLATFORM with a message that says what and why.
        out = std::make_shared<NullContext>(c, ranked[at].format, granted, major, minor);
        return TESSERA_SUCCESS;
    }

    // tesseraEnumerateConfigs: the ranked formats for a request, with what each would give up. An empty list
    // is a valid answer.
    TesseraResult enumerateConfigs(const TesseraContextConfig& c,
                                   std::vector<TesseraConfigInfo>& out) override {
        if (c.api != TESSERA_API_OPENGL && c.api != TESSERA_API_OPENGL_ES)
            return TESSERA_ERROR_UNSUPPORTED;
        const tessera::context::FormatWish wish = tessera::context::makeWish(
            c, c.samples, (c.flags & TESSERA_FLAG_SRGB) != 0, (c.flags & TESSERA_FLAG_DOUBLE_BUFFER) != 0);
        for (const tessera::context::RankedFormat& rf :
             tessera::context::rankFormats(wish, offeredFormats())) {
            TesseraConfigInfo info = tesseraDefaultConfigInfo();
            info.nativeId = static_cast<uint64_t>(rf.format.id);
            info.redBits = rf.format.red;
            info.greenBits = rf.format.green;
            info.blueBits = rf.format.blue;
            info.alphaBits = rf.format.alpha;
            info.depthBits = rf.format.depth;
            info.stencilBits = rf.format.stencil;
            info.samples = rf.format.samples;
            info.flags = (rf.format.srgb ? TESSERA_FLAG_SRGB : 0u) |
                         (rf.format.doubleBuffer ? TESSERA_FLAG_DOUBLE_BUFFER : 0u);
            info.caveats = rf.format.caveats;
            info.accelerated = TESSERA_ACCEL_SOFTWARE;
            info.relaxed = rf.missing;
            out.push_back(info);
        }
        return TESSERA_SUCCESS;
    }

    // PORT: the platform's proc-address lookup. Null if unknown; may be called with or without a context
    // current.
    void* getProcAddress(const char*) noexcept override {
        return nullptr;
    }
};

} // namespace

std::shared_ptr<tessera::context::Backend> makeNullBackend() {
    return std::make_shared<NullBackend>();
}

} // namespace tessera_null
