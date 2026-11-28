// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "wgl_backend.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "adapter.hpp"
#include "core/boundary.hpp"
#include "core/library.hpp"
#include "core/log.hpp"
#include "core/trace.hpp"
#include "platform/common/arb_context.hpp"
#include "platform/common/create_errors.hpp"
#include "platform/common/format_rank.hpp"
#include "platform/common/gl_debug.hpp"
#include "platform/common/gl_query.hpp"
#include "platform/common/quirks.hpp"
#include "platform/common/share_format.hpp"
#include "platform/common/swap_control.hpp"
#include "platform/common/version_negotiation.hpp"
#include "wgl_api.hpp"
#include "window_host.hpp"

namespace tessera::win32 {
namespace {

// ---- WGL pixel-format constants (kept local; we do not depend on wglext.h) -------------------------
constexpr int kWglDrawToWindow = 0x2001;
constexpr int kWglSupportOpenGL = 0x2010;
constexpr int kWglDoubleBuffer = 0x2011;
constexpr int kWglStereo = 0x2012;
constexpr int kWglPixelType = 0x2013;
constexpr int kWglRedBits = 0x2015;
constexpr int kWglGreenBits = 0x2017;
constexpr int kWglBlueBits = 0x2019;
constexpr int kWglAlphaBits = 0x201B;
constexpr int kWglDepthBits = 0x2022;
constexpr int kWglStencilBits = 0x2023;
constexpr int kWglTypeRgba = 0x202B;
constexpr int kWglTypeRgbaFloat = 0x21A0;
constexpr int kWglDrawToPbuffer = 0x202D;
constexpr int kWglSampleBuffers = 0x2041;
constexpr int kWglSamples = 0x2042;
constexpr int kWglFramebufferSrgb = 0x20A9;

using PfnCreateContextAttribs = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
using PfnChoosePixelFormat = BOOL(WINAPI*)(HDC, const int*, const FLOAT*, UINT, int*, UINT*);
using PfnGetPixelFormatAttribiv = BOOL(WINAPI*)(HDC, int, int, UINT, const int*, int*);
using PfnGetExtensionsString = const char*(WINAPI*)(HDC);
using PfnSwapInterval = BOOL(WINAPI*)(int);
using PfnGetSwapInterval = int(WINAPI*)(void);
using PfnCreatePbuffer = HANDLE(WINAPI*)(HDC, int, int, int, const int*);
using PfnGetPbufferDC = HDC(WINAPI*)(HANDLE);
using PfnReleasePbufferDC = int(WINAPI*)(HANDLE, HDC);
using PfnDestroyPbuffer = BOOL(WINAPI*)(HANDLE);

struct ExtFns {
    PfnCreateContextAttribs createContextAttribs = nullptr;
    PfnChoosePixelFormat choosePixelFormat = nullptr;
    PfnGetPixelFormatAttribiv getPixelFormatAttribiv = nullptr;
    PfnGetExtensionsString getExtensionsString = nullptr;
    PfnSwapInterval swapInterval = nullptr;
    PfnGetSwapInterval getSwapInterval = nullptr;
    PfnCreatePbuffer createPbuffer = nullptr;
    PfnGetPbufferDC getPbufferDC = nullptr;
    PfnReleasePbufferDC releasePbufferDC = nullptr;
    PfnDestroyPbuffer destroyPbuffer = nullptr;
};

// ---- state shared by the backend and all of its contexts ------------------------------------------

class WglShared {
  public:
    const WglApi* api = nullptr;
    WindowHost host;
    ExtFns fn;
    DriverIdentity
        identity; // who the OpenGL driver is, read from the bootstrap context (valid after initExtensions)
    // The pixel formats of the hidden windows' device, by drawable kind (pbuffer or window): listing them is
    // one driver call per format, so it is done once, and never cached when a call failed.
    mutable std::mutex formatMutex;
    mutable std::map<bool, std::vector<FormatCandidate>> formatCache;

    bool has(const char* extension) const {
        return std::find(exts_.begin(), exts_.end(), extension) != exts_.end();
    }

    /* Creates a throwaway legacy context to reach the ARB entry points and read the extension list.
     * Idempotent. The caller must hold a ForeignContextGuard: this changes the thread's current context. */
    bool initExtensions(std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (done_)
            return true;

        WindowHost::Window window;
        if (!host.createWindow(window, error))
            return false;

        HGLRC rc = nullptr;
        bool ok = false;
        do {
            PIXELFORMATDESCRIPTOR pfd = {};
            pfd.nSize = sizeof pfd;
            pfd.nVersion = 1;
            pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
            pfd.iPixelType = PFD_TYPE_RGBA;
            pfd.cColorBits = 32;
            pfd.cDepthBits = 24;
            pfd.iLayerType = PFD_MAIN_PLANE;
            const int pf = ChoosePixelFormat(window.dc, &pfd);
            if (!pf || !SetPixelFormat(window.dc, pf, &pfd)) {
                error = describeWin32Error("no usable pixel format for the bootstrap window", GetLastError());
                break;
            }
            rc = api->createContext(window.dc);
            if (!rc) {
                error = describeWin32Error("wglCreateContext failed (is a graphics driver installed?)",
                                           GetLastError());
                break;
            }
            if (!api->makeCurrent(window.dc, rc)) {
                error = describeWin32Error("wglMakeCurrent failed on the bootstrap context", GetLastError());
                break;
            }
            resolve();
            {
                using GetString = const unsigned char*(WINAPI*)(unsigned);
                const auto getString = reinterpret_cast<GetString>(api->lib.symbol("glGetString"));
                auto text = [&](unsigned name) {
                    const unsigned char* s = getString ? getString(name) : nullptr;
                    return s ? std::string(reinterpret_cast<const char*>(s)) : std::string();
                };
                identity.backend = "wgl";
                identity.vendor = text(0x1F00);   // GL_VENDOR
                identity.renderer = text(0x1F01); // GL_RENDERER
                identity.version = text(0x1F02);  // GL_VERSION
            }
            const char* list = nullptr;
            if (fn.getExtensionsString)
                list = fn.getExtensionsString(window.dc);
            if (list) {
                const char* p = list;
                while (*p) {
                    const char* e = p;
                    while (*e && *e != ' ')
                        ++e;
                    if (e > p)
                        exts_.emplace_back(p, static_cast<std::size_t>(e - p));
                    p = *e ? e + 1 : e;
                }
            }
            ok = true;
        } while (false);

        if (rc) {
            if (api->getCurrentContext() == rc)
                api->makeCurrent(nullptr, nullptr);
            api->deleteContext(rc);
        }
        host.destroyWindow(window);
        if (ok) {
            done_ = true;
            logf(TESSERA_LOG_DEBUG, "WGL: %zu extensions, ARB_create_context=%d ARB_pixel_format=%d",
                 exts_.size(), fn.createContextAttribs != nullptr, fn.choosePixelFormat != nullptr);
        }
        return ok;
    }

  private:
    template <class Fn> void get(const char* name, Fn& out) {
        PROC p = api->getProcAddress(name);
        out = isPlausibleProcAddress(reinterpret_cast<void*>(p)) ? reinterpret_cast<Fn>(p) : nullptr;
    }
    void resolve() {
        get("wglCreateContextAttribsARB", fn.createContextAttribs);
        get("wglChoosePixelFormatARB", fn.choosePixelFormat);
        get("wglGetPixelFormatAttribivARB", fn.getPixelFormatAttribiv);
        get("wglGetExtensionsStringARB", fn.getExtensionsString);
        if (!fn.getExtensionsString)
            get("wglGetExtensionsStringEXT", fn.getExtensionsString);
        get("wglSwapIntervalEXT", fn.swapInterval);
        get("wglGetSwapIntervalEXT", fn.getSwapInterval);
        get("wglCreatePbufferARB", fn.createPbuffer);
        get("wglGetPbufferDCARB", fn.getPbufferDC);
        get("wglReleasePbufferDCARB", fn.releasePbufferDC);
        get("wglDestroyPbufferARB", fn.destroyPbuffer);
    }

    std::mutex mutex_;
    bool done_ = false;
    std::vector<std::string> exts_;
};

// ---- a native context ---------------------------------------------------------------------------

class WglContext final : public ContextObject {
  public:
    TESSERA_CONTEXT_CLASS_TAG
    explicit WglContext(std::shared_ptr<WglShared> shared) : shared_(std::move(shared)) {}
    ~WglContext() override {
        destroy();
    }

    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out = info;
        return TESSERA_SUCCESS;
    }

    TesseraResult nativeHandles(TesseraNativeHandles& out) const noexcept override {
        out.kind = TESSERA_NATIVE_WGL;
        out.handles[0] = static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(rc));
        out.handles[1] = static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(dc));
        out.handles[2] = static_cast<uint64_t>(
            reinterpret_cast<std::uintptr_t>(foreignWindow ? foreignWindow : window.hwnd));
        out.handles[3] = static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(pbuffer));
        out.handles[4] = static_cast<uint64_t>(pixelFormat);
        return TESSERA_SUCCESS;
    }

    TesseraResult bindCurrent() noexcept override {
        if (foreignWindow && !IsWindow(foreignWindow))
            return fail(TESSERA_ERROR_PLATFORM, "the window this context renders into no longer exists");
        if (!shared_->api->makeCurrent(dc, rc))
            return fail(TESSERA_ERROR_PLATFORM, describeWin32Error("wglMakeCurrent failed", GetLastError()));
        return TESSERA_SUCCESS;
    }

    void unbindCurrent() noexcept override {
        if (rc && shared_->api->getCurrentContext() == rc)
            shared_->api->makeCurrent(nullptr, nullptr);
    }

    TesseraResult swapBuffers() noexcept override {
        if (pbuffer)
            return TESSERA_SUCCESS; // nothing to present
        if (foreignWindow && !IsWindow(foreignWindow))
            return fail(TESSERA_ERROR_WINDOW_GONE, "the window this context renders into no longer exists");
        if (!SwapBuffers(dc)) {
            const DWORD e = GetLastError();
            // 1400 ERROR_INVALID_WINDOW_HANDLE, 6 ERROR_INVALID_HANDLE, 1402 ERROR_INVALID_CURSOR_HANDLE
            // excluded: the window or its DC went away under us
            if (foreignWindow && (e == 1400 || e == 6))
                return fail(TESSERA_ERROR_WINDOW_GONE, describeWin32Error("SwapBuffers failed", e));
            return fail(TESSERA_ERROR_PLATFORM, describeWin32Error("SwapBuffers failed", e));
        }
        return TESSERA_SUCCESS;
    }

    TesseraResult setSwapInterval(int32_t interval) noexcept override {
        if (!shared_->fn.swapInterval || !shared_->has("WGL_EXT_swap_control"))
            return fail(TESSERA_ERROR_UNSUPPORTED, "WGL_EXT_swap_control is not available");
        if (interval < 0 && !shared_->has("WGL_EXT_swap_control_tear"))
            return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                        "adaptive vsync (WGL_EXT_swap_control_tear) is not available");
        if (pbuffer)
            return fail(TESSERA_ERROR_UNSUPPORTED, "swap interval does not apply to pbuffers");
        if (!shared_->fn.swapInterval(interval))
            return fail(TESSERA_ERROR_PLATFORM,
                        describeWin32Error("wglSwapIntervalEXT failed", GetLastError()));
        return TESSERA_SUCCESS;
    }

    TesseraResult getSwapControl(TesseraSwapControl& out) noexcept override {
        WglSwapInputs in;
        in.hasExt = shared_->has("WGL_EXT_swap_control");
        in.hasTear = shared_->has("WGL_EXT_swap_control_tear");
        in.setFn = shared_->fn.swapInterval != nullptr;
        in.getFn = shared_->fn.getSwapInterval != nullptr;
        out.caps = wglSwapCaps(in, !pbuffer);
        if (out.caps & TESSERA_SWAP_CAP_READBACK)
            out.applied =
                shared_->fn
                    .getSwapInterval(); // the current context's drawable; the core guarantees "current"
        return TESSERA_SUCCESS;
    }

    // A caller's window is resized by its owner and the surface follows by itself; our own hidden window has
    // no one to tell.
    TesseraResult resizeWindow(int32_t, int32_t) noexcept override {
        return foreignWindow
                   ? TESSERA_SUCCESS
                   : fail(TESSERA_ERROR_UNSUPPORTED, "this context has no window of a caller's to resize");
    }

    TesseraResult queryResetStatus(int32_t& out) noexcept override {
        return queryResetStatusFrom(resetFn, info.flags, out);
    }

    GlResetStatusFn resetFn = nullptr;
    std::shared_ptr<WglShared> shared_;
    WindowHost::Window window;
    HWND foreignWindow =
        nullptr; // a caller's window we render into (borrowed: never destroyed, only its DC is released)
    HANDLE pbuffer = nullptr;
    HDC dc = nullptr; // window DC, or pbuffer DC
    int pixelFormat = 0;
    HGLRC rc = nullptr;
    std::shared_ptr<WglContext> parent; // keeps a share parent's native context alive as long as we are
    TesseraContextInfo info = {};

  private:
    void destroy() noexcept {
        const WglApi* api = shared_->api;
        if (rc) {
            if (api->getCurrentContext() == rc)
                api->makeCurrent(nullptr, nullptr);
            api->deleteContext(rc);
            rc = nullptr;
        }
        if (pbuffer) {
            if (dc && shared_->fn.releasePbufferDC)
                shared_->fn.releasePbufferDC(pbuffer, dc);
            if (shared_->fn.destroyPbuffer)
                shared_->fn.destroyPbuffer(pbuffer);
            pbuffer = nullptr;
        }
        shared_->host.destroyWindow(window);
        if (foreignWindow && dc)
            ReleaseDC(foreignWindow, dc); // the window itself is not ours to destroy
        dc = nullptr;
    }
};

// ---- pixel format negotiation ---------------------------------------------------------------------

constexpr int kWglNumberPixelFormats = 0x2000;
constexpr int kWglAcceleration = 0x2003;
constexpr int kWglNoAcceleration = 0x2025;

bool setPixelFormat(HDC dc, int pf) {
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    DescribePixelFormat(dc, pf, sizeof pfd, &pfd); // may fail for ARB-only formats; pfd stays a valid stub
    return SetPixelFormat(dc, pf, &pfd) != FALSE;
}

/* Every pixel format the driver offers that can draw to the kind of drawable asked for, as ranking candidates
 * (id = the pixel format index). The ARB query reaches formats GDI cannot describe (multisampled, float,
 * sRGB); without it the GDI list is all there is. Formats that run on Microsoft's software renderer are left
 * out when the machine has a driver of its own: nobody asks for them by accident and a request must not end
 * up there. */
std::vector<FormatCandidate> buildPixelFormats(const WglShared& sh, HDC dc, bool pbuffer, bool& complete) {
    complete = true;
    std::vector<FormatCandidate> out;
    int count = 0;
    const bool haveArb = sh.fn.getPixelFormatAttribiv != nullptr && sh.has("WGL_ARB_pixel_format");
    if (haveArb) {
        const int key = kWglNumberPixelFormats;
        int n = 0;
        if (sh.fn.getPixelFormatAttribiv(dc, 1, 0, 1, &key, &n) && n > 0)
            count = n;
        else
            complete = false;
    }
    if (count > 0) {
        std::vector<int> keys = {pbuffer ? kWglDrawToPbuffer : kWglDrawToWindow,
                                 kWglSupportOpenGL,
                                 kWglAcceleration,
                                 kWglPixelType,
                                 kWglDoubleBuffer,
                                 kWglStereo,
                                 kWglRedBits,
                                 kWglGreenBits,
                                 kWglBlueBits,
                                 kWglAlphaBits,
                                 kWglDepthBits,
                                 kWglStencilBits};
        const bool haveSamples = sh.has("WGL_ARB_multisample");
        const bool haveSrgb = sh.has("WGL_ARB_framebuffer_sRGB") || sh.has("WGL_EXT_framebuffer_sRGB");
        const std::size_t samplesAt = keys.size();
        if (haveSamples)
            keys.push_back(kWglSamples);
        const std::size_t srgbAt = keys.size();
        if (haveSrgb)
            keys.push_back(kWglFramebufferSrgb);
        std::vector<int> values(keys.size());
        for (int pf = 1; pf <= count; ++pf) {
            std::fill(values.begin(), values.end(), 0);
            if (!sh.fn.getPixelFormatAttribiv(dc, pf, 0, static_cast<UINT>(keys.size()), keys.data(),
                                              values.data())) {
                complete = false;
                continue;
            }
            if (!values[0] || !values[1])
                continue; // cannot draw to this kind of drawable, or not with OpenGL
            if (values[3] != kWglTypeRgba && values[3] != kWglTypeRgbaFloat)
                continue;
            FormatCandidate c;
            c.id = pf;
            c.floatColor = values[3] == kWglTypeRgbaFloat;
            c.doubleBuffer = values[4] != 0;
            c.stereo = values[5] != 0;
            c.red = values[6];
            c.green = values[7];
            c.blue = values[8];
            c.alpha = values[9];
            c.depth = values[10];
            c.stencil = values[11];
            c.samples = haveSamples ? values[samplesAt] : 0;
            c.srgb = haveSrgb && values[srgbAt] != 0;
            if (values[2] == kWglNoAcceleration)
                c.caveats |= TESSERA_CAVEAT_SOFTWARE;
            out.push_back(c);
        }
    }
    if (out.empty()) {
        PIXELFORMATDESCRIPTOR pfd = {};
        pfd.nSize = sizeof pfd;
        pfd.nVersion = 1;
        const int n = DescribePixelFormat(dc, 1, sizeof pfd, &pfd);
        for (int pf = 1; pf <= n; ++pf) {
            if (!DescribePixelFormat(dc, pf, sizeof pfd, &pfd))
                continue;
            if (pbuffer || !(pfd.dwFlags & PFD_DRAW_TO_WINDOW) || !(pfd.dwFlags & PFD_SUPPORT_OPENGL) ||
                pfd.iPixelType != PFD_TYPE_RGBA)
                continue;
            FormatCandidate c;
            c.id = pf;
            c.doubleBuffer = (pfd.dwFlags & PFD_DOUBLEBUFFER) != 0;
            c.stereo = (pfd.dwFlags & PFD_STEREO) != 0;
            c.red = pfd.cRedBits;
            c.green = pfd.cGreenBits;
            c.blue = pfd.cBlueBits;
            c.alpha = pfd.cAlphaBits;
            c.depth = pfd.cDepthBits;
            c.stencil = pfd.cStencilBits;
            if ((pfd.dwFlags & PFD_GENERIC_FORMAT) && !(pfd.dwFlags & PFD_GENERIC_ACCELERATED))
                c.caveats |= TESSERA_CAVEAT_SOFTWARE;
            out.push_back(c);
        }
    }
    const bool anyAccelerated = std::any_of(out.begin(), out.end(), [](const FormatCandidate& c) {
        return !(c.caveats & TESSERA_CAVEAT_SOFTWARE);
    });
    if (anyAccelerated)
        out.erase(std::remove_if(
                      out.begin(), out.end(),
                      [](const FormatCandidate& c) { return (c.caveats & TESSERA_CAVEAT_SOFTWARE) != 0; }),
                  out.end());
    return out;
}

/* The formats, from the cache where the device context is one of our own hidden windows (`cacheable`): a
 * window of the caller's may be on another GPU's monitor and has its own list. */
std::vector<FormatCandidate> listPixelFormats(const WglShared& sh, HDC dc, bool pbuffer, bool cacheable) {
    if (cacheable) {
        std::lock_guard<std::mutex> lock(sh.formatMutex);
        const auto it = sh.formatCache.find(pbuffer);
        if (it != sh.formatCache.end())
            return it->second;
    }
    bool complete = true;
    std::vector<FormatCandidate> list = buildPixelFormats(sh, dc, pbuffer, complete);
    if (cacheable && complete && !list.empty()) {
        std::lock_guard<std::mutex> lock(sh.formatMutex);
        sh.formatCache[pbuffer] = list;
    }
    return list;
}

/* The request against what the driver offers: the ranked formats that can serve it. Strict requests list only
 * the ones that meet everything; best effort also the ones that meet the part it may give up. A strict
 * request for an extension feature the driver lacks has none (and says so in the last-error message). */
TesseraResult rankPixelFormats(const WglShared& sh, HDC dc, const TesseraContextConfig& c, bool pbuffer,
                               std::vector<FormatCandidate>& all, std::vector<RankedFormat>& ranked,
                               std::string& why, bool cacheable = true) {
    FormatRequest request;
    if (TesseraResult r = gateFormatFeatures(
            c, "WGL_", [&sh](const char* e) { return sh.has(e); }, request);
        r != TESSERA_SUCCESS) {
        why = tesseraGetLastErrorMessage();
        ranked.clear();
        return r;
    }
    all = listPixelFormats(sh, dc, pbuffer, cacheable);
    const FormatWish wish =
        makeWish(c, request.samples, request.srgb, (c.flags & TESSERA_FLAG_DOUBLE_BUFFER) != 0);
    ranked = rankFormats(wish, all);
    if (ranked.empty())
        why = explainNoFormat(wish, all);
    return TESSERA_SUCCESS;
}

/* The format to use: the ranked one that the window accepts, or the one TesseraContextConfig::configIndex
 * names. Every format tried is recorded in the attempt trace. On success `pfOut` is set (and, for windows,
 * applied). */
TesseraResult negotiatePixelFormat(const WglShared& sh, HDC dc, const TesseraContextConfig& c, bool pbuffer,
                                   int& pfOut, bool cacheable = true) {
    std::vector<FormatCandidate> all;
    std::vector<RankedFormat> ranked;
    std::string why;
    if (TesseraResult r = rankPixelFormats(sh, dc, c, pbuffer, all, ranked, why, cacheable);
        r != TESSERA_SUCCESS) {
        traceConfig(r, 0, 0, why);
        return r;
    }
    if (ranked.empty()) {
        traceConfig(TESSERA_ERROR_NO_MATCHING_CONFIG, 0, 0, why);
        return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                    "no pixel format matches the requested configuration: " + why);
    }
    std::size_t first = 0, last = ranked.size();
    if (c.configIndex != 0) {
        if (c.configIndex > ranked.size()) {
            traceConfig(TESSERA_ERROR_NO_MATCHING_CONFIG, 0, 0,
                        "configIndex " + std::to_string(c.configIndex) + " is beyond the " +
                            std::to_string(ranked.size()) + " formats that serve the request");
            return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                        "configIndex is beyond the formats that serve the request");
        }
        first = c.configIndex - 1;
        last = first + 1;
    }
    for (std::size_t i = first; i < last; ++i) {
        const RankedFormat& rf = ranked[i];
        const int pf = static_cast<int>(rf.format.id);
        if (pbuffer || setPixelFormat(dc, pf)) {
            traceConfig(TESSERA_SUCCESS, rf.format.id, rf.missing, "");
            pfOut = pf;
            if (rf.missing)
                logf(TESSERA_LOG_INFO, "WGL: pixel format %d relaxed (gives up 0x%x of the request)", pf,
                     rf.missing);
            return TESSERA_SUCCESS;
        }
        traceConfig(TESSERA_ERROR_PLATFORM, rf.format.id, rf.missing,
                    describeWin32Error("SetPixelFormat refused the format", GetLastError()));
    }
    return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                "the window refused every pixel format that serves the request");
}

// ---- native context creation ------------------------------------------------------------------------

TesseraResult createNativeContext(WglShared& sh, HDC dc, const TesseraContextConfig& c, HGLRC shareRc,
                                  HGLRC& rcOut) {
    const WglApi& api = *sh.api;

    ArbContextPlan plan;
    const TesseraResult planned = planArbContext(
        c, "WGL_", sh.fn.createContextAttribs != nullptr, [&sh](const char* e) { return sh.has(e); }, plan);
    if (planned != TESSERA_SUCCESS)
        return planned;

    if (plan.legacy) {
        HGLRC rc = api.createContext(dc);
        if (!rc)
            return fail(TESSERA_ERROR_PLATFORM,
                        describeWin32Error("wglCreateContext failed", GetLastError()));
        if (shareRc && !api.shareLists(shareRc, rc)) {
            const DWORD e = GetLastError();
            api.deleteContext(rc);
            return fail(TESSERA_ERROR_PLATFORM, describeWin32Error("wglShareLists failed", e));
        }
        rcOut = rc;
        return TESSERA_SUCCESS;
    }

    DWORD lastError = 0;
    const bool created =
        negotiateVersion(versionMemoryKey("wgl", 0, c), plan.versions, [&](const GlVersion& version) {
            const std::vector<int> attribs = plan.attribs(version);
            SetLastError(0);
            HGLRC rc = sh.fn.createContextAttribs(dc, shareRc, attribs.data());
            if (rc) {
                rcOut = rc;
                return true;
            }
            lastError = GetLastError();
            traceNote(describeWin32Error("wglCreateContextAttribsARB refused the version", lastError));
            return false;
        });
    if (created)
        return TESSERA_SUCCESS;

    // The driver rejected the request. The ARB spec names ERROR_INVALID_VERSION_ARB /
    // ERROR_INVALID_PROFILE_ARB, but drivers also answer a combination they dislike with plain Win32 codes
    // (NVIDIA: ERROR_INVALID_DATA), and put various high bits on all of them. Out-of-memory is the only
    // failure that is not about the request itself.
    switch (classifyWglCreateError(lastError)) { // create_errors.hpp: the one table of what a refusal means
    case TESSERA_ERROR_NO_MATCHING_CONFIG:
        return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                    "the driver does not support the requested OpenGL version/profile/flags");
    case TESSERA_ERROR_OUT_OF_MEMORY:
        return fail(TESSERA_ERROR_OUT_OF_MEMORY,
                    describeWin32Error("wglCreateContextAttribsARB failed", lastError));
    default:
        return fail(TESSERA_ERROR_PLATFORM,
                    describeWin32Error("wglCreateContextAttribsARB failed", lastError));
    }
}

// ---- reporting what we actually got -------------------------------------------------------------

/* Requires the context to be current on the calling thread. */
bool queryInfo(const WglShared& sh, HDC dc, int pf, const TesseraContextConfig& c, bool pbuffer,
               TesseraContextInfo& info) {
    const WglApi& api = *sh.api;
    GlQueryFns gl;
    gl.getString = reinterpret_cast<decltype(gl.getString)>(api.lib.symbol("glGetString"));
    gl.getIntegerv = reinterpret_cast<decltype(gl.getIntegerv)>(api.lib.symbol("glGetIntegerv"));
    gl.getError = reinterpret_cast<decltype(gl.getError)>(api.lib.symbol("glGetError"));
    if (!queryContextInfo(gl, info))
        return false;

    uint32_t flags = info.flags;

    // Pixel format: prefer the ARB query (also valid for ARB-only formats), fall back to GDI.
    bool queried = false;
    if (sh.fn.getPixelFormatAttribiv) {
        const int keys[] = {kWglRedBits,     kWglGreenBits,    kWglBlueBits, kWglAlphaBits, kWglDepthBits,
                            kWglStencilBits, kWglDoubleBuffer, kWglStereo,   kWglSamples,   kWglPixelType};
        int values[sizeof keys / sizeof keys[0]] = {};
        if (sh.fn.getPixelFormatAttribiv(dc, pf, 0, static_cast<UINT>(sizeof keys / sizeof keys[0]), keys,
                                         values)) {
            info.redBits = values[0];
            info.greenBits = values[1];
            info.blueBits = values[2];
            info.alphaBits = values[3];
            info.depthBits = values[4];
            info.stencilBits = values[5];
            if (values[6])
                flags |= TESSERA_FLAG_DOUBLE_BUFFER;
            if (values[7])
                flags |= TESSERA_FLAG_STEREO;
            info.samples = values[8];
            if (values[9] == kWglTypeRgbaFloat)
                flags |= TESSERA_FLAG_FLOAT_COLOR;
            queried = true;
            const int srgbKey = kWglFramebufferSrgb;
            int srgb = 0;
            if ((sh.has("WGL_ARB_framebuffer_sRGB") || sh.has("WGL_EXT_framebuffer_sRGB")) &&
                sh.fn.getPixelFormatAttribiv(dc, pf, 0, 1, &srgbKey, &srgb) && srgb)
                flags |= TESSERA_FLAG_SRGB;
        }
    }
    if (!queried) {
        PIXELFORMATDESCRIPTOR pfd = {};
        if (DescribePixelFormat(dc, pf, sizeof pfd, &pfd)) {
            info.redBits = pfd.cRedBits;
            info.greenBits = pfd.cGreenBits;
            info.blueBits = pfd.cBlueBits;
            info.alphaBits = pfd.cAlphaBits;
            info.depthBits = pfd.cDepthBits;
            info.stencilBits = pfd.cStencilBits;
            if (pfd.dwFlags & PFD_DOUBLEBUFFER)
                flags |= TESSERA_FLAG_DOUBLE_BUFFER;
            if (pfd.dwFlags & PFD_STEREO)
                flags |= TESSERA_FLAG_STEREO;
        }
    }
    info.flags = flags;
    info.surface =
        pbuffer ? TESSERA_SURFACE_PBUFFER
                : (c.surface == TESSERA_SURFACE_NONE ? TESSERA_SURFACE_NONE : TESSERA_SURFACE_HIDDEN_WINDOW);
    return true;
}

// ---- the backend --------------------------------------------------------------------------------

class WglBackend final : public Backend {
  public:
    const char* name() const noexcept override {
        return "wgl";
    }

    bool supportsAdapterSelection(const TesseraContextConfig& c) const noexcept override {
        uint64_t luid = 0;
        return c.adapter[0] == '\0' ||
               parseAdapterId(c.adapter, luid); // an id of another backend's kind is not ours
    }

    bool sharesAcrossApis() const noexcept override {
        return true; // NVIDIA's driver shared a desktop GL context with an ES one in testing (docs/compat.md)
    }

    /* Windows: the one thing only this backend can compare is a LUID against the adapter the parent was
     * verified on. */
    int32_t shareProblem(const TesseraContextConfig& c, const ContextObject& parent) const noexcept override {
        // Formats are not predicted: on NVIDIA every accelerated format shared with every other (measured,
        // all 168 window formats pairwise, docs/compat.md), and Microsoft's GDI renderer refuses ANY
        // different format (hosted runner), but which format a request gets is only known once it is chosen:
        // the verdict stays "yes" and the create explains.
        uint64_t wanted = c.adapterLuid;
        if (wanted == 0 && c.adapter[0] != '\0')
            parseAdapterId(c.adapter, wanted);
        if (wanted == 0)
            return TESSERA_SHARE_OK;
        TesseraContextInfo info = tesseraDefaultContextInfo();
        parent.describe(info);
        uint64_t have = 0;
        if (parseAdapterId(info.adapter, have) && have != wanted)
            return TESSERA_SHARE_DIFFERENT_ADAPTER;
        return TESSERA_SHARE_OK;
    }

    /* The formats for `c`, ranked, on a hidden window's device context (no context is created). */
    TesseraResult rankedForRequest(const TesseraContextConfig& c, std::vector<RankedFormat>& ranked,
                                   std::string& why) {
        std::string error;
        std::shared_ptr<WglShared> sh = getShared(error);
        if (!sh)
            return fail(TESSERA_ERROR_UNSUPPORTED, error);
        ForeignContextGuard guard;
        if (!sh->initExtensions(error))
            return fail(TESSERA_ERROR_PLATFORM, error);
        WindowHost::Window window;
        if (!sh->host.createWindow(window, error))
            return fail(TESSERA_ERROR_PLATFORM, error);
        std::vector<FormatCandidate> all;
        const TesseraResult r =
            rankPixelFormats(*sh, window.dc, c, c.surface == TESSERA_SURFACE_PBUFFER, all, ranked, why);
        sh->host.destroyWindow(window);
        return r;
    }

    TesseraResult enumerateConfigs(const TesseraContextConfig& c,
                                   std::vector<TesseraConfigInfo>& out) override {
        std::vector<RankedFormat> ranked;
        std::string why;
        if (TesseraResult r = rankedForRequest(c, ranked, why); r != TESSERA_SUCCESS)
            return r == TESSERA_ERROR_NO_MATCHING_CONFIG ? TESSERA_SUCCESS
                                                         : r; // nothing offered is an empty list
        for (const RankedFormat& rf : ranked) {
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
                         (rf.format.floatColor ? TESSERA_FLAG_FLOAT_COLOR : 0u) |
                         (rf.format.doubleBuffer ? TESSERA_FLAG_DOUBLE_BUFFER : 0u) |
                         (rf.format.stereo ? TESSERA_FLAG_STEREO : 0u);
            info.caveats = rf.format.caveats;
            info.accelerated = (rf.format.caveats & TESSERA_CAVEAT_SOFTWARE) ? TESSERA_ACCEL_SOFTWARE
                                                                             : TESSERA_ACCEL_UNKNOWN;
            info.relaxed = rf.missing;
            out.push_back(info);
        }
        return TESSERA_SUCCESS;
    }

    TesseraResult chooseWindowFormat(const TesseraContextConfig& c, uint32_t kind,
                                     TesseraWindowFormat& out) override {
        if (kind != TESSERA_WINDOW_WIN32)
            return fail(TESSERA_ERROR_UNSUPPORTED, "WGL serves Win32 windows");
        std::vector<RankedFormat> ranked;
        std::string why;
        if (TesseraResult r = rankedForRequest(c, ranked, why); r != TESSERA_SUCCESS)
            return r;
        if (ranked.empty())
            return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                        "no pixel format matches the requested configuration: " + why);
        const std::size_t at = c.configIndex != 0 ? c.configIndex - 1 : 0;
        if (at >= ranked.size())
            return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                        "configIndex is beyond the formats that serve the request");
        out.nativeId = static_cast<uint64_t>(ranked[at].format.id);
        out.configId = out.nativeId;
        out.relaxed = ranked[at].missing;
        out.depth = 0;
        return TESSERA_SUCCESS;
    }

    void enumerateAdapters(std::vector<TesseraAdapterInfo>& out) override {
        std::string error;
        for (const AdapterInfo& a : win32::enumerateAdapters(error)) {
            TesseraAdapterInfo info;
            toPublic(a, info);
            out.push_back(info);
        }
    }

    TesseraResult createContext(const TesseraContextConfig& c,
                                const std::shared_ptr<ContextObject>& shareWith,
                                std::shared_ptr<ContextObject>& out) override {
        std::string error;
        std::shared_ptr<WglShared> sh = getShared(error);
        if (!sh)
            return fail(TESSERA_ERROR_UNSUPPORTED, error);

        std::shared_ptr<WglContext> parent;
        if (shareWith) {
            parent = contextCast<WglContext>(shareWith);
            if (!parent)
                return fail(TESSERA_ERROR_UNSUPPORTED,
                            "cannot share objects with a context from another backend");
        }

        // Everything below may change this thread's current context; put the caller's back on every path.
        ForeignContextGuard guard;

        if (!sh->initExtensions(error))
            return fail(TESSERA_ERROR_PLATFORM, error);

        const bool wantPbuffer = c.surface == TESSERA_SURFACE_PBUFFER;
        if (wantPbuffer && !(sh->fn.createPbuffer && sh->fn.getPbufferDC && sh->fn.releasePbufferDC &&
                             sh->fn.destroyPbuffer && sh->has("WGL_ARB_pbuffer")))
            return fail(TESSERA_ERROR_UNSUPPORTED, "WGL_ARB_pbuffer is not available");

        auto ctx = std::make_shared<WglContext>(sh); // RAII: any failure below cleans up through ~WglContext
        if (!sh->host.createWindow(ctx->window, error))
            return fail(TESSERA_ERROR_PLATFORM, error);
        ctx->dc = ctx->window.dc;

        // Sharing: Microsoft's GDI Generic renderer refuses to share between two different pixel formats, so
        // there (quirk wgl-gdi-generic-share-same-format, docs/quirks.md) a parent's format that already
        // serves the request is used as it is. Every other driver chooses its own format by the ranking.
        bool reusedParentFormat = false;
        if (parent && !wantPbuffer && !parent->pbuffer && parent->pixelFormat > 0 && c.configIndex == 0 &&
            formatServesRequest(c, parent->info) &&
            quirkApplies("wgl-gdi-generic-share-same-format", sh->identity) &&
            setPixelFormat(ctx->dc, parent->pixelFormat)) {
            ctx->pixelFormat = parent->pixelFormat;
            reusedParentFormat = true;
            logf(TESSERA_LOG_DEBUG, "WGL: sharing with a parent, using its pixel format %d",
                 ctx->pixelFormat);
        }
        if (!reusedParentFormat) {
            if (TesseraResult r = negotiatePixelFormat(*sh, ctx->dc, c, wantPbuffer, ctx->pixelFormat);
                r != TESSERA_SUCCESS)
                return r;
        }

        if (wantPbuffer) {
            ctx->pbuffer = sh->fn.createPbuffer(ctx->window.dc, ctx->pixelFormat, 1, 1, nullptr);
            if (!ctx->pbuffer)
                return fail(TESSERA_ERROR_PLATFORM,
                            describeWin32Error("wglCreatePbufferARB failed", GetLastError()));
            ctx->dc = sh->fn.getPbufferDC(ctx->pbuffer);
            if (!ctx->dc)
                return fail(TESSERA_ERROR_PLATFORM,
                            describeWin32Error("wglGetPbufferDCARB failed", GetLastError()));
        }

        if (TesseraResult r = createNativeContext(*sh, ctx->dc, c, parent ? parent->rc : nullptr, ctx->rc);
            r != TESSERA_SUCCESS) {
            if (parent && !reusedParentFormat && !formatServesRequest(c, parent->info)) {
                const std::string why = tesseraGetLastErrorMessage();
                return fail(
                    TESSERA_ERROR_NO_MATCHING_CONFIG,
                    "the driver refused to share objects between the parent's framebuffer format (depth " +
                        std::to_string(parent->info.depthBits) + ", alpha " +
                        std::to_string(parent->info.alphaBits) + ", samples " +
                        std::to_string(parent->info.samples) + ") and the one this request needs: " + why);
            }
            return r;
        }
        ctx->parent = std::move(parent);

        return finishContext(*sh, ctx, c, wantPbuffer, false, out);
    }

    /*
     * Renders into a caller's window. Ownership rules (see tessera.h): the window is borrowed; an existing
     * pixel format is adopted and checked against the request; a missing one is set only if the caller
     * allowed it, because a window's pixel format can be set exactly once and a window that is not ours must
     * not be changed behind its owner's back.
     */
    uint32_t nativeWindowKind() const noexcept override {
        return TESSERA_WINDOW_WIN32;
    }

    TesseraResult createContextForWindow(const TesseraContextConfig& c, uint64_t nativeWindow, uint32_t flags,
                                         const std::shared_ptr<ContextObject>& shareWith,
                                         std::shared_ptr<ContextObject>& out) override {
        std::string error;
        std::shared_ptr<WglShared> sh = getShared(error);
        if (!sh)
            return fail(TESSERA_ERROR_UNSUPPORTED, error);

        std::shared_ptr<WglContext> parent;
        if (shareWith) {
            parent = contextCast<WglContext>(shareWith);
            if (!parent)
                return fail(TESSERA_ERROR_UNSUPPORTED,
                            "cannot share objects with a context from another backend");
        }
        HWND hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(nativeWindow));
        if (!IsWindow(hwnd))
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "nativeWindow is not a window handle");

        ForeignContextGuard guard;
        if (!sh->initExtensions(error))
            return fail(TESSERA_ERROR_PLATFORM, error);

        auto ctx = std::make_shared<WglContext>(sh); // RAII: failure paths release the DC through ~WglContext
        ctx->foreignWindow = hwnd;
        ctx->dc = GetDC(hwnd);
        if (!ctx->dc) {
            ctx->foreignWindow = nullptr; // no DC to release
            return fail(TESSERA_ERROR_PLATFORM,
                        describeWin32Error("GetDC failed on the window", GetLastError()));
        }

        const int existing = GetPixelFormat(ctx->dc);
        if (existing != 0) {
            ctx->pixelFormat = existing; // adopted as is; strict mode verifies it against the request below
        } else {
            if (!(flags & TESSERA_ATTACH_ALLOW_PIXEL_FORMAT))
                return fail(TESSERA_ERROR_INVALID_ARGUMENT,
                            "the window has no pixel format and TESSERA_ATTACH_ALLOW_PIXEL_FORMAT was not "
                            "given: Tessera does not modify windows it does not own");
            if (TesseraResult r = negotiatePixelFormat(*sh, ctx->dc, c, false, ctx->pixelFormat, false);
                r != TESSERA_SUCCESS)
                return r;
        }

        if (TesseraResult r = createNativeContext(*sh, ctx->dc, c, parent ? parent->rc : nullptr, ctx->rc);
            r != TESSERA_SUCCESS)
            return r;
        ctx->parent = std::move(parent);
        return finishContext(*sh, ctx, c, false, true, out);
    }

    void* getProcAddress(const char* name) noexcept override {
        const WglApi* api = wglApi();
        if (!api || !name)
            return nullptr;
        void* p =
            reinterpret_cast<void*>(api->getProcAddress(name)); // only resolves while a context is current
        if (isPlausibleProcAddress(p))
            return p;
        return api->lib.symbol(name); // OpenGL 1.1 functions are exported by opengl32.dll itself
    }

  private:
    /* Makes the new context current once to describe it, verifies strict requests, and binds the per-context
     * extras. */
    static TesseraResult finishContext(WglShared& sh, const std::shared_ptr<WglContext>& ctx,
                                       const TesseraContextConfig& c, bool pbuffer, bool window,
                                       std::shared_ptr<ContextObject>& out) {
        if (!sh.api->makeCurrent(ctx->dc, ctx->rc))
            return fail(TESSERA_ERROR_PLATFORM,
                        describeWin32Error("wglMakeCurrent failed on the new context", GetLastError()));
        const bool ok = queryInfo(sh, ctx->dc, ctx->pixelFormat, c, pbuffer, ctx->info);
        // The caller's ForeignContextGuard restores their context; it must not be left to us.
        if (!ok)
            return fail(TESSERA_ERROR_PLATFORM, "could not query the new context (glGetString failed)");
        if (window)
            ctx->info.surface = TESSERA_SURFACE_WINDOW;
        ctx->info.configId = static_cast<uint32_t>(ctx->pixelFormat);

        // Never negotiable, whatever the fallback policy: API, minimum version, profile.
        if (const char* why = hardRequirementViolation(c, ctx->info))
            return fail(TESSERA_ERROR_NO_MATCHING_CONFIG, why);

        // A request for a specific GPU: Windows decides which GPU's OpenGL driver we got, so check rather
        // than assume.
        if (adapterRequested(c)) {
            AdapterInfo wanted;
            std::string why;
            if (!resolveAdapter(c, wanted, why))
                return fail(TESSERA_ERROR_NO_MATCHING_CONFIG, why);
            std::string ignored;
            const std::string mismatch = verifyAdapter(wanted, win32::enumerateAdapters(ignored),
                                                       ctx->info.vendor, ctx->info.renderer);
            if (!mismatch.empty()) {
                if (c.adapterLuid != 0 || c.adapter[0] != '\0' || c.fallback == TESSERA_FALLBACK_STRICT)
                    return fail(TESSERA_ERROR_NO_MATCHING_CONFIG, mismatch);
                logf(TESSERA_LOG_WARN, "WGL: %s", mismatch.c_str());
            } else {
                // Verified: this is the requested adapter, even where the driver's identity alone is
                // ambiguous (several adapters of one vendor, as on a virtual machine).
                std::snprintf(ctx->info.adapter, sizeof ctx->info.adapter, "%s",
                              adapterId(wanted.luid).c_str());
                ctx->info.adapterClass |=
                    adapterClassOf(wanted); // keeps "software" if the driver itself is a CPU renderer
            }
        }

        // Who served this context: the one adapter whose driver this is, where that can be told; and, once
        // per process, the advice for a hybrid laptop that got the weaker GPU.
        {
            std::string ignored;
            const std::vector<AdapterInfo> all = win32::enumerateAdapters(ignored);
            if (ctx->info.adapter[0] != '\0') {
                // already set from a verified request above
            } else if (const AdapterInfo* serving =
                           identifyServing(all, ctx->info.vendor, ctx->info.renderer)) {
                std::snprintf(ctx->info.adapter, sizeof ctx->info.adapter, "%s",
                              adapterId(serving->luid).c_str());
                ctx->info.adapterClass |= adapterClassOf(*serving);
            }
            if (!adapterRequested(c)) {
                static std::once_flag advised;
                const std::string advice = hybridAdvisory(all, ctx->info.vendor, ctx->info.renderer);
                if (!advice.empty())
                    std::call_once(advised, [&advice] { logf(TESSERA_LOG_WARN, "WGL: %s", advice.c_str()); });
            }
        }

        // Strict mode promises exactly what was asked for: verify the parts the driver may have loosened.
        if (c.fallback == TESSERA_FALLBACK_STRICT && !contextSatisfies(c, ctx->info))
            return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                        "the created context does not satisfy the strict request");

        // Reset polling and debug-message forwarding are bound to the context that is current right now.
        const WglApi* api = sh.api;
        const auto glProc = [api](const char* n) -> void* {
            void* p = reinterpret_cast<void*>(api->getProcAddress(n));
            return isPlausibleProcAddress(p) ? p : api->lib.symbol(n);
        };
        ctx->resetFn = resolveResetStatus(glProc);
        if (ctx->info.flags & TESSERA_FLAG_DEBUG)
            installGlDebugForwarder(glProc);

        out = ctx;
        return TESSERA_SUCCESS;
    }

    std::shared_ptr<WglShared> getShared(std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shared_)
            return shared_;
        const WglApi* api = wglApi();
        if (!api) {
            error = "opengl32.dll is not available on this system";
            return nullptr;
        }
        auto s = std::make_shared<WglShared>();
        s->api = api;
        if (!s->host.start(error))
            return nullptr;
        shared_ = s;
        return shared_;
    }

    std::mutex mutex_;
    std::shared_ptr<WglShared> shared_;
};

} // namespace

std::shared_ptr<Backend> makeWglBackend() {
    return std::make_shared<WglBackend>();
}

} // namespace tessera::win32
