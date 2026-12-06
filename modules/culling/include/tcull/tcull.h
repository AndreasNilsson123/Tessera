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
 */
#ifndef TCULL_H
#define TCULL_H

#include <stddef.h>
#include <stdint.h>

#include "tmath/tmath.h"

#define TCULL_VERSION_MAJOR 0
#define TCULL_VERSION_MINOR 1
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
#define TCULL_FEATURE_BVH 0x1u /**< the bounding volume hierarchy (tcullBvh*) */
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

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TCULL_H */
