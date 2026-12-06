// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// tcull: batched culling and a bounding volume hierarchy (docs/culling.md). C++17 inside, the C API of
// tcull.h outside; nothing here throws, and every call validates what a caller can get wrong before it
// touches memory.
#include "tcull/tcull.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#ifndef TCULL_WITH_BVH
#define TCULL_WITH_BVH 1
#endif

namespace tessera::cull {
namespace {

constexpr uint32_t kKnownTests = TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE | TCULL_TEST_SIZE;
// Copies as much of a caller's struct as it says it has (its structSize) into a zeroed local one, so a caller
// built against an older, shorter struct gets zero for the fields it does not know, and the library never
// reads past what the caller declared.
template <class T> bool readStruct(const T* in, T& out) {
    if (in == nullptr)
        return false;
    const uint32_t size = in->structSize;
    if (size < 2 * sizeof(uint32_t))
        return false;
    out = T{};
    std::memcpy(&out, in, std::min<size_t>(size, sizeof(T)));
    out.structSize = static_cast<uint32_t>(sizeof(T));
    return true;
}

bool finite3(const float* v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

TcullResult validate(const TcullCullDesc& d) {
    if ((d.tests & ~kKnownTests) != 0)
        return TCULL_ERROR_UNSUPPORTED;
    if ((d.tests & TCULL_TEST_FRUSTUM) && d.frustum == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    if ((d.tests & (TCULL_TEST_DISTANCE | TCULL_TEST_SIZE)) && !finite3(d.eye))
        return TCULL_ERROR_INVALID_ARGUMENT;
    if ((d.tests & TCULL_TEST_DISTANCE) && !(d.maxDistance >= 0.0f))
        return TCULL_ERROR_INVALID_ARGUMENT; // NaN fails too
    if ((d.tests & TCULL_TEST_SIZE) &&
        !(d.minPixels >= 0.0f && d.pixelsPerUnit > 0.0f && std::isfinite(d.pixelsPerUnit)))
        return TCULL_ERROR_INVALID_ARGUMENT;
    return TCULL_OK;
}

float distanceTo(const float* eye, const tmVec3& p) {
    const float dx = p.x - eye[0], dy = p.y - eye[1], dz = p.z - eye[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// An object of this radius at this distance covers fewer pixels than asked for. Close enough to be inside its
// own bounding sphere: kept.
bool tooSmall(const TcullCullDesc& d, float radius, float dist) {
    if (!(dist > radius))
        return false;
    return 2.0f * radius * d.pixelsPerUnit / dist < d.minPixels;
}

uint8_t frustumResult(const tmFrustum& f, int (*classify)(tmPlane, tmSphere), tmSphere s) {
    int worst = TM_INSIDE;
    for (int i = 0; i < 6; ++i) {
        const int c = classify(f.planes[i], s);
        if (c == TM_OUTSIDE)
            return static_cast<uint8_t>(TCULL_CULLED_LEFT + static_cast<unsigned>(i));
        if (c == TM_INTERSECTS)
            worst = TM_INTERSECTS;
    }
    return worst == TM_INSIDE ? static_cast<uint8_t>(TCULL_VISIBLE_INSIDE)
                              : static_cast<uint8_t>(TCULL_VISIBLE_PARTIAL);
}

uint8_t testSphere(const TcullCullDesc& d, const tmSphere& s) {
    if (d.tests & (TCULL_TEST_DISTANCE | TCULL_TEST_SIZE)) {
        const float dist = distanceTo(d.eye, s.center);
        if ((d.tests & TCULL_TEST_DISTANCE) && dist - s.radius > d.maxDistance)
            return TCULL_CULLED_DISTANCE;
        if ((d.tests & TCULL_TEST_SIZE) && tooSmall(d, s.radius, dist))
            return TCULL_CULLED_SIZE;
    }
    if (d.tests & TCULL_TEST_FRUSTUM)
        return frustumResult(*d.frustum, tmPlaneClassifySphere, s);
    return TCULL_VISIBLE_PARTIAL;
}

// The distance from the eye to the nearest point of a box (0 when the eye is inside).
float nearestDistance(const float* eye, const tmAabb& b) {
    const float dx = std::max({b.min.x - eye[0], 0.0f, eye[0] - b.max.x});
    const float dy = std::max({b.min.y - eye[1], 0.0f, eye[1] - b.max.y});
    const float dz = std::max({b.min.z - eye[2], 0.0f, eye[2] - b.max.z});
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

uint8_t testBox(const TcullCullDesc& d, const tmAabb& b) {
    if (d.tests & (TCULL_TEST_DISTANCE | TCULL_TEST_SIZE)) {
        if ((d.tests & TCULL_TEST_DISTANCE) && nearestDistance(d.eye, b) > d.maxDistance)
            return TCULL_CULLED_DISTANCE;
        if (d.tests & TCULL_TEST_SIZE) {
            const tmVec3 e = tmAabbExtents(b); // the bounding sphere of the box
            if (tooSmall(d, tmV3Length(e), distanceTo(d.eye, tmAabbCenter(b))))
                return TCULL_CULLED_SIZE;
        }
    }
    if (d.tests & TCULL_TEST_FRUSTUM) {
        int worst = TM_INSIDE;
        for (int i = 0; i < 6; ++i) {
            const int c = tmPlaneClassifyAabb(d.frustum->planes[i], b);
            if (c == TM_OUTSIDE)
                return static_cast<uint8_t>(TCULL_CULLED_LEFT + static_cast<unsigned>(i));
            if (c == TM_INTERSECTS)
                worst = TM_INTERSECTS;
        }
        return worst == TM_INSIDE ? static_cast<uint8_t>(TCULL_VISIBLE_INSIDE)
                                  : static_cast<uint8_t>(TCULL_VISIBLE_PARTIAL);
    }
    return TCULL_VISIBLE_PARTIAL;
}

template <class Item, class Test>
TcullResult cullBatch(const TcullCullDesc* desc, const Item* items, uint32_t count, uint8_t* out, Test test) {
    TcullCullDesc d;
    if (!readStruct(desc, d))
        return TCULL_ERROR_INVALID_ARGUMENT;
    if (count > 0 && (items == nullptr || out == nullptr))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const TcullResult v = validate(d);
    if (v != TCULL_OK)
        return v;
    for (uint32_t i = 0; i < count; ++i)
        out[i] = test(d, items[i]);
    return TCULL_OK;
}

#if TCULL_WITH_BVH
constexpr uint32_t kMaxItems =
    0x3FFFFFFFu; // keeps every size computation inside 64 bits and every index inside 30

// A node covers the items order[start, end). A leaf has right == 0 (the root is never a right child); an
// internal node's left child is the next node and its right child is `right`: the tree is stored in
// pre-order, so a refit can run backwards over the array.
struct Node {
    float mn[3], mx[3];
    uint32_t start, end, right;
};

struct Block { // the header of the one memory block a BVH lives in
    tmAllocator alloc;
    size_t size;
    uint32_t count, nodeCount, depth;
    Node* nodes;
    uint32_t*
        order; // the items, grouped by leaf: order[k] is the caller's index of the k-th item in tree order
    tmAabb* boxes; // boxes[k] is the box of order[k]
};

void* mallocAlloc(void*, size_t size, size_t) {
    return std::malloc(size);
}
void mallocFree(void*, void* p, size_t) {
    std::free(p);
}

bool validBox(const tmAabb& b) {
    return std::isfinite(b.min.x) && std::isfinite(b.min.y) && std::isfinite(b.min.z) &&
           std::isfinite(b.max.x) && std::isfinite(b.max.y) && std::isfinite(b.max.z) && b.min.x <= b.max.x &&
           b.min.y <= b.max.y && b.min.z <= b.max.z;
}

tmAabb nodeBox(const Node& n) {
    tmAabb b;
    b.min = tmV3(n.mn[0], n.mn[1], n.mn[2]);
    b.max = tmV3(n.mx[0], n.mx[1], n.mx[2]);
    return b;
}

void setBox(Node& n, const tmAabb& b) {
    n.mn[0] = b.min.x;
    n.mn[1] = b.min.y;
    n.mn[2] = b.min.z;
    n.mx[0] = b.max.x;
    n.mx[1] = b.max.y;
    n.mx[2] = b.max.z;
}

float centroid(const tmAabb& b, int axis) {
    const float lo = axis == 0 ? b.min.x : (axis == 1 ? b.min.y : b.min.z);
    const float hi = axis == 0 ? b.max.x : (axis == 1 ? b.max.y : b.max.z);
    return (lo + hi) * 0.5f;
}

struct Builder {
    Block* blk;
    const tmAabb* in;
    uint32_t maxLeaf;

    uint32_t build(uint32_t start, uint32_t end, uint32_t depth) {
        const uint32_t id = blk->nodeCount++;
        tmAabb box = tmAabbEmpty(), cbox = tmAabbEmpty();
        for (uint32_t k = start; k < end; ++k) {
            const tmAabb& b = in[blk->order[k]];
            box = tmAabbMerge(box, b);
            cbox = tmAabbExpand(cbox, tmAabbCenter(b));
        }
        blk->depth = std::max(blk->depth, depth + 1);
        Node& self = blk->nodes[id];
        setBox(self, box);
        self.start = start;
        self.end = end;
        self.right = 0; // set below for an internal node
        if (end - start <= maxLeaf) {
            std::sort(blk->order + start,
                      blk->order + end); // a leaf's items in index order: the same on every standard library
            return id;
        }
        const tmVec3 ext = tmV3Sub(cbox.max, cbox.min);
        const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
        const uint32_t mid = start + (end - start) / 2;
        const tmAabb* boxes = in;
        std::nth_element(
            blk->order + start, blk->order + mid, blk->order + end, [boxes, axis](uint32_t a, uint32_t b) {
                const float ka = centroid(boxes[a], axis), kb = centroid(boxes[b], axis);
                return ka < kb ||
                       (ka == kb &&
                        a < b); // a strict total order: the two halves are the same sets on every platform
            });
        build(start, mid, depth + 1);
        const uint32_t right = build(mid, end, depth + 1);
        blk->nodes[id].right = right;
        return id;
    }
};

TcullResult readBounds(const tmAabb* bounds, uint32_t count) {
    if (count > kMaxItems || (count > 0 && bounds == nullptr))
        return TCULL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i)
        if (!validBox(bounds[i]))
            return TCULL_ERROR_INVALID_ARGUMENT;
    return TCULL_OK;
}
#endif // TCULL_WITH_BVH

} // namespace
} // namespace tessera::cull

using namespace tessera::cull;

struct TcullBvhImpl {
#if TCULL_WITH_BVH
    Block block;
#endif
};

extern "C" {

void TCULL_CALL tcullGetVersion(int32_t* major, int32_t* minor, int32_t* patch) {
    if (major)
        *major = TCULL_VERSION_MAJOR;
    if (minor)
        *minor = TCULL_VERSION_MINOR;
    if (patch)
        *patch = TCULL_VERSION_PATCH;
}

int32_t TCULL_CALL tcullGetAbiVersion(void) {
    return TCULL_ABI_VERSION;
}

TcullResult TCULL_CALL tcullGetBuildInfo(TcullBuildInfo* outInfo) {
    if (outInfo == nullptr || outInfo->structSize < 3 * sizeof(uint32_t))
        return TCULL_ERROR_INVALID_ARGUMENT;
    TcullBuildInfo info{};
    info.structSize = static_cast<uint32_t>(sizeof(info));
    info.abiVersion = TCULL_ABI_VERSION;
    info.features = TCULL_WITH_BVH ? TCULL_FEATURE_BVH : 0u;
    std::memcpy(outInfo, &info, std::min<size_t>(outInfo->structSize, sizeof(info)));
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullCullSpheres(const TcullCullDesc* desc, const tmSphere* spheres, uint32_t count,
                                        uint8_t* outResults) {
    return cullBatch(desc, spheres, count, outResults, testSphere);
}

TcullResult TCULL_CALL tcullCullBoxes(const TcullCullDesc* desc, const tmAabb* boxes, uint32_t count,
                                      uint8_t* outResults) {
    return cullBatch(desc, boxes, count, outResults, testBox);
}

TcullResult TCULL_CALL tcullCompactVisible(const uint8_t* results, uint32_t count, uint32_t* outIndices,
                                           uint32_t capacity, uint32_t* outCount) {
    if (outCount == nullptr || (count > 0 && results == nullptr) || (capacity > 0 && outIndices == nullptr))
        return TCULL_ERROR_INVALID_ARGUMENT;
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (TCULL_IS_CULLED(results[i]))
            continue;
        if (n < capacity)
            outIndices[n] = i;
        ++n;
    }
    *outCount = n;
    return n > capacity ? TCULL_ERROR_BUFFER_TOO_SMALL : TCULL_OK;
}

#if TCULL_WITH_BVH

TcullResult TCULL_CALL tcullBvhCreate(const TcullBvhDesc* desc, TcullBvh* outBvh) {
    if (outBvh == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    *outBvh = nullptr;
    TcullBvhDesc d;
    if (!readStruct(desc, d))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const TcullResult r = readBounds(d.bounds, d.count);
    if (r != TCULL_OK)
        return r;
    tmAllocator alloc = {mallocAlloc, mallocFree, nullptr};
    if (d.allocator != nullptr) {
        alloc = *d.allocator;
        if (alloc.alloc == nullptr || alloc.free == nullptr)
            return TCULL_ERROR_INVALID_ARGUMENT;
    }
    const uint32_t maxLeaf = d.maxLeafSize == 0 ? 4u : d.maxLeafSize;

    // One block: [header | nodes (at most 2 per item) | order | boxes]
    const uint64_t n = d.count;
    const uint64_t total = ((sizeof(TcullBvhImpl) + 15) & ~uint64_t{15}) + 2 * n * sizeof(Node) +
                           n * sizeof(uint32_t) + n * sizeof(tmAabb) + 16;
    if (total > static_cast<uint64_t>(SIZE_MAX))
        return TCULL_ERROR_OUT_OF_MEMORY;
    void* mem = alloc.alloc(alloc.user, static_cast<size_t>(total), 16);
    if (mem == nullptr)
        return TCULL_ERROR_OUT_OF_MEMORY;
    if (reinterpret_cast<uintptr_t>(mem) % alignof(TcullBvhImpl) != 0) {
        alloc.free(alloc.user, mem, static_cast<size_t>(total));
        return TCULL_ERROR_INVALID_ARGUMENT; // an allocator that ignores the alignment it was asked for
    }
    auto* impl = static_cast<TcullBvhImpl*>(mem);
    Block& blk = impl->block;
    blk = Block{};
    blk.alloc = alloc;
    blk.size = static_cast<size_t>(total);
    blk.count = d.count;
    unsigned char* p = static_cast<unsigned char*>(mem) + ((sizeof(TcullBvhImpl) + 15) & ~size_t{15});
    blk.nodes = reinterpret_cast<Node*>(p);
    p += 2 * static_cast<size_t>(n) * sizeof(Node);
    blk.order = reinterpret_cast<uint32_t*>(p);
    p += static_cast<size_t>(n) * sizeof(uint32_t);
    blk.boxes = reinterpret_cast<tmAabb*>(p);
    if (d.count > 0) {
        for (uint32_t i = 0; i < d.count; ++i)
            blk.order[i] = i;
        Builder b{&blk, d.bounds, maxLeaf};
        b.build(0, d.count, 0);
        for (uint32_t k = 0; k < d.count; ++k)
            blk.boxes[k] = d.bounds[blk.order[k]];
    }
    *outBvh = impl;
    return TCULL_OK;
}

void TCULL_CALL tcullBvhDestroy(TcullBvh bvh) {
    if (bvh == nullptr)
        return;
    const tmAllocator alloc = bvh->block.alloc;
    const size_t size = bvh->block.size;
    alloc.free(alloc.user, bvh, size);
}

TcullResult TCULL_CALL tcullBvhRefit(TcullBvh bvh, const tmAabb* bounds, uint32_t count) {
    if (bvh == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    Block& blk = bvh->block;
    if (count != blk.count)
        return TCULL_ERROR_INVALID_ARGUMENT;
    const TcullResult r = readBounds(bounds, count); // everything is checked before anything changes
    if (r != TCULL_OK)
        return r;
    for (uint32_t k = 0; k < count; ++k)
        blk.boxes[k] = bounds[blk.order[k]];
    for (uint32_t i = blk.nodeCount; i-- > 0;) {
        Node& n = blk.nodes[i];
        tmAabb box = tmAabbEmpty();
        if (n.right == 0) {
            for (uint32_t k = n.start; k < n.end; ++k)
                box = tmAabbMerge(box, blk.boxes[k]);
        } else {
            box = tmAabbMerge(nodeBox(blk.nodes[i + 1]), nodeBox(blk.nodes[n.right]));
        }
        setBox(n, box);
    }
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullBvhCull(TcullBvh bvh, const TcullCullDesc* desc, uint32_t* outIndices,
                                    uint32_t capacity, uint32_t* outCount) {
    if (bvh == nullptr || outCount == nullptr || (capacity > 0 && outIndices == nullptr))
        return TCULL_ERROR_INVALID_ARGUMENT;
    TcullCullDesc d;
    if (!readStruct(desc, d))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const TcullResult v = validate(d);
    if (v != TCULL_OK)
        return v;
    const Block& blk = bvh->block;
    uint32_t n = 0;
    auto emit = [&](uint32_t index) {
        if (n < capacity)
            outIndices[n] = index;
        ++n;
    };
    const bool frustumOnly = d.tests == TCULL_TEST_FRUSTUM;
    uint32_t stack[128]; // the tree is balanced: its depth is at most about 32, and a pop-push pair adds one
                         // entry per level
    uint32_t sp = 0;
    if (blk.nodeCount > 0)
        stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = blk.nodes[stack[--sp]];
        const tmAabb box = nodeBox(nd);
        int fc = TM_INSIDE;
        if (d.tests & TCULL_TEST_FRUSTUM) {
            for (int i = 0; i < 6 && fc != TM_OUTSIDE; ++i) {
                const int c = tmPlaneClassifyAabb(d.frustum->planes[i], box);
                if (c == TM_OUTSIDE)
                    fc = TM_OUTSIDE;
                else if (c == TM_INTERSECTS)
                    fc = TM_INTERSECTS;
            }
            if (fc == TM_OUTSIDE)
                continue;
        }
        if ((d.tests & TCULL_TEST_DISTANCE) && nearestDistance(d.eye, box) > d.maxDistance)
            continue;
        if (fc == TM_INSIDE && frustumOnly) { // the whole subtree is visible: no need to look at it
            for (uint32_t k = nd.start; k < nd.end; ++k)
                emit(blk.order[k]);
        } else if (nd.right == 0) {
            for (uint32_t k = nd.start; k < nd.end; ++k)
                if (!TCULL_IS_CULLED(testBox(d, blk.boxes[k])))
                    emit(blk.order[k]);
        } else {
            stack[sp++] = nd.right;
            stack[sp++] = static_cast<uint32_t>(&nd - blk.nodes) + 1;
        }
    }
    *outCount = n;
    return n > capacity ? TCULL_ERROR_BUFFER_TOO_SMALL : TCULL_OK;
}

TcullResult TCULL_CALL tcullBvhGetInfo(TcullBvh bvh, TcullBvhInfo* outInfo) {
    if (bvh == nullptr || outInfo == nullptr || outInfo->structSize < 2 * sizeof(uint32_t))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const Block& blk = bvh->block;
    TcullBvhInfo info{};
    info.structSize = static_cast<uint32_t>(sizeof(info));
    info.itemCount = blk.count;
    info.nodeCount = blk.nodeCount;
    info.depth = blk.depth;
    const tmAabb all = blk.nodeCount > 0 ? nodeBox(blk.nodes[0]) : tmAabbEmpty();
    info.boundsMin[0] = all.min.x;
    info.boundsMin[1] = all.min.y;
    info.boundsMin[2] = all.min.z;
    info.boundsMax[0] = all.max.x;
    info.boundsMax[1] = all.max.y;
    info.boundsMax[2] = all.max.z;
    std::memcpy(outInfo, &info, std::min<size_t>(outInfo->structSize, sizeof(info)));
    return TCULL_OK;
}

#else // TCULL_WITH_BVH == 0: the entry points stay, and say so

TcullResult TCULL_CALL tcullBvhCreate(const TcullBvhDesc*, TcullBvh* outBvh) {
    if (outBvh != nullptr)
        *outBvh = nullptr;
    return TCULL_ERROR_UNSUPPORTED;
}
void TCULL_CALL tcullBvhDestroy(TcullBvh) {}
TcullResult TCULL_CALL tcullBvhRefit(TcullBvh, const tmAabb*, uint32_t) {
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullBvhCull(TcullBvh, const TcullCullDesc*, uint32_t*, uint32_t, uint32_t* outCount) {
    if (outCount != nullptr)
        *outCount = 0;
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullBvhGetInfo(TcullBvh, TcullBvhInfo*) {
    return TCULL_ERROR_UNSUPPORTED;
}

#endif // TCULL_WITH_BVH

} // extern "C"
