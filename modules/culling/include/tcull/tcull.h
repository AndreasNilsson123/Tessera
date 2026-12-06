/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/**
 * tcull: visibility culling on the CPU (docs/culling.md). Layer 2 of the engine: it needs tmath and nothing
 * else (no GPU, no GL, no Tessera). A stable C API in the style of Tessera's: plain structs that start with
 * `structSize`, an opaque handle, a result code from every call, nothing allocated in a call that is meant to
 * run every frame.
 *
 * What it does: tests spheres and boxes against a view frustum, a maximum distance and a smallest on-screen
 * size, one call per batch with a reason for every object that is culled; and the same over a bounding volume
 * hierarchy (BVH) that you build once over your objects' boxes, refit when they move, and query for the
 * indices of what is visible. It does not own your scene: you pass bounds and get indices back.
 *
 * Threads: calls that only read (tcullCullSpheres, tcullCullBoxes, tcullCompactVisible, tcullBvhCull,
 * tcullBvhGetInfo) may run concurrently, on the same BVH too. tcullBvhCreate, tcullBvhRefit and
 * tcullBvhDestroy need the BVH to themselves. Input: a NaN in an object's bounds makes the batched calls
 * report it visible (no test can prove it is not); the BVH calls refuse non-finite boxes with
 * TCULL_ERROR_INVALID_ARGUMENT.
 *
 * Occlusion (tcullOcclusion*): a depth buffer on the CPU. You draw a few big, solid occluders into it
 * (triangles or boxes), then ask which of your objects' boxes lie wholly behind them. Conservative: an
 * object is only called occluded when every pixel its box can touch holds something nearer.
 */
#ifndef TCULL_H
#define TCULL_H

#include <stddef.h>
#include <stdint.h>

#include "tmath/tmath.h"

#define TCULL_VERSION_MAJOR 0
#define TCULL_VERSION_MINOR 2
#define TCULL_VERSION_PATCH 0
/** Bumped when a layout or a meaning changes. Pre-1.0 a minor version may do so (docs/abi-policy.md). */
#define TCULL_ABI_VERSION 1

/* Symbol visibility. Define TCULL_STATIC for a static library (the default build) and TCULL_BUILDING while
 * compiling the library. */
#if defined(TCULL_STATIC)
#define TCULL_API
#elif defined(_WIN32)
#if defined(TCULL_BUILDING)
#define TCULL_API __declspec(dllexport)
#else
#define TCULL_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define TCULL_API __attribute__((visibility("default")))
#else
#define TCULL_API
#endif
#if defined(_WIN32)
#define TCULL_CALL __cdecl
#else
#define TCULL_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t TcullResult;
#define TCULL_OK 0
#define TCULL_ERROR_INVALID_ARGUMENT                                                                         \
    (-1) /**< a null pointer, a bad structSize, a count that does not fit, a non-finite box, a bad parameter \
          */
#define TCULL_ERROR_OUT_OF_MEMORY (-2)
#define TCULL_ERROR_UNSUPPORTED                                                                              \
    (-3) /**< a test or feature this build does not contain (see tcullGetBuildInfo) */
#define TCULL_ERROR_BUFFER_TOO_SMALL                                                                         \
    (-4) /**< the output was filled up to its capacity; *outCount says how many there were */

/* ---- version and build ---- */
TCULL_API void TCULL_CALL tcullGetVersion(int32_t* major, int32_t* minor, int32_t* patch);
TCULL_API int32_t TCULL_CALL tcullGetAbiVersion(void);

/** What this build contains. A feature that is left out keeps its entry points and answers
 * TCULL_ERROR_UNSUPPORTED. */
#define TCULL_FEATURE_BVH 0x1u       /**< the bounding volume hierarchy (tcullBvh*) */
#define TCULL_FEATURE_OCCLUSION 0x2u /**< the software occlusion rasterizer (tcullOcclusion*) */
typedef struct TcullBuildInfo {
    uint32_t structSize; /**< set to sizeof(TcullBuildInfo) */
    uint32_t abiVersion; /**< TCULL_ABI_VERSION of the library, which may differ from the header's if they
                            were mixed */
    uint32_t features;   /**< TCULL_FEATURE_* */
    uint8_t reserved[20];
} TcullBuildInfo;
TCULL_API TcullResult TCULL_CALL tcullGetBuildInfo(TcullBuildInfo* outInfo);

/* ---- what to test ---- */
#define TCULL_TEST_FRUSTUM 0x1u  /**< against desc->frustum */
#define TCULL_TEST_DISTANCE 0x2u /**< culled when nothing of the object is within maxDistance of the eye */
#define TCULL_TEST_SIZE 0x4u     /**< culled when under minPixels on screen (perspective views) */

typedef struct TcullCullDesc {
    uint32_t
        structSize; /**< set to sizeof(TcullCullDesc); the library reads no more than this from your struct */
    uint32_t tests; /**< TCULL_TEST_* ; a bit this build does not know gives TCULL_ERROR_UNSUPPORTED */
    const tmFrustum* frustum; /**< required with TCULL_TEST_FRUSTUM (tmFrustumFromMatrix) */
    float eye[3];             /**< the camera position, for the distance and size tests */
    float maxDistance;        /**< TCULL_TEST_DISTANCE: >= 0 */
    float minPixels;          /**< TCULL_TEST_SIZE: the smallest projected diameter that is kept, >= 0 */
    float pixelsPerUnit;      /**< TCULL_TEST_SIZE: viewport height in pixels / (2 * tan(fovY / 2)), > 0 */
    uint8_t reserved[24];
} TcullCullDesc;

/* ---- the result of one object: one byte ---- */
#define TCULL_VISIBLE_INSIDE 0x01u  /**< wholly inside the frustum (and not culled by the other tests) */
#define TCULL_VISIBLE_PARTIAL 0x02u /**< crosses a frustum plane, or the frustum was not tested: draw it */
#define TCULL_CULLED_LEFT 0x10u     /**< wholly outside this frustum plane (the order of tmFrustum::planes) */
#define TCULL_CULLED_RIGHT 0x11u
#define TCULL_CULLED_BOTTOM 0x12u
#define TCULL_CULLED_TOP 0x13u
#define TCULL_CULLED_DEPTH0                                                                                  \
    0x14u /**< the plane of clip depth 0: the near plane, or the far plane with reverse-Z */
#define TCULL_CULLED_DEPTH1 0x15u
#define TCULL_CULLED_DISTANCE 0x20u
#define TCULL_CULLED_SIZE 0x21u
#define TCULL_CULLED_OCCLUDED                                                                                \
    0x22u /**< wholly behind what tcullOcclusionRasterize* drew (tcullOcclusionTestBoxes) */
/** Non-zero for a culled result. */
#define TCULL_IS_CULLED(r) (((r) & 0x30u) != 0u)

/**
 * Tests `count` spheres (or boxes), in the order distance, size, frustum; the first test that culls the
 * object names it in outResults[i]. outResults holds `count` bytes. count 0 is allowed (the pointers may then
 * be null).
 */
TCULL_API TcullResult TCULL_CALL tcullCullSpheres(const TcullCullDesc* desc, const tmSphere* spheres,
                                                  uint32_t count, uint8_t* outResults);
TCULL_API TcullResult TCULL_CALL tcullCullBoxes(const TcullCullDesc* desc, const tmAabb* boxes,
                                                uint32_t count, uint8_t* outResults);

/** Writes the indices of the objects that were not culled, ascending. *outCount is always the number of
 * visible objects; when it is more than `capacity` the first `capacity` are written and
 * TCULL_ERROR_BUFFER_TOO_SMALL is returned. */
TCULL_API TcullResult TCULL_CALL tcullCompactVisible(const uint8_t* results, uint32_t count,
                                                     uint32_t* outIndices, uint32_t capacity,
                                                     uint32_t* outCount);

/* ---- bounding volume hierarchy ---- */
typedef struct TcullBvhImpl* TcullBvh;

typedef struct TcullBvhDesc {
    uint32_t structSize;  /**< set to sizeof(TcullBvhDesc) */
    uint32_t maxLeafSize; /**< most objects in a leaf; 0 means 4 */
    const tmAabb* bounds; /**< one box per object, `count` of them; the BVH keeps its own copy */
    uint32_t count;       /**< 0 is allowed: an empty BVH that culls everything */
    const tmAllocator*
        allocator; /**< the BVH's memory comes from this (one block); null means malloc and free */
    uint8_t reserved[16];
} TcullBvhDesc;

typedef struct TcullBvhInfo {
    uint32_t structSize; /**< set to sizeof(TcullBvhInfo) */
    uint32_t itemCount;
    uint32_t nodeCount;
    uint32_t depth;     /**< the longest path from the root to a leaf, in nodes */
    float boundsMin[3]; /**< the box around everything (an empty BVH: min > max) */
    float boundsMax[3];
    uint8_t reserved[16];
} TcullBvhInfo;

/** Builds a BVH by splitting at the median along the widest axis: the result is balanced, so the depth is at
 * most about 32 whatever the objects look like. Build time is O(n log n). */
TCULL_API TcullResult TCULL_CALL tcullBvhCreate(const TcullBvhDesc* desc, TcullBvh* outBvh);
/** Safe with a null handle. */
TCULL_API void TCULL_CALL tcullBvhDestroy(TcullBvh bvh);
/** Moves the boxes (same objects, same count, same order as at creation) and recomputes every node in O(n)
 * without changing the tree. Cheap, but a tree whose objects have moved far from where they were builds loses
 * quality: rebuild when queries slow down. */
TCULL_API TcullResult TCULL_CALL tcullBvhRefit(TcullBvh bvh, const tmAabb* bounds, uint32_t count);
/** Writes the indices (as numbered at creation) of the objects the tests in `desc` do not cull. The result
 * agrees with tcullCullBoxes over the same boxes. The order is the tree's and is the same on every platform.
 * *outCount is the number visible; more than `capacity` gives TCULL_ERROR_BUFFER_TOO_SMALL with the first
 * `capacity` written. */
TCULL_API TcullResult TCULL_CALL tcullBvhCull(TcullBvh bvh, const TcullCullDesc* desc, uint32_t* outIndices,
                                              uint32_t capacity, uint32_t* outCount);
TCULL_API TcullResult TCULL_CALL tcullBvhGetInfo(TcullBvh bvh, TcullBvhInfo* outInfo);

/* ---- software occlusion ---- */
typedef struct TcullOcclusionImpl* TcullOcclusion;

/** The projection that built the matrices you pass (tmMat4Perspective flags). */
#define TCULL_OCCLUSION_REVERSE_Z 0x1u    /**< near maps to depth 1 (TM_PROJ_REVERSE_Z) */
#define TCULL_OCCLUSION_CLIP_NEG_ONE 0x2u /**< clip depth -1..1 (TM_PROJ_CLIP_NEG_ONE) */

typedef struct TcullOcclusionDesc {
    uint32_t structSize; /**< set to sizeof(TcullOcclusionDesc) */
    uint32_t width;      /**< 1..8192; width * height at most 2^24. A few hundred pixels across is enough. */
    uint32_t height;
    uint32_t flags; /**< TCULL_OCCLUSION_* ; a bit this build does not know gives TCULL_ERROR_UNSUPPORTED */
    const tmAllocator* allocator; /**< the buffer's memory comes from this (one block); null means malloc */
    uint8_t reserved[16];
} TcullOcclusionDesc;

/** A depth buffer cleared to "nothing drawn". Pixel (0, 0) is the lower left of the view (NDC -1, -1). */
TCULL_API TcullResult TCULL_CALL tcullOcclusionCreate(const TcullOcclusionDesc* desc, TcullOcclusion* outOcc);
/** Safe with a null handle. */
TCULL_API void TCULL_CALL tcullOcclusionDestroy(TcullOcclusion occ);
/** Forgets everything that was drawn. Call it once per frame before the occluders. */
TCULL_API TcullResult TCULL_CALL tcullOcclusionClear(TcullOcclusion occ);
/** The buffer: width * height floats, row by row from the bottom, valid until the next call that draws or
 * clears. 0 is the nearest and 1 the farthest depth whatever the flags (with TCULL_OCCLUSION_REVERSE_Z the
 * value is 1 minus the clip depth); 1 where nothing was drawn. For debugging and tests. */
TCULL_API TcullResult TCULL_CALL tcullOcclusionGetDepth(TcullOcclusion occ, const float** outDepth);

typedef struct TcullOccluderDesc {
    uint32_t structSize;    /**< set to sizeof(TcullOccluderDesc) */
    const tmMat4* viewProj; /**< required: world to clip space, as for tmFrustumFromMatrix */
    const float* positions; /**< vertexCount x 3 floats, `positionStride` bytes apart */
    uint32_t vertexCount;
    uint32_t positionStride; /**< in bytes; 0 means 12 (tightly packed) */
    const uint32_t* indices; /**< 3 per triangle; null means 0, 1, 2, 3, 4, 5, ... */
    uint32_t indexCount;     /**< a multiple of 3; with null indices, vertexCount is used instead */
    uint8_t reserved[16];
} TcullOccluderDesc;

/** Draws triangles into the buffer, both faces, keeping the nearest depth. Triangles are clipped against the
 * near plane. They must be solid and inside the real geometry: whatever they cover hides what is behind it.
 * A bad index is TCULL_ERROR_INVALID_ARGUMENT and nothing is drawn. */
TCULL_API TcullResult TCULL_CALL tcullOcclusionRasterize(TcullOcclusion occ, const TcullOccluderDesc* desc);
/** Draws each box as a solid (its 12 triangles). */
TCULL_API TcullResult TCULL_CALL tcullOcclusionRasterizeBoxes(TcullOcclusion occ, const tmMat4* viewProj,
                                                              const tmAabb* boxes, uint32_t count);
/** For each box that `inOutResults` does not already mark as culled (what tcullCullBoxes or tcullBvhCull
 * wrote; use TCULL_VISIBLE_PARTIAL for "not tested"), writes TCULL_CULLED_OCCLUDED when the buffer holds
 * something nearer over the whole of its screen rectangle. A box that reaches the near plane, or lies off the
 * screen, is left as it was. Read-only on the buffer: free-threaded. */
TCULL_API TcullResult TCULL_CALL tcullOcclusionTestBoxes(TcullOcclusion occ, const tmMat4* viewProj,
                                                         const tmAabb* boxes, uint32_t count,
                                                         uint8_t* inOutResults);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TCULL_H */
