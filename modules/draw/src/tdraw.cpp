// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// tdraw: the C API (docs/draw.md). Everything that is the same for the OpenGL device and the fake device
// lives here: argument checking, handles, the command list, the fallbacks, and rebuilding every resource from
// its description after a lost context. C++17 inside, nothing throws out of a call, and every call validates
// what a caller can get wrong before it touches the device.
#include "tdraw/tdraw.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <unordered_set>
#include <vector>

#include "backend.hpp"

using namespace tessera::draw;

namespace {

constexpr uint32_t kMaxSlots = 32;
constexpr uint32_t kMaxBufferSize = 1u << 30;
constexpr uint32_t kMaxStride = 2048;
constexpr uint32_t kKindBuffer = 0x42464652u, kKindShader = 0x53484452u, kKindPipeline = 0x504C4E45u;

thread_local char g_message[512];

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
TdrawResult
fail(TdrawResult r, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(g_message, sizeof(g_message), fmt, ap);
    va_end(ap);
    return r;
}
TdrawResult failStr(TdrawResult r, const std::string& s) {
    std::snprintf(g_message, sizeof(g_message), "%s", s.c_str());
    return r;
}

// Copies as much of a caller's struct as it says it has (its structSize) into a zeroed local one: a caller
// built against an older, shorter struct gets zero for the fields it does not know, and the library never
// reads past what the caller declared.
template <class T> bool readStruct(const T* in, T& out) {
    if (in == nullptr) {
        fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null pointer where a struct was expected");
        return false;
    }
    const uint32_t size = in->structSize;
    if (size < sizeof(uint32_t) * 2) {
        fail(TDRAW_ERROR_INVALID_ARGUMENT, "structSize %u is too small", size);
        return false;
    }
    out = T{};
    std::memcpy(&out, in, std::min<size_t>(size, sizeof(T)));
    out.structSize = static_cast<uint32_t>(sizeof(T));
    return true;
}

const char* const kFeatureNames[] = {"INSTANCING", "BASE_VERTEX", "BASE_INSTANCE", "INDEX_U32",
                                     "UNIFORM_BUFFER"};

std::string featureList(uint32_t bits) {
    std::string s;
    for (uint32_t i = 0; i < 5; ++i)
        if (bits & (1u << i)) {
            if (!s.empty())
                s += ", ";
            s += kFeatureNames[i];
        }
    return s;
}

} // namespace

struct TdrawDeviceImpl {
    std::unique_ptr<Backend> be;
    TdrawCaps caps{};
    uint32_t disabled = 0;
    bool fake = false;
    bool lost = false;
    std::unordered_set<const void*> live;
    std::vector<TdrawBufferImpl*> buffers; // in creation order, so a rebuild is the same every time
    std::vector<TdrawShaderImpl*> shaders;
    std::vector<TdrawPipelineImpl*> pipelines;
};
struct TdrawBufferImpl {
    uint32_t kind = kKindBuffer;
    TdrawDeviceImpl* dev = nullptr;
    uint32_t size = 0, usage = 0, flags = 0, id = 0;
    bool written = false, contentsLost = false;
    std::vector<uint8_t> shadow;
};
struct TdrawShaderImpl {
    uint32_t kind = kKindShader;
    TdrawDeviceImpl* dev = nullptr;
    uint32_t stage = 0, id = 0;
    std::string source;
};
struct TdrawPipelineImpl {
    uint32_t kind = kKindPipeline;
    TdrawDeviceImpl* dev = nullptr;
    uint32_t id = 0, skippedPreferred = 0;
    std::string vsSource, fsSource; // kept so a rebuild does not need the shader handles to be alive
    PipelineParams params;          // the backend ids in it are only valid while building
};
struct TdrawCommandsImpl {
    TdrawDeviceImpl* dev = nullptr;
    uint32_t flags = 0, capacity = 0;
    uint32_t count = 0;
    std::vector<uint8_t> data; // reserved to `capacity` once; recording never allocates
};

namespace {

#define TDRAW_GUARD(...)                                                                                     \
    try {                                                                                                    \
        __VA_ARGS__                                                                                          \
    } catch (const std::bad_alloc&) {                                                                        \
        return fail(TDRAW_ERROR_OUT_OF_MEMORY, "out of memory");                                             \
    } catch (...) {                                                                                          \
        return fail(TDRAW_ERROR_DEVICE, "an unexpected C++ exception");                                      \
    }

bool deviceOk(const TdrawDeviceImpl* d) {
    if (d == nullptr) {
        fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null device");
        return false;
    }
    return true;
}

bool isLive(const TdrawDeviceImpl* d, const void* p) {
    return p != nullptr && d->live.count(p) != 0;
}

// ---- the feature rules of a draw, used when recording and again when submitting (the caps may have changed
// in a rebuild) ----

TdrawResult checkDraw(const TdrawCaps& caps, bool allowFallback, bool indexed, uint32_t instanceCount,
                      uint32_t firstInstance, int32_t baseVertex, uint32_t indexType) {
    if (instanceCount == 0)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "instanceCount is 0 (use 1 for an ordinary draw)");
    if (instanceCount > 1 && !(caps.features & TDRAW_FEATURE_INSTANCING))
        return fail(TDRAW_ERROR_UNSUPPORTED,
                    "instanceCount %u needs INSTANCING, which this device lacks (no fallback)",
                    instanceCount);
    if (firstInstance != 0 && !(caps.features & TDRAW_FEATURE_BASE_INSTANCE) && !allowFallback)
        return fail(TDRAW_ERROR_UNSUPPORTED, "firstInstance needs BASE_INSTANCE, which this device lacks "
                                             "(TDRAW_COMMANDS_ALLOW_FALLBACK would emulate it)");
    if (indexed) {
        if (indexType == TDRAW_INDEX_U32 && !(caps.features & TDRAW_FEATURE_INDEX_U32))
            return fail(TDRAW_ERROR_UNSUPPORTED,
                        "32-bit indices need INDEX_U32, which this device lacks (no fallback)");
        if (baseVertex != 0 && !(caps.features & TDRAW_FEATURE_BASE_VERTEX) && !allowFallback)
            return fail(TDRAW_ERROR_UNSUPPORTED, "baseVertex needs BASE_VERTEX, which this device lacks "
                                                 "(TDRAW_COMMANDS_ALLOW_FALLBACK would emulate it)");
    }
    return TDRAW_OK;
}

// ---- the command list ----

enum Cmd : uint32_t {
    kClear = 1,
    kViewport,
    kPipeline,
    kVertexBuffer,
    kIndexBuffer,
    kUniformBuffer,
    kDraw,
    kDrawIndexed
};
struct CClear {
    uint32_t flags;
    float rgba[4], depth;
};
struct CViewport {
    int32_t x, y;
    uint32_t w, h;
};
struct CPipeline {
    TdrawPipelineImpl* p;
};
struct CVertexBuffer {
    uint32_t slot;
    TdrawBufferImpl* buffer;
    uint32_t offset;
};
struct CIndexBuffer {
    TdrawBufferImpl* buffer;
    uint32_t offset, type;
};
struct CUniformBuffer {
    uint32_t binding;
    TdrawBufferImpl* buffer;
    uint32_t offset, size;
};
struct CDraw {
    uint32_t vertexCount, instanceCount, firstVertex, firstInstance;
};
struct CDrawIndexed {
    uint32_t indexCount, instanceCount, firstIndex;
    int32_t baseVertex;
    uint32_t firstInstance;
};
struct Header {
    uint32_t type, size; // size: the payload
};

template <class T> TdrawResult record(TdrawCommandsImpl* c, Cmd type, const T& payload) {
    const size_t need = sizeof(Header) + sizeof(T);
    if (c->data.size() + need > c->capacity)
        return fail(TDRAW_ERROR_BUFFER_TOO_SMALL,
                    "the command list is full (%u bytes); make it larger or submit and reset", c->capacity);
    const Header h = {type, static_cast<uint32_t>(sizeof(T))};
    const size_t at = c->data.size();
    c->data.resize(at + need); // within the reserved capacity: no allocation
    std::memcpy(c->data.data() + at, &h, sizeof(h));
    std::memcpy(c->data.data() + at + sizeof(h), &payload, sizeof(T));
    ++c->count;
    return TDRAW_OK;
}

bool commandsOk(const TdrawCommandsImpl* c) {
    if (c == nullptr) {
        fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null command list");
        return false;
    }
    return true;
}
bool bufferOfDevice(const TdrawBufferImpl* b, const TdrawDeviceImpl* d) {
    if (b == nullptr || b->kind != kKindBuffer || b->dev != d) {
        fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null buffer, or one from another device");
        return false;
    }
    return true;
}

// ---- running a list ----

struct Bound {
    TdrawBufferImpl* buffer = nullptr;
    uint32_t offset = 0;
};

// Walks the list. With execute == false it only checks (handles alive, a pipeline bound, every buffer a draw
// reads bound, the device still able), so that a list that is wrong runs nothing; with true it does the same
// walk and calls the device.
TdrawResult run(TdrawDeviceImpl* dev, const TdrawCommandsImpl* c, bool execute, TdrawSubmitInfo& info) {
    Backend& be = *dev->be;
    const bool allow = (c->flags & TDRAW_COMMANDS_ALLOW_FALLBACK) != 0;
    TdrawPipelineImpl* pipe = nullptr;
    Bound vb[kMaxSlots];
    Bound ib;
    uint32_t ibType = 0;
    info.commandCount = 0;
    info.drawCalls = 0;
    info.fallbacksTaken = 0;
    size_t at = 0;
    while (at + sizeof(Header) <= c->data.size()) {
        Header h;
        std::memcpy(&h, c->data.data() + at, sizeof(h));
        const uint8_t* payload = c->data.data() + at + sizeof(h);
        at += sizeof(h) + h.size;
        ++info.commandCount;
        switch (h.type) {
        case kClear: {
            CClear p;
            std::memcpy(&p, payload, sizeof(p));
            if (execute)
                be.clear(p.flags, p.rgba, p.depth);
            break;
        }
        case kViewport: {
            CViewport p;
            std::memcpy(&p, payload, sizeof(p));
            if (execute)
                be.setViewport(p.x, p.y, p.w, p.h);
            break;
        }
        case kPipeline: {
            CPipeline p;
            std::memcpy(&p, payload, sizeof(p));
            if (!isLive(dev, p.p))
                return fail(TDRAW_ERROR_INVALID_ARGUMENT, "command %u binds a pipeline that was destroyed",
                            info.commandCount);
            pipe = p.p;
            if (execute)
                be.bindPipeline(pipe->id);
            break;
        }
        case kVertexBuffer: {
            CVertexBuffer p;
            std::memcpy(&p, payload, sizeof(p));
            if (!isLive(dev, p.buffer))
                return fail(TDRAW_ERROR_INVALID_ARGUMENT, "command %u binds a buffer that was destroyed",
                            info.commandCount);
            vb[p.slot] = {p.buffer, p.offset};
            if (execute)
                be.bindVertexBuffer(p.slot, p.buffer->id, p.offset);
            break;
        }
        case kIndexBuffer: {
            CIndexBuffer p;
            std::memcpy(&p, payload, sizeof(p));
            if (!isLive(dev, p.buffer))
                return fail(TDRAW_ERROR_INVALID_ARGUMENT, "command %u binds a buffer that was destroyed",
                            info.commandCount);
            ib = {p.buffer, p.offset};
            ibType = p.type;
            if (execute)
                be.bindIndexBuffer(p.buffer->id, p.offset, p.type);
            break;
        }
        case kUniformBuffer: {
            CUniformBuffer p;
            std::memcpy(&p, payload, sizeof(p));
            if (!isLive(dev, p.buffer))
                return fail(TDRAW_ERROR_INVALID_ARGUMENT, "command %u binds a buffer that was destroyed",
                            info.commandCount);
            if (p.binding >= dev->caps.maxUniformBindings)
                return fail(TDRAW_ERROR_UNSUPPORTED, "uniform binding %u is not below this device's limit %u",
                            p.binding, dev->caps.maxUniformBindings);
            if (execute)
                be.bindUniformBuffer(p.binding, p.buffer->id, p.offset, p.size);
            break;
        }
        case kDraw:
        case kDrawIndexed: {
            const bool indexed = h.type == kDrawIndexed;
            CDraw d{};
            CDrawIndexed di{};
            if (indexed)
                std::memcpy(&di, payload, sizeof(di));
            else
                std::memcpy(&d, payload, sizeof(d));
            const uint32_t instances = indexed ? di.instanceCount : d.instanceCount;
            const uint32_t firstInstance = indexed ? di.firstInstance : d.firstInstance;
            const int32_t baseVertex = indexed ? di.baseVertex : 0;
            if (pipe == nullptr)
                return fail(TDRAW_ERROR_INVALID_ARGUMENT, "command %u draws with no pipeline bound",
                            info.commandCount);
            if (indexed && ib.buffer == nullptr)
                return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                            "command %u draws indexed with no index buffer bound", info.commandCount);
            const TdrawResult r =
                checkDraw(dev->caps, allow, indexed, instances, firstInstance, baseVertex, ibType);
            if (r != TDRAW_OK)
                return r;
            for (const TdrawVertexBinding& b : pipe->params.bindings)
                if (vb[b.slot].buffer == nullptr)
                    return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                                "command %u draws but vertex buffer slot %u is not bound", info.commandCount,
                                b.slot);
            // A base vertex or a first instance the device cannot do: move the offsets of the bindings it
            // applies to. (The index values are not touched, so 16-bit indices stay 16-bit.)
            const bool emulateVertex =
                indexed && baseVertex != 0 && !(dev->caps.features & TDRAW_FEATURE_BASE_VERTEX);
            const bool emulateInstance =
                firstInstance != 0 && !(dev->caps.features & TDRAW_FEATURE_BASE_INSTANCE);
            std::pair<uint32_t, uint32_t> shifted[kMaxSlots]; // slot, original offset
            uint32_t shiftedCount = 0;
            if (emulateVertex || emulateInstance) {
                for (const TdrawVertexBinding& b : pipe->params.bindings) {
                    const bool perInstance = b.inputRate == TDRAW_RATE_INSTANCE;
                    const int64_t steps = perInstance
                                              ? static_cast<int64_t>(emulateInstance ? firstInstance : 0)
                                              : static_cast<int64_t>(emulateVertex ? baseVertex : 0);
                    if (steps == 0)
                        continue;
                    const int64_t moved =
                        static_cast<int64_t>(vb[b.slot].offset) + steps * static_cast<int64_t>(b.stride);
                    if (moved < 0 || moved > static_cast<int64_t>(UINT32_MAX))
                        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                                    "command %u: the emulated base vertex or first instance moves slot %u's "
                                    "offset out of range",
                                    info.commandCount, b.slot);
                    shifted[shiftedCount++] = {b.slot, vb[b.slot].offset};
                    if (execute)
                        be.bindVertexBuffer(b.slot, vb[b.slot].buffer->id, static_cast<uint32_t>(moved));
                }
                if (emulateVertex)
                    info.fallbacksTaken |= TDRAW_FEATURE_BASE_VERTEX;
                if (emulateInstance)
                    info.fallbacksTaken |= TDRAW_FEATURE_BASE_INSTANCE;
            }
            if (execute) {
                if (indexed)
                    be.drawIndexed(di.indexCount, di.instanceCount, di.firstIndex,
                                   emulateVertex ? 0 : baseVertex, emulateInstance ? 0 : firstInstance);
                else
                    be.draw(d.vertexCount, d.instanceCount, d.firstVertex,
                            emulateInstance ? 0 : firstInstance);
                for (uint32_t i = 0; i < shiftedCount; ++i)
                    be.bindVertexBuffer(shifted[i].first, vb[shifted[i].first].buffer->id, shifted[i].second);
            }
            ++info.drawCalls;
            break;
        }
        default:
            return fail(TDRAW_ERROR_DEVICE, "a corrupt command list (type %u)", h.type);
        }
    }
    return TDRAW_OK;
}

// ---- making and remaking the device's own objects from their descriptions ----

TdrawResult makeBackendBuffer(TdrawDeviceImpl* dev, TdrawBufferImpl* b, const void* data) {
    std::string err;
    const BufferParams p = {b->size, b->usage, b->flags, data};
    const TdrawResult r = dev->be->createBuffer(p, b->id, err);
    return r == TDRAW_OK ? r : failStr(r, err);
}

TdrawResult makeBackendPipeline(TdrawDeviceImpl* dev, TdrawPipelineImpl* pl, uint32_t vs, uint32_t fs) {
    PipelineParams p = pl->params;
    p.vertexShader = vs;
    p.fragmentShader = fs;
    std::string err;
    const TdrawResult r = dev->be->createPipeline(p, pl->id, err);
    return r == TDRAW_OK ? r : failStr(r, err);
}

// The pipeline again from the sources it keeps: compile both stages, link, drop the stages.
TdrawResult remakePipeline(TdrawDeviceImpl* dev, TdrawPipelineImpl* pl) {
    std::string err;
    uint32_t vs = 0, fs = 0;
    TdrawResult r = dev->be->createShader(TDRAW_SHADER_VERTEX, pl->vsSource, vs, err);
    if (r == TDRAW_OK)
        r = dev->be->createShader(TDRAW_SHADER_FRAGMENT, pl->fsSource, fs, err);
    if (r != TDRAW_OK) {
        if (vs != 0)
            dev->be->destroyShader(vs);
        return failStr(r, err);
    }
    r = makeBackendPipeline(dev, pl, vs, fs);
    dev->be->destroyShader(vs);
    dev->be->destroyShader(fs);
    return r;
}

TdrawResult rebuildAll(TdrawDeviceImpl* dev) {
    std::string err;
    TdrawCaps caps{};
    TdrawResult r = dev->be->rebuild(caps, err);
    if (r != TDRAW_OK)
        return failStr(r, err);
    caps.features &= TDRAW_FEATURES_KNOWN & ~dev->disabled;
    dev->caps = caps;
    for (TdrawBufferImpl* b : dev->buffers) {
        const bool haveShadow = (b->flags & TDRAW_BUFFER_SHADOW) != 0;
        r = makeBackendBuffer(dev, b, haveShadow ? b->shadow.data() : nullptr);
        if (r != TDRAW_OK)
            return r;
        b->contentsLost = b->written && !haveShadow;
    }
    for (TdrawShaderImpl* s : dev->shaders) {
        r = dev->be->createShader(s->stage, s->source, s->id, err);
        if (r != TDRAW_OK)
            return failStr(r, err);
    }
    for (TdrawPipelineImpl* p : dev->pipelines) {
        r = remakePipeline(dev, p);
        if (r != TDRAW_OK)
            return r;
    }
    dev->lost = false;
    return TDRAW_OK;
}

void destroyAll(TdrawDeviceImpl* dev) {
    for (TdrawPipelineImpl* p : dev->pipelines) {
        dev->be->destroyPipeline(p->id);
        delete p;
    }
    for (TdrawShaderImpl* s : dev->shaders) {
        dev->be->destroyShader(s->id);
        delete s;
    }
    for (TdrawBufferImpl* b : dev->buffers) {
        dev->be->destroyBuffer(b->id);
        delete b;
    }
    dev->pipelines.clear();
    dev->shaders.clear();
    dev->buffers.clear();
    dev->live.clear();
}

uint32_t formatSize(uint32_t f) {
    switch (f) {
    case TDRAW_FORMAT_R32_FLOAT:
        return 4;
    case TDRAW_FORMAT_RG32_FLOAT:
        return 8;
    case TDRAW_FORMAT_RGB32_FLOAT:
        return 12;
    case TDRAW_FORMAT_RGBA32_FLOAT:
        return 16;
    case TDRAW_FORMAT_RGBA8_UNORM:
        return 4;
    default:
        return 0;
    }
}

bool lostCheck(const TdrawDeviceImpl* dev) {
    if (dev->lost) {
        fail(TDRAW_ERROR_CONTEXT_LOST, "the context is lost: call tdrawRecover");
        return true;
    }
    return false;
}

TdrawResult checkLost(TdrawDeviceImpl* dev, TesseraContext context) {
    if (!dev->fake && context != TESSERA_NULL_HANDLE) {
        int32_t lost = 0;
        if (tesseraIsContextLost(context, &lost, nullptr) == TESSERA_SUCCESS && lost)
            dev->lost = true;
    }
    return dev->lost ? fail(TDRAW_ERROR_CONTEXT_LOST, "the context is lost: call tdrawRecover") : TDRAW_OK;
}

} // namespace

extern "C" {

const char* TDRAW_CALL tdrawResultString(TdrawResult r) {
    switch (r) {
    case TDRAW_OK:
        return "OK";
    case TDRAW_ERROR_INVALID_ARGUMENT:
        return "INVALID_ARGUMENT";
    case TDRAW_ERROR_OUT_OF_MEMORY:
        return "OUT_OF_MEMORY";
    case TDRAW_ERROR_UNSUPPORTED:
        return "UNSUPPORTED";
    case TDRAW_ERROR_BUFFER_TOO_SMALL:
        return "BUFFER_TOO_SMALL";
    case TDRAW_ERROR_CONTEXT_LOST:
        return "CONTEXT_LOST";
    case TDRAW_ERROR_SHADER_COMPILE:
        return "SHADER_COMPILE";
    case TDRAW_ERROR_NO_CONTEXT:
        return "NO_CONTEXT";
    case TDRAW_ERROR_DEVICE:
        return "DEVICE";
    default:
        return "UNKNOWN";
    }
}

const char* TDRAW_CALL tdrawGetLastErrorMessage(void) {
    return g_message;
}

void TDRAW_CALL tdrawGetVersion(int32_t* major, int32_t* minor, int32_t* patch) {
    if (major)
        *major = TDRAW_VERSION_MAJOR;
    if (minor)
        *minor = TDRAW_VERSION_MINOR;
    if (patch)
        *patch = TDRAW_VERSION_PATCH;
}

int32_t TDRAW_CALL tdrawGetAbiVersion(void) {
    return TDRAW_ABI_VERSION;
}

TdrawResult TDRAW_CALL tdrawGetBuildInfo(TdrawBuildInfo* outInfo) {
    if (outInfo == nullptr || outInfo->structSize < 3 * sizeof(uint32_t))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null or too small TdrawBuildInfo");
    TdrawBuildInfo info{};
    info.structSize = static_cast<uint32_t>(sizeof(info));
    info.abiVersion = TDRAW_ABI_VERSION;
    info.features = TDRAW_BUILD_GL | TDRAW_BUILD_FAKE;
    std::memcpy(outInfo, &info, std::min<size_t>(outInfo->structSize, sizeof(info)));
    return TDRAW_OK;
}

const char* TDRAW_CALL tdrawFeatureName(uint32_t feature) {
    for (uint32_t i = 0; i < 5; ++i)
        if (feature == (1u << i))
            return kFeatureNames[i];
    return "?";
}

/* ---- device ---- */

TdrawResult TDRAW_CALL tdrawDeviceCreate(const TdrawDeviceDesc* desc, TdrawDevice* outDevice) {
    if (outDevice == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "outDevice is null");
    *outDevice = nullptr;
    TdrawDeviceDesc d;
    if (!readStruct(desc, d))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (d.flags & ~TDRAW_DEVICE_FAKE)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "unknown device flags 0x%x", d.flags & ~TDRAW_DEVICE_FAKE);
    if (!(d.flags & TDRAW_DEVICE_FAKE) && d.fakeCaps != nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "fakeCaps without TDRAW_DEVICE_FAKE");
    TDRAW_GUARD({
        auto dev = std::make_unique<TdrawDeviceImpl>();
        dev->fake = (d.flags & TDRAW_DEVICE_FAKE) != 0;
        dev->be = dev->fake ? makeFakeBackend() : makeGlBackend();
        dev->disabled = d.disableFeatures;
        std::string err;
        const TdrawResult r = dev->be->init(d, dev->caps, err);
        if (r != TDRAW_OK)
            return failStr(r, err);
        dev->caps.features &= TDRAW_FEATURES_KNOWN & ~dev->disabled;
        *outDevice = dev.release();
        return TDRAW_OK;
    })
}

void TDRAW_CALL tdrawDeviceDestroy(TdrawDevice device) {
    if (device == nullptr)
        return;
    try {
        const bool canDelete = !device->fake && tesseraGetCurrentContext() != TESSERA_NULL_HANDLE;
        if (!device->fake && !canDelete) {
            // No context to delete in: the objects go with it. Free our records only.
            for (auto* p : device->pipelines)
                delete p;
            for (auto* s : device->shaders)
                delete s;
            for (auto* b : device->buffers)
                delete b;
        } else {
            destroyAll(device);
        }
        device->be->shutdown(canDelete || device->fake);
    } catch (...) {
    }
    delete device;
}

TdrawResult TDRAW_CALL tdrawGetCaps(TdrawDevice device, TdrawCaps* outCaps) {
    if (!deviceOk(device) || outCaps == nullptr || outCaps->structSize < 2 * sizeof(uint32_t))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null device or a null or too small TdrawCaps");
    std::memcpy(outCaps, &device->caps, std::min<size_t>(outCaps->structSize, sizeof(TdrawCaps)));
    return TDRAW_OK;
}

TdrawResult TDRAW_CALL tdrawExplainFeature(TdrawDevice device, uint32_t feature, char* out, uint32_t capacity,
                                           uint32_t* outNeeded) {
    if (!deviceOk(device) || outNeeded == nullptr || (capacity > 0 && out == nullptr))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null device, outNeeded or output");
    uint32_t index = 99;
    for (uint32_t i = 0; i < 5; ++i)
        if (feature == (1u << i))
            index = i;
    if (index == 99)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "0x%x is not one feature bit", feature);
    const TdrawCaps& c = device->caps;
    const char* api =
        c.api == TDRAW_API_GLES ? "OpenGL ES" : (c.api == TDRAW_API_FAKE ? "the fake device" : "OpenGL");
    std::string text = std::string(kFeatureNames[index]) + ": ";
    if (c.features & feature) {
        text += std::string("supported natively by this device (") + api + " " +
                std::to_string(c.versionMajor) + "." + std::to_string(c.versionMinor) + ").";
    } else {
        text += std::string("not available on this device (") + api + " " + std::to_string(c.versionMajor) +
                "." + std::to_string(c.versionMinor) +
                (device->disabled & feature ? ", turned off by disableFeatures" : "") + "). ";
        if (feature == TDRAW_FEATURE_BASE_VERTEX)
            text += "With TDRAW_COMMANDS_ALLOW_FALLBACK a draw with a baseVertex is emulated by moving the "
                    "vertex buffer offsets; "
                    "without it the call fails. Or use a device with OpenGL 3.2 or OpenGL ES 3.2.";
        else if (feature == TDRAW_FEATURE_BASE_INSTANCE)
            text += "With TDRAW_COMMANDS_ALLOW_FALLBACK a draw with a firstInstance is emulated by moving "
                    "the instance-rate vertex "
                    "buffer offsets; without it the call fails. Or use a device with OpenGL 4.2.";
        else
            text += "There is no fallback: change the content (no instancing, no 32-bit indices, no uniform "
                    "buffers) or use a "
                    "device with OpenGL 3.3 or OpenGL ES 3.0 and the feature turned on.";
    }
    *outNeeded = static_cast<uint32_t>(text.size() + 1);
    if (capacity < *outNeeded) {
        if (capacity > 0) {
            std::memcpy(out, text.c_str(), capacity - 1);
            out[capacity - 1] = '\0';
        }
        return fail(TDRAW_ERROR_BUFFER_TOO_SMALL, "the text needs %u bytes", *outNeeded);
    }
    std::memcpy(out, text.c_str(), text.size() + 1);
    return TDRAW_OK;
}

/* ---- buffers ---- */

TdrawResult TDRAW_CALL tdrawBufferCreate(TdrawDevice device, const TdrawBufferDesc* desc,
                                         TdrawBuffer* outBuffer) {
    if (outBuffer == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "outBuffer is null");
    *outBuffer = nullptr;
    TdrawBufferDesc d;
    if (!deviceOk(device) || !readStruct(desc, d))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    const uint32_t knownUsage = TDRAW_BUFFER_VERTEX | TDRAW_BUFFER_INDEX | TDRAW_BUFFER_UNIFORM;
    if (d.size == 0 || d.size > kMaxBufferSize)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "buffer size %u is not 1 .. 2^30", d.size);
    if (d.usage == 0 || (d.usage & ~knownUsage) != 0)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "usage 0x%x is empty or has unknown bits", d.usage);
    if ((d.flags & ~(TDRAW_BUFFER_DYNAMIC | TDRAW_BUFFER_SHADOW)) != 0)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "unknown buffer flags 0x%x", d.flags);
    if ((d.usage & TDRAW_BUFFER_UNIFORM) && !(device->caps.features & TDRAW_FEATURE_UNIFORM_BUFFER))
        return fail(TDRAW_ERROR_UNSUPPORTED,
                    "TDRAW_BUFFER_UNIFORM needs UNIFORM_BUFFER, which this device lacks (no fallback)");
    TDRAW_GUARD({
        auto b = std::make_unique<TdrawBufferImpl>();
        b->dev = device;
        b->size = d.size;
        b->usage = d.usage;
        b->flags = d.flags;
        b->written = d.initialData != nullptr;
        if (d.flags & TDRAW_BUFFER_SHADOW) {
            b->shadow.assign(d.size, 0);
            if (d.initialData != nullptr)
                std::memcpy(b->shadow.data(), d.initialData, d.size);
        }
        const TdrawResult r = makeBackendBuffer(device, b.get(), d.initialData);
        if (r != TDRAW_OK)
            return r;
        device->live.insert(b.get());
        device->buffers.push_back(b.get());
        *outBuffer = b.release();
        return TDRAW_OK;
    })
}

void TDRAW_CALL tdrawBufferDestroy(TdrawBuffer buffer) {
    if (buffer == nullptr)
        return;
    TdrawDeviceImpl* dev = buffer->dev;
    if (!isLive(dev, buffer))
        return; // already destroyed with its device
    if (!dev->lost)
        dev->be->destroyBuffer(buffer->id);
    dev->live.erase(buffer);
    dev->buffers.erase(std::find(dev->buffers.begin(), dev->buffers.end(), buffer));
    delete buffer;
}

TdrawResult TDRAW_CALL tdrawBufferUpdate(TdrawBuffer buffer, uint32_t offset, const void* data,
                                         uint32_t size) {
    if (buffer == nullptr || buffer->kind != kKindBuffer || data == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null buffer or data");
    if (static_cast<uint64_t>(offset) + size > buffer->size)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                    "the update (%u + %u bytes) is past the end of the %u-byte buffer", offset, size,
                    buffer->size);
    if (lostCheck(buffer->dev))
        return TDRAW_ERROR_CONTEXT_LOST;
    if (size == 0)
        return TDRAW_OK;
    const TdrawResult r = buffer->dev->be->updateBuffer(buffer->id, offset, data, size);
    if (r != TDRAW_OK)
        return fail(r, "the driver refused the buffer update");
    if (buffer->flags & TDRAW_BUFFER_SHADOW)
        std::memcpy(buffer->shadow.data() + offset, data, size);
    buffer->written = true;
    if (offset == 0 && size == buffer->size)
        buffer->contentsLost = false;
    return TDRAW_OK;
}

TdrawResult TDRAW_CALL tdrawBufferContentsLost(TdrawBuffer buffer, int32_t* outLost) {
    if (buffer == nullptr || buffer->kind != kKindBuffer || outLost == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null buffer or outLost");
    *outLost = buffer->contentsLost ? 1 : 0;
    return TDRAW_OK;
}

/* ---- shaders and pipelines ---- */

TdrawResult TDRAW_CALL tdrawShaderCreate(TdrawDevice device, const TdrawShaderDesc* desc,
                                         TdrawShader* outShader) {
    if (outShader == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "outShader is null");
    *outShader = nullptr;
    TdrawShaderDesc d;
    if (!deviceOk(device) || !readStruct(desc, d))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    if (d.stage != TDRAW_SHADER_VERTEX && d.stage != TDRAW_SHADER_FRAGMENT)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "stage %u is neither vertex nor fragment", d.stage);
    if (d.language != TDRAW_SHADER_GLSL)
        return fail(TDRAW_ERROR_UNSUPPORTED, "shader language %u: only GLSL is supported", d.language);
    if (d.source == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "the shader source is null");
    TDRAW_GUARD({
        auto s = std::make_unique<TdrawShaderImpl>();
        s->dev = device;
        s->stage = d.stage;
        s->source = d.sourceLength != 0 ? std::string(d.source, d.sourceLength) : std::string(d.source);
        if (s->source.empty())
            return fail(TDRAW_ERROR_INVALID_ARGUMENT, "the shader source is empty");
        std::string err;
        const TdrawResult r = device->be->createShader(d.stage, s->source, s->id, err);
        if (r != TDRAW_OK)
            return failStr(r, err);
        device->live.insert(s.get());
        device->shaders.push_back(s.get());
        *outShader = s.release();
        return TDRAW_OK;
    })
}

void TDRAW_CALL tdrawShaderDestroy(TdrawShader shader) {
    if (shader == nullptr)
        return;
    TdrawDeviceImpl* dev = shader->dev;
    if (!isLive(dev, shader))
        return;
    if (!dev->lost)
        dev->be->destroyShader(shader->id);
    dev->live.erase(shader);
    dev->shaders.erase(std::find(dev->shaders.begin(), dev->shaders.end(), shader));
    delete shader;
}

TdrawResult TDRAW_CALL tdrawPipelineCreate(TdrawDevice device, const TdrawPipelineDesc* desc,
                                           TdrawPipeline* outPipeline) {
    if (outPipeline == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "outPipeline is null");
    *outPipeline = nullptr;
    TdrawPipelineDesc d;
    if (!deviceOk(device) || !readStruct(desc, d))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    const TdrawCaps& caps = device->caps;
    if (!isLive(device, d.vertexShader) || d.vertexShader->stage != TDRAW_SHADER_VERTEX)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "vertexShader is not a live vertex shader of this device");
    if (!isLive(device, d.fragmentShader) || d.fragmentShader->stage != TDRAW_SHADER_FRAGMENT)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                    "fragmentShader is not a live fragment shader of this device");
    if ((d.attributeCount > 0 && d.attributes == nullptr) || (d.bindingCount > 0 && d.bindings == nullptr) ||
        (d.uniformBlockCount > 0 && d.uniformBlocks == nullptr))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a count is not 0 but its array is null");
    if (d.attributeCount > kMaxSlots || d.bindingCount > kMaxSlots || d.uniformBlockCount > kMaxSlots)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "more than %u attributes, bindings or uniform blocks",
                    kMaxSlots);
    if (d.topology > TDRAW_TOPOLOGY_POINTS || d.cullMode > TDRAW_CULL_FRONT || d.frontFace > TDRAW_FRONT_CW ||
        d.depthCompare > TDRAW_COMPARE_NEVER || d.depthWrite > 1 || d.blendEnable > 1 ||
        d.srcColor > TDRAW_BLEND_DST_COLOR || d.dstColor > TDRAW_BLEND_DST_COLOR ||
        d.srcAlpha > TDRAW_BLEND_DST_COLOR || d.dstAlpha > TDRAW_BLEND_DST_COLOR ||
        d.colorOp > TDRAW_BLEND_OP_REVERSE_SUBTRACT || d.alphaOp > TDRAW_BLEND_OP_REVERSE_SUBTRACT)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a pipeline state value is out of range");
    if ((d.requiredFeatures | d.preferredFeatures) & ~TDRAW_FEATURES_KNOWN)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "requiredFeatures or preferredFeatures has an unknown bit");
    if (d.flags & ~TDRAW_PIPELINE_ALLOW_FALLBACK)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "unknown pipeline flags 0x%x", d.flags);

    uint32_t bindingMask = 0, needed = d.requiredFeatures;
    for (uint32_t i = 0; i < d.bindingCount; ++i) {
        const TdrawVertexBinding& b = d.bindings[i];
        if (b.slot >= kMaxSlots || (bindingMask & (1u << b.slot)) != 0 || b.stride == 0 ||
            b.stride > kMaxStride || b.inputRate > TDRAW_RATE_INSTANCE)
            return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                        "binding %u is invalid (slot below %u and unique, stride 1 .. %u, rate 0 or 1)", i,
                        kMaxSlots, kMaxStride);
        bindingMask |= 1u << b.slot;
        if (b.inputRate == TDRAW_RATE_INSTANCE)
            needed |= TDRAW_FEATURE_INSTANCING;
    }
    uint32_t locationMask = 0;
    for (uint32_t i = 0; i < d.attributeCount; ++i) {
        const TdrawVertexAttribute& a = d.attributes[i];
        const uint32_t size = formatSize(a.format);
        if (size == 0 || a.location >= caps.maxVertexAttributes || (locationMask & (1u << a.location)) != 0)
            return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                        "attribute %u is invalid (a known format, a unique location below %u)", i,
                        caps.maxVertexAttributes);
        locationMask |= 1u << a.location;
        if (a.bufferSlot >= kMaxSlots || (bindingMask & (1u << a.bufferSlot)) == 0)
            return fail(TDRAW_ERROR_INVALID_ARGUMENT, "attribute %u reads slot %u, which has no binding", i,
                        a.bufferSlot);
        uint32_t stride = 0;
        for (uint32_t k = 0; k < d.bindingCount; ++k)
            if (d.bindings[k].slot == a.bufferSlot)
                stride = d.bindings[k].stride;
        if (static_cast<uint64_t>(a.offset) + size > stride)
            return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                        "attribute %u (offset %u, %u bytes) does not fit in its binding's stride %u", i,
                        a.offset, size, stride);
    }
    std::vector<std::pair<std::string, uint32_t>> blocks;
    for (uint32_t i = 0; i < d.uniformBlockCount; ++i) {
        const TdrawUniformBlock& u = d.uniformBlocks[i];
        if (u.name == nullptr || u.name[0] == '\0' || std::strlen(u.name) > 63)
            return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                        "uniform block %u has no name, or one over 63 characters", i);
        needed |= TDRAW_FEATURE_UNIFORM_BUFFER;
        if (u.binding >= caps.maxUniformBindings && (caps.features & TDRAW_FEATURE_UNIFORM_BUFFER))
            return fail(TDRAW_ERROR_INVALID_ARGUMENT, "uniform block '%s': binding %u is not below %u",
                        u.name, u.binding, caps.maxUniformBindings);
        blocks.emplace_back(u.name, u.binding);
    }
    if (const uint32_t missing = needed & ~caps.features)
        return fail(
            TDRAW_ERROR_UNSUPPORTED,
            "the pipeline needs %s, which this device lacks (no fallback; tdrawExplainFeature says more)",
            featureList(missing).c_str());
    TDRAW_GUARD({
        auto p = std::make_unique<TdrawPipelineImpl>();
        p->dev = device;
        p->vsSource = d.vertexShader->source;
        p->fsSource = d.fragmentShader->source;
        p->skippedPreferred = d.preferredFeatures & ~caps.features;
        PipelineParams& pp = p->params;
        pp.attributes.assign(d.attributes, d.attributes + d.attributeCount);
        pp.bindings.assign(d.bindings, d.bindings + d.bindingCount);
        pp.uniformBlocks = std::move(blocks);
        pp.topology = d.topology;
        pp.cullMode = d.cullMode;
        pp.frontFace = d.frontFace;
        pp.depthCompare = d.depthCompare;
        pp.depthWrite = d.depthWrite;
        pp.blendEnable = d.blendEnable;
        pp.srcColor = d.srcColor;
        pp.dstColor = d.dstColor;
        pp.colorOp = d.colorOp;
        pp.srcAlpha = d.srcAlpha;
        pp.dstAlpha = d.dstAlpha;
        pp.alphaOp = d.alphaOp;
        const TdrawResult r = makeBackendPipeline(device, p.get(), d.vertexShader->id, d.fragmentShader->id);
        if (r != TDRAW_OK)
            return r;
        device->live.insert(p.get());
        device->pipelines.push_back(p.get());
        *outPipeline = p.release();
        return TDRAW_OK;
    })
}

void TDRAW_CALL tdrawPipelineDestroy(TdrawPipeline pipeline) {
    if (pipeline == nullptr)
        return;
    TdrawDeviceImpl* dev = pipeline->dev;
    if (!isLive(dev, pipeline))
        return;
    if (!dev->lost)
        dev->be->destroyPipeline(pipeline->id);
    dev->live.erase(pipeline);
    dev->pipelines.erase(std::find(dev->pipelines.begin(), dev->pipelines.end(), pipeline));
    delete pipeline;
}

TdrawResult TDRAW_CALL tdrawPipelineGetInfo(TdrawPipeline pipeline, TdrawPipelineInfo* outInfo) {
    if (pipeline == nullptr || pipeline->kind != kKindPipeline || outInfo == nullptr ||
        outInfo->structSize < 2 * sizeof(uint32_t))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null pipeline or a null or too small TdrawPipelineInfo");
    TdrawPipelineInfo info{};
    info.structSize = static_cast<uint32_t>(sizeof(info));
    info.skippedPreferred = pipeline->skippedPreferred;
    std::memcpy(outInfo, &info, std::min<size_t>(outInfo->structSize, sizeof(info)));
    return TDRAW_OK;
}

/* ---- commands ---- */

TdrawResult TDRAW_CALL tdrawCommandsCreate(TdrawDevice device, const TdrawCommandsDesc* desc,
                                           TdrawCommands* outCommands) {
    if (outCommands == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "outCommands is null");
    *outCommands = nullptr;
    TdrawCommandsDesc d;
    if (!deviceOk(device) || !readStruct(desc, d))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (d.flags & ~TDRAW_COMMANDS_ALLOW_FALLBACK)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "unknown command list flags 0x%x", d.flags);
    const uint32_t capacity = d.capacityBytes == 0 ? 65536u : d.capacityBytes;
    if (capacity < 64 || capacity > (1u << 28))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "capacityBytes %u is not 64 .. 2^28", capacity);
    TDRAW_GUARD({
        auto c = std::make_unique<TdrawCommandsImpl>();
        c->dev = device;
        c->flags = d.flags;
        c->capacity = capacity;
        c->data.reserve(capacity);
        *outCommands = c.release();
        return TDRAW_OK;
    })
}

void TDRAW_CALL tdrawCommandsDestroy(TdrawCommands commands) {
    delete commands;
}

TdrawResult TDRAW_CALL tdrawCommandsReset(TdrawCommands commands) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    commands->data.clear();
    commands->count = 0;
    return TDRAW_OK;
}

TdrawResult TDRAW_CALL tdrawCmdClear(TdrawCommands commands, uint32_t flags, float r, float g, float b,
                                     float a, float depth) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (flags == 0 || (flags & ~(TDRAW_CLEAR_COLOR | TDRAW_CLEAR_DEPTH)) != 0)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "clear flags 0x%x are empty or unknown", flags);
    return record(commands, kClear, CClear{flags, {r, g, b, a}, depth});
}

TdrawResult TDRAW_CALL tdrawCmdSetViewport(TdrawCommands commands, int32_t x, int32_t y, uint32_t width,
                                           uint32_t height) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (width > 65536 || height > 65536)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "viewport %u x %u is over 65536", width, height);
    return record(commands, kViewport, CViewport{x, y, width, height});
}

TdrawResult TDRAW_CALL tdrawCmdBindPipeline(TdrawCommands commands, TdrawPipeline pipeline) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (pipeline == nullptr || pipeline->kind != kKindPipeline || pipeline->dev != commands->dev)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null pipeline, or one from another device");
    return record(commands, kPipeline, CPipeline{pipeline});
}

TdrawResult TDRAW_CALL tdrawCmdBindVertexBuffer(TdrawCommands commands, uint32_t slot, TdrawBuffer buffer,
                                                uint32_t offset) {
    if (!commandsOk(commands) || !bufferOfDevice(buffer, commands->dev))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (slot >= kMaxSlots || !(buffer->usage & TDRAW_BUFFER_VERTEX) || offset > buffer->size)
        return fail(
            TDRAW_ERROR_INVALID_ARGUMENT,
            "slot %u is not below %u, the buffer is not a vertex buffer, or offset %u is past its end", slot,
            kMaxSlots, offset);
    return record(commands, kVertexBuffer, CVertexBuffer{slot, buffer, offset});
}

TdrawResult TDRAW_CALL tdrawCmdBindIndexBuffer(TdrawCommands commands, TdrawBuffer buffer, uint32_t offset,
                                               uint32_t indexType) {
    if (!commandsOk(commands) || !bufferOfDevice(buffer, commands->dev))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (indexType != TDRAW_INDEX_U16 && indexType != TDRAW_INDEX_U32)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "indexType %u is neither 16 nor 32 bit", indexType);
    if (!(buffer->usage & TDRAW_BUFFER_INDEX) || offset > buffer->size)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                    "the buffer is not an index buffer, or offset %u is past its end", offset);
    if (indexType == TDRAW_INDEX_U32 && !(commands->dev->caps.features & TDRAW_FEATURE_INDEX_U32))
        return fail(TDRAW_ERROR_UNSUPPORTED,
                    "32-bit indices need INDEX_U32, which this device lacks (no fallback)");
    return record(commands, kIndexBuffer, CIndexBuffer{buffer, offset, indexType});
}

TdrawResult TDRAW_CALL tdrawCmdBindUniformBuffer(TdrawCommands commands, uint32_t binding, TdrawBuffer buffer,
                                                 uint32_t offset, uint32_t size) {
    if (!commandsOk(commands) || !bufferOfDevice(buffer, commands->dev))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    const TdrawCaps& caps = commands->dev->caps;
    if (!(caps.features & TDRAW_FEATURE_UNIFORM_BUFFER))
        return fail(TDRAW_ERROR_UNSUPPORTED,
                    "uniform buffers need UNIFORM_BUFFER, which this device lacks (no fallback)");
    if (!(buffer->usage & TDRAW_BUFFER_UNIFORM) || binding >= caps.maxUniformBindings || size == 0 ||
        static_cast<uint64_t>(offset) + size > buffer->size)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                    "the buffer is not a uniform buffer, binding %u is not below %u, or offset %u + size %u "
                    "is outside it",
                    binding, caps.maxUniformBindings, offset, size);
    return record(commands, kUniformBuffer, CUniformBuffer{binding, buffer, offset, size});
}

TdrawResult TDRAW_CALL tdrawCmdDraw(TdrawCommands commands, uint32_t vertexCount, uint32_t instanceCount,
                                    uint32_t firstVertex, uint32_t firstInstance) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    const TdrawResult r =
        checkDraw(commands->dev->caps, (commands->flags & TDRAW_COMMANDS_ALLOW_FALLBACK) != 0, false,
                  instanceCount, firstInstance, 0, 0);
    if (r != TDRAW_OK)
        return r;
    return record(commands, kDraw, CDraw{vertexCount, instanceCount, firstVertex, firstInstance});
}

TdrawResult TDRAW_CALL tdrawCmdDrawIndexed(TdrawCommands commands, uint32_t indexCount,
                                           uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
                                           uint32_t firstInstance) {
    if (!commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    // the index type is only known once an index buffer is bound: submit checks it again, with the state of
    // the list
    const TdrawResult r =
        checkDraw(commands->dev->caps, (commands->flags & TDRAW_COMMANDS_ALLOW_FALLBACK) != 0, true,
                  instanceCount, firstInstance, baseVertex, TDRAW_INDEX_U16);
    if (r != TDRAW_OK)
        return r;
    return record(commands, kDrawIndexed,
                  CDrawIndexed{indexCount, instanceCount, firstIndex, baseVertex, firstInstance});
}

TdrawResult TDRAW_CALL tdrawSubmit(TdrawDevice device, TdrawCommands commands, TdrawSubmitInfo* outInfo) {
    if (!deviceOk(device) || !commandsOk(commands))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (commands->dev != device)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "the command list is from another device");
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    TDRAW_GUARD({
        TdrawSubmitInfo info{};
        TdrawResult r = run(device, commands, false, info);
        if (r != TDRAW_OK)
            return r; // nothing was run
        device->be->beginSubmit();
        r = run(device, commands, true, info);
        std::string err;
        const TdrawResult e = device->be->endSubmit(err);
        if (r == TDRAW_OK && e != TDRAW_OK)
            r = failStr(e, err);
        if (r == TDRAW_OK && outInfo != nullptr && outInfo->structSize >= 2 * sizeof(uint32_t)) {
            info.structSize = static_cast<uint32_t>(sizeof(info));
            std::memcpy(outInfo, &info, std::min<size_t>(outInfo->structSize, sizeof(info)));
        }
        return r;
    })
}

TdrawResult TDRAW_CALL tdrawReadPixels(TdrawDevice device, int32_t x, int32_t y, uint32_t width,
                                       uint32_t height, uint8_t* out, uint32_t capacityBytes) {
    if (!deviceOk(device) || out == nullptr || width == 0 || height == 0 || width > 16384 || height > 16384)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT,
                    "a null device or output, or a size that is not 1 .. 16384");
    if (static_cast<uint64_t>(width) * height * 4 > capacityBytes)
        return fail(TDRAW_ERROR_BUFFER_TOO_SMALL, "%u x %u RGBA8 pixels need %llu bytes", width, height,
                    static_cast<unsigned long long>(width) * height * 4);
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    TDRAW_GUARD({
        std::string err;
        const TdrawResult r = device->be->readPixels(x, y, width, height, out, err);
        return r == TDRAW_OK ? r : failStr(r, err);
    })
}

/* ---- the frame loop ---- */

TdrawResult TDRAW_CALL tdrawFrameBegin(TdrawDevice device, TesseraContext context) {
    if (!deviceOk(device))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    return checkLost(device, context);
}

TdrawResult TDRAW_CALL tdrawFrameEnd(TdrawDevice device, TesseraContext context) {
    if (!deviceOk(device))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (lostCheck(device))
        return TDRAW_ERROR_CONTEXT_LOST;
    if (!device->fake) {
        const TesseraResult r = tesseraSwapBuffers(context);
        if (r == TESSERA_ERROR_CONTEXT_LOST)
            device->lost = true;
        else if (r != TESSERA_SUCCESS)
            return fail(TDRAW_ERROR_DEVICE, "tesseraSwapBuffers: %s (%s)", tesseraResultString(r),
                        tesseraGetLastErrorMessage());
    }
    return checkLost(device, context);
}

TdrawResult TDRAW_CALL tdrawDeviceRebuild(TdrawDevice device) {
    if (!deviceOk(device))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    TDRAW_GUARD({ return rebuildAll(device); })
}

TdrawResult TDRAW_CALL tdrawRecover(TdrawDevice device, TesseraContext lost, TesseraContext* outNew,
                                    uint32_t* outFlags) {
    if (!deviceOk(device))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (outNew != nullptr)
        *outNew = TESSERA_NULL_HANDLE;
    if (outFlags != nullptr)
        *outFlags = 0;
    if (!device->fake) {
        TesseraContext fresh = TESSERA_NULL_HANDLE;
        uint32_t flags = 0;
        TesseraResult r = tesseraRecreateContext(lost, &fresh, &flags);
        if (r != TESSERA_SUCCESS)
            return fail(TDRAW_ERROR_DEVICE, "tesseraRecreateContext: %s (%s)", tesseraResultString(r),
                        tesseraGetLastErrorMessage());
        if (outNew != nullptr)
            *outNew = fresh;
        if (outFlags != nullptr)
            *outFlags = flags;
        r = tesseraMakeCurrent(fresh);
        if (r != TESSERA_SUCCESS)
            return fail(TDRAW_ERROR_DEVICE, "tesseraMakeCurrent: %s (%s)", tesseraResultString(r),
                        tesseraGetLastErrorMessage());
    }
    TDRAW_GUARD({ return rebuildAll(device); })
}

/* ---- the fake device ---- */

TdrawResult TDRAW_CALL tdrawFakeLoseContext(TdrawDevice device) {
    if (!deviceOk(device))
        return TDRAW_ERROR_INVALID_ARGUMENT;
    if (!device->fake)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "not a fake device");
    device->lost = true;
    return TDRAW_OK;
}

TdrawResult TDRAW_CALL tdrawFakeGetLog(TdrawDevice device, char* out, uint32_t capacity, uint32_t* outNeeded,
                                       int32_t clear) {
    if (!deviceOk(device) || outNeeded == nullptr || (capacity > 0 && out == nullptr))
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "a null device, outNeeded or output");
    std::string* log = device->be->log();
    if (log == nullptr)
        return fail(TDRAW_ERROR_INVALID_ARGUMENT, "not a fake device");
    *outNeeded = static_cast<uint32_t>(log->size() + 1);
    if (capacity < *outNeeded) {
        if (capacity > 0) {
            std::memcpy(out, log->c_str(), capacity - 1);
            out[capacity - 1] = '\0';
        }
        return fail(TDRAW_ERROR_BUFFER_TOO_SMALL, "the log needs %u bytes", *outNeeded);
    }
    std::memcpy(out, log->c_str(), log->size() + 1);
    if (clear)
        log->clear();
    return TDRAW_OK;
}

} // extern "C"
