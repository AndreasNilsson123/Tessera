// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// macOS integration test: the public C API against the REAL OpenGL.framework (CGL). Registered only on Apple
// platforms.
//
// STATUS: written without access to a Mac, never run. It exists so that the first run on real hardware
// immediately shows whether the hand-declared CGL constants in modules/context/src/platform/cgl/cgl_types.hpp
// are right: the raw "other library" context below is created with the very same attribute values, so a wrong
// constant fails here instead of silently mis-selecting a pixel format. Apple's GL implementation is also the
// only thing that can show whether the colour-size heuristic and the version/profile behaviour the backend
// assumes hold up.
//
// Hosted macOS CI runners are VMs without a GPU: expect software OpenGL there and possibly no core profile.
#include <tessera/tessera.h>

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "platform/cgl/cgl_types.hpp"

using namespace tessera::context::cgl;

static int g_failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                    \
            ++g_failures;                                                                                    \
        }                                                                                                    \
    } while (0)
#define EXPECT(call, want)                                                                                   \
    do {                                                                                                     \
        const TesseraResult got_ = (call);                                                                   \
        if (got_ != (want)) {                                                                                \
            std::fprintf(stderr, "%s:%d: %s -> %s, expected %s (%s)\n", __FILE__, __LINE__, #call,           \
                         tesseraResultString(got_), tesseraResultString(want),                               \
                         tesseraGetLastErrorMessage());                                                      \
            ++g_failures;                                                                                    \
        }                                                                                                    \
    } while (0)

using GlGetString = const unsigned char* (*)(unsigned);
using GlGenTextures = void (*)(int, unsigned*);
using GlBindTexture = void (*)(unsigned, unsigned);
using GlIsTexture = unsigned char (*)(unsigned);

static CglFns g_cgl;

template <class Fn> static bool bind(void* lib, const char* name, Fn& out) {
    out = reinterpret_cast<Fn>(dlsym(lib, name));
    return out != nullptr;
}

static bool loadRaw() {
    void* lib = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return false;
    return bind(lib, "CGLChoosePixelFormat", g_cgl.CGLChoosePixelFormat) &&
           bind(lib, "CGLReleasePixelFormat", g_cgl.CGLReleasePixelFormat) &&
           bind(lib, "CGLCreateContext", g_cgl.CGLCreateContext) &&
           bind(lib, "CGLDestroyContext", g_cgl.CGLDestroyContext) &&
           bind(lib, "CGLSetCurrentContext", g_cgl.CGLSetCurrentContext) &&
           bind(lib, "CGLGetCurrentContext", g_cgl.CGLGetCurrentContext);
}

static TesseraContextConfig baseConfig() {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    c.api = TESSERA_API_OPENGL;
    return c;
}

static void testBasicLegacy() {
    TesseraContextConfig cfg = baseConfig();
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_SUCCESS);
    if (!ctx)
        return;
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    std::printf(
        "  legacy: %s | %s | GL %s\n    %d.%d profile=%u flags=0x%x rgba=%d%d%d%d d=%d s=%d samples=%d\n",
        info.vendor, info.renderer, info.version, info.versionMajor, info.versionMinor, info.profile,
        info.flags, info.redBits, info.greenBits, info.blueBits, info.alphaBits, info.depthBits,
        info.stencilBits, info.samples);
    CHECK(info.api == TESSERA_API_OPENGL);
    CHECK(info.versionMajor == 2 && info.versionMinor == 1); // what the legacy profile is documented to give
    CHECK(info.profile == TESSERA_PROFILE_COMPATIBILITY);
    CHECK(info.surface == TESSERA_SURFACE_NONE);
    CHECK(info.redBits >= 8 && info.greenBits >= 8 && info.blueBits >= 8); // checks the colour-size heuristic
    CHECK(g_cgl.CGLGetCurrentContext() == nullptr);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
}

static void testCore() {
    TesseraContextConfig cfg = baseConfig();
    cfg.profile = TESSERA_PROFILE_CORE;
    cfg.fallback = TESSERA_FALLBACK_STRICT;
    TesseraContext ctx = 0;
    const TesseraResult r = tesseraCreateContext(&cfg, &ctx);
    CHECK(r == TESSERA_SUCCESS ||
          r == TESSERA_ERROR_NO_MATCHING_CONFIG); // a VM without a core-capable renderer may refuse
    std::printf("  core: %s\n", tesseraResultString(r));
    if (r != TESSERA_SUCCESS)
        return;
    TesseraContextInfo info = tesseraDefaultContextInfo();
    tesseraGetContextInfo(ctx, &info);
    std::printf("    %s\n", info.version);
    CHECK(info.profile == TESSERA_PROFILE_CORE);
    CHECK(info.versionMajor > 3 || (info.versionMajor == 3 && info.versionMinor >= 2));
    CHECK(info.flags & TESSERA_FLAG_FORWARD_COMPATIBLE);
    tesseraDestroyContext(ctx);
}

static void testForeignUntouchedAndCurrent() {
    // The "other library": a raw legacy CGL context, built with the backend's own constants.
    const PixelFormatAttribute attribs[] = {kPFAOpenGLProfile, kProfileLegacy, 0};
    CGLPixelFormatObj pf = nullptr;
    GLint n = 0;
    CHECK(g_cgl.CGLChoosePixelFormat(attribs, &pf, &n) == kNoError && pf &&
          n > 0); // fails if a constant is wrong
    CGLContextObj foreign = nullptr;
    CHECK(g_cgl.CGLCreateContext(pf, nullptr, &foreign) == kNoError && foreign);
    if (pf)
        g_cgl.CGLReleasePixelFormat(pf);
    g_cgl.CGLSetCurrentContext(foreign);

    TesseraContextConfig cfg = baseConfig();
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_SUCCESS);
    CHECK(g_cgl.CGLGetCurrentContext() == foreign);

    TesseraContextConfig bad = baseConfig();
    bad.samples = 64;
    bad.fallback = TESSERA_FALLBACK_STRICT;
    TesseraContext none = 0;
    EXPECT(tesseraCreateContext(&bad, &none), TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(g_cgl.CGLGetCurrentContext() == foreign);

    EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
    CHECK(tesseraGetCurrentContext() == ctx);
    auto glGetString = reinterpret_cast<GlGetString>(tesseraGetProcAddress("glGetString"));
    CHECK(glGetString != nullptr);
    if (glGetString)
        CHECK(glGetString(0x1F02) != nullptr);
    CHECK(tesseraGetProcAddress("CGLCreateContext") == nullptr);
    g_cgl.CGLSetCurrentContext(foreign);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    CHECK(g_cgl.CGLGetCurrentContext() == foreign); // releasing ours must not drop theirs

    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    CHECK(g_cgl.CGLGetCurrentContext() == foreign);
    g_cgl.CGLSetCurrentContext(nullptr);
    if (foreign)
        g_cgl.CGLDestroyContext(foreign);
}

static void testSharingAndThreads() {
    TesseraContextConfig cfg = baseConfig();
    TesseraContext a = 0, b = 0;
    EXPECT(tesseraCreateContext(&cfg, &a), TESSERA_SUCCESS);
    if (!a)
        return;
    cfg.shareWith = a;
    EXPECT(tesseraCreateContext(&cfg, &b), TESSERA_SUCCESS);
    if (!b) {
        tesseraDestroyContext(a);
        return;
    }
    EXPECT(tesseraMakeCurrent(a), TESSERA_SUCCESS);
    auto genTextures = reinterpret_cast<GlGenTextures>(tesseraGetProcAddress("glGenTextures"));
    auto bindTexture = reinterpret_cast<GlBindTexture>(tesseraGetProcAddress("glBindTexture"));
    auto isTexture = reinterpret_cast<GlIsTexture>(tesseraGetProcAddress("glIsTexture"));
    unsigned tex = 0;
    CHECK(genTextures && bindTexture && isTexture);
    if (genTextures && bindTexture && isTexture) {
        genTextures(1, &tex);
        bindTexture(0x0DE1, tex);
        CHECK(isTexture(tex));
        EXPECT(tesseraMakeCurrent(b), TESSERA_SUCCESS);
        CHECK(isTexture(tex)); // visible through the share group
    }
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);

    std::thread([&] {
        EXPECT(tesseraMakeCurrent(a), TESSERA_SUCCESS);
        EXPECT(tesseraMakeCurrent(b), TESSERA_SUCCESS);
    }).join(); // exits with b current: Tessera releases it on thread exit
    EXPECT(tesseraMakeCurrent(b), TESSERA_SUCCESS);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    std::thread([&] { EXPECT(tesseraDestroyContext(a), TESSERA_SUCCESS); }).join();
    EXPECT(tesseraDestroyContext(b), TESSERA_SUCCESS);
}

// One way to say "this GPU" (ABI 0.14.0) against the real OpenGL.framework: the renderer inventory, who
// served a context, selecting that renderer by its id.
static void testAdapters() {
    int32_t count = 0;
    EXPECT(tesseraEnumerateAdapters(nullptr, 0, &count), TESSERA_SUCCESS);
    std::vector<TesseraAdapterInfo> list(static_cast<std::size_t>(count), tesseraDefaultAdapterInfo());
    if (count > 0)
        EXPECT(tesseraEnumerateAdapters(list.data(), count, &count), TESSERA_SUCCESS);
    for (const auto& a : list) {
        std::printf("  renderer %s | %s | flags 0x%x\n", a.id, a.name, a.flags);
        CHECK(std::strcmp(a.backend, "cgl") == 0 && std::strncmp(a.id, "cgl:0x", 6) == 0);
    }
    TesseraContextConfig cfg = baseConfig();
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_SUCCESS);
    if (!ctx)
        return;
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    std::printf("  served by: %s (class 0x%x, %s)\n", info.adapter, info.adapterClass, info.renderer);
    CHECK(std::strncmp(info.adapter, "cgl:0x", 6) == 0); // CGL always knows the renderer of its pixel format
    // Asking for the renderer that served us gets that renderer.
    TesseraContextConfig want = baseConfig();
    std::snprintf(want.adapter, sizeof want.adapter, "%s", info.adapter);
    EXPECT(tesseraCreateContext(&want, &ctx), TESSERA_SUCCESS);
    if (ctx) {
        TesseraContextInfo again = tesseraDefaultContextInfo();
        EXPECT(tesseraGetContextInfo(ctx, &again), TESSERA_SUCCESS);
        CHECK(std::strcmp(again.adapter, info.adapter) == 0);
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    }
    // A renderer that does not exist is a refusal, never another renderer.
    TesseraContextConfig none = baseConfig();
    std::snprintf(none.adapter, sizeof none.adapter, "cgl:0x00ffffff");
    EXPECT(tesseraCreateContext(&none, &ctx), TESSERA_ERROR_NO_MATCHING_CONFIG);
}

// ABI 0.16.0: the formats the framework gives for a request (CGL cannot list its pixel formats: this is what
// its own choice yields, in the order of the ladder), configIndex, what was relaxed, who renders, and
// REQUIRE_ACCELERATED against the real framework.
static void testFormats() {
    TesseraContextConfig cfg = baseConfig();
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    cfg.depthBits = 24;
    int32_t n = 0;
    EXPECT(tesseraEnumerateConfigs(&cfg, nullptr, 0, &n), TESSERA_SUCCESS);
    CHECK(n >= 1);
    std::vector<TesseraConfigInfo> list(static_cast<std::size_t>(n > 0 ? n : 1), tesseraDefaultConfigInfo());
    EXPECT(tesseraEnumerateConfigs(&cfg, list.data(), n, &n), TESSERA_SUCCESS);
    if (n < 1)
        return;
    std::printf("  %d format(s); the best: rgba %d%d%d%d d%d s%d x%d, relaxed 0x%x\n", n, list[0].redBits,
                list[0].greenBits, list[0].blueBits, list[0].alphaBits, list[0].depthBits,
                list[0].stencilBits, list[0].samples, list[0].relaxed);
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_SUCCESS);
    TesseraContextInfo info = tesseraDefaultContextInfo();
    if (ctx) {
        EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
        CHECK(info.depthBits == list[0].depthBits && info.samples == list[0].samples &&
              info.relaxed == list[0].relaxed);
        CHECK(info.accelerated == TESSERA_ACCEL_HARDWARE || info.accelerated == TESSERA_ACCEL_SOFTWARE);
        std::printf("  renders on %s\n",
                    info.accelerated == TESSERA_ACCEL_SOFTWARE ? "software" : "hardware");
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    }
    const uint32_t accelerated = info.accelerated;
    if (n > 1) {
        TesseraContextConfig second = cfg;
        second.configIndex = 2;
        EXPECT(tesseraCreateContext(&second, &ctx), TESSERA_SUCCESS);
        if (ctx) {
            TesseraContextInfo i2 = tesseraDefaultContextInfo();
            EXPECT(tesseraGetContextInfo(ctx, &i2), TESSERA_SUCCESS);
            CHECK(i2.depthBits == list[1].depthBits && i2.samples == list[1].samples);
            EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
        }
    }
    TesseraContextConfig beyond = cfg;
    beyond.configIndex = static_cast<uint32_t>(n) + 1;
    EXPECT(tesseraCreateContext(&beyond, &ctx), TESSERA_ERROR_NO_MATCHING_CONFIG);

    // 64 samples cannot be had: CGL answers with its closest format, which a strict request must not accept,
    // and a best-effort one reports as relaxed.
    TesseraContextConfig impossible = cfg;
    impossible.samples = 64;
    impossible.fallback = TESSERA_FALLBACK_STRICT;
    EXPECT(tesseraCreateContext(&impossible, &ctx), TESSERA_ERROR_NO_MATCHING_CONFIG);
    int32_t strictCount = -1;
    EXPECT(tesseraEnumerateConfigs(&impossible, nullptr, 0, &strictCount), TESSERA_SUCCESS);
    CHECK(strictCount == 0);
    impossible.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    EXPECT(tesseraCreateContext(&impossible, &ctx), TESSERA_SUCCESS);
    if (ctx) {
        TesseraContextInfo i3 = tesseraDefaultContextInfo();
        EXPECT(tesseraGetContextInfo(ctx, &i3), TESSERA_SUCCESS);
        CHECK((i3.relaxed & TESSERA_RELAXED_SAMPLES) != 0 && i3.samples < 64);
        std::printf("  best effort 64 samples: got %d, relaxed 0x%x\n", i3.samples, i3.relaxed);
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    }

    // REQUIRE_ACCELERATED: served by a GPU, refused on Apple's software renderer (the hosted VMs).
    TesseraContextConfig need = cfg;
    need.flags |= TESSERA_FLAG_REQUIRE_ACCELERATED;
    const TesseraResult r = tesseraCreateContext(&need, &ctx);
    if (accelerated == TESSERA_ACCEL_SOFTWARE) {
        CHECK(r == TESSERA_ERROR_NO_MATCHING_CONFIG);
        std::printf("  require accelerated on the software renderer: refused (%s)\n",
                    tesseraGetLastErrorMessage());
    } else {
        CHECK(r == TESSERA_SUCCESS);
    }
    if (ctx)
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    TesseraWindowFormat w = tesseraDefaultWindowFormat();
    EXPECT(tesseraChooseWindowFormat(&cfg, TESSERA_WINDOW_X11, &w), TESSERA_ERROR_UNSUPPORTED);
}

// Sharing explained (ABI 0.15.0): a core context and a legacy one cannot share objects on macOS; the
// preflight says so first, and agrees with what the create then does.
static void testShareVerdicts() {
    TesseraContextConfig legacy = baseConfig(), core = baseConfig();
    core.profile = TESSERA_PROFILE_CORE;
    TesseraContext lp = 0, cp = 0;
    EXPECT(tesseraCreateContext(&legacy, &lp), TESSERA_SUCCESS);
    EXPECT(tesseraCreateContext(&core, &cp), TESSERA_SUCCESS);
    if (!lp || !cp)
        return;
    struct Case {
        const TesseraContextConfig* want;
        TesseraContext parent;
        int32_t expected;
    };
    const Case cases[] = {{&legacy, lp, TESSERA_SHARE_OK},
                          {&core, cp, TESSERA_SHARE_OK},
                          {&core, lp, TESSERA_SHARE_PROFILE_MISMATCH},
                          {&legacy, cp, TESSERA_SHARE_PROFILE_MISMATCH}};
    for (const Case& c : cases) {
        int32_t why = -1;
        EXPECT(tesseraCanShare(c.want, c.parent, &why), TESSERA_SUCCESS);
        CHECK(why == c.expected);
        TesseraContextConfig share = *c.want;
        share.shareWith = c.parent;
        TesseraContext made = 0;
        const TesseraResult r = tesseraCreateContext(&share, &made);
        CHECK((why == TESSERA_SHARE_OK) ==
              (r == TESSERA_SUCCESS)); // the verdict is what the create then does
        if (made)
            EXPECT(tesseraDestroyContext(made), TESSERA_SUCCESS);
    }
    TesseraShareGroupInfo g = tesseraDefaultShareGroupInfo();
    EXPECT(tesseraGetShareGroup(lp, &g), TESSERA_SUCCESS);
    CHECK(g.members == 1 && g.alive == 1);
    EXPECT(tesseraDestroyContext(lp), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(cp), TESSERA_SUCCESS);
}

int main() {
    if (!loadRaw()) {
        std::fprintf(stderr, "test_cgl: OpenGL.framework not available, skipping\n");
        return 77;
    }
    if (tesseraInit() != TESSERA_SUCCESS) {
        std::fprintf(stderr, "tesseraInit failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
    }
    {
        TesseraContextConfig cfg = baseConfig();
        TesseraContext probe = 0;
        const TesseraResult r = tesseraCreateContext(&cfg, &probe);
        if (r != TESSERA_SUCCESS) {
            std::fprintf(stderr, "test_cgl: cannot create a basic context: %s (%s)\n", tesseraResultString(r),
                         tesseraGetLastErrorMessage());
            return 1;
        }
        tesseraDestroyContext(probe);
    }

    struct Section {
        const char* name;
        void (*fn)();
    };
    const Section sections[] = {
        {"legacy context", testBasicLegacy},
        {"core context", testCore},
        {"foreign context untouched / current / procs", testForeignUntouchedAndCurrent},
        {"sharing and threads", testSharingAndThreads},
        {"adapters (inventory, selection, report)", testAdapters},
        {"sharing verdicts", testShareVerdicts},
        {"formats (enumerate, configIndex, relaxed, accelerated)", testFormats},
    };
    for (const Section& sec : sections) {
        std::puts(sec.name);
        sec.fn();
    }
    tesseraTerminate();
    if (g_failures == 0)
        std::puts("test_cgl: OK");
    return g_failures == 0 ? 0 : 1;
}
