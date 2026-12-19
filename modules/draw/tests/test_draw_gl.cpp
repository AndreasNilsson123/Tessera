// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// tdraw on a real OpenGL / OpenGL ES context made with Tessera (whatever backend this machine has, a CPU
// renderer included): a triangle, an indexed instanced scene with a base vertex and a first instance
// (natively and through the fallback, which must give the same pixels), a uniform buffer, a shader that does
// not compile, and a rebuild of every resource on a second context. Exits 77 (skipped) when no context can be
// made.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "tdraw/tdraw.h"

static int g_checks, g_fail;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        ++g_checks;                                                                                          \
        if (!(c)) {                                                                                          \
            ++g_fail;                                                                                        \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);                                \
        }                                                                                                    \
    } while (0)
#define EXPECT(call, want)                                                                                   \
    do {                                                                                                     \
        const TdrawResult got_ = (call);                                                                     \
        ++g_checks;                                                                                          \
        if (got_ != (want)) {                                                                                \
            ++g_fail;                                                                                        \
            std::printf("%s:%d: %s -> %s, expected %s (%s)\n", __FILE__, __LINE__, #call,                    \
                        tdrawResultString(got_), tdrawResultString(want), tdrawGetLastErrorMessage());       \
        }                                                                                                    \
    } while (0)

static int g_w = 0, g_h = 0;
static bool g_es = false;

static TesseraContext makeContext() {
    TesseraContext ctx = TESSERA_NULL_HANDLE;
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    cfg.versionMajor = 3;
    cfg.versionMinor = 3;
    cfg.profile = TESSERA_PROFILE_CORE;
    if (tesseraCreateContext(&cfg, &ctx) == TESSERA_SUCCESS)
        return ctx;
    cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL_ES;
    cfg.versionMajor = 3;
    cfg.versionMinor = 0;
    if (tesseraCreateContext(&cfg, &ctx) == TESSERA_SUCCESS)
        return ctx;
    return TESSERA_NULL_HANDLE;
}

static std::string glsl(const char* body, bool fragment) {
    std::string s = g_es ? "#version 300 es\n" : "#version 330 core\n";
    if (g_es && fragment)
        s += "precision mediump float;\n";
    return s + body;
}

struct Pixels {
    std::vector<uint8_t> rgba;
    const uint8_t* at(int x, int y) const {
        return &rgba[static_cast<size_t>((y * g_w + x) * 4)];
    }
};

static Pixels readAll(TdrawDevice dev) {
    Pixels p;
    p.rgba.assign(static_cast<size_t>(g_w * g_h * 4), 0);
    EXPECT(tdrawReadPixels(dev, 0, 0, static_cast<uint32_t>(g_w), static_cast<uint32_t>(g_h), p.rgba.data(),
                           static_cast<uint32_t>(p.rgba.size())),
           TDRAW_OK);
    return p;
}
static bool isRed(const uint8_t* p) {
    return p[0] > 240 && p[1] < 16 && p[2] < 16;
}
static bool isBlue(const uint8_t* p) {
    return p[0] < 16 && p[1] < 16 && p[2] > 240;
}
static bool isGreen(const uint8_t* p) {
    return p[0] < 16 && p[1] > 240 && p[2] < 16;
}

static TdrawBuffer makeBuffer(TdrawDevice dev, const void* data, uint32_t size, uint32_t usage,
                              uint32_t flags = 0) {
    TdrawBufferDesc d{};
    d.structSize = sizeof(d);
    d.size = size;
    d.usage = usage;
    d.flags = flags;
    d.initialData = data;
    TdrawBuffer b = nullptr;
    EXPECT(tdrawBufferCreate(dev, &d, &b), TDRAW_OK);
    return b;
}
static TdrawShader makeShader(TdrawDevice dev, uint32_t stage, const std::string& src,
                              TdrawResult want = TDRAW_OK) {
    TdrawShaderDesc d{};
    d.structSize = sizeof(d);
    d.stage = stage;
    d.language = TDRAW_SHADER_GLSL;
    d.source = src.c_str();
    TdrawShader s = nullptr;
    EXPECT(tdrawShaderCreate(dev, &d, &s), want);
    return s;
}

// What one device draws: the same objects are made on each device we test.
struct World {
    TdrawDevice dev = nullptr;
    TdrawBuffer tri = nullptr, triAway = nullptr, quads = nullptr, indices = nullptr, offsets = nullptr,
                color = nullptr;
    TdrawShader vsPos = nullptr, vsInst = nullptr, fsRed = nullptr, fsBlock = nullptr;
    TdrawPipeline triPipe = nullptr, instPipe = nullptr, blockPipe = nullptr;
};

static World makeWorld(const TdrawDeviceDesc& dd) {
    World w;
    EXPECT(tdrawDeviceCreate(&dd, &w.dev), TDRAW_OK);
    if (w.dev == nullptr)
        return w;
    const float tri[9] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f};
    const float triAway[9] = {0.5f, 0.5f, 0.0f, 0.9f, 0.5f, 0.0f, 0.5f, 0.9f, 0.0f};
    // 4 vertices far off screen, then a small quad: a base vertex of 4 picks the quad
    const float quads[24] = {100,    100,    0, 101,   100,    0, 100,    101,   0, 101,   101,   0,
                             -0.15f, -0.15f, 0, 0.15f, -0.15f, 0, -0.15f, 0.15f, 0, 0.15f, 0.15f, 0};
    const uint16_t idx[6] = {0, 1, 2, 2, 1, 3};
    const float offs[6] = {-0.6f, 0.0f, 0.0f, 0.0f, 0.6f, 0.0f}; // three instances along x
    const float green[4] = {0, 1, 0, 1};
    w.triAway = makeBuffer(w.dev, triAway, sizeof(triAway), TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW);
    w.tri = makeBuffer(w.dev, tri, sizeof(tri), TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW);
    w.quads = makeBuffer(w.dev, quads, sizeof(quads), TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW);
    w.indices = makeBuffer(w.dev, idx, sizeof(idx), TDRAW_BUFFER_INDEX, TDRAW_BUFFER_SHADOW);
    w.offsets = makeBuffer(w.dev, offs, sizeof(offs), TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW);
    w.color = makeBuffer(w.dev, green, sizeof(green), TDRAW_BUFFER_UNIFORM, TDRAW_BUFFER_SHADOW);
    w.vsPos = makeShader(
        w.dev, TDRAW_SHADER_VERTEX,
        glsl("layout(location = 0) in vec3 pos;\nvoid main() { gl_Position = vec4(pos, 1.0); }\n", false));
    w.vsInst = makeShader(w.dev, TDRAW_SHADER_VERTEX,
                          glsl("layout(location = 0) in vec3 pos;\nlayout(location = 1) in vec2 offset;\n"
                               "void main() { gl_Position = vec4(pos.xy + offset, 0.0, 1.0); }\n",
                               false));
    w.fsRed = makeShader(w.dev, TDRAW_SHADER_FRAGMENT,
                         glsl("out vec4 color;\nvoid main() { color = vec4(1.0, 0.0, 0.0, 1.0); }\n", true));
    w.fsBlock = makeShader(
        w.dev, TDRAW_SHADER_FRAGMENT,
        glsl("layout(std140) uniform Colors { vec4 c; };\nout vec4 color;\nvoid main() { color = c; }\n",
             true));

    TdrawVertexAttribute attrs[2] = {{0, TDRAW_FORMAT_RGB32_FLOAT, 0, 0}, {1, TDRAW_FORMAT_RG32_FLOAT, 1, 0}};
    TdrawVertexBinding binds[2] = {{0, 12, TDRAW_RATE_VERTEX, 0}, {1, 8, TDRAW_RATE_INSTANCE, 0}};
    TdrawPipelineDesc p{};
    p.structSize = sizeof(p);
    p.vertexShader = w.vsPos;
    p.fragmentShader = w.fsRed;
    p.attributes = attrs;
    p.attributeCount = 1;
    p.bindings = binds;
    p.bindingCount = 1;
    EXPECT(tdrawPipelineCreate(w.dev, &p, &w.triPipe), TDRAW_OK);
    p.vertexShader = w.vsInst;
    p.attributeCount = 2;
    p.bindingCount = 2;
    EXPECT(tdrawPipelineCreate(w.dev, &p, &w.instPipe), TDRAW_OK);
    p.vertexShader = w.vsPos;
    p.fragmentShader = w.fsBlock;
    p.attributeCount = 1;
    p.bindingCount = 1;
    TdrawUniformBlock blk = {"Colors", 0, 0};
    p.uniformBlocks = &blk;
    p.uniformBlockCount = 1;
    EXPECT(tdrawPipelineCreate(w.dev, &p, &w.blockPipe), TDRAW_OK);
    return w;
}

static void destroyWorld(World& w) {
    tdrawDeviceDestroy(w.dev); // destroys everything made from it
    w = World{};
}

static void frameStart(TdrawCommands c, float r, float g, float b) {
    tdrawCmdSetViewport(c, 0, 0, static_cast<uint32_t>(g_w), static_cast<uint32_t>(g_h));
    tdrawCmdClear(c, TDRAW_CLEAR_COLOR, r, g, b, 1.0f, 1.0f);
}

static TdrawCommands newCommands(TdrawDevice dev, uint32_t flags) {
    TdrawCommandsDesc d{};
    d.structSize = sizeof(d);
    d.flags = flags;
    TdrawCommands c = nullptr;
    EXPECT(tdrawCommandsCreate(dev, &d, &c), TDRAW_OK);
    return c;
}

static Pixels drawTriangle(World& w, bool awayFromCentre = false) {
    TdrawCommands c = newCommands(w.dev, 0);
    frameStart(c, 0, 0, 1);
    tdrawCmdBindPipeline(c, w.triPipe);
    tdrawCmdBindVertexBuffer(c, 0, awayFromCentre ? w.triAway : w.tri, 0);
    EXPECT(tdrawCmdDraw(c, 3, 1, 0, 0), TDRAW_OK);
    EXPECT(tdrawSubmit(w.dev, c, nullptr), TDRAW_OK);
    tdrawCommandsDestroy(c);
    return readAll(w.dev);
}

// Three quads along x, instances [first, first + count): which instances are drawn tells whether the first
// instance worked.
static Pixels drawInstanced(World& w, uint32_t firstInstance, uint32_t count, TdrawSubmitInfo* info) {
    TdrawCommands c = newCommands(w.dev, TDRAW_COMMANDS_ALLOW_FALLBACK);
    frameStart(c, 0, 0, 1);
    tdrawCmdBindPipeline(c, w.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, w.quads, 0);
    tdrawCmdBindVertexBuffer(c, 1, w.offsets, 0);
    tdrawCmdBindIndexBuffer(c, w.indices, 0, TDRAW_INDEX_U16);
    EXPECT(tdrawCmdDrawIndexed(c, 6, count, 0, 4, firstInstance), TDRAW_OK);
    info->structSize = sizeof(*info);
    EXPECT(tdrawSubmit(w.dev, c, info), TDRAW_OK);
    tdrawCommandsDestroy(c);
    return readAll(w.dev);
}

// The default surface of a context can be a single pixel, so every scene is decided by the pixel at the
// centre.
static const uint8_t* centre(const Pixels& p) {
    return p.at(g_w / 2, g_h / 2);
}

static void checkTriangle(World& w) {
    CHECK(isRed(centre(drawTriangle(w))));
    CHECK(isBlue(
        centre(drawTriangle(w, true)))); // a triangle that does not cover the centre leaves the clear colour
}

int main() {
    if (tesseraInit() != TESSERA_SUCCESS) {
        std::printf("tdraw gl: tesseraInit failed, skipped\n");
        return 77;
    }
    TesseraContext ctx = makeContext();
    if (ctx == TESSERA_NULL_HANDLE || tesseraMakeCurrent(ctx) != TESSERA_SUCCESS) {
        std::printf("tdraw gl: no OpenGL context on this machine, skipped\n");
        tesseraTerminate();
        return 77;
    }
    using GetIntegerv = void (*)(unsigned, int*);
    int vp[4] = {0, 0, 0, 0};
    if (auto gi = reinterpret_cast<GetIntegerv>(tesseraGetProcAddress("glGetIntegerv")))
        gi(0x0BA2 /* GL_VIEWPORT */, vp);
    g_w = vp[2];
    g_h = vp[3];
    if (g_w < 1 || g_h < 1 || g_w > 2048 || g_h > 2048) {
        std::printf("tdraw gl: the surface is %d x %d, skipped\n", g_w, g_h);
        tesseraDestroyContext(ctx);
        tesseraTerminate();
        return 77;
    }

    TdrawDeviceDesc dd{};
    dd.structSize = sizeof(dd);
    World w = makeWorld(dd);
    if (w.dev == nullptr) {
        std::printf("tdraw gl: no device: %s\n", tdrawGetLastErrorMessage());
        return 1;
    }
    TdrawCaps caps{};
    caps.structSize = sizeof(caps);
    CHECK(tdrawGetCaps(w.dev, &caps) == TDRAW_OK);
    g_es = caps.api == TDRAW_API_GLES;
    std::printf("tdraw gl: %s %u.%u, %d x %d, features 0x%x\n", g_es ? "OpenGL ES" : "OpenGL",
                caps.versionMajor, caps.versionMinor, g_w, g_h, caps.features);
    CHECK(caps.features & TDRAW_FEATURE_INSTANCING);
    CHECK(caps.features & TDRAW_FEATURE_UNIFORM_BUFFER);

    // shaders and pipelines were made with the wrong sources above if g_es was not known yet: make the world
    // again now that it is
    destroyWorld(w);
    w = makeWorld(dd);
    if (w.dev == nullptr)
        return 1;

    // 1. a triangle
    checkTriangle(w);
    const Pixels tri = drawTriangle(w);

    // 2. instanced + indexed + base vertex. Three small quads sit at x = -0.6, 0 and 0.6, and the base vertex
    // 4 picks them out of a
    //    buffer that starts with four vertices far off screen: only the middle instance covers the centre
    //    pixel, so which instances were drawn shows in one pixel. Run natively (what the device has) and
    //    through the fallbacks: same pixels.
    TdrawSubmitInfo info{};
    struct Case {
        uint32_t first, count;
        bool redExpected;
    };
    const Case cases[] = {{0, 3, true},  {0, 1, false}, {1, 1, true},
                          {2, 1, false}, {1, 2, true},  {2, 1, false}};
    for (const Case& k : cases) {
        const Pixels p = drawInstanced(w, k.first, k.count, &info);
        CHECK(k.redExpected ? isRed(centre(p)) : isBlue(centre(p)));
    }
    const Pixels all = drawInstanced(w, 0, 3, &info);
    const bool nativeBaseVertex = (caps.features & TDRAW_FEATURE_BASE_VERTEX) != 0;
    CHECK(((info.fallbacksTaken & TDRAW_FEATURE_BASE_VERTEX) != 0) == !nativeBaseVertex);

    TdrawDeviceDesc noBase = dd;
    noBase.disableFeatures = TDRAW_FEATURE_BASE_VERTEX | TDRAW_FEATURE_BASE_INSTANCE;
    World w2 = makeWorld(noBase);
    if (w2.dev != nullptr) {
        TdrawSubmitInfo info2{};
        for (const Case& k : cases) {
            const Pixels p = drawInstanced(w2, k.first, k.count, &info2);
            CHECK(k.redExpected ? isRed(centre(p)) : isBlue(centre(p)));
            CHECK((info2.fallbacksTaken & TDRAW_FEATURE_BASE_VERTEX) != 0);
            CHECK(((info2.fallbacksTaken & TDRAW_FEATURE_BASE_INSTANCE) != 0) == (k.first != 0));
        }
        destroyWorld(w2);
    }

    // 3. a uniform buffer: the fragment shader's colour comes from it
    {
        TdrawCommands c = newCommands(w.dev, 0);
        frameStart(c, 0, 0, 1);
        tdrawCmdBindPipeline(c, w.blockPipe);
        tdrawCmdBindVertexBuffer(c, 0, w.tri, 0);
        EXPECT(tdrawCmdBindUniformBuffer(c, 0, w.color, 0, 16), TDRAW_OK);
        tdrawCmdDraw(c, 3, 1, 0, 0);
        EXPECT(tdrawSubmit(w.dev, c, nullptr), TDRAW_OK);
        tdrawCommandsDestroy(c);
        const Pixels p = readAll(w.dev);
        CHECK(isGreen(centre(p)));
        // and updating it changes the next frame
        const float red[4] = {1, 0, 0, 1};
        EXPECT(tdrawBufferUpdate(w.color, 0, red, 16), TDRAW_OK);
        c = newCommands(w.dev, 0);
        frameStart(c, 0, 0, 1);
        tdrawCmdBindPipeline(c, w.blockPipe);
        tdrawCmdBindVertexBuffer(c, 0, w.tri, 0);
        tdrawCmdBindUniformBuffer(c, 0, w.color, 0, 16);
        tdrawCmdDraw(c, 3, 1, 0, 0);
        EXPECT(tdrawSubmit(w.dev, c, nullptr), TDRAW_OK);
        tdrawCommandsDestroy(c);
        CHECK(isRed(centre(readAll(w.dev))));
    }

    // 4. what the driver says about bad shaders and bad pipelines
    {
        TdrawShader bad =
            makeShader(w.dev, TDRAW_SHADER_FRAGMENT, glsl("void main() { this is not glsl }\n", true),
                       TDRAW_ERROR_SHADER_COMPILE);
        CHECK(bad == nullptr && std::strlen(tdrawGetLastErrorMessage()) > 8);
        TdrawVertexAttribute a = {0, TDRAW_FORMAT_RGB32_FLOAT, 0, 0};
        TdrawVertexBinding b = {0, 12, TDRAW_RATE_VERTEX, 0};
        TdrawUniformBlock blk = {"NoSuchBlock", 0, 0};
        TdrawPipelineDesc p{};
        p.structSize = sizeof(p);
        p.vertexShader = w.vsPos;
        p.fragmentShader = w.fsBlock;
        p.attributes = &a;
        p.attributeCount = 1;
        p.bindings = &b;
        p.bindingCount = 1;
        p.uniformBlocks = &blk;
        p.uniformBlockCount = 1;
        TdrawPipeline pl = nullptr;
        EXPECT(tdrawPipelineCreate(w.dev, &p, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        CHECK(pl == nullptr && std::strstr(tdrawGetLastErrorMessage(), "NoSuchBlock") != nullptr);
    }

    // 5. the same objects on a second context: a new context is what a recovery gives you (the real loss is
    // the context
    //    module's to test; here the old context is simply replaced)
    {
        TesseraContext ctx2 = makeContext();
        CHECK(ctx2 != TESSERA_NULL_HANDLE);
        if (ctx2 != TESSERA_NULL_HANDLE && tesseraMakeCurrent(ctx2) == TESSERA_SUCCESS) {
            int32_t lost = 0;
            CHECK(tesseraIsContextLost(ctx2, &lost, nullptr) == TESSERA_SUCCESS && lost == 0);
            EXPECT(tdrawDeviceRebuild(w.dev), TDRAW_OK);
            tesseraDestroyContext(ctx);
            ctx = ctx2;
            EXPECT(tdrawFrameBegin(w.dev, ctx), TDRAW_OK);
            checkTriangle(w);
            const Pixels again = drawTriangle(w);
            CHECK(again.rgba == tri.rgba);
            EXPECT(tdrawFrameEnd(w.dev, ctx), TDRAW_OK);
            TdrawSubmitInfo i{};
            CHECK(drawInstanced(w, 0, 3, &i).rgba == all.rgba);
        }
    }

    destroyWorld(w);
    tesseraDestroyContext(ctx);
    tesseraTerminate();
    std::printf("tdraw gl: %d checks, %s\n", g_checks, g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
