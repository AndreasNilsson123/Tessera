// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// tdraw on the fake device: no GPU. The fake writes every call the library makes to a log, so each test says
// exactly what a device would have been asked to do, for the full capability set and for sets that lack a
// feature: the errors that name the missing feature, the fallbacks that rewrite a draw, the refusals that run
// nothing, and the rebuild after a lost context.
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

static bool contains(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

static TdrawDevice makeDevice(uint32_t features = TDRAW_FEATURES_KNOWN, uint32_t disable = 0) {
    TdrawCaps caps{};
    caps.structSize = sizeof(caps);
    caps.api = TDRAW_API_FAKE;
    caps.versionMajor = 3;
    caps.versionMinor = 3;
    caps.features = features;
    caps.maxVertexAttributes = 8;
    caps.maxUniformBindings = (features & TDRAW_FEATURE_UNIFORM_BUFFER) ? 4u : 0u;
    TdrawDeviceDesc d{};
    d.structSize = sizeof(d);
    d.flags = TDRAW_DEVICE_FAKE;
    d.fakeCaps = &caps;
    d.disableFeatures = disable;
    TdrawDevice dev = nullptr;
    EXPECT(tdrawDeviceCreate(&d, &dev), TDRAW_OK);
    return dev;
}

// The log since the last call, and empties it.
static std::string takeLog(TdrawDevice dev) {
    uint32_t need = 0;
    tdrawFakeGetLog(dev, nullptr, 0, &need, 0);
    std::string s(need, '\0');
    CHECK(tdrawFakeGetLog(dev, &s[0], need, &need, 1) == TDRAW_OK);
    s.resize(need - 1);
    return s;
}

// A small scene. Creation order fixes the fake's ids: vertex buffer 1, index buffer 2, instance buffer 3,
// vertex shader 4, fragment shader 5, pipeline 6 (one vertex binding), instanced pipeline 7 (plus a
// per-instance binding).
struct Scene {
    TdrawDevice dev = nullptr;
    TdrawBuffer vb = nullptr, ib = nullptr, inst = nullptr;
    TdrawShader vs = nullptr, fs = nullptr;
    TdrawPipeline pipe = nullptr, instPipe = nullptr;
};

static TdrawBuffer makeBuffer(TdrawDevice dev, uint32_t size, uint32_t usage, uint32_t flags = 0,
                              const void* data = nullptr) {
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
static TdrawShader makeShader(TdrawDevice dev, uint32_t stage, const char* src) {
    TdrawShaderDesc d{};
    d.structSize = sizeof(d);
    d.stage = stage;
    d.language = TDRAW_SHADER_GLSL;
    d.source = src;
    TdrawShader s = nullptr;
    EXPECT(tdrawShaderCreate(dev, &d, &s), TDRAW_OK);
    return s;
}

static Scene makeScene(TdrawDevice dev) {
    Scene s;
    s.dev = dev;
    const float verts[9] = {0};
    s.vb = makeBuffer(dev, 36, TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW, verts);
    s.ib = makeBuffer(dev, 12, TDRAW_BUFFER_INDEX);
    s.inst = makeBuffer(dev, 32, TDRAW_BUFFER_VERTEX);
    s.vs = makeShader(dev, TDRAW_SHADER_VERTEX, "#version 330 core\nvoid main(){}");
    s.fs = makeShader(dev, TDRAW_SHADER_FRAGMENT, "#version 330 core\nvoid main(){}");
    TdrawVertexAttribute attrs[2] = {{0, TDRAW_FORMAT_RGB32_FLOAT, 0, 0}, {1, TDRAW_FORMAT_RG32_FLOAT, 1, 0}};
    TdrawVertexBinding binds[2] = {{0, 12, TDRAW_RATE_VERTEX, 0}, {1, 8, TDRAW_RATE_INSTANCE, 0}};
    TdrawPipelineDesc p{};
    p.structSize = sizeof(p);
    p.vertexShader = s.vs;
    p.fragmentShader = s.fs;
    p.attributes = attrs;
    p.attributeCount = 1;
    p.bindings = binds;
    p.bindingCount = 1;
    EXPECT(tdrawPipelineCreate(dev, &p, &s.pipe), TDRAW_OK);
    p.attributeCount = 2;
    p.bindingCount = 2;
    EXPECT(tdrawPipelineCreate(dev, &p, &s.instPipe), TDRAW_OK);
    return s;
}

static void destroyScene(Scene& s) {
    tdrawPipelineDestroy(s.pipe);
    tdrawPipelineDestroy(s.instPipe);
    tdrawShaderDestroy(s.vs);
    tdrawShaderDestroy(s.fs);
    tdrawBufferDestroy(s.vb);
    tdrawBufferDestroy(s.ib);
    tdrawBufferDestroy(s.inst);
    tdrawDeviceDestroy(s.dev);
}

static TdrawCommands makeCommands(TdrawDevice dev, uint32_t flags = 0, uint32_t capacity = 0) {
    TdrawCommandsDesc d{};
    d.structSize = sizeof(d);
    d.flags = flags;
    d.capacityBytes = capacity;
    TdrawCommands c = nullptr;
    EXPECT(tdrawCommandsCreate(dev, &d, &c), TDRAW_OK);
    return c;
}

// ---- 1. the plain frame: what a device is asked to do, in order ----
static void testTriangleAndInstanced() {
    Scene s = makeScene(makeDevice());
    TdrawCommands c = makeCommands(s.dev);
    EXPECT(tdrawCmdSetViewport(c, 0, 0, 64, 64), TDRAW_OK);
    EXPECT(tdrawCmdClear(c, TDRAW_CLEAR_COLOR, 0, 0, 0, 1, 1.0f), TDRAW_OK);
    EXPECT(tdrawCmdBindPipeline(c, s.pipe), TDRAW_OK);
    EXPECT(tdrawCmdBindVertexBuffer(c, 0, s.vb, 0), TDRAW_OK);
    EXPECT(tdrawCmdDraw(c, 3, 1, 0, 0), TDRAW_OK);
    takeLog(s.dev);
    TdrawSubmitInfo info{};
    info.structSize = sizeof(info);
    EXPECT(tdrawSubmit(s.dev, c, &info), TDRAW_OK);
    CHECK(takeLog(s.dev) ==
          "begin\nviewport 0 0 64 64\nclear flags=1 color=0.00,0.00,0.00,1.00 depth=1.00\n"
          "bind_pipeline 6\nbind_vertex_buffer slot=0 buffer=1 offset=0\ndraw 3 1 0 0\nend\n");
    CHECK(info.commandCount == 5 && info.drawCalls == 1 && info.fallbacksTaken == 0);

    // instanced and indexed, natively: the draw reaches the device as asked
    EXPECT(tdrawCommandsReset(c), TDRAW_OK);
    EXPECT(tdrawCmdBindPipeline(c, s.instPipe), TDRAW_OK);
    EXPECT(tdrawCmdBindVertexBuffer(c, 0, s.vb, 0), TDRAW_OK);
    EXPECT(tdrawCmdBindVertexBuffer(c, 1, s.inst, 0), TDRAW_OK);
    EXPECT(tdrawCmdBindIndexBuffer(c, s.ib, 0, TDRAW_INDEX_U16), TDRAW_OK);
    EXPECT(tdrawCmdDrawIndexed(c, 6, 4, 0, 2, 1), TDRAW_OK);
    EXPECT(tdrawSubmit(s.dev, c, &info), TDRAW_OK);
    const std::string log = takeLog(s.dev);
    CHECK(log == "begin\nbind_pipeline 7\nbind_vertex_buffer slot=0 buffer=1 offset=0\n"
                 "bind_vertex_buffer slot=1 buffer=3 offset=0\nbind_index_buffer buffer=2 offset=0 type=0\n"
                 "draw_indexed 6 4 0 2 1\nend\n");
    CHECK(info.fallbacksTaken == 0 && info.drawCalls == 1);
    tdrawCommandsDestroy(c);
    destroyScene(s);
}

// The first test's exact text, spelled out (kept apart so a mismatch prints one clear failure).
static void testExactLog() {
    Scene s = makeScene(makeDevice());
    TdrawCommands c = makeCommands(s.dev);
    tdrawCmdSetViewport(c, 0, 0, 64, 64);
    tdrawCmdClear(c, TDRAW_CLEAR_COLOR | TDRAW_CLEAR_DEPTH, 0, 0, 0, 1, 1.0f);
    tdrawCmdBindPipeline(c, s.pipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdDraw(c, 3, 1, 0, 0);
    takeLog(s.dev);
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_OK);
    CHECK(takeLog(s.dev) ==
          "begin\nviewport 0 0 64 64\nclear flags=3 color=0.00,0.00,0.00,1.00 depth=1.00\n"
          "bind_pipeline 6\nbind_vertex_buffer slot=0 buffer=1 offset=0\ndraw 3 1 0 0\nend\n");
    tdrawCommandsDestroy(c);
    destroyScene(s);
}

// ---- 2. the fallbacks: the same list on a device that lacks a base vertex and a first instance ----
static void testFallbacks() {
    const uint32_t noBase = TDRAW_FEATURES_KNOWN & ~(TDRAW_FEATURE_BASE_VERTEX | TDRAW_FEATURE_BASE_INSTANCE);
    Scene s = makeScene(makeDevice(noBase));

    // without permission: the recording says what is missing, and the list does not grow
    {
        TdrawCommands c = makeCommands(s.dev);
        EXPECT(tdrawCmdBindPipeline(c, s.instPipe), TDRAW_OK);
        EXPECT(tdrawCmdDrawIndexed(c, 6, 4, 0, 2, 0), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "BASE_VERTEX") &&
              contains(tdrawGetLastErrorMessage(), "ALLOW_FALLBACK"));
        EXPECT(tdrawCmdDrawIndexed(c, 6, 4, 0, 0, 3), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "BASE_INSTANCE"));
        EXPECT(tdrawCmdDrawIndexed(c, 6, 4, 0, 0, 0), TDRAW_OK); // nothing to emulate
        tdrawCommandsDestroy(c);
    }
    // with permission: the offsets of the bindings that step per vertex (base vertex) and per instance (first
    // instance) move
    TdrawCommands c = makeCommands(s.dev, TDRAW_COMMANDS_ALLOW_FALLBACK);
    tdrawCmdBindPipeline(c, s.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdBindVertexBuffer(c, 1, s.inst, 0);
    tdrawCmdBindIndexBuffer(c, s.ib, 0, TDRAW_INDEX_U16);
    EXPECT(tdrawCmdDrawIndexed(c, 6, 4, 0, 2, 1), TDRAW_OK);
    takeLog(s.dev);
    TdrawSubmitInfo info{};
    info.structSize = sizeof(info);
    EXPECT(tdrawSubmit(s.dev, c, &info), TDRAW_OK);
    CHECK(takeLog(s.dev) ==
          "begin\nbind_pipeline 7\nbind_vertex_buffer slot=0 buffer=1 offset=0\n"
          "bind_vertex_buffer slot=1 buffer=3 offset=0\nbind_index_buffer buffer=2 offset=0 type=0\n"
          "bind_vertex_buffer slot=0 buffer=1 offset=24\nbind_vertex_buffer slot=1 buffer=3 offset=8\n"
          "draw_indexed 6 4 0 0 0\n"
          "bind_vertex_buffer slot=0 buffer=1 offset=0\nbind_vertex_buffer slot=1 buffer=3 offset=0\nend\n");
    CHECK(info.fallbacksTaken == (TDRAW_FEATURE_BASE_VERTEX | TDRAW_FEATURE_BASE_INSTANCE) &&
          info.drawCalls == 1);

    // no first instance this time: only the base vertex is reported, and only the per-vertex binding moves (a
    // negative one too)
    tdrawCommandsReset(c);
    tdrawCmdBindPipeline(c, s.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 36);
    tdrawCmdBindVertexBuffer(c, 1, s.inst, 0);
    tdrawCmdBindIndexBuffer(c, s.ib, 4, TDRAW_INDEX_U16);
    EXPECT(tdrawCmdDrawIndexed(c, 3, 1, 1, -2, 0), TDRAW_OK);
    takeLog(s.dev);
    EXPECT(tdrawSubmit(s.dev, c, &info), TDRAW_OK);
    CHECK(contains(takeLog(s.dev), "bind_vertex_buffer slot=0 buffer=1 offset=12\n") &&
          info.fallbacksTaken == TDRAW_FEATURE_BASE_VERTEX);
    // a base vertex that would move an offset below zero is refused at submit, and nothing runs
    tdrawCommandsReset(c);
    tdrawCmdBindPipeline(c, s.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdBindVertexBuffer(c, 1, s.inst, 0);
    tdrawCmdBindIndexBuffer(c, s.ib, 0, TDRAW_INDEX_U16);
    tdrawCmdDrawIndexed(c, 3, 1, 0, -1, 0);
    takeLog(s.dev);
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(takeLog(s.dev).empty());
    tdrawCommandsDestroy(c);

    // the plain non-indexed draw with a first instance
    c = makeCommands(s.dev, TDRAW_COMMANDS_ALLOW_FALLBACK);
    tdrawCmdBindPipeline(c, s.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdBindVertexBuffer(c, 1, s.inst, 8);
    EXPECT(tdrawCmdDraw(c, 3, 2, 0, 2), TDRAW_OK);
    takeLog(s.dev);
    EXPECT(tdrawSubmit(s.dev, c, &info), TDRAW_OK);
    CHECK(contains(takeLog(s.dev), "bind_vertex_buffer slot=1 buffer=3 offset=24\ndraw 3 2 0 0\n") &&
          info.fallbacksTaken == TDRAW_FEATURE_BASE_INSTANCE);
    tdrawCommandsDestroy(c);
    destroyScene(s);
}

// ---- 3. features with no fallback: an error that names them ----
static void testMissingFeatures() {
    // no instancing: a pipeline with a per-instance binding, an instanced draw
    {
        TdrawDevice dev = makeDevice(TDRAW_FEATURES_KNOWN & ~TDRAW_FEATURE_INSTANCING);
        Scene s;
        s.dev = dev;
        s.vs = makeShader(dev, TDRAW_SHADER_VERTEX, "v");
        s.fs = makeShader(dev, TDRAW_SHADER_FRAGMENT, "f");
        TdrawVertexAttribute a = {0, TDRAW_FORMAT_RG32_FLOAT, 0, 0};
        TdrawVertexBinding b = {0, 8, TDRAW_RATE_INSTANCE, 0};
        TdrawPipelineDesc p{};
        p.structSize = sizeof(p);
        p.vertexShader = s.vs;
        p.fragmentShader = s.fs;
        p.attributes = &a;
        p.attributeCount = 1;
        p.bindings = &b;
        p.bindingCount = 1;
        EXPECT(tdrawPipelineCreate(dev, &p, &s.pipe), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "INSTANCING") && s.pipe == nullptr);
        b.inputRate = TDRAW_RATE_VERTEX;
        EXPECT(tdrawPipelineCreate(dev, &p, &s.pipe), TDRAW_OK);
        TdrawCommands c =
            makeCommands(dev, TDRAW_COMMANDS_ALLOW_FALLBACK); // allowed fallbacks do not cover this one
        EXPECT(tdrawCmdDraw(c, 3, 2, 0, 0), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "INSTANCING"));
        EXPECT(tdrawCmdDraw(c, 3, 1, 0, 0), TDRAW_OK);
        // a required feature the caller lists is checked even if the pipeline would not need it
        p.requiredFeatures = TDRAW_FEATURE_INSTANCING;
        TdrawPipeline q = nullptr;
        EXPECT(tdrawPipelineCreate(dev, &p, &q), TDRAW_ERROR_UNSUPPORTED);
        // a preferred one is skipped and recorded
        p.requiredFeatures = 0;
        p.preferredFeatures = TDRAW_FEATURE_INSTANCING | TDRAW_FEATURE_INDEX_U32;
        EXPECT(tdrawPipelineCreate(dev, &p, &q), TDRAW_OK);
        TdrawPipelineInfo pi{};
        pi.structSize = sizeof(pi);
        EXPECT(tdrawPipelineGetInfo(q, &pi), TDRAW_OK);
        CHECK(pi.skippedPreferred == TDRAW_FEATURE_INSTANCING);
        tdrawPipelineDestroy(q);
        tdrawCommandsDestroy(c);
        destroyScene(s);
    }
    // no 32-bit indices, no uniform buffers
    {
        TdrawDevice dev =
            makeDevice(TDRAW_FEATURES_KNOWN & ~(TDRAW_FEATURE_INDEX_U32 | TDRAW_FEATURE_UNIFORM_BUFFER));
        TdrawBuffer ib = makeBuffer(dev, 64, TDRAW_BUFFER_INDEX);
        TdrawCommands c = makeCommands(dev);
        EXPECT(tdrawCmdBindIndexBuffer(c, ib, 0, TDRAW_INDEX_U32), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "INDEX_U32"));
        EXPECT(tdrawCmdBindIndexBuffer(c, ib, 0, TDRAW_INDEX_U16), TDRAW_OK);
        TdrawBufferDesc d{};
        d.structSize = sizeof(d);
        d.size = 64;
        d.usage = TDRAW_BUFFER_UNIFORM;
        TdrawBuffer ub = nullptr;
        EXPECT(tdrawBufferCreate(dev, &d, &ub), TDRAW_ERROR_UNSUPPORTED);
        CHECK(contains(tdrawGetLastErrorMessage(), "UNIFORM_BUFFER") && ub == nullptr);
        tdrawCommandsDestroy(c);
        tdrawBufferDestroy(ib);
        tdrawDeviceDestroy(dev);
    }
    // disableFeatures removes bits from what the device reports (a real GPU's fallback can be tested with it)
    {
        TdrawDevice dev = makeDevice(TDRAW_FEATURES_KNOWN, TDRAW_FEATURE_BASE_VERTEX);
        TdrawCaps caps{};
        caps.structSize = sizeof(caps);
        EXPECT(tdrawGetCaps(dev, &caps), TDRAW_OK);
        CHECK(caps.features == (TDRAW_FEATURES_KNOWN & ~TDRAW_FEATURE_BASE_VERTEX) &&
              caps.api == TDRAW_API_FAKE);
        char text[512];
        uint32_t need = 0;
        EXPECT(tdrawExplainFeature(dev, TDRAW_FEATURE_BASE_VERTEX, text, sizeof(text), &need), TDRAW_OK);
        CHECK(contains(text, "BASE_VERTEX") && contains(text, "disableFeatures") &&
              contains(text, "ALLOW_FALLBACK"));
        EXPECT(tdrawExplainFeature(dev, TDRAW_FEATURE_INSTANCING, text, sizeof(text), &need), TDRAW_OK);
        CHECK(contains(text, "supported natively"));
        EXPECT(tdrawExplainFeature(dev, TDRAW_FEATURE_INSTANCING, text, 8, &need),
               TDRAW_ERROR_BUFFER_TOO_SMALL);
        CHECK(need > 8 && std::strlen(text) == 7);
        EXPECT(tdrawExplainFeature(dev, 0x3u, text, sizeof(text), &need),
               TDRAW_ERROR_INVALID_ARGUMENT); // two bits
        tdrawDeviceDestroy(dev);
    }
    CHECK(std::strcmp(tdrawFeatureName(TDRAW_FEATURE_BASE_INSTANCE), "BASE_INSTANCE") == 0 &&
          std::strcmp(tdrawFeatureName(3), "?") == 0);
}

// ---- 4. argument checks ----
static void testValidation() {
    TdrawDevice dev = makeDevice();
    TdrawBuffer b = nullptr;
    TdrawBufferDesc bd{};
    bd.structSize = sizeof(bd);
    bd.size = 64;
    bd.usage = TDRAW_BUFFER_VERTEX;
    EXPECT(tdrawBufferCreate(nullptr, &bd, &b), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawBufferCreate(dev, nullptr, &b), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawBufferCreate(dev, &bd, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    for (int variant = 0; variant < 5; ++variant) {
        TdrawBufferDesc e = bd;
        if (variant == 0)
            e.size = 0;
        if (variant == 1)
            e.size = (1u << 30) + 1;
        if (variant == 2)
            e.usage = 0;
        if (variant == 3)
            e.usage = 0x80u;
        if (variant == 4)
            e.flags = 0x40u;
        b = reinterpret_cast<TdrawBuffer>(1);
        EXPECT(tdrawBufferCreate(dev, &e, &b), TDRAW_ERROR_INVALID_ARGUMENT);
        CHECK(b == nullptr);
    }
    {
        TdrawBufferDesc e = bd;
        e.structSize = 4;
        EXPECT(tdrawBufferCreate(dev, &e, &b), TDRAW_ERROR_INVALID_ARGUMENT);
    }
    b = makeBuffer(dev, 64, TDRAW_BUFFER_VERTEX | TDRAW_BUFFER_INDEX);
    const uint8_t bytes[64] = {};
    EXPECT(tdrawBufferUpdate(b, 0, bytes, 64), TDRAW_OK);
    EXPECT(tdrawBufferUpdate(b, 60, bytes, 8), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawBufferUpdate(b, 0xFFFFFFFFu, bytes, 8), TDRAW_ERROR_INVALID_ARGUMENT); // 32-bit wrap-around
    EXPECT(tdrawBufferUpdate(b, 0, nullptr, 8), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawBufferUpdate(nullptr, 0, bytes, 8), TDRAW_ERROR_INVALID_ARGUMENT);
    int32_t lost = 7;
    EXPECT(tdrawBufferContentsLost(b, &lost), TDRAW_OK);
    CHECK(lost == 0);

    // shaders
    TdrawShader sh = nullptr;
    TdrawShaderDesc sd{};
    sd.structSize = sizeof(sd);
    sd.stage = TDRAW_SHADER_VERTEX;
    sd.language = TDRAW_SHADER_GLSL;
    sd.source = "void main(){}";
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_OK);
    tdrawShaderDestroy(sh);
    sd.sourceLength = 4; // only the first 4 bytes are the source
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_OK);
    tdrawShaderDestroy(sh);
    sd.sourceLength = 0;
    sd.source = "#error nope";
    sh = reinterpret_cast<TdrawShader>(1);
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_ERROR_SHADER_COMPILE);
    CHECK(sh == nullptr && contains(tdrawGetLastErrorMessage(), "#error"));
    sd.source = nullptr;
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_ERROR_INVALID_ARGUMENT);
    sd.source = "";
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_ERROR_INVALID_ARGUMENT);
    sd.source = "x";
    sd.stage = 9;
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_ERROR_INVALID_ARGUMENT);
    sd.stage = TDRAW_SHADER_VERTEX;
    sd.language = 2;
    EXPECT(tdrawShaderCreate(dev, &sd, &sh), TDRAW_ERROR_UNSUPPORTED);

    // pipelines: shaders of the wrong stage, a layout that does not fit
    TdrawShader vs = makeShader(dev, TDRAW_SHADER_VERTEX, "v"),
                fs = makeShader(dev, TDRAW_SHADER_FRAGMENT, "f");
    TdrawVertexBinding bind = {0, 12, TDRAW_RATE_VERTEX, 0};
    TdrawVertexAttribute attr = {0, TDRAW_FORMAT_RGB32_FLOAT, 0, 0};
    TdrawPipelineDesc pd{};
    pd.structSize = sizeof(pd);
    pd.vertexShader = vs;
    pd.fragmentShader = fs;
    pd.attributes = &attr;
    pd.attributeCount = 1;
    pd.bindings = &bind;
    pd.bindingCount = 1;
    TdrawPipeline pl = nullptr;
    EXPECT(tdrawPipelineCreate(dev, &pd, &pl), TDRAW_OK);
    tdrawPipelineDestroy(pl);
    pl = nullptr;
    {
        TdrawPipelineDesc e = pd;
        e.vertexShader = fs; // wrong stage
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        e = pd;
        e.fragmentShader = nullptr;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        e = pd;
        e.topology = 9;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        e = pd;
        e.requiredFeatures = 0x100u;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        e = pd;
        e.attributes = nullptr;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        TdrawVertexAttribute bad = attr;
        e = pd;
        e.attributes = &bad;
        bad.location = 8; // the fake device has 8
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        bad = attr;
        bad.bufferSlot = 3; // no binding for it
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        bad = attr;
        bad.offset = 4; // 4 + 12 bytes in a 12-byte stride
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        bad = attr;
        bad.format = 99;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        TdrawVertexBinding badBind = bind;
        e = pd;
        e.bindings = &badBind;
        badBind.stride = 0;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        badBind.stride = 4096;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        TdrawUniformBlock blk = {nullptr, 0, 0};
        e = pd;
        e.uniformBlocks = &blk;
        e.uniformBlockCount = 1;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        blk.name = "Camera";
        blk.binding = 99;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
        blk.binding = 1;
        EXPECT(tdrawPipelineCreate(dev, &e, &pl), TDRAW_OK);
        tdrawPipelineDestroy(pl);
    }
    // a destroyed shader cannot be used for a new pipeline
    tdrawShaderDestroy(vs);
    EXPECT(tdrawPipelineCreate(dev, &pd, &pl), TDRAW_ERROR_INVALID_ARGUMENT);
    tdrawShaderDestroy(fs);
    tdrawBufferDestroy(b);
    tdrawBufferDestroy(nullptr);
    tdrawShaderDestroy(nullptr);
    tdrawPipelineDestroy(nullptr);
    tdrawDeviceDestroy(dev);
    tdrawDeviceDestroy(nullptr);

    // devices
    TdrawDevice d2 = nullptr;
    TdrawDeviceDesc dd{};
    dd.structSize = sizeof(dd);
    EXPECT(tdrawDeviceCreate(&dd, &d2),
           TDRAW_ERROR_NO_CONTEXT); // no GL context on this thread: the real device says so
    CHECK(d2 == nullptr);
    dd.flags = 0x80u;
    EXPECT(tdrawDeviceCreate(&dd, &d2), TDRAW_ERROR_INVALID_ARGUMENT);
    dd.flags = 0;
    TdrawCaps caps{};
    dd.fakeCaps = &caps;
    EXPECT(tdrawDeviceCreate(&dd, &d2), TDRAW_ERROR_INVALID_ARGUMENT); // fakeCaps without the flag
    EXPECT(tdrawDeviceCreate(nullptr, &d2), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawGetCaps(nullptr, &caps), TDRAW_ERROR_INVALID_ARGUMENT);
}

// ---- 5. the command list: capacity, ownership, what a submit refuses ----
static void testCommands() {
    Scene s = makeScene(makeDevice());
    Scene other = makeScene(makeDevice());
    // a list of 64 bytes holds exactly what fits: it says so and never grows
    TdrawCommands tiny = makeCommands(s.dev, 0, 64);
    int recorded = 0;
    while (tdrawCmdSetViewport(tiny, 0, 0, 1, 1) == TDRAW_OK)
        ++recorded;
    CHECK(recorded == 2); // 2 x (8 byte header + 16 byte payload) = 48, the third would need 72
    EXPECT(tdrawCmdSetViewport(tiny, 0, 0, 1, 1), TDRAW_ERROR_BUFFER_TOO_SMALL);
    EXPECT(tdrawCommandsReset(tiny), TDRAW_OK);
    EXPECT(tdrawCmdSetViewport(tiny, 0, 0, 1, 1), TDRAW_OK);
    tdrawCommandsDestroy(tiny);
    {
        TdrawCommandsDesc d{};
        d.structSize = sizeof(d);
        d.capacityBytes = 8;
        TdrawCommands c = nullptr;
        EXPECT(tdrawCommandsCreate(s.dev, &d, &c), TDRAW_ERROR_INVALID_ARGUMENT);
        d.capacityBytes = 0;
        d.flags = 0x8u;
        EXPECT(tdrawCommandsCreate(s.dev, &d, &c), TDRAW_ERROR_INVALID_ARGUMENT);
    }

    TdrawCommands c = makeCommands(s.dev);
    EXPECT(tdrawCmdBindPipeline(c, other.pipe), TDRAW_ERROR_INVALID_ARGUMENT); // another device's handle
    EXPECT(tdrawCmdBindVertexBuffer(c, 0, other.vb, 0), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdBindVertexBuffer(c, 0, s.ib, 0),
           TDRAW_ERROR_INVALID_ARGUMENT); // an index buffer is not a vertex buffer
    EXPECT(tdrawCmdBindVertexBuffer(c, 32, s.vb, 0), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdBindVertexBuffer(c, 0, s.vb, 37), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdBindIndexBuffer(c, s.vb, 0, TDRAW_INDEX_U16), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdBindIndexBuffer(c, s.ib, 0, 7), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdBindUniformBuffer(c, 0, s.vb, 0, 16),
           TDRAW_ERROR_INVALID_ARGUMENT); // not a uniform buffer
    EXPECT(tdrawCmdClear(c, 0, 0, 0, 0, 0, 0), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdClear(c, 0x10u, 0, 0, 0, 0, 0), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdDraw(c, 3, 0, 0, 0), TDRAW_ERROR_INVALID_ARGUMENT); // instanceCount 0
    EXPECT(tdrawCmdSetViewport(nullptr, 0, 0, 1, 1), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawCmdSetViewport(c, 0, 0, 70000, 1), TDRAW_ERROR_INVALID_ARGUMENT);

    // a list that is wrong runs nothing at all
    takeLog(s.dev);
    tdrawCmdClear(c, TDRAW_CLEAR_COLOR, 0, 0, 0, 1, 1);
    tdrawCmdDraw(c, 3, 1, 0, 0); // no pipeline bound
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(contains(tdrawGetLastErrorMessage(), "no pipeline") && takeLog(s.dev).empty());
    tdrawCommandsReset(c);
    tdrawCmdBindPipeline(c, s.instPipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0); // slot 1 (the per-instance binding) is not bound
    tdrawCmdDraw(c, 3, 1, 0, 0);
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(contains(tdrawGetLastErrorMessage(), "slot 1") && takeLog(s.dev).empty());
    tdrawCommandsReset(c);
    tdrawCmdBindPipeline(c, s.pipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdDrawIndexed(c, 3, 1, 0, 0, 0); // no index buffer
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(contains(tdrawGetLastErrorMessage(), "index buffer") && takeLog(s.dev).empty());
    // a resource destroyed after it was recorded: refused, and nothing ran (the first command is a valid
    // clear)
    tdrawCommandsReset(c);
    tdrawCmdClear(c, TDRAW_CLEAR_COLOR, 0, 0, 0, 1, 1);
    tdrawCmdBindPipeline(c, s.pipe);
    tdrawCmdBindVertexBuffer(c, 0, s.vb, 0);
    tdrawCmdDraw(c, 3, 1, 0, 0);
    takeLog(s.dev);
    TdrawBuffer doomed = s.vb;
    tdrawBufferDestroy(doomed);
    s.vb = nullptr;
    takeLog(s.dev);
    EXPECT(tdrawSubmit(s.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(contains(tdrawGetLastErrorMessage(), "destroyed") && takeLog(s.dev).empty());
    EXPECT(tdrawSubmit(other.dev, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT); // a list belongs to one device
    EXPECT(tdrawSubmit(nullptr, c, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    EXPECT(tdrawSubmit(s.dev, nullptr, nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    CHECK(contains(takeLog(s.dev), "begin") == false);

    tdrawCommandsDestroy(c);
    destroyScene(s);
    destroyScene(other);
}

// ---- 6. a lost context and the rebuild ----
static void testLossAndRebuild() {
    TdrawDevice dev = makeDevice();
    const float data[4] = {1, 2, 3, 4};
    TdrawBuffer shadowed = makeBuffer(dev, 16, TDRAW_BUFFER_VERTEX, TDRAW_BUFFER_SHADOW, data);
    TdrawBuffer plain = makeBuffer(dev, 16, TDRAW_BUFFER_VERTEX, 0, data);
    TdrawBuffer empty = makeBuffer(dev, 16, TDRAW_BUFFER_VERTEX); // never written: nothing to lose
    TdrawShader vs = makeShader(dev, TDRAW_SHADER_VERTEX, "v"),
                fs = makeShader(dev, TDRAW_SHADER_FRAGMENT, "f");
    TdrawVertexBinding bind = {0, 16, TDRAW_RATE_VERTEX, 0};
    TdrawVertexAttribute attr = {0, TDRAW_FORMAT_RGBA32_FLOAT, 0, 0};
    TdrawPipelineDesc pd{};
    pd.structSize = sizeof(pd);
    pd.vertexShader = vs;
    pd.fragmentShader = fs;
    pd.attributes = &attr;
    pd.attributeCount = 1;
    pd.bindings = &bind;
    pd.bindingCount = 1;
    TdrawPipeline pl = nullptr;
    EXPECT(tdrawPipelineCreate(dev, &pd, &pl), TDRAW_OK);
    tdrawShaderDestroy(vs); // the pipeline is rebuilt from what it kept, not from the shader handles
    tdrawShaderDestroy(fs);
    TdrawCommands c = makeCommands(dev);
    tdrawCmdBindPipeline(c, pl);
    tdrawCmdBindVertexBuffer(c, 0, shadowed, 0);
    tdrawCmdDraw(c, 1, 1, 0, 0);

    EXPECT(tdrawFrameBegin(dev, TESSERA_NULL_HANDLE), TDRAW_OK);
    EXPECT(tdrawSubmit(dev, c, nullptr), TDRAW_OK);
    EXPECT(tdrawFrameEnd(dev, TESSERA_NULL_HANDLE), TDRAW_OK);

    EXPECT(tdrawFakeLoseContext(dev), TDRAW_OK);
    EXPECT(tdrawFrameBegin(dev, TESSERA_NULL_HANDLE), TDRAW_ERROR_CONTEXT_LOST);
    EXPECT(tdrawFrameEnd(dev, TESSERA_NULL_HANDLE), TDRAW_ERROR_CONTEXT_LOST);
    EXPECT(tdrawSubmit(dev, c, nullptr), TDRAW_ERROR_CONTEXT_LOST);
    EXPECT(tdrawBufferUpdate(plain, 0, data, 16), TDRAW_ERROR_CONTEXT_LOST);
    TdrawBuffer nb = nullptr;
    TdrawBufferDesc bd{};
    bd.structSize = sizeof(bd);
    bd.size = 16;
    bd.usage = TDRAW_BUFFER_VERTEX;
    EXPECT(tdrawBufferCreate(dev, &bd, &nb), TDRAW_ERROR_CONTEXT_LOST);

    takeLog(dev);
    TesseraContext fresh = 5;
    uint32_t flags = 9;
    EXPECT(tdrawRecover(dev, TESSERA_NULL_HANDLE, &fresh, &flags), TDRAW_OK);
    CHECK(fresh == TESSERA_NULL_HANDLE && flags == 0); // the fake makes no context
    // every object is made again: buffers first (with the shadow's contents), then the pipeline from its kept
    // sources
    CHECK(
        takeLog(dev) ==
        "rebuild\ncreate_buffer 7 size=16 usage=1 data=1\ncreate_buffer 8 size=16 usage=1 data=0\n"
        "create_buffer 9 size=16 usage=1 data=0\ncreate_shader 10 stage=1\ncreate_shader 11 stage=2\n"
        "create_pipeline 12 vs=10 fs=11 attrs=1 bindings=1 blocks=0\ndestroy_shader 10\ndestroy_shader 11\n");
    int32_t lost = -1;
    EXPECT(tdrawBufferContentsLost(shadowed, &lost), TDRAW_OK);
    CHECK(lost == 0);
    EXPECT(tdrawBufferContentsLost(plain, &lost), TDRAW_OK);
    CHECK(lost == 1); // written, no shadow: the contents are gone and the caller is told
    EXPECT(tdrawBufferContentsLost(empty, &lost), TDRAW_OK);
    CHECK(lost == 0);
    EXPECT(tdrawBufferUpdate(plain, 0, data, 16), TDRAW_OK); // a whole-buffer upload clears it
    EXPECT(tdrawBufferContentsLost(plain, &lost), TDRAW_OK);
    CHECK(lost == 0);
    // the handles are the same, and the frame runs again
    EXPECT(tdrawFrameBegin(dev, TESSERA_NULL_HANDLE), TDRAW_OK);
    takeLog(dev);
    EXPECT(tdrawSubmit(dev, c, nullptr), TDRAW_OK);
    CHECK(contains(takeLog(dev),
                   "bind_pipeline 12\nbind_vertex_buffer slot=0 buffer=7 offset=0\ndraw 1 1 0 0\n"));
    // a rebuild by hand (the application made the new context itself)
    EXPECT(tdrawDeviceRebuild(dev), TDRAW_OK);
    EXPECT(tdrawFakeLoseContext(nullptr), TDRAW_ERROR_INVALID_ARGUMENT);

    tdrawCommandsDestroy(c);
    tdrawDeviceDestroy(dev); // frees what is left: two buffers, a pipeline, ... without a leak (checked by
                             // the sanitizer jobs)
}

static void testMisc() {
    int32_t major = -1, minor = -1, patch = -1;
    tdrawGetVersion(&major, &minor, &patch);
    CHECK(major == TDRAW_VERSION_MAJOR && minor == TDRAW_VERSION_MINOR && patch == TDRAW_VERSION_PATCH);
    CHECK(tdrawGetAbiVersion() == TDRAW_ABI_VERSION);
    TdrawBuildInfo bi{};
    bi.structSize = sizeof(bi);
    EXPECT(tdrawGetBuildInfo(&bi), TDRAW_OK);
    CHECK(bi.abiVersion == TDRAW_ABI_VERSION && (bi.features & TDRAW_BUILD_GL) &&
          (bi.features & TDRAW_BUILD_FAKE));
    EXPECT(tdrawGetBuildInfo(nullptr), TDRAW_ERROR_INVALID_ARGUMENT);
    for (TdrawResult r : {TDRAW_OK, TDRAW_ERROR_INVALID_ARGUMENT, TDRAW_ERROR_OUT_OF_MEMORY,
                          TDRAW_ERROR_UNSUPPORTED, TDRAW_ERROR_BUFFER_TOO_SMALL, TDRAW_ERROR_CONTEXT_LOST,
                          TDRAW_ERROR_SHADER_COMPILE, TDRAW_ERROR_NO_CONTEXT, TDRAW_ERROR_DEVICE, -99})
        CHECK(tdrawResultString(r) != nullptr && tdrawResultString(r)[0] != '\0');
    // a struct from an older caller (shorter) is read as far as it goes: fakeCaps with only the first fields
    TdrawCaps caps{};
    caps.structSize = 5 * sizeof(uint32_t); // up to and including `features`... plus one more field
    caps.versionMajor = 2;
    caps.features = TDRAW_FEATURE_INDEX_U32;
    caps.maxVertexAttributes = 99; // beyond the declared size: ignored
    TdrawDeviceDesc dd{};
    dd.structSize = sizeof(dd);
    dd.flags = TDRAW_DEVICE_FAKE;
    dd.fakeCaps = &caps;
    TdrawDevice dev = nullptr;
    EXPECT(tdrawDeviceCreate(&dd, &dev), TDRAW_OK);
    TdrawCaps got{};
    got.structSize = sizeof(got);
    EXPECT(tdrawGetCaps(dev, &got), TDRAW_OK);
    CHECK(got.features == TDRAW_FEATURE_INDEX_U32 && got.maxVertexAttributes == 0 && got.versionMajor == 2);
    tdrawDeviceDestroy(dev);
}

int main() {
    testTriangleAndInstanced();
    testExactLog();
    testFallbacks();
    testMissingFeatures();
    testValidation();
    testCommands();
    testLossAndRebuild();
    testMisc();
    std::printf("tdraw fake device: %d checks, %s\n", g_checks, g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
