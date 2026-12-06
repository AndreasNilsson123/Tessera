// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// White-box tests for the Phase 1 core. Links the core objects directly (internals are not exported by
// the shared library). A fake backend exercises the full create/describe/destroy/terminate flow without
// needing a GPU or window system.
#include <algorithm>
#include <tessera/tessera.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "platform/common/arb_context.hpp"
#include "platform/common/context_priority.hpp"
#if defined(_WIN32)
#include "platform/win32/adapter.hpp"
#endif
#include "platform/common/create_errors.hpp"
#include "platform/common/device_select.hpp"
#include "platform/common/gl_query.hpp"
#include "platform/common/software_renderer.hpp"
#include "platform/common/swap_control.hpp"
#include "platform/common/version_negotiation.hpp"

#include "core/backend.hpp"
#include "core/boundary.hpp"
#include "core/config.hpp"
#include "core/foreign_state.hpp"
#include "core/handle_table.hpp"
#include "core/library.hpp"
#include "core/runtime.hpp"
#if defined(__linux__)
#include "platform/x11/glx_api.hpp"
#endif
#include "core/thread_affinity.hpp"
#include "platform/common/gl_query.hpp"

static int g_failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                    \
            ++g_failures;                                                                                    \
        }                                                                                                    \
    } while (0)

using namespace tessera::context;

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

static_assert(sizeof(TesseraContextInfo) == 504, "TesseraContextInfo layout");

// ------------------------------------------------------------------ handle table

struct Dummy {
    explicit Dummy(int v = 0) : value(v) {}
    int value;
};

static void testHandleTable() {
    HandleTable<Dummy> t(0x44, 8);
    CHECK(t.insert(std::make_shared<Dummy>(1)) == TESSERA_NULL_HANDLE); // closed
    t.open();

    const TesseraHandle a = t.insert(std::make_shared<Dummy>(1));
    CHECK(a != TESSERA_NULL_HANDLE);
    CHECK(t.get(a) && t.get(a)->value == 1);
    CHECK(t.get(TESSERA_NULL_HANDLE) == nullptr);
    CHECK(t.get(a ^ (1ull << 56)) == nullptr); // wrong type tag
    CHECK(t.get(a + 1) == nullptr);            // other index, never allocated

    CHECK(t.remove(a) != nullptr);
    CHECK(t.get(a) == nullptr);    // stale
    CHECK(t.remove(a) == nullptr); // double remove
    const TesseraHandle b = t.insert(std::make_shared<Dummy>(2));
    CHECK(b != a); // same slot, new generation
    CHECK(static_cast<uint32_t>(b) == static_cast<uint32_t>(a));
    CHECK(t.get(a) == nullptr && t.get(b)->value == 2);

    // A user of an object keeps it alive across a concurrent destroy.
    std::shared_ptr<Dummy> held = t.get(b);
    t.remove(b);
    CHECK(held->value == 2);

    // Capacity limit.
    std::vector<TesseraHandle> hs;
    for (int i = 0; i < 8; ++i)
        hs.push_back(t.insert(std::make_shared<Dummy>(i)));
    CHECK(t.insert(std::make_shared<Dummy>(99)) == TESSERA_NULL_HANDLE);
    CHECK(t.size() == 8);

    auto drained = t.closeAndDrain();
    CHECK(drained.size() == 8);
    CHECK(t.size() == 0);
    for (TesseraHandle h : hs)
        CHECK(t.get(h) == nullptr);
    CHECK(t.insert(std::make_shared<Dummy>(1)) == TESSERA_NULL_HANDLE);

    // Concurrency smoke test: many threads insert/get/remove with no crashes and no leaks.
    HandleTable<Dummy> c(0x45, 1u << 16);
    c.open();
    std::vector<std::thread> threads;
    for (int th = 0; th < 8; ++th)
        threads.emplace_back([&c, th] {
            for (int i = 0; i < 5000; ++i) {
                TesseraHandle h = c.insert(std::make_shared<Dummy>(th * 100000 + i));
                auto o = c.get(h);
                CHECK(o && o->value == th * 100000 + i);
                CHECK(c.remove(h) != nullptr);
                CHECK(c.get(h) == nullptr);
            }
        });
    for (auto& th : threads)
        th.join();
    CHECK(c.size() == 0);
}

// ------------------------------------------------------------------ config

static void testConfig() {
    TesseraContextConfig out;
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;

    CHECK(normalizeConfig(&cfg, out) == TESSERA_SUCCESS);
    CHECK(normalizeConfig(nullptr, out) == TESSERA_ERROR_INVALID_ARGUMENT);

    TesseraContextConfig bad = cfg;
    bad.structSize = 0;
    CHECK(normalizeConfig(&bad, out) == TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(std::strstr(tesseraGetLastErrorMessage(), "structSize") != nullptr);

    bad = cfg;
    bad.api = 0;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.api = 99;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.api = TESSERA_API_OPENGL_ES;
    bad.profile = TESSERA_PROFILE_CORE;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.profile = TESSERA_PROFILE_CORE;
    bad.versionMajor = 3;
    bad.versionMinor = 1;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.profile = TESSERA_PROFILE_CORE;
    bad.versionMajor = 3;
    bad.versionMinor = 2;
    CHECK(normalizeConfig(&bad, out) == TESSERA_SUCCESS);
    bad = cfg;
    bad.flags = 0x80000000u;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.flags = TESSERA_FLAG_RESET_NOTIFICATION;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.flags = TESSERA_FLAG_NO_ERROR | TESSERA_FLAG_DEBUG;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.samples = -1;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.depthBits = 99;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.surface = 77;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    bad.adapter[47] = 'x'; // not NUL-terminated
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    std::snprintf(bad.adapter, sizeof bad.adapter, "luid:0000");
    bad.adapter[20] = 'z'; // data after the terminator
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    std::snprintf(bad.adapter, sizeof bad.adapter, "bad\x01id");
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);
    bad = cfg;
    std::snprintf(bad.adapter, sizeof bad.adapter, "uuid:11111111-2222-3333-4444-555555555555");
    CHECK(normalizeConfig(&bad, out) == TESSERA_SUCCESS); // the longest form fits (41 characters)
    bad.adapterLuid = 1;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS); // an id and a LUID cannot both name the GPU
    bad.adapterLuid = 0;
    bad.gpuPreference = TESSERA_GPU_LOW_POWER;
    CHECK(normalizeConfig(&bad, out) != TESSERA_SUCCESS);

    // Older caller: structSize ends right after `fallback`; the rest must read as zero, not as garbage.
    struct Padded {
        TesseraContextConfig c;
        unsigned char canary[64];
    } padded;
    std::memset(&padded, 0xAB, sizeof padded);
    padded.c = cfg;
    padded.c.structSize = (uint32_t)(offsetof(TesseraContextConfig, fallback) + sizeof(TesseraEnum));
    padded.c.samples = 0x7777; // beyond structSize: must be ignored
    CHECK(normalizeConfig(&padded.c, out) == TESSERA_SUCCESS);
    CHECK(out.samples == 0 && out.redBits == 0);
    CHECK(out.structSize == sizeof(TesseraContextConfig));

    // Newer caller (bigger struct): extra bytes ignored.
    padded.c = cfg;
    padded.c.structSize = (uint32_t)sizeof padded;
    CHECK(normalizeConfig(&padded.c, out) == TESSERA_SUCCESS);
}

// ------------------------------------------------------------------ foreign-state guard

struct FakeOps {
    struct State {
        int value;
    };
    static inline int current = 0;
    static inline int captures = 0;
    static inline int restores = 0;
    static State capture() noexcept {
        ++captures;
        return {current};
    }
    static void restore(const State& s) noexcept {
        ++restores;
        current = s.value;
    }
};

static int guardedEarlyReturn(bool fail) {
    ScopedForeignState<FakeOps> guard;
    FakeOps::current = 42; // pretend we made our own context current
    if (fail)
        return -1;
    return 0;
}

static void testForeignGuard() {
    FakeOps::current = 7;
    {
        ScopedForeignState<FakeOps> g;
        FakeOps::current = 99;
    }
    CHECK(FakeOps::current == 7);

    FakeOps::current = 7;
    CHECK(guardedEarlyReturn(true) == -1);
    CHECK(FakeOps::current == 7);

    FakeOps::current = 7;
    try {
        ScopedForeignState<FakeOps> g;
        FakeOps::current = 5;
        throw 1;
    } catch (int) {
    }
    CHECK(FakeOps::current == 7); // restored on exception

    FakeOps::current = 7;
    {
        ScopedForeignState<FakeOps> g;
        FakeOps::current = 8;
        g.dismiss();
    }
    CHECK(FakeOps::current == 8);
    CHECK(FakeOps::captures == FakeOps::restores + 1); // the dismissed one captured but did not restore
}

// ------------------------------------------------------------------ dynamic loader

static void testLibrary() {
#if defined(_WIN32)
    DynamicLibrary lib = DynamicLibrary::open("kernel32.dll");
    CHECK(lib);
    CHECK(lib.symbol("GetCurrentProcessId") != nullptr);
#else
    DynamicLibrary lib = DynamicLibrary::open("libm.so.6");
    if (!lib)
        lib = DynamicLibrary::open("libSystem.dylib");
    CHECK(lib);
    CHECK(lib.symbol("cos") != nullptr);
#endif
    CHECK(lib.symbol("tessera_definitely_not_a_symbol") == nullptr);
    DynamicLibrary moved = std::move(lib);
    CHECK(!lib && moved);
    moved.close();
    CHECK(!moved);

    CHECK(!DynamicLibrary::open("tessera_no_such_library_xyz.dll"));
    CHECK(!DynamicLibrary::open(nullptr));

    CHECK(!isPlausibleProcAddress(nullptr));
    CHECK(!isPlausibleProcAddress(reinterpret_cast<void*>(1)));
    CHECK(!isPlausibleProcAddress(reinterpret_cast<void*>(2)));
    CHECK(!isPlausibleProcAddress(reinterpret_cast<void*>(3)));
    CHECK(!isPlausibleProcAddress(reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1))));
    CHECK(isPlausibleProcAddress(reinterpret_cast<void*>(0x1000)));
}

// ------------------------------------------------------------------ runtime with fake backends

static std::atomic<int> g_liveFakeContexts{0};

template <std::size_t N> static void copyStr(char (&dst)[N], const char* src) {
    std::size_t i = 0;
    for (; i + 1 < N && src[i] != char(0); ++i)
        dst[i] = src[i];
    dst[i] = char(0);
}

class FakeContext : public ContextObject {
  public:
    explicit FakeContext(const TesseraContextConfig& c, std::shared_ptr<ContextObject> share)
        : cfg(c), shared(std::move(share)) {
        ++g_liveFakeContexts;
    }
    ~FakeContext() override {
        --g_liveFakeContexts;
    }
    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out.api = cfg.api;
        out.versionMajor = cfg.versionMajor ? cfg.versionMajor : 4;
        out.versionMinor = cfg.versionMinor;
        out.samples = cfg.samples;
        out.flags = cfg.flags;
        copyStr(out.vendor, "Fake Vendor");
        copyStr(out.renderer, "Fake Renderer");
        copyStr(out.version, "4.6 fake");
        return TESSERA_SUCCESS;
    }
    TesseraContextConfig cfg;
    std::shared_ptr<ContextObject> shared;
};

class FakeBackend : public Backend {
  public:
    FakeBackend(const char* n, TesseraEnum onlyApi) : name_(n), api_(onlyApi) {}
    const char* name() const noexcept override {
        return name_;
    }
    TesseraResult createContext(const TesseraContextConfig& c, const std::shared_ptr<ContextObject>& share,
                                std::shared_ptr<ContextObject>& out) override {
        ++calls;
        if (c.api != api_)
            return TESSERA_ERROR_UNSUPPORTED;
        if (share && std::strcmp(share->backendName, name_) != 0)
            return TESSERA_ERROR_UNSUPPORTED; // like the real backends: a parent of another backend is that
                                              // backend's to serve
        if (c.samples > 8)
            return TESSERA_ERROR_NO_MATCHING_CONFIG;
        if (c.samples == 5)
            throw std::bad_alloc();
        if (c.samples == 6)
            throw std::runtime_error("boom");
        out = std::make_shared<FakeContext>(c, share);
        return TESSERA_SUCCESS;
    }
    int calls = 0;

  private:
    const char* name_;
    TesseraEnum api_;
};

static std::vector<std::string> g_logs;
static void TESSERA_CALL logSink(int32_t level, const char* msg, void* user) {
    (void)user;
    g_logs.push_back(std::to_string(level) + ":" + msg);
}

static void testRuntime() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext ctx = 1234;

    // Before init.
    CHECK(tesseraTerminate() == TESSERA_ERROR_NOT_INITIALIZED);
    CHECK(tesseraCreateContext(&cfg, &ctx) == TESSERA_ERROR_NOT_INITIALIZED);
    CHECK(ctx == TESSERA_NULL_HANDLE); // out param always reset

    // Reference counting: two inits need two terminates.
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    CHECK(Runtime::instance().refCount() == 2);

    // No backend registered in this build yet.
    CHECK(tesseraCreateContext(&cfg, &ctx) == TESSERA_ERROR_UNSUPPORTED);
    CHECK(std::strstr(tesseraGetLastErrorMessage(), "backend") != nullptr);

    auto desktop = std::make_shared<FakeBackend>("fake-desktop", TESSERA_API_OPENGL);
    auto es = std::make_shared<FakeBackend>("fake-es", TESSERA_API_OPENGL_ES);
    Runtime::instance().registerBackend(desktop);
    Runtime::instance().registerBackend(es);

    // Argument validation at the C boundary.
    CHECK(tesseraCreateContext(&cfg, nullptr) == TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(tesseraCreateContext(nullptr, &ctx) == TESSERA_ERROR_INVALID_ARGUMENT);

    // Create, describe, destroy.
    cfg.versionMajor = 3;
    cfg.versionMinor = 3;
    cfg.samples = 4;
    CHECK(tesseraCreateContext(&cfg, &ctx) == TESSERA_SUCCESS);
    CHECK(ctx != TESSERA_NULL_HANDLE);
    CHECK(g_liveFakeContexts == 1);

    TesseraContextInfo info = tesseraDefaultContextInfo();
    CHECK(tesseraGetContextInfo(ctx, &info) == TESSERA_SUCCESS);
    CHECK(info.versionMajor == 3 && info.versionMinor == 3 && info.samples == 4);
    CHECK(std::strcmp(info.renderer, "Fake Renderer") == 0);

    // A short structSize writes only that many bytes (older caller with a smaller struct).
    unsigned char raw[sizeof(TesseraContextInfo) + 16];
    std::memset(raw, 0xCD, sizeof raw);
    auto* small = reinterpret_cast<TesseraContextInfo*>(raw);
    small->structSize = 16;
    CHECK(tesseraGetContextInfo(ctx, small) == TESSERA_SUCCESS);
    CHECK(small->structSize == 16);
    CHECK(raw[16] == 0xCD && raw[17] == 0xCD); // untouched
    CHECK(tesseraGetContextInfo(ctx, nullptr) == TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraContextInfo unset;
    std::memset(&unset, 0, sizeof unset);
    CHECK(tesseraGetContextInfo(ctx, &unset) == TESSERA_ERROR_INVALID_ARGUMENT); // structSize not set

    // Backend fallthrough: ES request is declined by the desktop backend, served by the ES one.
    TesseraContextConfig esCfg = tesseraDefaultContextConfig();
    esCfg.api = TESSERA_API_OPENGL_ES;
    TesseraContext esCtx = 0;
    CHECK(tesseraCreateContext(&esCfg, &esCtx) == TESSERA_SUCCESS);
    CHECK(desktop->calls >= 2 && es->calls == 1);

    // Sharing: valid, then invalid.
    TesseraContextConfig shareCfg = tesseraDefaultContextConfig();
    shareCfg.api = TESSERA_API_OPENGL;
    shareCfg.shareWith = ctx;
    TesseraContext sharing = 0;
    CHECK(tesseraCreateContext(&shareCfg, &sharing) == TESSERA_SUCCESS);
    shareCfg.shareWith = 0xdeadbeefull;
    TesseraContext bogus = 0;
    CHECK(tesseraCreateContext(&shareCfg, &bogus) == TESSERA_ERROR_INVALID_HANDLE);

    // Destroying the share parent while the child lives is safe (child holds a reference).
    CHECK(tesseraDestroyContext(ctx) == TESSERA_SUCCESS);
    CHECK(g_liveFakeContexts == 3 - 0); // parent kept alive by the sharing child; es + sharing + parent
    CHECK(tesseraDestroyContext(sharing) == TESSERA_SUCCESS);
    CHECK(g_liveFakeContexts == 1); // parent now released as well; only esCtx remains

    // Stale / double / null destroy and query.
    CHECK(tesseraDestroyContext(ctx) == TESSERA_ERROR_INVALID_HANDLE);
    CHECK(tesseraDestroyContext(TESSERA_NULL_HANDLE) == TESSERA_ERROR_INVALID_HANDLE);
    CHECK(tesseraGetContextInfo(ctx, &info) == TESSERA_ERROR_INVALID_HANDLE);
    info = tesseraDefaultContextInfo();

    // Backend failures map to the right codes; exceptions never escape.
    TesseraContextConfig failCfg = tesseraDefaultContextConfig();
    failCfg.api = TESSERA_API_OPENGL;
    TesseraContext none = 0;
    failCfg.samples = 16;
    CHECK(tesseraCreateContext(&failCfg, &none) == TESSERA_ERROR_NO_MATCHING_CONFIG);
    failCfg.samples = 5;
    CHECK(tesseraCreateContext(&failCfg, &none) == TESSERA_ERROR_OUT_OF_MEMORY);
    failCfg.samples = 6;
    CHECK(tesseraCreateContext(&failCfg, &none) == TESSERA_ERROR_UNKNOWN);
    CHECK(std::strcmp(tesseraGetLastErrorMessage(), "boom") == 0);
    CHECK(none == TESSERA_NULL_HANDLE);

    // First terminate keeps things alive (refcount 2 -> 1).
    g_logs.clear();
    tesseraSetLogCallback(logSink, nullptr);
    CHECK(tesseraTerminate() == TESSERA_SUCCESS);
    CHECK(g_liveFakeContexts == 1);
    CHECK(tesseraGetContextInfo(esCtx, &info) == TESSERA_SUCCESS);

    // Last terminate destroys leaked contexts, drops backends, and logs a warning.
    CHECK(tesseraTerminate() == TESSERA_SUCCESS);
    CHECK(g_liveFakeContexts == 0);
    CHECK(tesseraGetContextInfo(esCtx, &info) == TESSERA_ERROR_INVALID_HANDLE);
    bool warned = false;
    for (const auto& l : g_logs)
        if (l.rfind("2:", 0) == 0 && l.find("never destroyed") != std::string::npos)
            warned = true;
    CHECK(warned);
    tesseraSetLogCallback(nullptr, nullptr);

    // Re-init works, backends are gone again, old handles stay invalid.
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    CHECK(tesseraCreateContext(&cfg, &ctx) == TESSERA_ERROR_UNSUPPORTED);
    CHECK(tesseraGetContextInfo(esCtx, &info) == TESSERA_ERROR_INVALID_HANDLE);
    CHECK(tesseraTerminate() == TESSERA_SUCCESS);

    // Concurrent init/terminate from many threads ends balanced.
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([] {
            for (int i = 0; i < 500; ++i) {
                CHECK(tesseraInit() == TESSERA_SUCCESS);
                CHECK(tesseraTerminate() == TESSERA_SUCCESS);
            }
        });
    for (auto& t : threads)
        t.join();
    CHECK(Runtime::instance().refCount() == 0);
}

// Thread-ownership rules live in the core, independent of any native backend.
static void testAffinity() {
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    Runtime::instance().registerBackend(std::make_shared<FakeBackend>("fake", TESSERA_API_OPENGL));

    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext ctx = 0;
    CHECK(tesseraCreateContext(&cfg, &ctx) == TESSERA_SUCCESS);

    // The fake backend does not implement native binding, so core-level claims are exercised via UNSUPPORTED
    // being reported without leaving a stale claim behind.
    CHECK(tesseraMakeCurrent(ctx) == TESSERA_ERROR_UNSUPPORTED);
    CHECK(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE);
    std::thread([&] {
        CHECK(tesseraMakeCurrent(ctx) == TESSERA_ERROR_UNSUPPORTED);
    }).join(); // no stuck owner
    CHECK(tesseraSetSwapInterval(ctx, 1) == TESSERA_ERROR_WRONG_THREAD);
    CHECK(tesseraSwapBuffers(ctx) == TESSERA_ERROR_WRONG_THREAD);
    CHECK(tesseraMakeCurrent(TESSERA_NULL_HANDLE) == TESSERA_SUCCESS);
    CHECK(tesseraGetProcAddress("glGetString") == nullptr);
    CHECK(tesseraGetProcAddress(nullptr) == nullptr);

    // ContextAffinity directly: live owner blocks others, a dead owner is reclaimed.
    ContextAffinity aff;
    const auto me = currentThreadToken();
    CHECK(aff.tryAcquire(me));
    std::shared_ptr<ThreadToken> other;
    std::thread([&] { other = currentThreadToken(); }).join(); // thread has exited => token dead
    CHECK(!other->alive.load());
    CHECK(aff.ownedBy(me) && !aff.busyElsewhere(me));
    aff.release(me);
    CHECK(aff.tryAcquire(other));  // claim it as a thread that is already dead...
    CHECK(!aff.busyElsewhere(me)); // ...which does not count as busy
    CHECK(aff.tryAcquire(me));     // and can be taken over
    CHECK(aff.ownedBy(me));
    std::shared_ptr<ThreadToken> live;
    std::atomic<bool> published{false};
    std::atomic<bool> release{false};
    std::thread holder([&] {
        live = currentThreadToken();
        published.store(true); // release/acquire pair with the load below makes `live` safe to read
        while (!release.load())
            std::this_thread::yield();
    });
    while (!published.load())
        std::this_thread::yield();
    aff.release(me);
    CHECK(aff.tryAcquire(live));
    CHECK(aff.busyElsewhere(me));
    CHECK(!aff.tryAcquire(me)); // a live thread's claim is respected
    release = true;
    holder.join();
    CHECK(aff.tryAcquire(me)); // ...until that thread exits

    CHECK(tesseraDestroyContext(ctx) == TESSERA_SUCCESS);
    CHECK(tesseraTerminate() == TESSERA_SUCCESS);
}

// Whatever a broken driver returns from glGetString(GL_VERSION) must be rejected or parsed, never overflow.
static void testGlVersionParsing() {
    struct Case {
        const char* text;
        bool ok;
        bool es;
        int major, minor;
    };
    const Case cases[] = {
        {"4.6.0 NVIDIA 546.30", true, false, 4, 6},
        {"2.1 Metal - 83.1", true, false, 2, 1},
        {"4.2 (Compatibility Profile) Mesa 23.2.1", true, false, 4, 2},
        {"OpenGL ES 3.2 Mesa 23.2.1", true, true, 3, 2},
        {"OpenGL ES-CM 1.1 Fake", true, true, 1, 1},
        {"1.0", true, false, 1, 0},
        {"10.20", true, false, 10, 20},
        {"", false, false, 0, 0},
        {"garbage", false, false, 0, 0},
        {"OpenGL ES", false, true, 0, 0},
        {"4.", false, false, 0, 0},
        {".6", false, false, 0, 0},
        {"4,6", false, false, 0, 0},
        {" 4.5", false, false, 0, 0},
        {"-4.5", false, false, 0, 0},
        {"99999999999999999999.1", false, false, 0, 0}, // would overflow an int accumulator
        {"4.99999999999999999999", false, false, 0, 0},
        {"2147483648.0", false, false, 0, 0},
        {"OpenGL ES 99999999999.1", false, true, 0, 0},
    };
    for (const Case& c : cases) {
        bool es = false;
        int major = -1, minor = -1;
        const bool ok = parseGlVersion(c.text, es, major, minor);
        if (ok != c.ok) {
            std::fprintf(stderr, "parseGlVersion(\"%s\") -> %d, expected %d\n", c.text, ok, c.ok);
            ++g_failures;
        } else if (ok && (es != c.es || major != c.major || minor != c.minor)) {
            std::fprintf(stderr, "parseGlVersion(\"%s\") -> es=%d %d.%d, expected es=%d %d.%d\n", c.text, es,
                         major, minor, c.es, c.major, c.minor);
            ++g_failures;
        }
    }
    bool es = false;
    int major = 0, minor = 0;
    CHECK(!parseGlVersion(nullptr, es, major, minor));
}

// ---- a fake backend whose contexts can be bound, reset and lost on command
// ----------------------------------

static std::atomic<int> g_liveRobust{0};
static std::atomic<uint32_t> g_swapCaps{0};
static std::atomic<int32_t> g_swapApplied{TESSERA_SWAP_UNKNOWN};
static std::atomic<int32_t> g_swapMax{0};
static std::atomic<TesseraResult> g_swapResult{TESSERA_SUCCESS};
static std::atomic<int> g_resetToReport{0};
static std::atomic<bool> g_bindReportsLost{false};
static std::atomic<TesseraResult> g_robustSwapResult{TESSERA_SUCCESS};
static std::mutex g_destroyMutex;
static std::thread::id g_lastDestroyThread;

class RobustFakeContext : public ContextObject {
  public:
    explicit RobustFakeContext(const TesseraContextConfig& c) : cfg(c) {
        ++g_liveRobust;
    }
    ~RobustFakeContext() override {
        {
            std::lock_guard<std::mutex> lock(g_destroyMutex);
            g_lastDestroyThread = std::this_thread::get_id(); // which thread performed the "native" teardown
        }
        --g_liveRobust;
    }
    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out.api = cfg.api;
        out.versionMajor = cfg.versionMajor;
        out.samples = cfg.samples;
        out.flags = TESSERA_FLAG_ROBUST_ACCESS | TESSERA_FLAG_RESET_NOTIFICATION;
        return TESSERA_SUCCESS;
    }
    TesseraResult bindCurrent() noexcept override {
        if (g_bindReportsLost)
            return fail(TESSERA_ERROR_CONTEXT_LOST, "device lost");
        bound = true;
        return TESSERA_SUCCESS;
    }
    void unbindCurrent() noexcept override {
        bound = false;
    }
    TesseraResult swapBuffers() noexcept override {
        return g_robustSwapResult;
    }
    TesseraResult setSwapInterval(int32_t) noexcept override {
        return TESSERA_SUCCESS;
    }
    TesseraResult queryResetStatus(int32_t& out) noexcept override {
        out = g_resetToReport;
        return TESSERA_SUCCESS;
    }
    TesseraResult getSwapControl(TesseraSwapControl& out) noexcept override {
        out.caps = g_swapCaps;
        out.applied = g_swapApplied; // the core must hide this unless the backend also claims READBACK
        out.maxInterval = g_swapMax;
        return g_swapResult;
    }
    TesseraContextConfig cfg;
    bool bound = false;
};

class RobustFakeBackend : public Backend {
  public:
    const char* name() const noexcept override {
        return "robust-fake";
    }
    TesseraResult createContext(const TesseraContextConfig& c, const std::shared_ptr<ContextObject>&,
                                std::shared_ptr<ContextObject>& out) override {
        out = std::make_shared<RobustFakeContext>(c);
        return TESSERA_SUCCESS;
    }
};

static TesseraContext makeRobust(TesseraContextConfig cfg, TesseraContext shareWith = 0) {
    cfg.shareWith = shareWith;
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_SUCCESS);
    return ctx;
}

// Drives the context into the lost state the way an application would: poll while the "driver" reports a
// reset.
static void loseContext(TesseraContext ctx, int32_t status) {
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
    g_resetToReport = status;
    int32_t got = 99;
    EXPECT(tesseraGetResetStatus(ctx, &got), TESSERA_SUCCESS);
    CHECK(got == status);
    g_resetToReport = TESSERA_RESET_NONE; // the driver is quiet again; the context must stay lost regardless
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
}

static void testResetAndLoss() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext ctx = makeRobust(cfg);
    int32_t status = 99;

    EXPECT(tesseraGetResetStatus(ctx, &status), TESSERA_ERROR_WRONG_THREAD); // not current anywhere
    EXPECT(tesseraGetResetStatus(ctx, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraGetResetStatus(ctx, &status), TESSERA_SUCCESS);
    CHECK(status == TESSERA_RESET_NONE);
    EXPECT(tesseraSwapBuffers(ctx), TESSERA_SUCCESS); // healthy

    g_resetToReport = TESSERA_RESET_GUILTY;
    EXPECT(tesseraGetResetStatus(ctx, &status), TESSERA_SUCCESS);
    CHECK(status == TESSERA_RESET_GUILTY);
    g_resetToReport = TESSERA_RESET_NONE; // the loss is permanent: asking again must not "heal" it
    status = 99;
    EXPECT(tesseraGetResetStatus(ctx, &status), TESSERA_SUCCESS);
    CHECK(status == TESSERA_RESET_GUILTY);
    EXPECT(tesseraSwapBuffers(ctx), TESSERA_ERROR_CONTEXT_LOST);
    EXPECT(tesseraSetSwapInterval(ctx, 1), TESSERA_ERROR_CONTEXT_LOST);
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_ERROR_CONTEXT_LOST);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE),
           TESSERA_SUCCESS); // letting go of a lost context always works
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_ERROR_CONTEXT_LOST);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    // A loss the backend discovers natively (e.g. EGL_CONTEXT_LOST at make-current) marks the context the
    // same way.
    TesseraContext native = makeRobust(cfg);
    g_bindReportsLost = true;
    EXPECT(tesseraMakeCurrent(native), TESSERA_ERROR_CONTEXT_LOST);
    g_bindReportsLost = false;
    EXPECT(tesseraMakeCurrent(native), TESSERA_ERROR_CONTEXT_LOST); // stays lost
    CHECK(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE);
    EXPECT(tesseraDestroyContext(native), TESSERA_SUCCESS);

    // Each reset status is passed through unchanged.
    for (int32_t s : {TESSERA_RESET_INNOCENT, TESSERA_RESET_UNKNOWN}) {
        TesseraContext c = makeRobust(cfg);
        loseContext(c, s);
        EXPECT(tesseraDestroyContext(c), TESSERA_SUCCESS);
    }
    CHECK(g_liveRobust == 0);
}

// ---- context priority: native encoding, the ARB plan (GLX/WGL), strict satisfaction, validation

static void testContextPriority() {
    using namespace tessera::context;
    // Encoding round trip; unknown driver answers are DEFAULT, never guessed.
    for (uint32_t p : {TESSERA_PRIORITY_LOW, TESSERA_PRIORITY_MEDIUM, TESSERA_PRIORITY_HIGH})
        CHECK(priorityFromNative(nativePriority(p)) == p);
    CHECK(nativePriority(TESSERA_PRIORITY_DEFAULT) == 0 && nativePriority(77) == 0);
    CHECK(priorityFromNative(0) == TESSERA_PRIORITY_DEFAULT &&
          priorityFromNative(0x3104) == TESSERA_PRIORITY_DEFAULT);
    CHECK(nativePriority(TESSERA_PRIORITY_HIGH) == 0x3101 && nativePriority(TESSERA_PRIORITY_LOW) == 0x3103);

    auto has = [](bool priorityExt) {
        return [priorityExt](const char* e) {
            const std::string s = e;
            return s == "GLX_ARB_create_context" || s == "WGL_ARB_create_context" ||
                   (priorityExt && s == "GLX_EXT_context_priority");
        };
    };
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    ArbContextPlan plan;

    // Without a request nothing changes: the legacy path still suffices.
    CHECK(planArbContext(cfg, "GLX_", true, has(true), plan) == TESSERA_SUCCESS && plan.legacy);

    // With one the legacy path no longer suffices (it cannot carry attributes), and the attribute is sent.
    cfg.priority = TESSERA_PRIORITY_HIGH;
    CHECK(planArbContext(cfg, "GLX_", true, has(true), plan) == TESSERA_SUCCESS && !plan.legacy);
    bool sent = false;
    for (std::size_t i = 0; i + 1 < plan.extra.size(); i += 2)
        sent = sent || (plan.extra[i] == 0x3100 && plan.extra[i + 1] == 0x3101);
    CHECK(sent);

    // The extension is missing: strict refuses, best-effort drops the request (and the plan has no priority
    // attribute).
    CHECK(planArbContext(cfg, "GLX_", true, has(false), plan) == TESSERA_ERROR_NO_MATCHING_CONFIG);
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    CHECK(planArbContext(cfg, "GLX_", true, has(false), plan) == TESSERA_SUCCESS);
    sent = false;
    for (std::size_t i = 0; i + 1 < plan.extra.size(); i += 2)
        sent = sent || plan.extra[i] == 0x3100;
    CHECK(!sent);

    // WGL has no such extension at all, whatever the driver advertises.
    cfg.fallback = TESSERA_FALLBACK_STRICT;
    CHECK(planArbContext(cfg, "WGL_", true, has(true), plan) == TESSERA_ERROR_NO_MATCHING_CONFIG);
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    CHECK(planArbContext(cfg, "WGL_", true, has(true), plan) == TESSERA_SUCCESS);

    // A driver with no ARB_create_context at all (Microsoft's GDI renderer): best-effort drops the priority
    // and still gets its legacy context; strict refuses and names the priority.
    const auto nothing = [](const char*) { return false; };
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    CHECK(planArbContext(cfg, "WGL_", false, nothing, plan) == TESSERA_SUCCESS && plan.legacy);
    CHECK(planArbContext(cfg, "GLX_", false, nothing, plan) == TESSERA_SUCCESS && plan.legacy);
    cfg.fallback = TESSERA_FALLBACK_STRICT;
    CHECK(planArbContext(cfg, "WGL_", false, nothing, plan) == TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(planArbContext(cfg, "GLX_", false, nothing, plan) == TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(std::strstr(tesseraGetLastErrorMessage(), "priority") != nullptr);

    // Strict satisfaction compares with what the driver reports it granted.
    TesseraContextConfig want = tesseraDefaultContextConfig();
    want.api = TESSERA_API_OPENGL;
    want.priority = TESSERA_PRIORITY_HIGH;
    TesseraContextInfo got = tesseraDefaultContextInfo();
    got.api = TESSERA_API_OPENGL;
    got.priority = TESSERA_PRIORITY_HIGH;
    CHECK(contextSatisfies(want, got));
    got.priority =
        TESSERA_PRIORITY_MEDIUM; // drivers grant a lower level when the process lacks the privilege
    CHECK(!contextSatisfies(want, got));
    got.priority = TESSERA_PRIORITY_DEFAULT;
    CHECK(!contextSatisfies(want, got));
    want.priority = TESSERA_PRIORITY_DEFAULT; // no request: whatever the driver says is fine
    CHECK(contextSatisfies(want, got));
    got.priority = TESSERA_PRIORITY_LOW;
    CHECK(contextSatisfies(want, got));

    // Validation at the API boundary, and the pool keys on it.
    TesseraContextConfig bad = tesseraDefaultContextConfig();
    bad.api = TESSERA_API_OPENGL;
    bad.priority = 4;
    TesseraContext none = 0;
    EXPECT(tesseraCreateContext(&bad, &none), TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(none == TESSERA_NULL_HANDLE);
    TesseraContextConfig a = tesseraDefaultContextConfig(), b = a;
    a.api = b.api = TESSERA_API_OPENGL;
    a.priority = TESSERA_PRIORITY_HIGH;
    int32_t countA = -1, countB = -1;
    EXPECT(tesseraGetPooledCount(&a, &countA), TESSERA_SUCCESS);
    EXPECT(tesseraGetPooledCount(&b, &countB), TESSERA_SUCCESS);
    CHECK(countA == 0 && countB == 0);
}

// ---- choosing an EGL device: the matching rules, against faked device lists

static std::string fakeCanonical(const std::string& p) {
    // Stands in for realpath: the by-path links resolve to the render nodes they point at.
    if (p == "/dev/dri/by-path/pci-0000:01:00.0-render")
        return "/dev/dri/renderD128";
    if (p == "/dev/dri/by-path/pci-0000:2f:00.0-render")
        return "/dev/dri/renderD129";
    return p;
}

static tessera::context::EglDeviceDesc fakeDevice(const char* node, const char* uuid) {
    tessera::context::EglDeviceDesc d;
    if (node)
        d.renderNode = node;
    if (uuid)
        d.hasUuid = tessera::context::parseDeviceUuid(uuid, d.uuid);
    return d;
}

static void testDeviceSelection() {
    using namespace tessera::context;
    const std::string u0 = "11111111-2222-3333-4444-555555555555";
    const std::string u1 = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";
    const std::vector<EglDeviceDesc> two = {fakeDevice("/dev/dri/renderD128", u0.c_str()),
                                            fakeDevice("/dev/dri/renderD129", u1.c_str())};

    // Classification.
    CHECK(classifyDeviceSelector("") == DeviceSelectorKind::Empty);
    CHECK(classifyDeviceSelector("0") == DeviceSelectorKind::Index);
    CHECK(classifyDeviceSelector("/dev/dri/renderD128") == DeviceSelectorKind::RenderNode);
    CHECK(classifyDeviceSelector("0000:01:00.0") == DeviceSelectorKind::Pci);
    CHECK(classifyDeviceSelector("0000:2F:00.0") == DeviceSelectorKind::Pci);
    CHECK(classifyDeviceSelector(u0) == DeviceSelectorKind::Uuid);
    CHECK(classifyDeviceSelector("uuid:" + u0) == DeviceSelectorKind::Uuid);
    CHECK(classifyDeviceSelector("11111111222233334444555555555555") == DeviceSelectorKind::Uuid);
    CHECK(classifyDeviceSelector("gpu0") == DeviceSelectorKind::Invalid);
    CHECK(classifyDeviceSelector("0000:zz:00.0") == DeviceSelectorKind::Invalid);
    CHECK(classifyDeviceSelector("11111111-2222-3333-4444-55555555555") ==
          DeviceSelectorKind::Invalid); // short

    // UUID parsing: both spellings, any case, and malformed text.
    std::array<std::uint8_t, 16> a{}, b{}, c{};
    CHECK(parseDeviceUuid(u0, a) && a[0] == 0x11 && a[15] == 0x55);
    CHECK(parseDeviceUuid("11111111222233334444555555555555", b) && a == b);
    CHECK(parseDeviceUuid("UUID:AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE", c) ==
          false); // the prefix is lowercase
    CHECK(parseDeviceUuid("uuid:AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE", c) && c[0] == 0xaa);
    CHECK(!parseDeviceUuid("11111111-2222-3333-4444-55555555555g", c));
    CHECK(!parseDeviceUuid("11111111_2222_3333_4444_555555555555", c));
    CHECK(!parseDeviceUuid("", c));

    // Index.
    CHECK(selectDevice("0", two, fakeCanonical).index == 0);
    CHECK(selectDevice("1", two, fakeCanonical).index == 1);
    CHECK(selectDevice("2", two, fakeCanonical).index == -1);
    CHECK(selectDevice("99999", two, fakeCanonical).index == -1); // beyond any count; must not overflow atoi
    CHECK(selectDevice("0", {}, fakeCanonical).index == -1);

    // Render node, directly and through the PCI by-path link.
    CHECK(selectDevice("/dev/dri/renderD129", two, fakeCanonical).index == 1);
    CHECK(selectDevice("/dev/dri/renderD130", two, fakeCanonical).index == -1);
    CHECK(selectDevice("0000:01:00.0", two, fakeCanonical).index == 0);
    CHECK(selectDevice("0000:2f:00.0", two, fakeCanonical).index == 1);
    CHECK(selectDevice("0000:2F:00.0", two, fakeCanonical).index == 1); // the by-path name is lowercase
    CHECK(selectDevice("0000:ff:1f.7", two, fakeCanonical).index == -1);

    // UUID: stable across boots, so this is the form to persist.
    CHECK(selectDevice(u1, two, fakeCanonical).index == 1);
    CHECK(selectDevice("uuid:" + u0, two, fakeCanonical).index == 0);
    CHECK(selectDevice("AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE", two, fakeCanonical).index == 1);
    const DeviceChoice nope = selectDevice("00000000-0000-0000-0000-000000000000", two, fakeCanonical);
    CHECK(nope.index == -1 && nope.reason.find("no EGL device has UUID") != std::string::npos);

    // A driver without the extension for the form asked for: refused with the reason, never another GPU.
    const std::vector<EglDeviceDesc> noUuid = {fakeDevice("/dev/dri/renderD128", nullptr),
                                               fakeDevice("/dev/dri/renderD129", nullptr)};
    DeviceChoice r = selectDevice(u0, noUuid, fakeCanonical);
    CHECK(r.index == -1 && r.reason.find("EGL_EXT_device_persistent_id") != std::string::npos);
    const std::vector<EglDeviceDesc> noNode = {fakeDevice(nullptr, u0.c_str()),
                                               fakeDevice(nullptr, u1.c_str())};
    r = selectDevice("/dev/dri/renderD128", noNode, fakeCanonical);
    CHECK(r.index == -1 && r.reason.find("EGL_EXT_device_drm_render_node") != std::string::npos);
    CHECK(selectDevice(u1, noNode, fakeCanonical).index == 1); // the UUID still works there

    // Devices where only some report the attribute (a software device next to a GPU).
    const std::vector<EglDeviceDesc> mixed = {fakeDevice(nullptr, nullptr),
                                              fakeDevice("/dev/dri/renderD128", u0.c_str())};
    CHECK(selectDevice("/dev/dri/renderD128", mixed, fakeCanonical).index == 1);
    CHECK(selectDevice(u0, mixed, fakeCanonical).index == 1);
    CHECK(selectDevice("0", mixed, fakeCanonical).index == 0);

    // Ambiguity is a driver bug and is refused rather than guessed.
    const std::vector<EglDeviceDesc> dup = {fakeDevice("/dev/dri/renderD128", u0.c_str()),
                                            fakeDevice("/dev/dri/renderD128", u0.c_str())};
    CHECK(selectDevice("/dev/dri/renderD128", dup, fakeCanonical).index == -1);
    CHECK(selectDevice(u0, dup, fakeCanonical).index == -1);

    // Garbage never selects anything and says what was expected.
    r = selectDevice("gpu0", two, fakeCanonical);
    CHECK(r.index == -1 && r.reason.find("not an index") != std::string::npos);
    CHECK(selectDevice("", two, fakeCanonical).index == -1);
    CHECK(selectDevice(std::string(5000, 'x'), two, fakeCanonical).index == -1);

    // "software": the first device that says it is a software device; none at all is a refusal with a reason.
    std::vector<EglDeviceDesc> withSoftware = two;
    CHECK(selectDevice("software", withSoftware, fakeCanonical).index == -1);
    CHECK(selectDevice("software", withSoftware, fakeCanonical).reason.find("software") != std::string::npos);
    withSoftware.push_back(fakeDevice("", nullptr));
    withSoftware.back().software = true;
    CHECK(selectDevice("software", withSoftware, fakeCanonical).index == 2);
    CHECK(selectDevice("SOFTWARE", withSoftware, fakeCanonical).index == 2);
    CHECK(classifyDeviceSelector("software") == DeviceSelectorKind::Software);
    CHECK(selectDevice("software", {}, fakeCanonical).index == -1);
}

// ---- "one way to say this GPU" (ABI 0.14.0): ids, selectors, the hybrid advisory
// -----------------------------------------

static void testEglAdapterIds() {
    using namespace tessera::context;
    EglDeviceDesc d;
    CHECK(eglAdapterId(d, 3) == "index:3"); // nothing better to say
    d.renderNode = "/dev/dri/renderD128";
    CHECK(eglAdapterId(d, 0) == "node:/dev/dri/renderD128");
    d.hasUuid = parseDeviceUuid("11111111-2222-3333-4444-555555555555", d.uuid);
    CHECK(eglAdapterId(d, 0) == "uuid:11111111-2222-3333-4444-555555555555"); // the UUID is the best name
    CHECK(eglAdapterId(d, 0).size() < 48);                                    // it fits the field
    d.hasUuid = false;
    d.renderNode = std::string(60, 'x'); // a path that cannot fit the field falls back to the index
    CHECK(eglAdapterId(d, 7) == "index:7");

    // The id as a TESSERA_EGL_DEVICE selector, and the round trip through selectDevice.
    std::string sel;
    CHECK(eglSelectorFromAdapterId("uuid:11111111-2222-3333-4444-555555555555", sel) &&
          classifyDeviceSelector(sel) == DeviceSelectorKind::Uuid);
    CHECK(eglSelectorFromAdapterId("node:/dev/dri/renderD129", sel) && sel == "/dev/dri/renderD129");
    CHECK(eglSelectorFromAdapterId("pci:0000:01:00.0", sel) && sel == "0000:01:00.0");
    CHECK(eglSelectorFromAdapterId("index:2", sel) && sel == "2");
    CHECK(!eglSelectorFromAdapterId("luid:00000000-00001234", sel));
    CHECK(!eglSelectorFromAdapterId("cgl:0x00024600", sel));
    CHECK(!eglSelectorFromAdapterId("index:abc", sel));
    CHECK(!eglSelectorFromAdapterId("uuid:nonsense", sel));
    CHECK(!eglSelectorFromAdapterId("node:relative/path", sel));
    CHECK(!eglSelectorFromAdapterId("", sel));
    std::vector<EglDeviceDesc> two(2);
    two[0].hasUuid = parseDeviceUuid("aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", two[0].uuid);
    two[1].hasUuid = parseDeviceUuid("11111111-2222-3333-4444-555555555555", two[1].uuid);
    for (int i = 0; i < 2; ++i) { // an id we hand out selects the device it names
        CHECK(eglSelectorFromAdapterId(eglAdapterId(two[static_cast<std::size_t>(i)], i), sel));
        CHECK(selectDevice(sel, two, [](const std::string& p) { return p; }).index == i);
    }
}

#if defined(_WIN32)
static tessera::context::win32::AdapterInfo fakeAdapter(const char* name, uint32_t vendor, uint64_t luid,
                                                        uint64_t memory, bool software = false) {
    tessera::context::win32::AdapterInfo a;
    a.name = name;
    a.vendorId = vendor;
    a.luid = luid;
    a.dedicatedVideoMemory = memory;
    a.software = software;
    return a;
}

static void testWindowsAdapterIds() {
    using namespace tessera::context::win32;
    CHECK(adapterId(0x0000000100000abcull) == "luid:00000001-00000ABC");
    uint64_t luid = 0;
    CHECK(parseAdapterId("luid:00000001-00000ABC", luid) && luid == 0x0000000100000abcull);
    CHECK(parseAdapterId("luid:00000001-00000abc", luid) && luid == 0x0000000100000abcull); // any case
    CHECK(!parseAdapterId("luid:00000000-00000000", luid)); // 0 means "no request", not an adapter
    CHECK(!parseAdapterId("luid:1-2", luid));
    CHECK(!parseAdapterId("luid:00000001-00000ABCx", luid));
    CHECK(!parseAdapterId("luid:0000000100000ABC", luid));
    CHECK(!parseAdapterId("uuid:11111111-2222-3333-4444-555555555555", luid));
    CHECK(!parseAdapterId("", luid) && !parseAdapterId(nullptr, luid));
    for (uint64_t v : {0x1ull, 0xFFFFFFFFFFFFFFFFull, 0x8000000000000001ull, 0x0000000100000abcull}) {
        CHECK(parseAdapterId(adapterId(v).c_str(), luid) && luid == v); // round trip
        CHECK(adapterId(v).size() < 48);
    }

    const AdapterInfo nvidia = fakeAdapter("NVIDIA GeForce RTX 3060 Laptop GPU", 0x10DE, 0x1000, 6ull << 30);
    const AdapterInfo intel = fakeAdapter("Intel(R) UHD Graphics", 0x8086, 0x2000, 128ull << 20);
    const AdapterInfo warp = fakeAdapter("Microsoft Basic Render Driver", 0x1414, 0x3000, 0, true);
    CHECK(adapterClassOf(nvidia) == TESSERA_ADAPTER_DISCRETE);
    CHECK(adapterClassOf(intel) == TESSERA_ADAPTER_INTEGRATED);
    CHECK(adapterClassOf(warp) == TESSERA_ADAPTER_SOFTWARE);
    TesseraAdapterInfo pub;
    toPublic(nvidia, pub);
    CHECK(std::strcmp(pub.id, "luid:00000000-00001000") == 0 && pub.vendorId == 0x10DE && pub.luid == 0x1000);

    // Who served the context: the one adapter of that vendor, nothing when it cannot be told.
    const std::vector<AdapterInfo> hybrid = {intel, nvidia, warp};
    const AdapterInfo* serving =
        identifyServing(hybrid, "NVIDIA Corporation", "NVIDIA GeForce RTX 3060/PCIe/SSE2");
    CHECK(serving && serving->luid == 0x1000);
    serving = identifyServing(hybrid, "Intel", "Intel(R) UHD Graphics");
    CHECK(serving && serving->luid == 0x2000);
    serving = identifyServing(hybrid, "Microsoft Corporation", "GDI Generic");
    CHECK(serving && serving->software);
    CHECK(identifyServing(hybrid, "Acme", "Mystery GPU") == nullptr);
    const std::vector<AdapterInfo> twoNvidia = {nvidia,
                                                fakeAdapter("NVIDIA Quadro", 0x10DE, 0x4000, 8ull << 30)};
    CHECK(identifyServing(twoNvidia, "NVIDIA Corporation", "NVIDIA GeForce") == nullptr); // two of one vendor

    // The hybrid-laptop advice: only when the process got the weaker GPU while a stronger one of another
    // vendor exists.
    CHECK(hybridAdvisory(hybrid, "Intel", "Intel(R) UHD Graphics").find("NvOptimusEnablement") !=
          std::string::npos);
    CHECK(hybridAdvisory(hybrid, "NVIDIA Corporation", "NVIDIA GeForce RTX 3060")
              .empty()); // the good one: nothing to say
    CHECK(hybridAdvisory({nvidia, warp}, "NVIDIA Corporation", "NVIDIA GeForce")
              .empty()); // one GPU: nothing to say
    CHECK(hybridAdvisory({nvidia, warp}, "Microsoft Corporation", "GDI Generic")
              .empty());                                      // software is not "the weaker GPU"
    CHECK(hybridAdvisory(hybrid, "Acme", "Mystery").empty()); // unknown driver: no guess
}
#endif

// ---- loss, beyond polling (ROADMAP 12.6, ADR 0018)
// -----------------------------------------------------------------------

struct LossLog {
    std::atomic<int> calls{0};
    std::atomic<int32_t> status{-1};
    std::atomic<TesseraContext> context{0};
};
static LossLog g_lossLog;
static void onLossForCause(TesseraContext c, int32_t status, void*) {
    g_lossLog.context = c;
    g_lossLog.status = status;
    ++g_lossLog.calls;
}

static TesseraContextConfig robustPolledConfig(uint32_t extraFlags = 0) {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    c.api = TESSERA_API_OPENGL;
    c.flags = TESSERA_FLAG_ROBUST_ACCESS | TESSERA_FLAG_RESET_NOTIFICATION | extraFlags;
    return c;
}

// A runtime with only the robust fake, for the tests that run after the shared one has been shut down.
static void startRobustRuntime() {
    tesseraTerminate(); // (an error when nothing is running)
    tessera::context::Runtime::disableBuiltinBackendsForTesting();
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
    g_resetToReport = TESSERA_RESET_NONE;
    g_bindReportsLost = false;
    g_robustSwapResult = TESSERA_SUCCESS;
}

static void testOpportunisticPolling() {
    startRobustRuntime();
    tesseraSetContextLostCallback(onLossForCause, nullptr);
    g_lossLog.calls = 0;
    g_resetToReport = TESSERA_RESET_NONE;
    int32_t cause = 99, lost = 0, status = 0;

    // A healthy robust context: nothing happens, no callback, however often it is made current and swapped.
    TesseraContext ctx = makeRobust(robustPolledConfig());
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
    EXPECT(tesseraSwapBuffers(ctx), TESSERA_SUCCESS);
    CHECK(g_lossLog.calls == 0);
    EXPECT(tesseraGetLossCause(ctx, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_NONE);

    // The driver resets the GPU between two frames: the swap notices, without the application polling.
    g_resetToReport = TESSERA_RESET_INNOCENT;
    EXPECT(tesseraSwapBuffers(ctx), TESSERA_ERROR_CONTEXT_LOST);
    CHECK(g_lossLog.calls == 1 && g_lossLog.status == TESSERA_RESET_INNOCENT && g_lossLog.context == ctx);
    EXPECT(tesseraIsContextLost(ctx, &lost, &status), TESSERA_SUCCESS);
    CHECK(lost == 1 && status == TESSERA_RESET_INNOCENT);
    EXPECT(tesseraGetLossCause(ctx, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_GPU_RESET);
    EXPECT(tesseraSwapBuffers(ctx), TESSERA_ERROR_CONTEXT_LOST); // stays lost
    CHECK(g_lossLog.calls == 1);                                 // once per context
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);

    // A context that was reset while it was not current: making it current notices, and leaves nothing
    // current.
    g_lossLog.calls = 0;
    TesseraContext away = makeRobust(robustPolledConfig());
    g_resetToReport = TESSERA_RESET_GUILTY;
    EXPECT(tesseraMakeCurrent(away), TESSERA_ERROR_CONTEXT_LOST);
    CHECK(g_lossLog.calls == 1 && g_lossLog.status == TESSERA_RESET_GUILTY);
    CHECK(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE);
    EXPECT(tesseraGetLossCause(away, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_GPU_RESET);
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraDestroyContext(away), TESSERA_SUCCESS);

    // The opt-out: the same reset goes unnoticed until the application asks.
    g_lossLog.calls = 0;
    TesseraContext quiet = makeRobust(robustPolledConfig(TESSERA_FLAG_NO_RESET_POLL));
    EXPECT(tesseraMakeCurrent(quiet), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_GUILTY;
    EXPECT(tesseraSwapBuffers(quiet), TESSERA_SUCCESS);
    CHECK(g_lossLog.calls == 0);
    EXPECT(tesseraGetResetStatus(quiet, &status), TESSERA_SUCCESS); // explicit polling still works
    CHECK(status == TESSERA_RESET_GUILTY && g_lossLog.calls == 1);
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(quiet), TESSERA_SUCCESS);

    // Without reset notification there is nothing to poll: a "reset" the fake would report is never looked
    // at.
    g_lossLog.calls = 0;
    TesseraContextConfig plain = tesseraDefaultContextConfig();
    plain.api = TESSERA_API_OPENGL;
    TesseraContext p = makeRobust(plain);
    EXPECT(tesseraMakeCurrent(p), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_GUILTY;
    EXPECT(tesseraSwapBuffers(p), TESSERA_SUCCESS);
    CHECK(g_lossLog.calls == 0);
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(p), TESSERA_SUCCESS);
    tesseraSetContextLostCallback(nullptr, nullptr);
    tesseraTerminate();
}

static void testLossCauses() {
    startRobustRuntime();
    tesseraSetContextLostCallback(onLossForCause, nullptr);
    int32_t cause = 99;
    EXPECT(tesseraGetLossCause(TESSERA_NULL_HANDLE, &cause), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraGetLossCause(1, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);

    // The backend says "context lost" itself (display, driver, power event): no reset status, cause DEVICE.
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext a = makeRobust(cfg);
    g_bindReportsLost = true;
    EXPECT(tesseraMakeCurrent(a), TESSERA_ERROR_CONTEXT_LOST);
    g_bindReportsLost = false;
    EXPECT(tesseraGetLossCause(a, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_DEVICE);
    int32_t lost = 0, status = 0;
    EXPECT(tesseraIsContextLost(a, &lost, &status), TESSERA_SUCCESS);
    CHECK(lost == 1 && status == TESSERA_RESET_UNKNOWN);
    EXPECT(tesseraDestroyContext(a), TESSERA_SUCCESS);

    // The window is gone: not a GPU problem, and the response differs (do not recreate onto it).
    g_lossLog.calls = 0;
    TesseraContext w = makeRobust(cfg);
    EXPECT(tesseraMakeCurrent(w), TESSERA_SUCCESS);
    g_robustSwapResult = TESSERA_ERROR_WINDOW_GONE;
    EXPECT(tesseraSwapBuffers(w), TESSERA_ERROR_WINDOW_GONE);
    g_robustSwapResult = TESSERA_SUCCESS;
    CHECK(g_lossLog.calls == 1);
    EXPECT(tesseraGetLossCause(w, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_WINDOW_GONE);
    EXPECT(tesseraSwapBuffers(w), TESSERA_ERROR_CONTEXT_LOST); // lost from now on
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(w), TESSERA_SUCCESS);

    // An explicit poll that finds a reset: GPU_RESET. The first cause wins (a second report changes nothing).
    TesseraContext r = makeRobust(cfg);
    EXPECT(tesseraMakeCurrent(r), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_GUILTY;
    int32_t got = 0;
    EXPECT(tesseraGetResetStatus(r, &got), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_NONE;
    g_robustSwapResult = TESSERA_ERROR_WINDOW_GONE;
    EXPECT(tesseraSwapBuffers(r), TESSERA_ERROR_CONTEXT_LOST); // already lost: the swap is not even tried
    g_robustSwapResult = TESSERA_SUCCESS;
    EXPECT(tesseraGetLossCause(r, &cause), TESSERA_SUCCESS);
    CHECK(cause == TESSERA_LOSS_GPU_RESET);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(r), TESSERA_SUCCESS);
    tesseraSetContextLostCallback(nullptr, nullptr);
    CHECK(std::strcmp(tesseraResultString(TESSERA_ERROR_WINDOW_GONE), "window gone") == 0);
    tesseraTerminate();
}

// A backend with two GPUs, a software fallback and the ability to lose one of them, to follow recreate
// policies.
static std::atomic<bool> g_gpuAGone{false};
static std::atomic<bool> g_gpuBPresent{true};
static std::atomic<bool> g_acceptsSharing{true};

class PolicyContext : public ContextObject {
  public:
    PolicyContext(const char* id, uint32_t cls) {
        std::snprintf(adapter, sizeof adapter, "%s", id);
        adapterClass = cls;
    }
    TesseraResult describe(TesseraContextInfo& out) const noexcept override {
        out.api = TESSERA_API_OPENGL;
        std::snprintf(out.adapter, sizeof out.adapter, "%s", adapter);
        out.adapterClass = adapterClass;
        return TESSERA_SUCCESS;
    }
    char adapter[48] = {};
    uint32_t adapterClass = 0;
};

class PolicyBackend : public Backend {
  public:
    explicit PolicyBackend(bool software) : software_(software) {}
    const char* name() const noexcept override {
        return software_ ? "policy-software" : "policy";
    }
    bool supportsAdapterSelection(const TesseraContextConfig& c) const noexcept override {
        return !software_ && std::strncmp(c.adapter, "fake:", 5) == 0;
    }
    int32_t shareProblem(const TesseraContextConfig&, const ContextObject&) const noexcept override {
        return g_acceptsSharing ? TESSERA_SHARE_OK : TESSERA_SHARE_DIFFERENT_DISPLAY;
    }
    TesseraResult createContext(const TesseraContextConfig& c, const std::shared_ptr<ContextObject>& share,
                                std::shared_ptr<ContextObject>& out) override {
        if (software_) {
            out = std::make_shared<PolicyContext>("fake:cpu", TESSERA_ADAPTER_SOFTWARE);
            return TESSERA_SUCCESS;
        }
        const bool wantsA = std::strcmp(c.adapter, "fake:A") == 0;
        const bool wantsB = std::strcmp(c.adapter, "fake:B") == 0;
        if (share && !g_acceptsSharing)
            return fail(TESSERA_ERROR_INVALID_ARGUMENT, "cannot share objects across these devices");
        if (wantsA || (c.adapter[0] == '\0' && !g_gpuAGone)) {
            if (g_gpuAGone)
                return fail(TESSERA_ERROR_NO_MATCHING_CONFIG, "the device was removed");
            out = std::make_shared<PolicyContext>("fake:A", TESSERA_ADAPTER_DISCRETE);
            return TESSERA_SUCCESS;
        }
        if ((wantsB || c.adapter[0] == '\0') && g_gpuBPresent) {
            out = std::make_shared<PolicyContext>("fake:B", TESSERA_ADAPTER_INTEGRATED);
            return TESSERA_SUCCESS;
        }
        return fail(TESSERA_ERROR_NO_MATCHING_CONFIG, "no GPU left");
    }

  private:
    bool software_;
};

static void testRecreatePolicies() {
    // A fresh runtime with only the policy backends.
    tesseraTerminate();
    tessera::context::Runtime::disableBuiltinBackendsForTesting();
    tesseraInit();
    tessera::context::Runtime::instance().registerBackend(std::make_shared<PolicyBackend>(false));
    tessera::context::Runtime::instance().setSoftwareBackendForTesting(std::make_shared<PolicyBackend>(true));
    g_gpuAGone = false;
    g_gpuBPresent = true;
    g_acceptsSharing = true;

    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    std::snprintf(cfg.adapter, sizeof cfg.adapter, "fake:A");
    TesseraContext a = 0;
    EXPECT(tesseraCreateContext(&cfg, &a), TESSERA_SUCCESS);
    TesseraContextConfig shared = cfg;
    shared.shareWith = a;
    TesseraContext a2 = 0;
    EXPECT(tesseraCreateContext(&shared, &a2), TESSERA_SUCCESS);

    // A GPU no backend can name: the report says why, not whatever the thread's last error happened to be.
    TesseraContextConfig nobody = cfg;
    std::snprintf(nobody.adapter, sizeof nobody.adapter, "other:1");
    EXPECT(tesseraMakeCurrent(~static_cast<TesseraContext>(0)), TESSERA_ERROR_INVALID_HANDLE);
    TesseraProbeReport report = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&nobody, &report), TESSERA_ERROR_UNSUPPORTED);
    CHECK(std::strstr(report.message, "GPU request") != nullptr);

    uint32_t flags = 0;
    TesseraContext n = 0;
    EXPECT(tesseraRecreateContextWithPolicy(a, 99, &n, &flags), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_SAME_ADAPTER, nullptr, &flags),
           TESSERA_ERROR_INVALID_ARGUMENT);

    // The GPU is still there: the same adapter, the share group preserved, nothing changed.
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_SAME_ADAPTER, &n, &flags), TESSERA_SUCCESS);
    CHECK(flags == TESSERA_RECREATE_SHARE_PRESERVED);
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(n, &info), TESSERA_SUCCESS);
    CHECK(std::strcmp(info.adapter, "fake:A") == 0);
    EXPECT(tesseraDestroyContext(n), TESSERA_SUCCESS);

    // Device removal: the same adapter is gone.
    g_gpuAGone = true;
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_SAME_ADAPTER, &n, &flags),
           TESSERA_ERROR_NO_MATCHING_CONFIG);
    EXPECT(tesseraRecreateContext(a, &n, &flags),
           TESSERA_ERROR_NO_MATCHING_CONFIG); // the old call is the same policy
    // Any hardware: GPU B serves; the new device cannot share with the survivors, so it starts an empty
    // group.
    g_acceptsSharing = false;
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_ANY_HARDWARE, &n, &flags), TESSERA_SUCCESS);
    CHECK((flags & TESSERA_RECREATE_ADAPTER_CHANGED) && !(flags & TESSERA_RECREATE_SHARE_PRESERVED) &&
          !(flags & TESSERA_RECREATE_SOFTWARE));
    info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(n, &info), TESSERA_SUCCESS);
    CHECK(std::strcmp(info.adapter, "fake:B") == 0);
    EXPECT(tesseraDestroyContext(n), TESSERA_SUCCESS);
    // ... and where sharing is possible, the group is preserved too.
    g_acceptsSharing = true;
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_ANY_HARDWARE, &n, &flags), TESSERA_SUCCESS);
    CHECK((flags & TESSERA_RECREATE_ADAPTER_CHANGED) && (flags & TESSERA_RECREATE_SHARE_PRESERVED));
    EXPECT(tesseraDestroyContext(n), TESSERA_SUCCESS);

    // No GPU left at all: ANY_HARDWARE fails, ALLOW_SOFTWARE reports that it fell back to the CPU.
    g_gpuBPresent = false;
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_ANY_HARDWARE, &n, &flags),
           TESSERA_ERROR_NO_MATCHING_CONFIG);
    CHECK(n == TESSERA_NULL_HANDLE);
    EXPECT(tesseraRecreateContextWithPolicy(a, TESSERA_RECREATE_ALLOW_SOFTWARE, &n, &flags), TESSERA_SUCCESS);
    CHECK((flags & TESSERA_RECREATE_SOFTWARE) && (flags & TESSERA_RECREATE_ADAPTER_CHANGED) &&
          !(flags & TESSERA_RECREATE_SHARE_PRESERVED));
    info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(n, &info), TESSERA_SUCCESS);
    CHECK(std::strcmp(info.adapter, "fake:cpu") == 0 && (info.adapterClass & TESSERA_ADAPTER_SOFTWARE));
    EXPECT(tesseraDestroyContext(n), TESSERA_SUCCESS);

    // The software result is refused where the caller wants hardware, even when the default backend itself
    // answered with a CPU device.
    EXPECT(tesseraDestroyContext(a2), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(a), TESSERA_SUCCESS);
    tesseraTerminate();
}

static void testShareGroupAndPreflight() {
    tesseraTerminate();
    tessera::context::Runtime::disableBuiltinBackendsForTesting();
    tesseraInit();
    auto desktop = std::make_shared<FakeBackend>("fake-desktop", TESSERA_API_OPENGL);
    auto es = std::make_shared<FakeBackend>("fake-es", TESSERA_API_OPENGL_ES);
    tessera::context::Runtime::instance().registerBackend(desktop);
    tessera::context::Runtime::instance().registerBackend(es);
    g_acceptsSharing = true;

    TesseraContextConfig gl = tesseraDefaultContextConfig();
    gl.api = TESSERA_API_OPENGL;
    TesseraContextConfig gles = gl;
    gles.api = TESSERA_API_OPENGL_ES;
    TesseraContext a = 0, b = 0, c = 0, e = 0;
    EXPECT(tesseraCreateContext(&gl, &a), TESSERA_SUCCESS);
    TesseraContextConfig withA = gl;
    withA.shareWith = a;
    EXPECT(tesseraCreateContext(&withA, &b), TESSERA_SUCCESS);
    EXPECT(tesseraCreateContext(&gl, &c), TESSERA_SUCCESS);
    EXPECT(tesseraCreateContext(&gles, &e), TESSERA_SUCCESS);

    // Introspection: a and b are one group, c another, ids opaque but equal within a group.
    TesseraShareGroupInfo ga = tesseraDefaultShareGroupInfo(), gb = ga, gc = ga;
    EXPECT(tesseraGetShareGroup(a, &ga), TESSERA_SUCCESS);
    EXPECT(tesseraGetShareGroup(b, &gb), TESSERA_SUCCESS);
    EXPECT(tesseraGetShareGroup(c, &gc), TESSERA_SUCCESS);
    CHECK(ga.groupId == gb.groupId && ga.groupId != gc.groupId);
    CHECK(ga.members == 2 && ga.alive == 2 && gc.members == 1 && gc.alive == 1);
    EXPECT(tesseraGetShareGroup(TESSERA_NULL_HANDLE, &ga), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraGetShareGroup(a, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraShareGroupInfo unsized = tesseraDefaultShareGroupInfo();
    unsized.structSize = 0;
    EXPECT(tesseraGetShareGroup(a, &unsized), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraShareGroupInfo tiny = tesseraDefaultShareGroupInfo(); // an older caller that knows only the first
                                                                 // 8 bytes: nothing past them is written
    unsigned char canary[64];
    std::memset(canary, 0xAB, sizeof canary);
    struct Padded {
        TesseraShareGroupInfo g;
        unsigned char c[64];
    } padded;
    std::memcpy(padded.c, canary, sizeof canary);
    padded.g = tiny;
    padded.g.structSize = 8;
    EXPECT(tesseraGetShareGroup(a, &padded.g), TESSERA_SUCCESS);
    CHECK(std::memcmp(padded.c, canary, sizeof canary) == 0);

    // Preflight: the verdict, before any create.
    int32_t why = -1;
    EXPECT(tesseraCanShare(&gl, a, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_OK);
    EXPECT(tesseraCanShare(&gles, a, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_API_MISMATCH);
    EXPECT(tesseraCanShare(&gl, e, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_API_MISMATCH);
    EXPECT(tesseraCanShare(&gl, TESSERA_NULL_HANDLE, &why), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraCanShare(nullptr, a, &why), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraCanShare(&gl, a, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraContextConfig bad = gl;
    bad.api = 99;
    EXPECT(tesseraCanShare(&bad, a, &why), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraContextConfig named = gl;
    std::snprintf(named.adapter, sizeof named.adapter, "luid:00000000-00000001");
    EXPECT(tesseraCanShare(&named, a, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_DIFFERENT_BACKEND); // a request for a GPU that no registered backend can name

    // The verdict agrees with the create: a "no" is a failed create, a "yes" a successful one.
    for (const TesseraContextConfig* want : {&gl, &gles}) {
        for (TesseraContext parent : {a, e}) {
            int32_t verdict = -1;
            EXPECT(tesseraCanShare(want, parent, &verdict), TESSERA_SUCCESS);
            TesseraContextConfig share = *want;
            share.shareWith = parent;
            TesseraContext made = 0;
            const TesseraResult r = tesseraCreateContext(&share, &made);
            CHECK((verdict == TESSERA_SHARE_OK) == (r == TESSERA_SUCCESS));
            if (made)
                tesseraDestroyContext(made);
        }
    }

    // Leaving the group: the count drops.
    EXPECT(tesseraDestroyContext(b), TESSERA_SUCCESS);
    EXPECT(tesseraGetShareGroup(a, &ga), TESSERA_SUCCESS);
    CHECK(ga.members == 1 && ga.alive == 1);
    for (TesseraContext h : {a, c, e})
        EXPECT(tesseraDestroyContext(h), TESSERA_SUCCESS);
    tesseraTerminate();
}

static void testShareVerdictOnLostAndDisplay() {
    startRobustRuntime();
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext a = makeRobust(cfg);
    TesseraContext b = makeRobust(cfg, a);
    int32_t why = -1;
    EXPECT(tesseraCanShare(&cfg, a, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_OK);
    loseContext(a, TESSERA_RESET_GUILTY);
    EXPECT(tesseraCanShare(&cfg, a, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_PARENT_LOST);
    cfg.shareWith = a;
    TesseraContext none = 0;
    EXPECT(tesseraCreateContext(&cfg, &none), TESSERA_ERROR_CONTEXT_LOST); // what the preflight predicted
    TesseraShareGroupInfo g = tesseraDefaultShareGroupInfo();
    EXPECT(tesseraGetShareGroup(b, &g), TESSERA_SUCCESS);
    CHECK(g.members == 2 && g.alive == 1); // a host can see what survives without its own bookkeeping
    cfg.shareWith = 0;
    EXPECT(tesseraCanShare(&cfg, b, &why), TESSERA_SUCCESS);
    CHECK(why == TESSERA_SHARE_OK);
    EXPECT(tesseraDestroyContext(a), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(b), TESSERA_SUCCESS);
    tesseraTerminate();
}

// ---- version negotiation (ROADMAP 12.2, ADR 0016)
// ------------------------------------------------------------------

static TesseraContextConfig versionRequest(uint32_t api, int major, int minor,
                                           uint32_t profile = TESSERA_PROFILE_ANY, uint32_t flags = 0) {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    c.api = api;
    c.versionMajor = major;
    c.versionMinor = minor;
    c.profile = profile;
    c.flags = flags;
    return c;
}

static std::string ladderText(const std::vector<tessera::context::GlVersion>& v) {
    std::string out;
    for (const auto& r : v)
        out += std::to_string(r.first) + "." + std::to_string(r.second) + " ";
    return out;
}

static void testVersionLadder() {
    using namespace tessera::context;
    const auto gl = TESSERA_API_OPENGL, es = TESSERA_API_OPENGL_ES;
    // A floor is a floor: the newest version first, down to the request.
    CHECK(ladderText(versionLadder(versionRequest(gl, 3, 3, TESSERA_PROFILE_CORE))) ==
          "4.6 4.5 4.4 4.3 4.2 4.1 4.0 3.3 ");
    CHECK(ladderText(versionLadder(versionRequest(gl, 4, 1, TESSERA_PROFILE_CORE))) ==
          "4.6 4.5 4.4 4.3 4.2 4.1 ");
    CHECK(ladderText(versionLadder(versionRequest(gl, 4, 6, TESSERA_PROFILE_CORE))) == "4.6 ");
    CHECK(
        ladderText(versionLadder(versionRequest(gl, 3, 2, TESSERA_PROFILE_COMPATIBILITY))).rfind("4.6 ", 0) ==
        0);
    // A floor below the profiles' own start (3.2) is asked for as the last rung, after everything newer.
    CHECK(ladderText(versionLadder(versionRequest(gl, 2, 1, TESSERA_PROFILE_COMPATIBILITY))) ==
          "4.6 4.5 4.4 4.3 4.2 4.1 4.0 3.3 3.2 2.1 ");
    // EXACT_VERSION: only the request.
    CHECK(ladderText(versionLadder(
              versionRequest(gl, 3, 3, TESSERA_PROFILE_CORE, TESSERA_FLAG_EXACT_VERSION))) == "3.3 ");
    // No version: a profile walks the whole ladder, no profile leaves it to the driver.
    CHECK(versionLadder(versionRequest(gl, 0, 0, TESSERA_PROFILE_CORE)).size() == 9);
    CHECK(ladderText(versionLadder(versionRequest(gl, 0, 0))) == "0.0 ");
    // OpenGL ES: unspecified walks 3.2 3.1 3.0 2.0; a floor cuts it; exact is exact; unspecified + exact
    // keeps the old 2.0.
    CHECK(ladderText(versionLadder(versionRequest(es, 0, 0))) == "3.2 3.1 3.0 2.0 ");
    CHECK(ladderText(versionLadder(versionRequest(es, 2, 0))) == "3.2 3.1 3.0 2.0 ");
    CHECK(ladderText(versionLadder(versionRequest(es, 3, 0))) == "3.2 3.1 3.0 ");
    CHECK(ladderText(versionLadder(versionRequest(es, 3, 2))) == "3.2 ");
    CHECK(ladderText(versionLadder(
              versionRequest(es, 3, 0, TESSERA_PROFILE_ANY, TESSERA_FLAG_EXACT_VERSION))) == "3.0 ");
    CHECK(ladderText(versionLadder(
              versionRequest(es, 0, 0, TESSERA_PROFILE_ANY, TESSERA_FLAG_EXACT_VERSION))) == "2.0 ");
    CHECK(ladderText(versionLadder(versionRequest(es, 1, 1))) ==
          "3.2 3.1 3.0 2.0 1.1 "); // an unknown floor is still asked for
}

static void testVersionMemory() {
    using namespace tessera::context;
    VersionMemory& memory = VersionMemory::instance();
    memory.clear();
    const TesseraContextConfig c = versionRequest(TESSERA_API_OPENGL, 3, 3, TESSERA_PROFILE_CORE);
    const std::vector<GlVersion> ladder = versionLadder(c); // 4.6 .. 3.3
    const std::string key = versionMemoryKey("fake", 7, c);

    // A driver whose newest core context is 4.2: the first create fails up the ladder, the second makes ONE
    // call.
    int calls = 0;
    auto driver = [&](int maxMajor, int maxMinor) {
        return [&calls, maxMajor, maxMinor](const GlVersion& v) {
            ++calls;
            return v.first < maxMajor || (v.first == maxMajor && v.second <= maxMinor);
        };
    };
    GlVersion got{};
    CHECK(negotiateVersion(key, ladder, driver(4, 2), &got) && got == GlVersion(4, 2));
    CHECK(calls == 5); // 4.6, 4.5, 4.4, 4.3 fail, 4.2 works
    calls = 0;
    CHECK(negotiateVersion(key, ladder, driver(4, 2), &got) && got == GlVersion(4, 2));
    CHECK(calls == 1); // the second identical request: no failing driver call

    // Never trusted: the driver changed (a different GPU behind the same name); the remembered 4.2 now fails
    // and the full ladder runs again, finding 3.3.
    calls = 0;
    CHECK(negotiateVersion(key, ladder, driver(3, 3), &got) && got == GlVersion(3, 3));
    CHECK(calls == 8); // 4.2 (remembered) fails, then 4.6 4.5 4.4 4.3 4.1 4.0 fail and 3.3 works (4.2 is not
                       // asked twice)
    // ... and it remembers the new answer.
    calls = 0;
    CHECK(negotiateVersion(key, ladder, driver(3, 3), &got) && got == GlVersion(3, 3));
    CHECK(calls == 1);

    // Every rung fails: false, nothing remembered for it.
    memory.clear();
    CHECK(!negotiateVersion(key, ladder, [](const GlVersion&) { return false; }));
    CHECK(memory.size() == 0);

    // A single-rung ladder (exact) has nothing to remember.
    const TesseraContextConfig exact =
        versionRequest(TESSERA_API_OPENGL, 3, 3, TESSERA_PROFILE_CORE, TESSERA_FLAG_EXACT_VERSION);
    CHECK(negotiateVersion(versionMemoryKey("fake", 7, exact), versionLadder(exact),
                           [](const GlVersion&) { return true; }));
    CHECK(memory.size() == 0);

    // Keys: another display/adapter, API, profile, floor, context flag or adapter request is another entry;
    // flags that do not change the context (sRGB, double buffering) are not.
    const std::string base = versionMemoryKey("fake", 7, c);
    CHECK(base == versionMemoryKey("fake", 7, c));
    CHECK(base != versionMemoryKey("other", 7, c));
    CHECK(base != versionMemoryKey("fake", 8, c));
    CHECK(base !=
          versionMemoryKey("fake", 7, versionRequest(TESSERA_API_OPENGL, 4, 0, TESSERA_PROFILE_CORE)));
    CHECK(base != versionMemoryKey("fake", 7,
                                   versionRequest(TESSERA_API_OPENGL, 3, 3, TESSERA_PROFILE_COMPATIBILITY)));
    CHECK(base !=
          versionMemoryKey(
              "fake", 7, versionRequest(TESSERA_API_OPENGL, 3, 3, TESSERA_PROFILE_CORE, TESSERA_FLAG_DEBUG)));
    TesseraContextConfig gpu = c;
    gpu.gpuPreference = TESSERA_GPU_HIGH_PERFORMANCE;
    CHECK(base != versionMemoryKey("fake", 7, gpu));
    CHECK(base == versionMemoryKey("fake", 7,
                                   versionRequest(TESSERA_API_OPENGL, 3, 3, TESSERA_PROFILE_CORE,
                                                  TESSERA_FLAG_SRGB | TESSERA_FLAG_DOUBLE_BUFFER)));
    memory.clear();
}

// The one table of what a driver's refusal means: a row per code.
static void testCreateErrorTable() {
    using namespace tessera::context;
    // WGL (the high bits drivers add are masked off)
    CHECK(classifyWglCreateError(0x2095) == TESSERA_ERROR_NO_MATCHING_CONFIG); // ERROR_INVALID_VERSION_ARB
    CHECK(classifyWglCreateError(0xC0072096) ==
          TESSERA_ERROR_NO_MATCHING_CONFIG); // ERROR_INVALID_PROFILE_ARB with high bits
    CHECK(classifyWglCreateError(0x000D) == TESSERA_ERROR_NO_MATCHING_CONFIG); // ERROR_INVALID_DATA (NVIDIA)
    CHECK(classifyWglCreateError(0x0057) == TESSERA_ERROR_NO_MATCHING_CONFIG); // ERROR_INVALID_PARAMETER
    CHECK(classifyWglCreateError(0x0008) == TESSERA_ERROR_OUT_OF_MEMORY);      // ERROR_NOT_ENOUGH_MEMORY
    CHECK(classifyWglCreateError(0x000E) == TESSERA_ERROR_OUT_OF_MEMORY);      // ERROR_OUTOFMEMORY
    CHECK(classifyWglCreateError(0) == TESSERA_ERROR_PLATFORM);
    CHECK(classifyWglCreateError(0x0005) ==
          TESSERA_ERROR_PLATFORM); // ERROR_ACCESS_DENIED: not about the request
    // GLX (X errors)
    CHECK(classifyGlxCreateError(11) == TESSERA_ERROR_OUT_OF_MEMORY);     // BadAlloc
    CHECK(classifyGlxCreateError(8) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BadMatch
    CHECK(classifyGlxCreateError(2) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BadValue
    CHECK(classifyGlxCreateError(0) == TESSERA_ERROR_NO_MATCHING_CONFIG); // no X error but no context either
    // EGL
    CHECK(classifyEglCreateError(0x3003) == TESSERA_ERROR_OUT_OF_MEMORY);      // BAD_ALLOC
    CHECK(classifyEglCreateError(0x3009) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BAD_MATCH
    CHECK(classifyEglCreateError(0x3004) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BAD_ATTRIBUTE
    CHECK(classifyEglCreateError(0x3005) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BAD_CONFIG
    CHECK(classifyEglCreateError(0x300C) == TESSERA_ERROR_NO_MATCHING_CONFIG); // BAD_PARAMETER
    CHECK(classifyEglCreateError(0x3001) == TESSERA_ERROR_PLATFORM);           // NOT_INITIALIZED
    CHECK(classifyEglCreateError(0x3008) == TESSERA_ERROR_PLATFORM);           // BAD_DISPLAY
    CHECK(classifyEglCreateError(0x300E) == TESSERA_ERROR_PLATFORM);           // CONTEXT_LOST
    // CGL
    CHECK(classifyCglCreateError(10016) == TESSERA_ERROR_OUT_OF_MEMORY);      // kCGLBadAlloc
    CHECK(classifyCglCreateError(10009) == TESSERA_ERROR_NO_MATCHING_CONFIG); // kCGLBadMatch
    CHECK(classifyCglCreateError(10002) == TESSERA_ERROR_NO_MATCHING_CONFIG); // kCGLBadPixelFormat
    CHECK(classifyCglCreateError(10004) == TESSERA_ERROR_PLATFORM);           // kCGLBadContext
}

// The software backend's promise is checked on the renderer string, because Mesa's "software device"
// extension also covers GPU drivers (WSL's D3D12 driver reports it).
static void testCpuRendererNames() {
    using tessera::context::isCpuRenderer;
    CHECK(isCpuRenderer("llvmpipe (LLVM 15.0.7, 256 bits)"));
    CHECK(isCpuRenderer("softpipe"));
    CHECK(isCpuRenderer("Software Rasterizer"));
    CHECK(isCpuRenderer("ANGLE (Microsoft, Microsoft Basic Render Driver (0x0000008C) Direct3D11 vs_5_0 "
                        "ps_5_0, D3D11-10.0.26100.9711)"));
    CHECK(isCpuRenderer(
        "ANGLE (Google, Vulkan 1.3.0 (SwiftShader Device (Subzero) (0x0000C0DE)), SwiftShader driver)"));
    CHECK(isCpuRenderer("GDI Generic"));
    CHECK(isCpuRenderer("Apple Software Renderer"));
    CHECK(!isCpuRenderer("D3D12 (NVIDIA GeForce RTX 3060 Laptop GPU)"));
    CHECK(!isCpuRenderer("NVIDIA GeForce RTX 3060 Laptop GPU/PCIe/SSE2"));
    CHECK(!isCpuRenderer("ANGLE (NVIDIA, NVIDIA GeForce RTX 3060 Laptop GPU (0x00002560) Direct3D11 vs_5_0 "
                         "ps_5_0, D3D11-31.0.15.4630)"));
    CHECK(!isCpuRenderer(
        "AMD Radeon RX 7800 XT (radeonsi, navi32, LLVM 15.0.7, DRM 3.54, 6.1.0)")); // LLVM compiles shaders,
                                                                                    // it is not llvmpipe
    CHECK(!isCpuRenderer(""));
}

// Several threads lose contexts while another keeps replacing the callback: every loss is reported exactly
// once, to one of the two callbacks, and nothing races (this runs under TSan in CI).
static std::atomic<int> g_lostToA{0}, g_lostToB{0};
static void TESSERA_CALL lostA(TesseraContext, int32_t, void*) {
    ++g_lostToA;
}
static void TESSERA_CALL lostB(TesseraContext, int32_t, void*) {
    ++g_lostToB;
}

static void testContextLostCallbackThreads() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    constexpr int kThreads = 4, kPerThread = 150;
    g_lostToA = g_lostToB = 0;
    g_resetToReport =
        TESSERA_RESET_GUILTY; // every poll reports a reset: each context is lost by its first poll
    tesseraSetContextLostCallback(lostA, nullptr);
    std::atomic<int> done{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&] {
            for (int i = 0; i < kPerThread; ++i) {
                TesseraContext ctx = 0;
                if (tesseraCreateContext(&cfg, &ctx) != TESSERA_SUCCESS)
                    continue;
                int32_t status = 0;
                if (tesseraMakeCurrent(ctx) == TESSERA_SUCCESS) {
                    tesseraGetResetStatus(ctx, &status);
                    tesseraGetResetStatus(ctx, &status); // already lost: no second event
                    tesseraMakeCurrent(TESSERA_NULL_HANDLE);
                }
                tesseraDestroyContext(ctx);
            }
            ++done;
        });
    }
    bool useA = false;
    while (done.load() < kThreads) {
        tesseraSetContextLostCallback(useA ? lostA : lostB, nullptr);
        useA = !useA;
        std::this_thread::yield();
    }
    for (std::thread& w : workers)
        w.join();
    g_resetToReport = TESSERA_RESET_NONE;
    tesseraSetContextLostCallback(nullptr, nullptr);
    CHECK(g_lostToA.load() + g_lostToB.load() == kThreads * kPerThread);
    CHECK(g_liveRobust == 0);
}

// ---- swap control reporting: the pure decision logic, then the core's handling of a backend's answer

static void testSwapControlLogic() {
    using namespace tessera::context;
    GlxSwapInputs in;
    CHECK(chooseGlxSwapApi(in) == GlxSwapApi::None);
    CHECK(glxSwapCaps(in, true) == 0);

    // An advertised extension whose entry point did not resolve is not usable.
    in.hasExt = true;
    CHECK(chooseGlxSwapApi(in) == GlxSwapApi::None);
    in.extFn = true;
    CHECK(chooseGlxSwapApi(in) == GlxSwapApi::Ext);
    CHECK(glxSwapCaps(in, true) == TESSERA_SWAP_CAP_CONTROL); // no read-back entry point, no tear
    CHECK(glxSwapCaps(in, false) == 0);                       // pbuffer / no drawable: nothing to swap
    in.queryDrawableFn = true;
    CHECK(glxSwapCaps(in, true) == (TESSERA_SWAP_CAP_CONTROL | TESSERA_SWAP_CAP_READBACK));
    in.hasTear = true;
    CHECK(glxSwapCaps(in, true) ==
          (TESSERA_SWAP_CAP_CONTROL | TESSERA_SWAP_CAP_READBACK | TESSERA_SWAP_CAP_ADAPTIVE));

    // Preference order EXT > MESA > SGI; adaptive and drawable read-back only belong to EXT.
    GlxSwapInputs mesa;
    mesa.hasMesa = mesa.mesaFn = mesa.hasSgi = mesa.sgiFn = true;
    mesa.hasTear = true; // advertised, but it extends EXT only
    CHECK(chooseGlxSwapApi(mesa) == GlxSwapApi::Mesa);
    CHECK(glxSwapCaps(mesa, true) == TESSERA_SWAP_CAP_CONTROL);
    mesa.getMesaFn = true;
    CHECK(glxSwapCaps(mesa, true) == (TESSERA_SWAP_CAP_CONTROL | TESSERA_SWAP_CAP_READBACK));
    GlxSwapInputs sgi;
    sgi.hasSgi = sgi.sgiFn = true;
    sgi.queryDrawableFn = sgi.getMesaFn = true; // irrelevant to SGI
    CHECK(chooseGlxSwapApi(sgi) == GlxSwapApi::Sgi);
    CHECK(glxSwapCaps(sgi, true) == TESSERA_SWAP_CAP_CONTROL);
    GlxSwapInputs all = in;
    all.hasMesa = all.mesaFn = all.hasSgi = all.sgiFn = true;
    CHECK(chooseGlxSwapApi(all) == GlxSwapApi::Ext);

    // EXT reports a magnitude and flags the tearing mode separately.
    CHECK(glxAppliedInterval(1, false) == 1);
    CHECK(glxAppliedInterval(1, true) == -1);
    CHECK(glxAppliedInterval(0, true) == 0); // vsync off is never "adaptive"

    WglSwapInputs w;
    CHECK(wglSwapCaps(w, true) == 0);
    w.hasExt = true;
    CHECK(wglSwapCaps(w, true) == 0); // extension without the entry point
    w.setFn = true;
    CHECK(wglSwapCaps(w, true) == TESSERA_SWAP_CAP_CONTROL);
    CHECK(wglSwapCaps(w, false) == 0);
    w.getFn = true;
    w.hasTear = true;
    CHECK(wglSwapCaps(w, true) ==
          (TESSERA_SWAP_CAP_CONTROL | TESSERA_SWAP_CAP_READBACK | TESSERA_SWAP_CAP_ADAPTIVE));
}

static void testSwapControlApi() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    TesseraContext ctx = makeRobust(cfg);
    TesseraSwapControl sc = tesseraDefaultSwapControl();

    // Argument and thread rules mirror tesseraSetSwapInterval.
    EXPECT(tesseraGetSwapControl(ctx, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraSwapControl unsized = {};
    EXPECT(tesseraGetSwapControl(ctx, &unsized), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_ERROR_WRONG_THREAD); // not current anywhere
    EXPECT(tesseraGetSwapControl(0xBAD, &sc), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);

    // A backend with no swap control (the default) reports nothing, successfully.
    g_swapCaps = 0;
    g_swapApplied = 7; // a backend that forgets to clear it must not leak a value without READBACK
    sc = tesseraDefaultSwapControl();
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_SUCCESS);
    CHECK(sc.caps == 0 && sc.requested == TESSERA_SWAP_UNKNOWN && sc.applied == TESSERA_SWAP_UNKNOWN);
    CHECK(sc.maxInterval == 0);

    // `requested` follows successful calls only.
    EXPECT(tesseraSetSwapInterval(ctx, 1), TESSERA_SUCCESS);
    g_swapCaps = TESSERA_SWAP_CAP_CONTROL | TESSERA_SWAP_CAP_READBACK | TESSERA_SWAP_CAP_ADAPTIVE;
    g_swapApplied = 1;
    g_swapMax = 4;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_SUCCESS);
    CHECK(sc.caps == g_swapCaps.load());
    CHECK(sc.requested == 1 && sc.applied == 1 && sc.maxInterval == 4);
    EXPECT(tesseraSetSwapInterval(ctx, -1), TESSERA_SUCCESS);
    g_swapApplied = -1;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_SUCCESS);
    CHECK(sc.requested == -1 && sc.applied == -1);

    // A driver that clamps: the request and what is in effect differ, and both are visible.
    EXPECT(tesseraSetSwapInterval(ctx, 8), TESSERA_SUCCESS);
    g_swapApplied = 4;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_SUCCESS);
    CHECK(sc.requested == 8 && sc.applied == 4);

    // An older (smaller) caller struct gets only what fits, and its own structSize back.
    TesseraSwapControl small = tesseraDefaultSwapControl();
    small.structSize = 3 * sizeof(uint32_t);
    small.applied = 12345; // beyond the caller's size: must stay untouched
    EXPECT(tesseraGetSwapControl(ctx, &small), TESSERA_SUCCESS);
    CHECK(small.structSize == 3 * sizeof(uint32_t) && small.caps == g_swapCaps.load());
    CHECK(small.applied == 12345);

    // Without READBACK the applied value is hidden by the core even if the backend wrote one.
    g_swapCaps = TESSERA_SWAP_CAP_CONTROL;
    g_swapApplied = 2;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_SUCCESS);
    CHECK(sc.applied == TESSERA_SWAP_UNKNOWN);

    // A native "context lost" from the backend marks the context lost, like any other call.
    g_swapResult = TESSERA_ERROR_CONTEXT_LOST;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_ERROR_CONTEXT_LOST);
    g_swapResult = TESSERA_SUCCESS;
    EXPECT(tesseraGetSwapControl(ctx, &sc), TESSERA_ERROR_CONTEXT_LOST); // stays lost
    int32_t lost = 0;
    EXPECT(tesseraIsContextLost(ctx, &lost, nullptr), TESSERA_SUCCESS);
    CHECK(lost == 1);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    g_swapCaps = 0;
    g_swapApplied = TESSERA_SWAP_UNKNOWN;
    g_swapMax = 0;
    CHECK(g_liveRobust == 0);
}

// ---- context-lost callback and tesseraIsContextLost

struct LostEvent {
    TesseraContext context;
    int32_t status;
    std::thread::id thread;
};
static std::mutex g_lostMutex;
static std::vector<LostEvent> g_lostEvents;
static TesseraContext g_recreated = TESSERA_NULL_HANDLE; // set by the "auto-recreate" callback below
static bool g_recreateInCallback = false;

static void TESSERA_CALL onLost(TesseraContext context, int32_t status, void* userData) {
    CHECK(userData == &g_lostEvents);
    {
        std::lock_guard<std::mutex> lock(g_lostMutex);
        g_lostEvents.push_back({context, status, std::this_thread::get_id()});
    }
    if (g_recreateInCallback) { // the callback may use the API: this is the "opt-in recreate" pattern
        uint32_t flags = 0;
        CHECK(tesseraRecreateContext(context, &g_recreated, &flags) == TESSERA_SUCCESS);
        int32_t lost = 0;
        CHECK(tesseraIsContextLost(context, &lost, nullptr) == TESSERA_SUCCESS && lost == 1);
    }
}

static void testContextLostCallback() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    int32_t lost = 99, status = 99;

    // Queries on a healthy / dead / bad-argument handle.
    TesseraContext healthy = makeRobust(cfg);
    EXPECT(tesseraIsContextLost(healthy, &lost, &status), TESSERA_SUCCESS);
    CHECK(lost == 0 && status == TESSERA_RESET_NONE);
    EXPECT(tesseraIsContextLost(healthy, &lost, nullptr), TESSERA_SUCCESS); // outStatus is optional
    EXPECT(tesseraIsContextLost(healthy, nullptr, &status), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraIsContextLost(0xBAD, &lost, &status), TESSERA_ERROR_INVALID_HANDLE);
    CHECK(lost == 0);

    // No callback registered: losing a context is silent, and the query still reports it.
    TesseraContext quiet = makeRobust(cfg);
    loseContext(quiet, TESSERA_RESET_GUILTY);
    EXPECT(tesseraIsContextLost(quiet, &lost, &status), TESSERA_SUCCESS);
    CHECK(lost == 1 && status == TESSERA_RESET_GUILTY);
    EXPECT(tesseraDestroyContext(quiet), TESSERA_SUCCESS);

    tesseraSetContextLostCallback(onLost, &g_lostEvents);
    g_lostEvents.clear();

    // Detected by polling: once, with the status, on the polling thread, and the context is already marked.
    TesseraContext polled = makeRobust(cfg);
    loseContext(polled, TESSERA_RESET_INNOCENT);
    EXPECT(tesseraGetResetStatus(polled, &status), TESSERA_ERROR_WRONG_THREAD); // not current: no new event
    CHECK(g_lostEvents.size() == 1);
    CHECK(g_lostEvents[0].context == polled && g_lostEvents[0].status == TESSERA_RESET_INNOCENT);
    CHECK(g_lostEvents[0].thread == std::this_thread::get_id());
    EXPECT(tesseraMakeCurrent(polled), TESSERA_ERROR_CONTEXT_LOST); // later calls do not fire it again
    EXPECT(tesseraSwapBuffers(polled), TESSERA_ERROR_CONTEXT_LOST);
    CHECK(g_lostEvents.size() == 1);

    // Detected natively at make-current: reported as UNKNOWN.
    TesseraContext native = makeRobust(cfg);
    g_bindReportsLost = true;
    EXPECT(tesseraMakeCurrent(native), TESSERA_ERROR_CONTEXT_LOST);
    g_bindReportsLost = false;
    CHECK(g_lostEvents.size() == 2);
    CHECK(g_lostEvents[1].context == native && g_lostEvents[1].status == TESSERA_RESET_UNKNOWN);

    // A context that is never lost never fires, and a healthy poll does not either.
    EXPECT(tesseraMakeCurrent(healthy), TESSERA_SUCCESS);
    g_resetToReport = TESSERA_RESET_NONE;
    EXPECT(tesseraGetResetStatus(healthy, &status), TESSERA_SUCCESS);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    CHECK(g_lostEvents.size() == 2);

    // The callback may recreate: the whole "re-create on loss" helper fits in a few lines.
    g_recreateInCallback = true;
    TesseraContext victim = makeRobust(cfg);
    loseContext(victim, TESSERA_RESET_GUILTY);
    g_recreateInCallback = false;
    CHECK(g_lostEvents.size() == 3 && g_lostEvents[2].context == victim);
    CHECK(g_recreated != TESSERA_NULL_HANDLE);
    EXPECT(tesseraMakeCurrent(g_recreated), TESSERA_SUCCESS);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(g_recreated), TESSERA_SUCCESS);
    g_recreated = TESSERA_NULL_HANDLE;

    // Disabled again: silent.
    tesseraSetContextLostCallback(nullptr, nullptr);
    g_lostEvents.clear();
    TesseraContext after = makeRobust(cfg);
    loseContext(after, TESSERA_RESET_GUILTY);
    CHECK(g_lostEvents.empty());

    for (TesseraContext c : {healthy, polled, native, victim, after})
        EXPECT(tesseraDestroyContext(c), TESSERA_SUCCESS);
    CHECK(g_liveRobust == 0);
}

static void testRecreateAndShareGroups() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    cfg.versionMajor = 3;
    cfg.samples = 4;
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;

    TesseraContext a = makeRobust(cfg);
    TesseraContext b = makeRobust(cfg, a);
    TesseraContext c = makeRobust(cfg, a);
    uint32_t flags = 99;
    TesseraContext n1 = 0;

    // The old share group has survivors: the new context joins it, with the same request as the lost one.
    loseContext(a, TESSERA_RESET_GUILTY);
    EXPECT(tesseraRecreateContext(a, &n1, &flags), TESSERA_SUCCESS);
    CHECK(flags & TESSERA_RECREATE_SHARE_PRESERVED);
    TesseraContextInfo info = tesseraDefaultContextInfo();
    EXPECT(tesseraGetContextInfo(n1, &info), TESSERA_SUCCESS);
    CHECK(info.versionMajor == 3 && info.samples == 4);
    EXPECT(tesseraMakeCurrent(n1), TESSERA_SUCCESS);
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);

    // Sharing with a lost context is refused: the caller must pick a survivor.
    TesseraContextConfig sharing = cfg;
    sharing.shareWith = a;
    TesseraContext refused = 0;
    EXPECT(tesseraCreateContext(&sharing, &refused), TESSERA_ERROR_CONTEXT_LOST);
    CHECK(refused == TESSERA_NULL_HANDLE);

    // Lose one more; the group still has c and n1.
    loseContext(b, TESSERA_RESET_INNOCENT);
    TesseraContext n2 = 0;
    EXPECT(tesseraRecreateContext(b, &n2, &flags), TESSERA_SUCCESS);
    CHECK(flags & TESSERA_RECREATE_SHARE_PRESERVED);

    // Every member lost: nothing to join, so the new context starts a fresh group and says so.
    loseContext(c, TESSERA_RESET_UNKNOWN);
    loseContext(n1, TESSERA_RESET_UNKNOWN);
    loseContext(n2, TESSERA_RESET_UNKNOWN);
    TesseraContext n3 = 0;
    flags = 99;
    EXPECT(tesseraRecreateContext(a, &n3, &flags), TESSERA_SUCCESS);
    CHECK(flags == 0);
    EXPECT(tesseraMakeCurrent(n3), TESSERA_SUCCESS); // and it is healthy
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);

    // Destroying members shrinks the group; a context that never shared has no group to preserve.
    EXPECT(tesseraDestroyContext(a), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(b), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(c), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(n1), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(n2), TESSERA_SUCCESS);
    TesseraContext alone = makeRobust(cfg);
    loseContext(alone, TESSERA_RESET_GUILTY);
    TesseraContext n4 = 0;
    flags = 99;
    EXPECT(tesseraRecreateContext(alone, &n4, &flags), TESSERA_SUCCESS);
    CHECK(flags == 0);
    EXPECT(tesseraDestroyContext(alone), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(n3), TESSERA_SUCCESS);
    EXPECT(tesseraDestroyContext(n4), TESSERA_SUCCESS);

    TesseraContext none = 0;
    EXPECT(tesseraRecreateContext(0xBAD, &none, &flags), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraRecreateContext(a, nullptr, &flags),
           TESSERA_ERROR_INVALID_ARGUMENT); // `a` is destroyed: still no crash
    CHECK(g_liveRobust == 0);
}

static void testDeferredDestruction() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;

    // Destroyed by one thread while another holds it: the handle dies at once, the teardown happens ON the
    // owner.
    TesseraContext ctx = makeRobust(cfg);
    std::atomic<bool> held{false}, destroyed{false};
    std::thread::id ownerId;
    std::thread owner([&] {
        ownerId = std::this_thread::get_id();
        EXPECT(tesseraMakeCurrent(ctx), TESSERA_SUCCESS);
        held = true;
        while (!destroyed.load())
            std::this_thread::yield();
        CHECK(g_liveRobust == 1); // still alive: only this thread may release it
        CHECK(tessera::context::Runtime::instance().pendingDestructions() == 1);
        EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE),
               TESSERA_SUCCESS); // the owner lets go: teardown happens here
        CHECK(g_liveRobust == 0);
    });
    while (!held.load())
        std::this_thread::yield();
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    EXPECT(tesseraMakeCurrent(ctx), TESSERA_ERROR_INVALID_HANDLE);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_ERROR_INVALID_HANDLE);
    destroyed = true;
    owner.join();
    CHECK(g_liveRobust == 0 && tessera::context::Runtime::instance().pendingDestructions() == 0);
    {
        std::lock_guard<std::mutex> lock(g_destroyMutex);
        CHECK(g_lastDestroyThread == ownerId);
    }

    // The owner exits without releasing: its exit hook performs the teardown, on its own thread.
    TesseraContext leaving = makeRobust(cfg);
    held = false;
    destroyed = false;
    std::thread::id leaverId;
    std::thread leaver([&] {
        leaverId = std::this_thread::get_id();
        EXPECT(tesseraMakeCurrent(leaving), TESSERA_SUCCESS);
        held = true;
        while (!destroyed.load())
            std::this_thread::yield();
    });
    while (!held.load())
        std::this_thread::yield();
    EXPECT(tesseraDestroyContext(leaving), TESSERA_SUCCESS);
    CHECK(g_liveRobust == 1);
    destroyed = true;
    leaver.join();
    CHECK(g_liveRobust == 0 && tessera::context::Runtime::instance().pendingDestructions() == 0);
    {
        std::lock_guard<std::mutex> lock(g_destroyMutex);
        CHECK(g_lastDestroyThread == leaverId);
    }

    // The owner switches to another context: the switch completes the teardown.
    TesseraContext first = makeRobust(cfg), second = makeRobust(cfg);
    held = false;
    destroyed = false;
    std::thread switcher([&] {
        EXPECT(tesseraMakeCurrent(first), TESSERA_SUCCESS);
        held = true;
        while (!destroyed.load())
            std::this_thread::yield();
        EXPECT(tesseraMakeCurrent(second), TESSERA_SUCCESS);
        CHECK(g_liveRobust == 1); // `first` is gone, `second` remains
        EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE), TESSERA_SUCCESS);
    });
    while (!held.load())
        std::this_thread::yield();
    EXPECT(tesseraDestroyContext(first), TESSERA_SUCCESS);
    destroyed = true;
    switcher.join();
    EXPECT(tesseraDestroyContext(second), TESSERA_SUCCESS);
    CHECK(g_liveRobust == 0);

    // tesseraTerminate while a destroyed context is still held elsewhere: nothing leaks, nothing crashes.
    EXPECT(tesseraTerminate(), TESSERA_SUCCESS);
    EXPECT(tesseraInit(), TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
    TesseraContext heldAtTerminate = makeRobust(cfg);
    held = false;
    destroyed = false;
    std::atomic<bool> terminated{false};
    std::thread late([&] {
        EXPECT(tesseraMakeCurrent(heldAtTerminate), TESSERA_SUCCESS);
        held = true;
        while (!terminated.load())
            std::this_thread::yield();
        EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE),
               TESSERA_SUCCESS); // the runtime is gone: harmless no-op
    });
    while (!held.load())
        std::this_thread::yield();
    EXPECT(tesseraDestroyContext(heldAtTerminate), TESSERA_SUCCESS);
    EXPECT(tesseraTerminate(), TESSERA_SUCCESS);
    terminated = true;
    late.join();
    CHECK(g_liveRobust == 0);
    EXPECT(tesseraInit(), TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
}

static void testResourceWarnings() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    g_logs.clear();
    tesseraSetLogCallback(logSink, nullptr);
    std::vector<TesseraContext> all;
    for (int i = 0; i < 300; ++i)
        all.push_back(makeRobust(cfg));
    tesseraSetLogCallback(nullptr, nullptr);
    int warnings = 0;
    for (const auto& l : g_logs)
        if (l.rfind("2:", 0) == 0 && l.find("live contexts") != std::string::npos)
            ++warnings;
    CHECK(warnings == 2); // once at 64 and once at 256, not once per context
    for (TesseraContext ctx : all)
        EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
    CHECK(g_liveRobust == 0);
}

#if defined(__linux__)
// ---- the scoped X error handler must survive another library leaving it installed
// ------------------------------------
static int g_hostHandlerCalls = 0;
static int hostXHandler(tessera::context::x11::Display*, tessera::context::x11::XErrorEvent*) {
    ++g_hostHandlerCalls;
    return 0;
}

static void testXErrorScopeStaleInstall() {
    const tessera::context::x11::LinuxApi* api = tessera::context::x11::linuxApi();
    if (!api) {
        std::puts("  (libX11/libGL not available, skipped)");
        return;
    }
    using tessera::context::x11::XErrorHandler;
    const XErrorHandler original =
        api->xlib.XSetErrorHandler(&hostXHandler); // the "host application" installs its handler
    {
        tessera::context::x11::XErrorScope scope(*api, nullptr);
        // While we are active, another library pushes its own handler: it receives OUR handler as the one to
        // restore later.
        XErrorHandler ours = api->xlib.XSetErrorHandler(&hostXHandler);
        (void)api->xlib.XSetErrorHandler(ours);
        (void)ours;
    }
    // After the scope ended the host handler is back. Now the other library "pops" late and reinstalls what
    // it was given.
    XErrorHandler installed = api->xlib.XSetErrorHandler(&hostXHandler);
    CHECK(installed == &hostXHandler);
    // Emulate the leak: install our own handler again via a scope's constructor path, then abandon it without
    // restoring.
    XErrorHandler leaked = nullptr;
    {
        tessera::context::x11::XErrorScope scope(*api, nullptr);
        leaked = api->xlib.XSetErrorHandler(&hostXHandler); // = scopedHandler while the scope is active
        (void)api->xlib.XSetErrorHandler(leaked);
    }
    CHECK(leaked != nullptr && leaked != &hostXHandler);
    api->xlib.XSetErrorHandler(
        leaked); // the late restore: scopedHandler is now installed with no scope active

    {
        tessera::context::x11::XErrorScope scope(
            *api, nullptr); // used to record scopedHandler as "previous" and recurse forever
        XErrorHandler current = api->xlib.XSetErrorHandler(&hostXHandler);
        CHECK(current == leaked);
        (void)api->xlib.XSetErrorHandler(current);
        tessera::context::x11::XErrorEvent ev = {};
        g_hostHandlerCalls = 0;
        current(reinterpret_cast<tessera::context::x11::Display*>(0x1234),
                &ev);                   // an error on somebody else's display
        CHECK(g_hostHandlerCalls == 1); // forwarded to the real host handler exactly once, no recursion
    }
    // And the stale install is cleaned up: the host handler, not ours, is what the scope restored.
    XErrorHandler after = api->xlib.XSetErrorHandler(original);
    CHECK(after == &hostXHandler);
}
#endif

static void testPoolAndNativeApi() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    CHECK(tesseraPooledContextCount() == 0);

    // Pre-warmed contexts are real, counted, and handed out only for an identical request.
    EXPECT(tesseraPrewarmContexts(&cfg, 4), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == 4);
    CHECK(g_liveRobust == 4);
    TesseraContext a = 0;
    EXPECT(tesseraCreateContext(&cfg, &a), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == 3 && g_liveRobust == 4); // taken, not created
    TesseraContextConfig other = cfg;
    other.depthBits = 16;
    TesseraContext b = 0;
    EXPECT(tesseraCreateContext(&other, &b), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == 3 && g_liveRobust == 5);
    TesseraContextConfig sharing = cfg;
    sharing.shareWith = a;
    TesseraContext c = 0;
    EXPECT(tesseraCreateContext(&sharing, &c), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == 3 && g_liveRobust == 6); // sharing never takes a pooled context

    // Limits and misuse.
    EXPECT(tesseraPrewarmContexts(&cfg, 62),
           TESSERA_ERROR_INVALID_ARGUMENT); // 3 pooled + 62 > 64: refused up front
    CHECK(tesseraPooledContextCount() == 3);
    EXPECT(tesseraPrewarmContexts(&cfg, 61), TESSERA_SUCCESS); // exactly 64 in total
    CHECK(tesseraPooledContextCount() == 64);
    EXPECT(tesseraPrewarmContexts(&cfg, 1), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraPrewarmContexts(&sharing, 1), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraPrewarmContexts(&cfg, -1), TESSERA_ERROR_INVALID_ARGUMENT);

    // Many threads taking at once: each gets its own context, none twice, the count stays exact.
    std::vector<TesseraContext> taken(16, 0);
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < taken.size(); ++i)
        threads.emplace_back([&, i] { EXPECT(tesseraCreateContext(&cfg, &taken[i]), TESSERA_SUCCESS); });
    for (auto& th : threads)
        th.join();
    std::sort(taken.begin(), taken.end());
    CHECK(std::adjacent_find(taken.begin(), taken.end()) == taken.end());
    CHECK(tesseraPooledContextCount() == 64 - 16);

    // A failing request pools nothing and leaves nothing behind.
    TesseraContextConfig impossible = cfg;
    impossible.samples = 99; // fails validation (a backend failure is covered by the real-driver tests)
    const int32_t before = tesseraPooledContextCount();
    EXPECT(tesseraPrewarmContexts(&impossible, 3), TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(tesseraPooledContextCount() == before);

    // Terminate empties the pool and destroys every pooled native context.
    for (TesseraContext h : taken)
        EXPECT(tesseraDestroyContext(h), TESSERA_SUCCESS);
    for (TesseraContext h : {a, b, c})
        EXPECT(tesseraDestroyContext(h), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() > 0);
    EXPECT(tesseraTerminate(), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == 0);
    CHECK(g_liveRobust == 0);
    EXPECT(tesseraInit(), TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());

    // Backends that offer neither native handles nor window attach say so, without side effects.
    TesseraContext ctx = makeRobust(cfg);
    TesseraNativeHandles nh = tesseraDefaultNativeHandles();
    EXPECT(tesseraGetNativeHandles(ctx, &nh), TESSERA_ERROR_UNSUPPORTED);
    TesseraContext none = 0;
    EXPECT(tesseraCreateContextForWindow(&cfg, 0x1234, 0, &none), TESSERA_ERROR_UNSUPPORTED);
    CHECK(none == TESSERA_NULL_HANDLE && g_liveRobust == 1);
    EXPECT(tesseraCreateContextForWindow(&cfg, 0, 0, &none), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraCreateContextForWindow(&cfg, 0x1234, 0x80, &none), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraDestroyContext(ctx), TESSERA_SUCCESS);
}

static void testProbe() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    const std::size_t liveBefore = tessera::context::Runtime::instance().liveContexts();
    const int32_t pooledBefore = tesseraPooledContextCount();

    TesseraProbeReport rep = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&cfg, &rep), TESSERA_SUCCESS);
    CHECK(rep.result == TESSERA_SUCCESS && std::strcmp(rep.backend, "robust-fake") == 0 &&
          rep.message[0] == '\0');
    CHECK(g_liveRobust == 0);                                                  // created and destroyed again
    CHECK(tessera::context::Runtime::instance().liveContexts() == liveBefore); // no handle was registered
    CHECK(tesseraPooledContextCount() == pooledBefore);

    // A probe never takes a pooled context (it must test the driver, not a cache).
    EXPECT(tesseraPrewarmContexts(&cfg, 1), TESSERA_SUCCESS);
    EXPECT(tesseraProbe(&cfg, &rep), TESSERA_SUCCESS);
    CHECK(tesseraPooledContextCount() == pooledBefore + 1 && g_liveRobust == 1);

    // Argument errors: report untouched for a bad config/report, filled in for a request-level failure.
    TesseraProbeReport untouched = tesseraDefaultProbeReport();
    untouched.message[0] = 'x';
    TesseraContextConfig bad = cfg;
    bad.samples = 99;
    EXPECT(tesseraProbe(&bad, &untouched), TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(untouched.message[0] == 'x');
    EXPECT(tesseraProbe(nullptr, &rep), TESSERA_ERROR_INVALID_ARGUMENT);
    EXPECT(tesseraProbe(&cfg, nullptr), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraProbeReport unsized;
    std::memset(&unsized, 0, sizeof unsized);
    EXPECT(tesseraProbe(&cfg, &unsized), TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraContextConfig sharing = cfg;
    sharing.shareWith = 1;
    rep = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&sharing, &rep), TESSERA_ERROR_INVALID_ARGUMENT);
    CHECK(rep.result == TESSERA_ERROR_INVALID_ARGUMENT && std::strstr(rep.message, "share") != nullptr);

    // A caller with a smaller report struct gets only what fits.
    unsigned char raw[sizeof(TesseraProbeReport) + 16];
    std::memset(raw, 0xCD, sizeof raw);
    auto* small = reinterpret_cast<TesseraProbeReport*>(raw);
    small->structSize = 8;
    EXPECT(tesseraProbe(&cfg, small), TESSERA_SUCCESS);
    CHECK(small->structSize == 8 && small->result == TESSERA_SUCCESS && raw[8] == 0xCD);

    // Many threads probing at once.
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                TesseraProbeReport r = tesseraDefaultProbeReport();
                EXPECT(tesseraProbe(&cfg, &r), TESSERA_SUCCESS);
            }
        });
    for (auto& th : threads)
        th.join();
    CHECK(g_liveRobust == 1); // only the pooled one remains
    EXPECT(tesseraTerminate(), TESSERA_SUCCESS);
    CHECK(g_liveRobust == 0);
    TesseraProbeReport before = tesseraDefaultProbeReport();
    EXPECT(tesseraProbe(&cfg, &before), TESSERA_ERROR_NOT_INITIALIZED);
    CHECK(before.result == TESSERA_ERROR_NOT_INITIALIZED);
    EXPECT(tesseraInit(), TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
}

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define TESSERA_RSS_TEST_OFF 1
#endif
#endif
#else
#define TESSERA_RSS_TEST_OFF 1
#endif

#ifndef TESSERA_RSS_TEST_OFF
static long residentKb() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line))
        if (line.rfind("VmRSS:", 0) == 0)
            return std::atol(line.c_str() + 6);
    return -1;
}

// Tessera's own bookkeeping (handle table, share groups, zombies, thread tokens, pool) must not grow with the
// number of contexts created and destroyed. A fake backend takes every driver out of the picture: when the
// soak test showed resident memory growing on Linux, this is what showed it was Mesa's Direct3D12 driver (the
// same loop against raw libGL grows the same way) and not us.
static void testNoGrowthWithManyContexts() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    const auto work = [&cfg](int cycles) {
        for (int i = 0; i < cycles; ++i) {
            TesseraContext a = 0, b = 0, c = 0;
            tesseraCreateContext(&cfg, &a);
            TesseraContextConfig sharing = cfg;
            sharing.shareWith = a;
            tesseraCreateContext(&sharing, &b);
            tesseraCreateContext(&cfg, &c);
            tesseraMakeCurrent(a);
            tesseraMakeCurrent(b);
            tesseraMakeCurrent(TESSERA_NULL_HANDLE);
            tesseraDestroyContext(a);
            tesseraDestroyContext(b);
            tesseraDestroyContext(c);
        }
    };
    const auto run = [&work](int cycles) {
        std::vector<std::thread> threads;
        for (int t = 0; t < 3; ++t)
            threads.emplace_back(work, cycles);
        for (auto& t : threads)
            t.join();
    };
    run(5000); // warm-up: allocator arenas, thread-local state
    const long before = residentKb();
    run(30000); // 270,000 contexts
    const long after = residentKb();
    std::printf("  resident memory %ld KB -> %ld KB over 270000 contexts\n", before, after);
    CHECK(after - before < 2048); // a leak of even 8 bytes per context would be ~2 MB; the real figure is ~0
    CHECK(g_liveRobust == 0 && tessera::context::Runtime::instance().liveContexts() == 0 &&
          tessera::context::Runtime::instance().pendingDestructions() == 0);
}
#endif

static void testAdapterRequestsAgainstFake() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    cfg.gpuPreference = TESSERA_GPU_LOW_POWER;
    TesseraContext ctx = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx),
           TESSERA_ERROR_UNSUPPORTED); // the fake backend cannot choose a GPU
    CHECK(ctx == TESSERA_NULL_HANDLE && g_liveRobust == 0);
    cfg.gpuPreference = 7;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_ERROR_INVALID_ARGUMENT);
    cfg.gpuPreference = TESSERA_GPU_HIGH_PERFORMANCE;
    cfg.adapterLuid = 5;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_ERROR_INVALID_ARGUMENT); // both at once
    cfg.gpuPreference = 0;
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_ERROR_UNSUPPORTED);
    TesseraContextConfig pooled = tesseraDefaultContextConfig();
    pooled.api = TESSERA_API_OPENGL;
    EXPECT(tesseraPrewarmContexts(&pooled, 1), TESSERA_SUCCESS);
    EXPECT(tesseraCreateContext(&cfg, &ctx), TESSERA_ERROR_UNSUPPORTED);
    CHECK(tesseraPooledContextCount() >= 1); // the default pool entry is not used for a GPU request
    TesseraContext plain = makeRobust(pooled);
    EXPECT(tesseraDestroyContext(plain), TESSERA_SUCCESS);
}

static void testPoolTopUpAgainstFake() {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    tesseraPoolClear();
    int32_t created = -1;
    EXPECT(tesseraPoolTopUp(&cfg, 3, &created), TESSERA_SUCCESS);
    CHECK(created == 3 && g_liveRobust == 3);
    EXPECT(tesseraPoolTopUp(&cfg, 3, &created), TESSERA_SUCCESS);
    CHECK(created == 0 && g_liveRobust == 3);
    CHECK(tesseraPoolClear() == 3 && g_liveRobust == 0); // clearing destroys the native contexts
    EXPECT(tesseraPoolTopUp(&cfg, 2, &created), TESSERA_SUCCESS);
    EXPECT(tesseraTerminate(), TESSERA_SUCCESS); // terminate empties the pool too
    CHECK(g_liveRobust == 0 && tesseraPooledContextCount() == 0);
    int32_t count = 7;
    EXPECT(tesseraGetPooledCount(&cfg, &count), TESSERA_SUCCESS);
    CHECK(count == 0);
    EXPECT(tesseraPoolTopUp(&cfg, 1, &created), TESSERA_ERROR_NOT_INITIALIZED);
    EXPECT(tesseraInit(), TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
}

static void testLifecycleRobustness() {
    CHECK(tesseraInit() == TESSERA_SUCCESS);
    tessera::context::Runtime::instance().registerBackend(std::make_shared<RobustFakeBackend>());
    testResetAndLoss();
    testContextLostCallback();
    testContextLostCallbackThreads();
    testDeviceSelection();
    testCpuRendererNames();
    testEglAdapterIds();
#if defined(_WIN32)
    testWindowsAdapterIds();
#endif
    testVersionLadder();
    testVersionMemory();
    testCreateErrorTable();
    testContextPriority();
    testSwapControlLogic();
    testSwapControlApi();
    testRecreateAndShareGroups();
    testDeferredDestruction();
    testResourceWarnings();
    testPoolAndNativeApi();
#if defined(__linux__)
    testXErrorScopeStaleInstall();
#endif
    testProbe();
    testAdapterRequestsAgainstFake();
    testPoolTopUpAgainstFake();
#ifndef TESSERA_RSS_TEST_OFF
    testNoGrowthWithManyContexts();
#endif
    CHECK(tesseraTerminate() == TESSERA_SUCCESS);

    // The 0.15.0 tests start and stop their own runtimes with their own fake backends.
    testOpportunisticPolling();
    testLossCauses();
    testRecreatePolicies();
    testShareGroupAndPreflight();
    testShareVerdictOnLostAndDisplay();
}

int main() {
    Runtime::disableBuiltinBackendsForTesting(); // inject fakes only; real backends have their own tests
    testHandleTable();
    testGlVersionParsing();
    testConfig();
    testForeignGuard();
    testLibrary();
    testRuntime();
    testAffinity();
    testLifecycleRobustness();
    if (g_failures == 0)
        std::puts("test_core: OK");
    return g_failures == 0 ? 0 : 1;
}
