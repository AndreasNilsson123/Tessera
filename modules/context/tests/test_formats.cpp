// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// ROADMAP 12.1 and 12.8 (ADR 0019), white-box and without a GPU: the ranking of framebuffer formats (pure
// logic, run against shuffled and adversarial candidate lists), the relaxed and acceleration facts,
// TESSERA_FLAG_REQUIRE_ACCELERATED, the attempt trace, and the enumerate / window-format entry points against
// a fake backend. The real drivers are checked by test_wgl, test_glx, test_egl, test_eglwindow and test_cgl.
#include <tessera/tessera.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "core/backend.hpp"
#include "core/boundary.hpp"
#include "core/config.hpp"
#include "core/runtime.hpp"
#include "core/trace.hpp"
#include "platform/common/arb_context.hpp"
#include "platform/common/format_rank.hpp"

using namespace tessera::context;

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

// ------------------------------------------------------------------------------------------ the ranking

static FormatCandidate fmt(int64_t id, int depth, int stencil, int samples, int alpha, bool dbl = true) {
    FormatCandidate c;
    c.id = id;
    c.red = c.green = c.blue = 8;
    c.alpha = alpha;
    c.depth = depth;
    c.stencil = stencil;
    c.samples = samples;
    c.doubleBuffer = dbl;
    return c;
}

// A driver's list: many formats, several of them equal in everything the ranking looks at except the id.
static std::vector<FormatCandidate> sampleList() {
    std::vector<FormatCandidate> v;
    int64_t id = 1;
    for (int depth : {0, 16, 24, 32})
        for (int stencil : {0, 8})
            for (int samples : {0, 2, 4, 8})
                for (int alpha : {0, 8})
                    v.push_back(fmt(id++, depth, stencil, samples, alpha));
    // Same bits, but slow and in software: must lose to the clean format with the same bits.
    FormatCandidate slow = fmt(id++, 24, 8, 0, 8);
    slow.caveats = TESSERA_CAVEAT_SLOW;
    v.push_back(slow);
    FormatCandidate soft = fmt(id++, 24, 8, 0, 8);
    soft.caveats = TESSERA_CAVEAT_SOFTWARE;
    v.push_back(soft);
    FormatCandidate srgb = fmt(id++, 24, 8, 0, 8);
    srgb.srgb = true;
    v.push_back(srgb);
    FormatCandidate flt = fmt(id++, 24, 0, 0, 16);
    flt.floatColor = true;
    flt.red = flt.green = flt.blue = 16;
    v.push_back(flt);
    v.push_back(fmt(id++, 24, 8, 0, 8, false)); // single-buffered twin
    FormatCandidate noVisual = fmt(id++, 24, 8, 0, 8);
    noVisual.nativeVisual = false;
    v.push_back(noVisual);
    return v;
}

static std::vector<int64_t> idsOf(const std::vector<RankedFormat>& r) {
    std::vector<int64_t> ids;
    for (const RankedFormat& x : r)
        ids.push_back(x.format.id);
    return ids;
}

static TesseraContextConfig baseConfig() {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    c.api = TESSERA_API_OPENGL;
    c.flags = TESSERA_FLAG_DOUBLE_BUFFER;
    return c;
}

// The result must not depend on the order the driver listed the formats in.
static void checkOrderIndependent(const char* what, const FormatWish& wish,
                                  const std::vector<FormatCandidate>& list) {
    const std::vector<int64_t> baseline = idsOf(rankFormats(wish, list));
    auto same = [&](std::vector<FormatCandidate> v, const char* how) {
        const std::vector<int64_t> got = idsOf(rankFormats(wish, v));
        if (got != baseline) {
            std::fprintf(stderr, "ranking changed with the driver's order (%s, %s)\n", what, how);
            ++g_failures;
        }
    };
    std::vector<FormatCandidate> v = list;
    std::reverse(v.begin(), v.end());
    same(v, "reversed");
    // Adversarial: the best formats last, the worst first (sorted by the opposite of the ranking).
    v = list;
    std::sort(v.begin(), v.end(), [](const FormatCandidate& a, const FormatCandidate& b) {
        return a.depth + a.stencil + a.samples > b.depth + b.stencil + b.samples;
    });
    same(v, "heaviest first");
    std::sort(v.begin(), v.end(),
              [](const FormatCandidate& a, const FormatCandidate& b) { return a.id > b.id; });
    same(v, "by id descending");
    std::mt19937 rng(12345);
    for (int i = 0; i < 200; ++i) {
        v = list;
        std::shuffle(v.begin(), v.end(), rng);
        same(v, "shuffled");
    }
}

static void testRankingOrderIndependence() {
    const std::vector<FormatCandidate> list = sampleList();
    TesseraContextConfig strict = baseConfig();
    strict.depthBits = 24;
    strict.stencilBits = 8;
    strict.alphaBits = 8;
    checkOrderIndependent("strict 24/8/a8", makeWish(strict, 0, false, true), list);

    TesseraContextConfig msaa = baseConfig();
    msaa.depthBits = 24;
    msaa.samples = 4;
    msaa.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    checkOrderIndependent("best effort msaa 4", makeWish(msaa, 4, false, true), list);

    TesseraContextConfig depthFirst = msaa;
    depthFirst.relaxFirst[0] = TESSERA_RELAXED_DEPTH;
    checkOrderIndependent("best effort, depth first", makeWish(depthFirst, 4, false, true), list);

    TesseraContextConfig plain = baseConfig();
    checkOrderIndependent("no requirements", makeWish(plain, 0, false, true), list);

    TesseraContextConfig fl = baseConfig();
    fl.flags |= TESSERA_FLAG_FLOAT_COLOR;
    checkOrderIndependent("float", makeWish(fl, 0, false, true), list);
}

static void testRankingChoices() {
    const std::vector<FormatCandidate> list = sampleList();

    // Strict: only formats that meet everything; the clean exact one wins over the slow, software and larger
    // ones.
    TesseraContextConfig c = baseConfig();
    c.depthBits = 24;
    c.stencilBits = 8;
    c.alphaBits = 8;
    std::vector<RankedFormat> r = rankFormats(makeWish(c, 0, false, true), list);
    CHECK(!r.empty());
    for (const RankedFormat& x : r) {
        CHECK(x.missing == 0);
        CHECK(x.format.depth >= 24 && x.format.stencil >= 8 && x.format.alpha >= 8);
    }
    CHECK(r[0].format.depth == 24 && r[0].format.stencil == 8 && r[0].format.alpha == 8 &&
          r[0].format.samples == 0);
    CHECK(r[0].format.caveats == 0 && r[0].format.nativeVisual);
    // The slow format and the software one come after every clean format with the same bits.
    std::size_t slowAt = 0, softAt = 0, cleanLast = 0;
    for (std::size_t i = 0; i < r.size(); ++i) {
        if (r[i].format.caveats & TESSERA_CAVEAT_SLOW)
            slowAt = i;
        if (r[i].format.caveats & TESSERA_CAVEAT_SOFTWARE)
            softAt = i;
        if (r[i].format.caveats == 0 && r[i].format.depth == 24 && r[i].format.stencil == 8 &&
            r[i].format.samples == 0 && r[i].format.alpha == 8 && r[i].format.nativeVisual)
            cleanLast = i;
    }
    CHECK(slowAt > cleanLast && softAt > slowAt);

    // Exact sample count over a larger one.
    c.samples = 4;
    c.depthBits = 0;
    c.stencilBits = 0;
    c.alphaBits = 0;
    r = rankFormats(makeWish(c, 4, false, true), list);
    CHECK(!r.empty() && r[0].format.samples == 4);

    // Nothing offers 16 samples: strict has no answer, best effort gives samples up (the most expendable
    // default).
    c.samples = 16;
    CHECK(rankFormats(makeWish(c, 16, false, true), list).empty());
    c.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    r = rankFormats(makeWish(c, 16, false, true), list);
    CHECK(!r.empty() && r[0].format.samples == 8 && r[0].missing == TESSERA_RELAXED_SAMPLES);

    // sRGB asked for: the sRGB-capable format first, and only it in strict mode.
    TesseraContextConfig s = baseConfig();
    s.flags |= TESSERA_FLAG_SRGB;
    r = rankFormats(makeWish(s, 0, true, true), list);
    CHECK(r.size() == 1 && r[0].format.srgb);
    s.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    r = rankFormats(makeWish(s, 0, true, true), list);
    CHECK(r.size() > 1 && r[0].format.srgb && r.back().missing == TESSERA_RELAXED_SRGB);

    // Float: only float formats qualify.
    TesseraContextConfig f = baseConfig();
    f.flags |= TESSERA_FLAG_FLOAT_COLOR;
    r = rankFormats(makeWish(f, 0, false, true), list);
    CHECK(r.size() == 1 && r[0].format.floatColor);

    // A format that cannot back a window (no visual) ranks after its twin that can.
    TesseraContextConfig w = baseConfig();
    w.depthBits = 24;
    w.stencilBits = 8;
    w.alphaBits = 8;
    r = rankFormats(makeWish(w, 0, false, true), list);
    std::size_t visualLessAt = r.size(), twinAt = r.size();
    for (std::size_t i = 0; i < r.size(); ++i) {
        if (!r[i].format.nativeVisual)
            visualLessAt = i;
        else if (r[i].format.depth == 24 && r[i].format.stencil == 8 && r[i].format.samples == 0 &&
                 r[i].format.alpha == 8 && r[i].format.caveats == 0 && !r[i].format.srgb &&
                 twinAt == r.size())
            twinAt = i;
    }
    CHECK(visualLessAt < r.size() && twinAt < visualLessAt);

    // Double buffering requested: a single-buffered format never appears; not requested: it is merely last.
    r = rankFormats(makeWish(w, 0, false, true), list);
    for (const RankedFormat& x : r)
        CHECK(x.format.doubleBuffer);
    TesseraContextConfig nodbl = w;
    nodbl.flags &= ~TESSERA_FLAG_DOUBLE_BUFFER;
    r = rankFormats(makeWish(nodbl, 0, false, false), list);
    CHECK(!r.empty() && r[0].format.doubleBuffer);
}

static void testRelaxationPriority() {
    // Two formats: more samples but a shallow depth buffer, or fewer samples with the depth that was asked
    // for.
    const std::vector<FormatCandidate> list = {fmt(1, 16, 0, 4, 0), fmt(2, 24, 0, 2, 0)};
    TesseraContextConfig c = baseConfig();
    c.depthBits = 24;
    c.samples = 4;
    c.fallback = TESSERA_FALLBACK_BEST_EFFORT;

    // The default gives samples up first: the 24-bit format wins.
    std::vector<RankedFormat> r = rankFormats(makeWish(c, 4, false, true), list);
    CHECK(r.size() == 2 && r[0].format.id == 2 && r[0].missing == TESSERA_RELAXED_SAMPLES);
    // Depth first: the 4-sample format wins.
    c.relaxFirst[0] = TESSERA_RELAXED_DEPTH;
    r = rankFormats(makeWish(c, 4, false, true), list);
    CHECK(r.size() == 2 && r[0].format.id == 1 && r[0].missing == TESSERA_RELAXED_DEPTH);
    // Alpha and colour are only given up when listed.
    TesseraContextConfig a = baseConfig();
    a.alphaBits = 8;
    a.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    CHECK(rankFormats(makeWish(a, 0, false, true), {fmt(1, 0, 0, 0, 0)}).empty());
    a.relaxFirst[0] = TESSERA_RELAXED_ALPHA;
    r = rankFormats(makeWish(a, 0, false, true), {fmt(1, 0, 0, 0, 0)});
    CHECK(r.size() == 1 && r[0].missing == TESSERA_RELAXED_ALPHA);
    // Strict ignores the list.
    a.fallback = TESSERA_FALLBACK_STRICT;
    CHECK(rankFormats(makeWish(a, 0, false, true), {fmt(1, 0, 0, 0, 0)}).empty());
}

static void testExplainNoFormat() {
    const std::vector<FormatCandidate> list = {fmt(1, 24, 8, 4, 8), fmt(2, 16, 0, 0, 0)};
    TesseraContextConfig c = baseConfig();
    c.samples = 16;
    CHECK(explainNoFormat(makeWish(c, 16, false, true), list).find("16 samples (the most is 4)") !=
          std::string::npos);
    c.samples = 0;
    c.depthBits = 32;
    CHECK(explainNoFormat(makeWish(c, 0, false, true), list).find("32 depth bits (the most is 24)") !=
          std::string::npos);
    c.depthBits = 0;
    c.flags |= TESSERA_FLAG_FLOAT_COLOR;
    CHECK(explainNoFormat(makeWish(c, 0, false, true), list).find("floating-point") != std::string::npos);
    CHECK(explainNoFormat(makeWish(c, 0, false, true), {}).find("offers no framebuffer formats") !=
          std::string::npos);
    // Each part is available somewhere, none together.
    TesseraContextConfig both = baseConfig();
    both.depthBits = 24;
    both.samples = 4;
    both.stencilBits = 8;
    const std::vector<FormatCandidate> split = {fmt(1, 24, 0, 4, 0), fmt(2, 24, 8, 0, 0)};
    CHECK(explainNoFormat(makeWish(both, 4, false, true), split).find("together") != std::string::npos);
}

static void testRelaxedFrom() {
    TesseraContextConfig want = baseConfig();
    want.samples = 4;
    want.depthBits = 24;
    want.stencilBits = 8;
    want.alphaBits = 8;
    want.flags |= TESSERA_FLAG_SRGB | TESSERA_FLAG_DEBUG;
    want.versionMajor = 3;
    want.versionMinor = 3;
    TesseraContextInfo got = tesseraDefaultContextInfo();
    got.versionMajor = 4;
    got.versionMinor = 6;
    got.samples = 4;
    got.depthBits = 24;
    got.stencilBits = 8;
    got.alphaBits = 8;
    got.flags = TESSERA_FLAG_SRGB | TESSERA_FLAG_DEBUG | TESSERA_FLAG_DOUBLE_BUFFER;
    CHECK(relaxedFrom(want, got) == 0);
    got.samples = 2;
    CHECK(relaxedFrom(want, got) == TESSERA_RELAXED_SAMPLES);
    got.depthBits = 16;
    got.flags &= ~TESSERA_FLAG_SRGB;
    CHECK(relaxedFrom(want, got) == (TESSERA_RELAXED_SAMPLES | TESSERA_RELAXED_DEPTH | TESSERA_RELAXED_SRGB));
    got = tesseraDefaultContextInfo();
    got.versionMajor = 3;
    got.versionMinor = 0;
    got.samples = 4;
    got.depthBits = 24;
    got.stencilBits = 8;
    got.alphaBits = 8;
    got.flags = TESSERA_FLAG_SRGB | TESSERA_FLAG_DOUBLE_BUFFER; // the debug flag was dropped
    CHECK(relaxedFrom(want, got) == (TESSERA_RELAXED_VERSION | TESSERA_RELAXED_FLAGS));
}

static void testCglLadderOrder() {
    // The ladder of a backend that cannot list its formats follows the same priority list.
    auto atts = formatAttempts(8, true, false);
    // default: samples 8,4,2,1,0 then sRGB then depth
    CHECK(atts.size() == 1 + 4 + 1 + 1);
    CHECK(atts.front().samples == 8 && atts.front().srgb && !atts.front().relaxDepth);
    CHECK(atts[4].samples == 0 && atts[4].srgb && !atts[4].relaxDepth);
    CHECK(!atts[5].srgb && !atts[5].relaxDepth);
    CHECK(atts[6].relaxDepth);
    auto depthFirst = formatAttempts(4, false, false, {TESSERA_RELAXED_DEPTH});
    CHECK(depthFirst.size() == 1 + 1 + 3); // exact, depth given up, then samples 2, 1, 0
    CHECK(depthFirst[1].relaxDepth && depthFirst[1].samples == 4);
    CHECK(depthFirst.back().samples == 0 && depthFirst.back().relaxDepth);
    CHECK(formatAttempts(8, true, true).size() == 1); // strict: one attempt
}

// ------------------------------------------------------------------------- the core entry points, fake
// backend

static bool g_fakeSoftware = false;
static int g_fakeSamples = 4;
static int g_fakeDepth = 24;
static int g_fakeFail = 0; // 0 = succeed, else the result to fail with

class FormatContext : public ContextObject {
  public:
    explicit FormatContext(bool software) : software_(software) {}
    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out.api = TESSERA_API_OPENGL;
        out.versionMajor = 4;
        out.versionMinor = 6;
        out.samples = g_fakeSamples;
        out.depthBits = g_fakeDepth;
        out.flags = TESSERA_FLAG_DOUBLE_BUFFER;
        out.configId = 77;
        std::snprintf(out.renderer, sizeof out.renderer, "%s",
                      software_ ? "llvmpipe (LLVM 15)" : "NVIDIA GeForce RTX");
        return TESSERA_SUCCESS;
    }

  private:
    bool software_;
};

class FormatBackend : public Backend {
  public:
    explicit FormatBackend(const char* name, bool alwaysSoftware = false)
        : name_(name), soft_(alwaysSoftware) {}
    const char* name() const noexcept override {
        return name_;
    }
    TesseraResult createContext(const TesseraContextConfig&, const std::shared_ptr<ContextObject>&,
                                std::shared_ptr<ContextObject>& out) override {
        traceConfig(TESSERA_ERROR_PLATFORM, 11, 0, "SetPixelFormat refused the format");
        traceConfig(g_fakeFail ? g_fakeFail : TESSERA_SUCCESS, 12, TESSERA_RELAXED_SAMPLES, "");
        traceVersion(TESSERA_ERROR_NO_MATCHING_CONFIG, 4, 6, "");
        if (g_fakeFail)
            return fail(g_fakeFail, "the fake backend was told to fail");
        out = std::make_shared<FormatContext>(soft_ || g_fakeSoftware);
        return TESSERA_SUCCESS;
    }
    TesseraResult enumerateConfigs(const TesseraContextConfig&,
                                   std::vector<TesseraConfigInfo>& out) override {
        for (int i = 0; i < 3; ++i) {
            TesseraConfigInfo c = tesseraDefaultConfigInfo();
            c.nativeId = 100 + static_cast<uint64_t>(i);
            c.depthBits = 24 - 8 * i;
            c.samples = i;
            c.relaxed = i == 0 ? 0u : TESSERA_RELAXED_DEPTH;
            out.push_back(c);
        }
        return TESSERA_SUCCESS;
    }
    TesseraResult chooseWindowFormat(const TesseraContextConfig&, uint32_t kind,
                                     TesseraWindowFormat& out) override {
        if (kind != TESSERA_WINDOW_X11)
            return TESSERA_ERROR_UNSUPPORTED;
        out.nativeId = 0x21;
        out.depth = 24;
        out.configId = 5;
        return TESSERA_SUCCESS;
    }

  private:
    const char* name_;
    bool soft_;
};

static void freshRuntime(std::vector<std::shared_ptr<Backend>> backends) {
    tesseraTerminate();
    Runtime::disableBuiltinBackendsForTesting();
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    for (auto& b : backends)
        Runtime::instance().registerBackend(std::move(b));
    g_fakeSoftware = false;
    g_fakeSamples = 4;
    g_fakeDepth = 24;
    g_fakeFail = 0;
}

static void testRelaxedAndAcceleratedFacts() {
    freshRuntime({std::make_shared<FormatBackend>("gpu")});
    TesseraContextConfig c = baseConfig();
    c.samples = 4;
    c.depthBits = 24;
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    CHECK(info.relaxed == 0);
    CHECK(info.accelerated == TESSERA_ACCEL_HARDWARE);
    CHECK(info.configId == 77);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    // The driver grants less than asked: reported as relaxed, in one place, whatever the backend.
    g_fakeSamples = 2;
    g_fakeDepth = 16;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    CHECK(info.relaxed == (TESSERA_RELAXED_SAMPLES | TESSERA_RELAXED_DEPTH));
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    // A caller with the old, smaller struct is not written past its size.
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    unsigned char raw[sizeof(TesseraContextInfo) + 16];
    std::memset(raw, 0xAB, sizeof raw);
    TesseraContextInfo* small = reinterpret_cast<TesseraContextInfo*>(raw);
    small->structSize = static_cast<uint32_t>(offsetof(TesseraContextInfo, configId));
    EXPECT(tesseraGetContextInfo(ctx, small), TESSERA_SUCCESS);
    CHECK(raw[offsetof(TesseraContextInfo, configId)] == 0xAB); // untouched
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
}

static void testRequireAccelerated() {
    // Only a CPU renderer available: the request is refused, with the reason, and nothing leaks.
    freshRuntime({std::make_shared<FormatBackend>("cpu-only", true)});
    TesseraContextConfig c = baseConfig();
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS); // without the flag a CPU renderer is fine
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    CHECK(info.accelerated == TESSERA_ACCEL_SOFTWARE);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    c.flags |= TESSERA_FLAG_REQUIRE_ACCELERATED;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(ctx == TESSERA_NULL_HANDLE);
    CHECK(std::strstr(tesseraGetLastErrorMessage(), "REQUIRE_ACCELERATED") != nullptr);
    CHECK(std::strstr(tesseraGetLastErrorMessage(), "llvmpipe") != nullptr);
    CHECK(Runtime::instance().liveContexts() == 0);
    TesseraProbeReport report = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&c, &report), TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(std::strstr(report.message, "llvmpipe") != nullptr);

    // A GPU behind the CPU backend in the order: the request falls through to it.
    freshRuntime({std::make_shared<FormatBackend>("cpu-only", true), std::make_shared<FormatBackend>("gpu")});
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    CHECK(info.accelerated == TESSERA_ACCEL_HARDWARE);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    c.flags &= ~TESSERA_FLAG_REQUIRE_ACCELERATED;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS); // the first backend (the CPU one) serves it
    info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(ctx, &info), TESSERA_SUCCESS);
    CHECK(info.accelerated == TESSERA_ACCEL_SOFTWARE);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
}

static void testAttemptTrace() {
    freshRuntime({std::make_shared<FormatBackend>("gpu")});
    int32_t n = -1;
    EXPECT(tesseraGetAttempts(nullptr, 0, &n), TESSERA_SUCCESS);
    TesseraContextConfig c = baseConfig();
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    EXPECT(tesseraGetAttempts(nullptr, 0, &n), TESSERA_SUCCESS);
    CHECK(n == 3);
    TesseraAttempt steps[8];
    for (TesseraAttempt& s : steps)
        s = tesseraDefaultAttempt();
    int32_t got = 0;
    EXPECT(tesseraGetAttempts(steps, 8, &got), TESSERA_SUCCESS);
    CHECK(got == 3);
    CHECK(steps[0].kind == TESSERA_ATTEMPT_CONFIG && steps[0].result == TESSERA_ERROR_PLATFORM &&
          steps[0].configId == 11);
    CHECK(std::strstr(steps[0].detail, "SetPixelFormat refused") != nullptr);
    CHECK(std::strcmp(steps[0].backend, "gpu") == 0);
    CHECK(steps[1].kind == TESSERA_ATTEMPT_CONFIG && steps[1].result == TESSERA_SUCCESS &&
          steps[1].configId == 12 && steps[1].relaxed == TESSERA_RELAXED_SAMPLES);
    CHECK(steps[2].kind == TESSERA_ATTEMPT_VERSION && steps[2].versionMajor == 4 &&
          steps[2].versionMinor == 6);
    // A capacity smaller than the trace still reports the full count; and a bad argument is an error.
    EXPECT(tesseraGetAttempts(steps, 1, &got), TESSERA_SUCCESS);
    CHECK(got == 3);
    EXPECT(tesseraGetAttempts(steps, -1, &got), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraGetAttempts(nullptr, 4, &got), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraGetAttempts(steps, 4, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);

    // A failed create adds the backend's own failure as the last step.
    g_fakeFail = TESSERA_ERROR_NO_MATCHING_CONFIG;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_ERROR_NO_MATCHING_CONFIG);
    EXPECT(tesseraGetAttempts(steps, 8, &got), TESSERA_SUCCESS);
    CHECK(got == 4);
    CHECK(steps[3].kind == TESSERA_ATTEMPT_BACKEND && steps[3].result == TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(std::strstr(steps[3].detail, "told to fail") != nullptr);
    // The next call starts a new trace.
    g_fakeFail = 0;
    EXPECT(tesseraCreateContext(&c, &ctx), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    EXPECT(tesseraGetAttempts(nullptr, 0, &got), TESSERA_SUCCESS);
    CHECK(got == 3);

    // The probe carries the trace in its report.
    TesseraProbeReport report = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&c, &report), TESSERA_SUCCESS);
    CHECK(report.attemptCount == 3 && report.attempts[0].configId == 11);
    g_fakeFail = TESSERA_ERROR_NO_MATCHING_CONFIG;
    report = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&c, &report), TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(report.attemptCount == 4 && report.attempts[3].kind == TESSERA_ATTEMPT_BACKEND);
    // An older, smaller report struct is not overrun.
    unsigned char raw[sizeof(TesseraProbeReport) + 16];
    std::memset(raw, 0xCD, sizeof raw);
    TesseraProbeReport* old = reinterpret_cast<TesseraProbeReport*>(raw);
    old->structSize = static_cast<uint32_t>(offsetof(TesseraProbeReport, attemptCount));
    old->info.structSize = sizeof(TesseraContextInfo);
    EXPECT(tesseraProbe(&c, old), TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(raw[offsetof(TesseraProbeReport, attemptCount)] == 0xCD);

    // The trace is bounded.
    traceBegin();
    for (int i = 0; i < 200; ++i)
        traceConfig(TESSERA_ERROR_NO_MATCHING_CONFIG, static_cast<uint64_t>(i), 0, "x");
    CHECK(traceCount() == TESSERA_MAX_ATTEMPTS);
    // Each thread has its own.
    int32_t other = -1;
    std::thread([&] { tesseraGetAttempts(nullptr, 0, &other); }).join();
    CHECK(other == 0);
    g_fakeFail = 0;
}

static void testEnumerateAndWindowFormat() {
    freshRuntime({std::make_shared<FormatBackend>("gpu")});
    TesseraContextConfig c = baseConfig();
    int32_t n = -1;
    EXPECT(tesseraEnumerateConfigs(&c, nullptr, 0, &n), TESSERA_SUCCESS);
    CHECK(n == 3);
    TesseraConfigInfo list[4];
    for (TesseraConfigInfo& x : list)
        x = tesseraDefaultConfigInfo();
    EXPECT(tesseraEnumerateConfigs(&c, list, 2, &n), TESSERA_SUCCESS);
    CHECK(n == 3);
    CHECK(list[0].index == 1 && list[1].index == 2 && list[0].nativeId == 100 && list[1].nativeId == 101);
    CHECK(std::strcmp(list[0].backend, "gpu") == 0);
    CHECK(list[1].relaxed == TESSERA_RELAXED_DEPTH && list[2].structSize == sizeof(TesseraConfigInfo) &&
          list[2].nativeId == 0); // not written past the capacity
    // A stride smaller than the struct (an older caller) is honoured.
    unsigned char raw[2 * 64];
    std::memset(raw, 0xEE, sizeof raw);
    TesseraConfigInfo* shortStride = reinterpret_cast<TesseraConfigInfo*>(raw);
    shortStride->structSize = 64;
    EXPECT(tesseraEnumerateConfigs(&c, shortStride, 2, &n), TESSERA_SUCCESS);
    CHECK(reinterpret_cast<TesseraConfigInfo*>(raw + 64)->nativeId == 101);
    CHECK(reinterpret_cast<TesseraConfigInfo*>(raw + 64)->structSize == 64);

    EXPECT(tesseraEnumerateConfigs(&c, nullptr, 1, &n), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraEnumerateConfigs(&c, list, -1, &n), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraEnumerateConfigs(&c, list, 1, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraEnumerateConfigs(nullptr, list, 1, &n), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraContextConfig bad = c;
    bad.relaxFirst[2] = 3; // two bits
    EXPECT(tesseraEnumerateConfigs(&bad, list, 1, &n), TESSERA_ERROR_INVALID_ARGUMENT);
    bad.relaxFirst[2] = TESSERA_RELAXED_VERSION; // not a format category
    EXPECT(tesseraEnumerateConfigs(&bad, list, 1, &n), TESSERA_ERROR_INVALID_ARGUMENT);
    bad.relaxFirst[2] = TESSERA_RELAXED_STENCIL;
    EXPECT(tesseraEnumerateConfigs(&bad, list, 1, &n), TESSERA_SUCCESS);

    TesseraWindowFormat w = tesseraDefaultWindowFormat();
    EXPECT(tesseraChooseWindowFormat(&c, TESSERA_WINDOW_X11, &w), TESSERA_SUCCESS);
    CHECK(w.kind == TESSERA_WINDOW_X11 && w.nativeId == 0x21 && w.depth == 24 && w.configId == 5);
    CHECK(std::strcmp(w.backend, "gpu") == 0);
    EXPECT(tesseraChooseWindowFormat(&c, TESSERA_WINDOW_WIN32, &w), TESSERA_ERROR_UNSUPPORTED);
    EXPECT(tesseraChooseWindowFormat(&c, TESSERA_WINDOW_WAYLAND, &w), TESSERA_ERROR_UNSUPPORTED);
    EXPECT(tesseraChooseWindowFormat(&c, TESSERA_WINDOW_X11, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);

    // No backend at all, or one that cannot list: UNSUPPORTED, not a crash.
    freshRuntime({});
    EXPECT(tesseraEnumerateConfigs(&c, list, 1, &n), TESSERA_ERROR_UNSUPPORTED);
    EXPECT(tesseraChooseWindowFormat(&c, TESSERA_WINDOW_X11, &w), TESSERA_ERROR_UNSUPPORTED);
    tesseraTerminate();
    EXPECT(tesseraEnumerateConfigs(&c, list, 1, &n), TESSERA_ERROR_NOT_INITIALIZED);
}

int main() {
    testRankingOrderIndependence();
    testRankingChoices();
    testRelaxationPriority();
    testExplainNoFormat();
    testRelaxedFrom();
    testCglLadderOrder();
    testRelaxedAndAcceleratedFacts();
    testRequireAccelerated();
    testAttemptTrace();
    testEnumerateAndWindowFormat();
    tesseraTerminate();
    if (g_failures == 0)
        std::puts("test_formats: OK");
    return g_failures == 0 ? 0 : 1;
}
