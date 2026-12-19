/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/**
 * tdraw: a thin device interface over OpenGL / OpenGL ES (docs/draw.md). Layer 4 of the engine: it needs
 * tmath and Tessera (the only module that talks to a context). A stable C API in the style of Tessera's:
 * plain structs that start with `structSize`, opaque handles, a result code from every call.
 *
 * What it does: creates buffers, shaders and pipelines (all fixed-function state is baked into a pipeline);
 * records a frame as a list of commands (bind, clear, draw, draw indexed, instanced) that can be recorded on
 * any thread and submitted on the context thread; and runs a frame loop with Tessera: begin, submit, end
 * (present), and recover when the context is lost, rebuilding every resource from the description it was made
 * with. What it does not do (yet): textures, samplers, render targets, compute, indirect and multi-draw, a
 * render graph. Shaders are GLSL source handed to the driver as is.
 *
 * What the device can do is a bit set (TdrawCaps::features) from real queries. A pipeline or a command buffer
 * says what it requires; the library either does the exact thing, a documented fallback the caller allowed
 * (TDRAW_COMMANDS_ALLOW_FALLBACK; the submit result says which was used), or answers TDRAW_ERROR_UNSUPPORTED
 * with a message that names the feature. Nothing silently gets worse.
 *
 * Threads: a device and everything made from it belong to the thread that has its GL context current, except
 * that a command buffer may be recorded on any one thread at a time and then submitted on the context thread.
 * Do not destroy a resource a recorded command buffer still names; submit checks every handle and refuses a
 * dead one.
 */
#ifndef TDRAW_H
#define TDRAW_H

#include <stddef.h>
#include <stdint.h>

#include "tessera/tessera.h"
#include "tmath/tmath.h"

#define TDRAW_VERSION_MAJOR 0
#define TDRAW_VERSION_MINOR 1
#define TDRAW_VERSION_PATCH 0
/** Bumped when a layout or a meaning changes. Pre-1.0 a minor version may do so (docs/abi-policy.md). */
#define TDRAW_ABI_VERSION 1

/* Symbol visibility. Define TDRAW_STATIC for a static library (the default build) and TDRAW_BUILDING while
 * compiling the library. */
#if defined(TDRAW_STATIC)
#define TDRAW_API
#elif defined(_WIN32)
#if defined(TDRAW_BUILDING)
#define TDRAW_API __declspec(dllexport)
#else
#define TDRAW_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define TDRAW_API __attribute__((visibility("default")))
#else
#define TDRAW_API
#endif
#if defined(_WIN32)
#define TDRAW_CALL __cdecl
#else
#define TDRAW_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t TdrawResult;
#define TDRAW_OK 0
#define TDRAW_ERROR_INVALID_ARGUMENT                                                                         \
    (-1) /**< a null pointer, a bad structSize, a dead or foreign handle, a bad value */
#define TDRAW_ERROR_OUT_OF_MEMORY (-2)
#define TDRAW_ERROR_UNSUPPORTED (-3)      /**< this device cannot do it (the message names the feature) */
#define TDRAW_ERROR_BUFFER_TOO_SMALL (-4) /**< a command buffer is full, or an output buffer is too small */
#define TDRAW_ERROR_CONTEXT_LOST (-5) /**< the context is lost: tdrawRecover, then record the frame again */
#define TDRAW_ERROR_SHADER_COMPILE                                                                           \
    (-6) /**< a shader did not compile or a pipeline did not link (the message has the log) */
#define TDRAW_ERROR_NO_CONTEXT (-7) /**< no OpenGL context is current on this thread */
#define TDRAW_ERROR_DEVICE (-8)     /**< the driver reported an error */

/** The text of a result code. Never null. */
TDRAW_API const char* TDRAW_CALL tdrawResultString(TdrawResult result);
/** What went wrong in the last failing call on this thread (empty if none). Valid until the next call. */
TDRAW_API const char* TDRAW_CALL tdrawGetLastErrorMessage(void);

/* ---- version and build ---- */
TDRAW_API void TDRAW_CALL tdrawGetVersion(int32_t* major, int32_t* minor, int32_t* patch);
TDRAW_API int32_t TDRAW_CALL tdrawGetAbiVersion(void);

typedef struct TdrawBuildInfo {
    uint32_t structSize; /**< set to sizeof(TdrawBuildInfo) */
    uint32_t abiVersion; /**< TDRAW_ABI_VERSION of the library, which may differ from the header's if they
                            were mixed */
    uint32_t features;   /**< TDRAW_BUILD_* */
    uint8_t reserved[20];
} TdrawBuildInfo;
#define TDRAW_BUILD_GL 0x1u   /**< the OpenGL / OpenGL ES device */
#define TDRAW_BUILD_FAKE 0x2u /**< the fake device (a recorded log instead of a GPU), for tests */
TDRAW_API TdrawResult TDRAW_CALL tdrawGetBuildInfo(TdrawBuildInfo* outInfo);

/* ---- what a device can do ---- */
#define TDRAW_FEATURE_INSTANCING                                                                             \
    0x01u /**< instanceCount above 1, and vertex bindings that step per instance */
#define TDRAW_FEATURE_BASE_VERTEX                                                                            \
    0x02u /**< baseVertex of an indexed draw, natively (fallback: shifted buffer offsets) */
#define TDRAW_FEATURE_BASE_INSTANCE 0x04u  /**< firstInstance, natively (fallback: shifted buffer offsets) */
#define TDRAW_FEATURE_INDEX_U32 0x08u      /**< 32-bit indices */
#define TDRAW_FEATURE_UNIFORM_BUFFER 0x10u /**< uniform buffer objects (a block of uniforms in a buffer) */
#define TDRAW_FEATURES_KNOWN 0x1Fu

/** The name of one feature bit ("BASE_VERTEX"); "?" for anything else. Never null. */
TDRAW_API const char* TDRAW_CALL tdrawFeatureName(uint32_t feature);

#define TDRAW_API_GL 1u
#define TDRAW_API_GLES 2u
#define TDRAW_API_FAKE 3u
typedef struct TdrawCaps {
    uint32_t structSize; /**< set to sizeof(TdrawCaps) */
    uint32_t api;        /**< TDRAW_API_* */
    uint32_t versionMajor;
    uint32_t versionMinor;
    uint32_t features; /**< TDRAW_FEATURE_*: what the device does natively (a quirk may remove a bit, never
                          add one) */
    uint32_t maxVertexAttributes;
    uint32_t maxUniformBindings; /**< 0 without TDRAW_FEATURE_UNIFORM_BUFFER */
    uint32_t reserved32;
    uint8_t reserved[32];
} TdrawCaps;

/* ---- device ---- */
typedef struct TdrawDeviceImpl* TdrawDevice;
#define TDRAW_DEVICE_FAKE                                                                                    \
    0x1u /**< no GPU: commands are written to a log (tdrawFakeGetLog) and caps come from `fakeCaps` */
typedef struct TdrawDeviceDesc {
    uint32_t structSize;      /**< set to sizeof(TdrawDeviceDesc) */
    uint32_t flags;           /**< TDRAW_DEVICE_* */
    uint32_t disableFeatures; /**< TDRAW_FEATURE_* to remove from what the device reports (to test a fallback
                                 on a real GPU) */
    uint32_t reserved32;
    const TdrawCaps* fakeCaps; /**< with TDRAW_DEVICE_FAKE: the capabilities to report; null means GL 4.6 with
                                  everything */
    uint8_t reserved[24];
} TdrawDeviceDesc;

/** Creates a device for the OpenGL / OpenGL ES context that is current on this thread (made current with
 * tesseraMakeCurrent): needs OpenGL 3.3 or OpenGL ES 3.0. TDRAW_ERROR_NO_CONTEXT if there is none. With
 * TDRAW_DEVICE_FAKE no context is needed. */
TDRAW_API TdrawResult TDRAW_CALL tdrawDeviceCreate(const TdrawDeviceDesc* desc, TdrawDevice* outDevice);
/** Destroys the device and every resource still made from it. Safe with a null handle. With a GL device the
 * context must still be current, or the GL objects are left to the context's own destruction. */
TDRAW_API void TDRAW_CALL tdrawDeviceDestroy(TdrawDevice device);
TDRAW_API TdrawResult TDRAW_CALL tdrawGetCaps(TdrawDevice device, TdrawCaps* outCaps);
/** Writes what the device can say about one feature: whether it is native, and if not what the fallback is
 * and what to change. NUL-terminated; *outNeeded is the size with the NUL; BUFFER_TOO_SMALL if capacity is
 * less. */
TDRAW_API TdrawResult TDRAW_CALL tdrawExplainFeature(TdrawDevice device, uint32_t feature, char* out,
                                                     uint32_t capacity, uint32_t* outNeeded);

/* ---- buffers ---- */
typedef struct TdrawBufferImpl* TdrawBuffer;
#define TDRAW_BUFFER_VERTEX 0x1u
#define TDRAW_BUFFER_INDEX 0x2u
#define TDRAW_BUFFER_UNIFORM 0x4u /**< needs TDRAW_FEATURE_UNIFORM_BUFFER */
#define TDRAW_BUFFER_DYNAMIC 0x1u /**< flags: the contents change often (a hint to the driver) */
#define TDRAW_BUFFER_SHADOW                                                                                  \
    0x2u /**< flags: keep a copy in memory, so the contents survive a lost context                           \
          */
typedef struct TdrawBufferDesc {
    uint32_t structSize;     /**< set to sizeof(TdrawBufferDesc) */
    uint32_t size;           /**< bytes, 1 .. 2^30 */
    uint32_t usage;          /**< TDRAW_BUFFER_* (at least one) */
    uint32_t flags;          /**< TDRAW_BUFFER_DYNAMIC, _SHADOW */
    const void* initialData; /**< `size` bytes, or null for undefined contents */
    uint8_t reserved[16];
} TdrawBufferDesc;
TDRAW_API TdrawResult TDRAW_CALL tdrawBufferCreate(TdrawDevice device, const TdrawBufferDesc* desc,
                                                   TdrawBuffer* outBuffer);
/** Safe with a null handle. */
TDRAW_API void TDRAW_CALL tdrawBufferDestroy(TdrawBuffer buffer);
TDRAW_API TdrawResult TDRAW_CALL tdrawBufferUpdate(TdrawBuffer buffer, uint32_t offset, const void* data,
                                                   uint32_t size);
/** *outLost is 1 when a rebuild (tdrawDeviceRebuild, tdrawRecover) could not restore the contents (no
 * TDRAW_BUFFER_SHADOW): upload them again, then the flag clears on the next tdrawBufferUpdate of the whole
 * buffer. */
TDRAW_API TdrawResult TDRAW_CALL tdrawBufferContentsLost(TdrawBuffer buffer, int32_t* outLost);

/* ---- shaders and pipelines ---- */
typedef struct TdrawShaderImpl* TdrawShader;
#define TDRAW_SHADER_VERTEX 1u
#define TDRAW_SHADER_FRAGMENT 2u
#define TDRAW_SHADER_GLSL                                                                                    \
    1u /**< source text for the device's GLSL ("#version 330 core" or "#version 300 es" on the first line)   \
        */
typedef struct TdrawShaderDesc {
    uint32_t structSize;   /**< set to sizeof(TdrawShaderDesc) */
    uint32_t stage;        /**< TDRAW_SHADER_* */
    uint32_t language;     /**< TDRAW_SHADER_GLSL */
    uint32_t sourceLength; /**< bytes of `source`; 0 means it is NUL-terminated */
    const char* source;
    uint8_t reserved[16];
} TdrawShaderDesc;
/** Compiles the shader (a compile error is TDRAW_ERROR_SHADER_COMPILE with the driver's log in the message).
 * Vertex inputs must be declared with `layout(location = N)`. */
TDRAW_API TdrawResult TDRAW_CALL tdrawShaderCreate(TdrawDevice device, const TdrawShaderDesc* desc,
                                                   TdrawShader* outShader);
/** Safe with a null handle. A pipeline made from it keeps working. */
TDRAW_API void TDRAW_CALL tdrawShaderDestroy(TdrawShader shader);

typedef struct TdrawPipelineImpl* TdrawPipeline;
#define TDRAW_FORMAT_R32_FLOAT 1u
#define TDRAW_FORMAT_RG32_FLOAT 2u
#define TDRAW_FORMAT_RGB32_FLOAT 3u
#define TDRAW_FORMAT_RGBA32_FLOAT 4u
#define TDRAW_FORMAT_RGBA8_UNORM 5u
typedef struct TdrawVertexAttribute {
    uint32_t location; /**< the `layout(location = N)` of the shader input; below caps.maxVertexAttributes */
    uint32_t format;   /**< TDRAW_FORMAT_* */
    uint32_t bufferSlot; /**< which vertex buffer binding (tdrawCmdBindVertexBuffer slot) it reads */
    uint32_t offset;     /**< bytes from the start of one element of that binding */
} TdrawVertexAttribute;
#define TDRAW_RATE_VERTEX 0u
#define TDRAW_RATE_INSTANCE 1u /**< needs TDRAW_FEATURE_INSTANCING */
typedef struct TdrawVertexBinding {
    uint32_t slot;
    uint32_t stride;    /**< bytes between elements, 1 .. 2048 */
    uint32_t inputRate; /**< TDRAW_RATE_* */
    uint32_t reserved32;
} TdrawVertexBinding;
typedef struct TdrawUniformBlock {
    const char* name; /**< the name of a `uniform Name { ... }` block in the shaders */
    uint32_t binding; /**< the binding point (tdrawCmdBindUniformBuffer) below caps.maxUniformBindings */
    uint32_t reserved32;
} TdrawUniformBlock;

#define TDRAW_TOPOLOGY_TRIANGLES 0u
#define TDRAW_TOPOLOGY_TRIANGLE_STRIP 1u
#define TDRAW_TOPOLOGY_LINES 2u
#define TDRAW_TOPOLOGY_LINE_STRIP 3u
#define TDRAW_TOPOLOGY_POINTS 4u
#define TDRAW_CULL_NONE 0u
#define TDRAW_CULL_BACK 1u
#define TDRAW_CULL_FRONT 2u
#define TDRAW_FRONT_CCW 0u
#define TDRAW_FRONT_CW 1u
#define TDRAW_COMPARE_OFF 0u /**< depthCompare: the depth test is off */
#define TDRAW_COMPARE_LESS 1u
#define TDRAW_COMPARE_LEQUAL 2u
#define TDRAW_COMPARE_GREATER 3u
#define TDRAW_COMPARE_GEQUAL 4u
#define TDRAW_COMPARE_EQUAL 5u
#define TDRAW_COMPARE_NOTEQUAL 6u
#define TDRAW_COMPARE_ALWAYS 7u
#define TDRAW_COMPARE_NEVER 8u
#define TDRAW_BLEND_ZERO 0u
#define TDRAW_BLEND_ONE 1u
#define TDRAW_BLEND_SRC_ALPHA 2u
#define TDRAW_BLEND_ONE_MINUS_SRC_ALPHA 3u
#define TDRAW_BLEND_DST_ALPHA 4u
#define TDRAW_BLEND_ONE_MINUS_DST_ALPHA 5u
#define TDRAW_BLEND_SRC_COLOR 6u
#define TDRAW_BLEND_DST_COLOR 7u
#define TDRAW_BLEND_OP_ADD 0u
#define TDRAW_BLEND_OP_SUBTRACT 1u
#define TDRAW_BLEND_OP_REVERSE_SUBTRACT 2u
#define TDRAW_PIPELINE_ALLOW_FALLBACK                                                                        \
    0x1u /**< flags: reserved (no pipeline-level fallback exists yet; a missing preferred feature is         \
            recorded either way) */

/** Everything a draw needs besides its buffers; a zeroed struct (plus shaders and layout) is: triangle list,
 * no culling, counter-clockwise front, depth test off, no blending. */
typedef struct TdrawPipelineDesc {
    uint32_t structSize; /**< set to sizeof(TdrawPipelineDesc) */
    TdrawShader vertexShader;
    TdrawShader fragmentShader;
    const TdrawVertexAttribute* attributes;
    uint32_t attributeCount; /**< 0 is allowed (a shader that makes its vertices from gl_VertexID) */
    const TdrawVertexBinding* bindings;
    uint32_t bindingCount;
    const TdrawUniformBlock* uniformBlocks;
    uint32_t uniformBlockCount;
    uint32_t topology;
    uint32_t cullMode;
    uint32_t frontFace;
    uint32_t depthCompare;
    uint32_t depthWrite;  /**< 0 or 1 */
    uint32_t blendEnable; /**< 0 or 1 */
    uint32_t srcColor, dstColor, colorOp;
    uint32_t srcAlpha, dstAlpha, alphaOp;
    uint32_t requiredFeatures;  /**< TDRAW_FEATURE_*: missing ones fail the call with UNSUPPORTED and name the
                                   feature */
    uint32_t preferredFeatures; /**< missing ones are skipped and recorded in tdrawPipelineGetInfo */
    uint32_t flags;             /**< TDRAW_PIPELINE_* */
    uint8_t reserved[16];
} TdrawPipelineDesc;
/** Links the program and checks the layout against what the device can do. Needs TDRAW_FEATURE_INSTANCING for
 * an instance-rate binding and TDRAW_FEATURE_UNIFORM_BUFFER for a uniform block, without being told. */
TDRAW_API TdrawResult TDRAW_CALL tdrawPipelineCreate(TdrawDevice device, const TdrawPipelineDesc* desc,
                                                     TdrawPipeline* outPipeline);
/** Safe with a null handle. */
TDRAW_API void TDRAW_CALL tdrawPipelineDestroy(TdrawPipeline pipeline);
typedef struct TdrawPipelineInfo {
    uint32_t structSize;       /**< set to sizeof(TdrawPipelineInfo) */
    uint32_t skippedPreferred; /**< the preferredFeatures the device does not have */
    uint8_t reserved[24];
} TdrawPipelineInfo;
TDRAW_API TdrawResult TDRAW_CALL tdrawPipelineGetInfo(TdrawPipeline pipeline, TdrawPipelineInfo* outInfo);

/* ---- commands ---- */
typedef struct TdrawCommandsImpl* TdrawCommands;
#define TDRAW_COMMANDS_ALLOW_FALLBACK                                                                        \
    0x1u /**< a draw the device cannot do natively may be emulated (the submit result says which) */
typedef struct TdrawCommandsDesc {
    uint32_t structSize;    /**< set to sizeof(TdrawCommandsDesc) */
    uint32_t capacityBytes; /**< the most this list can hold; 0 means 65536. Recording past it is
                               BUFFER_TOO_SMALL: it never allocates */
    uint32_t flags;         /**< TDRAW_COMMANDS_* */
    uint32_t reserved32;
    uint8_t reserved[16];
} TdrawCommandsDesc;
TDRAW_API TdrawResult TDRAW_CALL tdrawCommandsCreate(TdrawDevice device, const TdrawCommandsDesc* desc,
                                                     TdrawCommands* outCommands);
/** Safe with a null handle. */
TDRAW_API void TDRAW_CALL tdrawCommandsDestroy(TdrawCommands commands);
/** Empties the list; the storage stays. */
TDRAW_API TdrawResult TDRAW_CALL tdrawCommandsReset(TdrawCommands commands);

#define TDRAW_CLEAR_COLOR 0x1u
#define TDRAW_CLEAR_DEPTH 0x2u
#define TDRAW_INDEX_U16 0u
#define TDRAW_INDEX_U32 1u /**< needs TDRAW_FEATURE_INDEX_U32 */

/* Recording validates what it can without the GPU: handles of this device, ranges, and what the device lacks
 * (UNSUPPORTED naming the feature, unless the list allows a fallback and there is one). */
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdClear(TdrawCommands commands, uint32_t flags, float r, float g,
                                               float b, float a, float depth);
/** The viewport in pixels of the context's surface; the origin is the lower left. */
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdSetViewport(TdrawCommands commands, int32_t x, int32_t y,
                                                     uint32_t width, uint32_t height);
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdBindPipeline(TdrawCommands commands, TdrawPipeline pipeline);
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdBindVertexBuffer(TdrawCommands commands, uint32_t slot,
                                                          TdrawBuffer buffer, uint32_t offset);
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdBindIndexBuffer(TdrawCommands commands, TdrawBuffer buffer,
                                                         uint32_t offset, uint32_t indexType);
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdBindUniformBuffer(TdrawCommands commands, uint32_t binding,
                                                           TdrawBuffer buffer, uint32_t offset,
                                                           uint32_t size);
/** instanceCount 1 for an ordinary draw. instanceCount > 1 needs TDRAW_FEATURE_INSTANCING; firstInstance != 0
 * needs BASE_INSTANCE or the fallback. */
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdDraw(TdrawCommands commands, uint32_t vertexCount,
                                              uint32_t instanceCount, uint32_t firstVertex,
                                              uint32_t firstInstance);
/** baseVertex != 0 needs TDRAW_FEATURE_BASE_VERTEX or the fallback (the vertex buffer offsets are moved by
 * baseVertex * stride for the draw, so the indices stay 16- or 32-bit as they are). */
TDRAW_API TdrawResult TDRAW_CALL tdrawCmdDrawIndexed(TdrawCommands commands, uint32_t indexCount,
                                                     uint32_t instanceCount, uint32_t firstIndex,
                                                     int32_t baseVertex, uint32_t firstInstance);

typedef struct TdrawSubmitInfo {
    uint32_t structSize; /**< set to sizeof(TdrawSubmitInfo) */
    uint32_t
        fallbacksTaken; /**< TDRAW_FEATURE_* the device lacked and the library emulated for this submit */
    uint32_t commandCount;
    uint32_t drawCalls; /**< draws issued to the device (an emulated draw is still one) */
    uint8_t reserved[16];
} TdrawSubmitInfo;
/** Runs the list on the device now. Checks every handle first and runs nothing if one is dead. `outInfo` may
 * be null. */
TDRAW_API TdrawResult TDRAW_CALL tdrawSubmit(TdrawDevice device, TdrawCommands commands,
                                             TdrawSubmitInfo* outInfo);
/** Reads back RGBA8 pixels of the surface, rows from the bottom. UNSUPPORTED on the fake device. */
TDRAW_API TdrawResult TDRAW_CALL tdrawReadPixels(TdrawDevice device, int32_t x, int32_t y, uint32_t width,
                                                 uint32_t height, uint8_t* out, uint32_t capacityBytes);

/* ---- the frame loop with Tessera ---- */
/** Starts a frame: TDRAW_ERROR_CONTEXT_LOST if Tessera has seen `context` lost (see tessera.h), else OK. With
 * the fake device `context` is ignored. */
TDRAW_API TdrawResult TDRAW_CALL tdrawFrameBegin(TdrawDevice device, TesseraContext context);
/** Presents (tesseraSwapBuffers) and checks the context again: CONTEXT_LOST if it was lost meanwhile. */
TDRAW_API TdrawResult TDRAW_CALL tdrawFrameEnd(TdrawDevice device, TesseraContext context);
/** After CONTEXT_LOST: makes a new context (tesseraRecreateContext, flags in outFlags as there), makes it
 * current, and rebuilds the device on it. The lost context stays yours to destroy. */
TDRAW_API TdrawResult TDRAW_CALL tdrawRecover(TdrawDevice device, TesseraContext lost, TesseraContext* outNew,
                                              uint32_t* outFlags);
/** Rebuilds the device on the context that is current now (when you made the new context yourself): every
 * shader and pipeline is made again from its description, every buffer with TDRAW_BUFFER_SHADOW gets its
 * contents back and the others are empty and report tdrawBufferContentsLost. Handles stay valid. */
TDRAW_API TdrawResult TDRAW_CALL tdrawDeviceRebuild(TdrawDevice device);

/* ---- the fake device (TDRAW_DEVICE_FAKE), for tests ---- */
/** Marks the fake context lost: the next tdrawFrameBegin or tdrawFrameEnd returns CONTEXT_LOST until
 * tdrawRecover. */
TDRAW_API TdrawResult TDRAW_CALL tdrawFakeLoseContext(TdrawDevice device);
/** Copies the log of device calls, one per line ("draw_indexed ..."), NUL-terminated; *outNeeded is the size
 * with the NUL. `clear` empties the log afterwards. */
TDRAW_API TdrawResult TDRAW_CALL tdrawFakeGetLog(TdrawDevice device, char* out, uint32_t capacity,
                                                 uint32_t* outNeeded, int32_t clear);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TDRAW_H */
