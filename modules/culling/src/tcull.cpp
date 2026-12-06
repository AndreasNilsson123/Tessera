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
#ifndef TCULL_WITH_OCCLUSION
#define TCULL_WITH_OCCLUSION 1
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

constexpr uint32_t kMaxItems =
    0x3FFFFFFFu; // keeps every size computation inside 64 bits and every index inside 30

[[maybe_unused]] void* mallocAlloc(void*, size_t size, size_t) {
    return std::malloc(size);
}
[[maybe_unused]] void mallocFree(void*, void* p, size_t) {
    std::free(p);
}

[[maybe_unused]] bool validBox(const tmAabb& b) {
    return std::isfinite(b.min.x) && std::isfinite(b.min.y) && std::isfinite(b.min.z) &&
           std::isfinite(b.max.x) && std::isfinite(b.max.y) && std::isfinite(b.max.z) && b.min.x <= b.max.x &&
           b.min.y <= b.max.y && b.min.z <= b.max.z;
}

#if TCULL_WITH_BVH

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

#if TCULL_WITH_OCCLUSION
constexpr uint32_t kOccFlags = TCULL_OCCLUSION_REVERSE_Z | TCULL_OCCLUSION_CLIP_NEG_ONE;
constexpr uint32_t kOccMaxSide = 8192, kOccMaxPixels = 1u << 24;
constexpr double kMinW = 1e-7; // a vertex nearer the eye's plane than this is clipped away

struct OccHeader { // the header of the one memory block a depth buffer lives in
    tmAllocator alloc;
    size_t size;
    uint32_t width, height, flags;
    float* depth; // width * height, 0 nearest .. 1 farthest, row 0 at the bottom
};

struct Clip {
    double x, y, z, w;
};

Clip toClip(const tmMat4& m, double x, double y, double z) {
    const float* a = m.m;
    return {a[0] * x + a[4] * y + a[8] * z + a[12], a[1] * x + a[5] * y + a[9] * z + a[13],
            a[2] * x + a[6] * y + a[10] * z + a[14], a[3] * x + a[7] * y + a[11] * z + a[15]};
}

// Signed distance from the near plane (>= 0 is in front of it), in the projection the flags describe.
double nearDistance(uint32_t flags, const Clip& c) {
    if (flags & TCULL_OCCLUSION_REVERSE_Z)
        return c.w - c.z;
    return (flags & TCULL_OCCLUSION_CLIP_NEG_ONE) ? c.z + c.w : c.z;
}

// The depth the buffer stores: 0 nearest, 1 farthest, whatever the projection.
double bufferDepth(uint32_t flags, const Clip& c) {
    double d = c.z / c.w;
    if (flags & TCULL_OCCLUSION_CLIP_NEG_ONE)
        d = d * 0.5 + 0.5;
    if (flags & TCULL_OCCLUSION_REVERSE_Z)
        d = 1.0 - d;
    return d;
}

struct Screen {
    double x, y, d;
};

Screen toScreen(const OccHeader& h, const Clip& c) {
    return {(c.x / c.w * 0.5 + 0.5) * h.width, (c.y / c.w * 0.5 + 0.5) * h.height, bufferDepth(h.flags, c)};
}

// Keeps the part of a convex polygon where dist(v) >= 0 (Sutherland-Hodgman). `in` holds n <= 5 vertices.
template <class Dist> int clipPolygon(const Clip* in, int n, Clip* out, Dist dist) {
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const Clip &a = in[i], &b = in[(i + 1) % n];
        const double da = dist(a), db = dist(b);
        if (da >= 0)
            out[m++] = a;
        if ((da >= 0) != (db >= 0)) {
            const double t = da / (da - db);
            out[m++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                        a.w + (b.w - a.w) * t};
        }
    }
    return m;
}

// Both faces, no fill rule: a pixel whose centre is inside or on the triangle takes the nearer depth, so a
// pixel on a shared edge is simply written twice. shortcut: double precision per pixel and no tiles or SIMD;
// upgrade when the rasterizer shows up in a profile.
void drawTriangle(OccHeader& h, const Screen& a, const Screen& b, const Screen& c) {
    double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (!(area != 0.0) || !std::isfinite(area))
        return;
    const double sign = area < 0 ? -1.0 : 1.0;
    area *= sign;
    const double W = h.width, H = h.height;
    const double fx0 = std::ceil(std::min({a.x, b.x, c.x}) - 0.5),
                 fx1 = std::floor(std::max({a.x, b.x, c.x}) - 0.5);
    const double fy0 = std::ceil(std::min({a.y, b.y, c.y}) - 0.5),
                 fy1 = std::floor(std::max({a.y, b.y, c.y}) - 0.5);
    if (!(fx1 >= 0 && fy1 >= 0 && fx0 <= W - 1 && fy0 <= H - 1))
        return; // also false for NaN
    const int x0 = static_cast<int>(std::max(fx0, 0.0)), x1 = static_cast<int>(std::min(fx1, W - 1));
    const int y0 = static_cast<int>(std::max(fy0, 0.0)), y1 = static_cast<int>(std::min(fy1, H - 1));
    for (int y = y0; y <= y1; ++y) {
        float* row = h.depth + static_cast<size_t>(y) * h.width;
        const double py = y + 0.5;
        for (int x = x0; x <= x1; ++x) {
            const double px = x + 0.5;
            const double w0 = sign * ((c.x - b.x) * (py - b.y) - (c.y - b.y) * (px - b.x));
            const double w1 = sign * ((a.x - c.x) * (py - c.y) - (a.y - c.y) * (px - c.x));
            const double w2 = sign * ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x));
            if (w0 < 0 || w1 < 0 || w2 < 0)
                continue;
            double d = (w0 * a.d + w1 * b.d + w2 * c.d) / area;
            d = d < 0 ? 0 : (d > 1 ? 1 : d);
            if (d < row[x])
                row[x] = static_cast<float>(d);
        }
    }
}

void drawClipTriangle(OccHeader& h, const Clip& a, const Clip& b, const Clip& c) {
    const Clip tri[3] = {a, b, c};
    Clip p[5], q[5];
    const uint32_t flags = h.flags;
    int n = clipPolygon(tri, 3, p, [&](const Clip& v) { return nearDistance(flags, v); });
    if (n < 3)
        return;
    n = clipPolygon(p, n, q, [](const Clip& v) { return v.w - kMinW; });
    if (n < 3)
        return;
    Screen s[5];
    for (int i = 0; i < n; ++i)
        s[i] = toScreen(h, q[i]);
    for (int i = 1; i + 1 < n; ++i)
        drawTriangle(h, s[0], s[i], s[i + 1]);
}

bool finiteMatrix(const tmMat4& m) {
    for (float v : m.m)
        if (!std::isfinite(v))
            return false;
    return true;
}

// The 8 corners of a box: bit 0 of the index picks x, bit 1 y, bit 2 z. The 12 triangles of its 6 faces.
tmVec3 corner(const tmAabb& b, int i) {
    return tmV3((i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z);
}
constexpr int kBoxTris[12][3] = {{0, 1, 3}, {0, 3, 2}, {4, 6, 7}, {4, 7, 5}, {0, 4, 5}, {0, 5, 1},
                                 {2, 3, 7}, {2, 7, 6}, {0, 2, 6}, {0, 6, 4}, {1, 5, 7}, {1, 7, 3}};
#endif // TCULL_WITH_OCCLUSION

} // namespace
} // namespace tessera::cull

using namespace tessera::cull;

struct TcullBvhImpl {
#if TCULL_WITH_BVH
    Block block;
#endif
};

struct TcullOcclusionImpl {
#if TCULL_WITH_OCCLUSION
    OccHeader h;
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
    info.features =
        (TCULL_WITH_BVH ? TCULL_FEATURE_BVH : 0u) | (TCULL_WITH_OCCLUSION ? TCULL_FEATURE_OCCLUSION : 0u);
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

#if TCULL_WITH_OCCLUSION

TcullResult TCULL_CALL tcullOcclusionCreate(const TcullOcclusionDesc* desc, TcullOcclusion* outOcc) {
    if (outOcc == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    *outOcc = nullptr;
    TcullOcclusionDesc d;
    if (!readStruct(desc, d))
        return TCULL_ERROR_INVALID_ARGUMENT;
    if ((d.flags & ~kOccFlags) != 0)
        return TCULL_ERROR_UNSUPPORTED;
    if (d.width == 0 || d.height == 0 || d.width > kOccMaxSide || d.height > kOccMaxSide ||
        static_cast<uint64_t>(d.width) * d.height > kOccMaxPixels)
        return TCULL_ERROR_INVALID_ARGUMENT;
    tmAllocator alloc = {mallocAlloc, mallocFree, nullptr};
    if (d.allocator != nullptr) {
        alloc = *d.allocator;
        if (alloc.alloc == nullptr || alloc.free == nullptr)
            return TCULL_ERROR_INVALID_ARGUMENT;
    }
    const size_t head = (sizeof(TcullOcclusionImpl) + 15) & ~size_t{15};
    const size_t total =
        head + static_cast<size_t>(d.width) * d.height * sizeof(float); // at most 64 MiB + header
    void* mem = alloc.alloc(alloc.user, total, 16);
    if (mem == nullptr)
        return TCULL_ERROR_OUT_OF_MEMORY;
    if (reinterpret_cast<uintptr_t>(mem) % alignof(TcullOcclusionImpl) != 0) {
        alloc.free(alloc.user, mem, total);
        return TCULL_ERROR_INVALID_ARGUMENT; // an allocator that ignores the alignment it was asked for
    }
    auto* impl = static_cast<TcullOcclusionImpl*>(mem);
    impl->h = OccHeader{alloc,    total,   d.width,
                        d.height, d.flags, reinterpret_cast<float*>(static_cast<unsigned char*>(mem) + head)};
    std::fill_n(impl->h.depth, static_cast<size_t>(d.width) * d.height, 1.0f);
    *outOcc = impl;
    return TCULL_OK;
}

void TCULL_CALL tcullOcclusionDestroy(TcullOcclusion occ) {
    if (occ == nullptr)
        return;
    const tmAllocator alloc = occ->h.alloc;
    const size_t size = occ->h.size;
    alloc.free(alloc.user, occ, size);
}

TcullResult TCULL_CALL tcullOcclusionClear(TcullOcclusion occ) {
    if (occ == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    std::fill_n(occ->h.depth, static_cast<size_t>(occ->h.width) * occ->h.height, 1.0f);
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullOcclusionGetDepth(TcullOcclusion occ, const float** outDepth) {
    if (occ == nullptr || outDepth == nullptr)
        return TCULL_ERROR_INVALID_ARGUMENT;
    *outDepth = occ->h.depth;
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullOcclusionRasterize(TcullOcclusion occ, const TcullOccluderDesc* desc) {
    TcullOccluderDesc d;
    if (occ == nullptr || !readStruct(desc, d) || d.viewProj == nullptr || !finiteMatrix(*d.viewProj))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const uint32_t stride = d.positionStride == 0 ? 12u : d.positionStride;
    const uint32_t indexCount = d.indices != nullptr ? d.indexCount : d.vertexCount - d.vertexCount % 3;
    if (stride < 12 || stride % 4 != 0 || d.vertexCount > kMaxItems || indexCount > kMaxItems ||
        indexCount % 3 != 0 || (d.vertexCount > 0 && d.positions == nullptr) ||
        (indexCount > 0 && d.indices == nullptr && d.vertexCount < indexCount))
        return TCULL_ERROR_INVALID_ARGUMENT;
    if (d.indices != nullptr)
        for (uint32_t i = 0; i < indexCount; ++i)
            if (d.indices[i] >= d.vertexCount)
                return TCULL_ERROR_INVALID_ARGUMENT; // checked before anything is drawn
    const auto* base = reinterpret_cast<const unsigned char*>(d.positions);
    auto vertex = [&](uint32_t i) {
        float p[3];
        std::memcpy(p, base + static_cast<size_t>(i) * stride, sizeof(p));
        return toClip(*d.viewProj, p[0], p[1], p[2]);
    };
    for (uint32_t t = 0; t < indexCount; t += 3) {
        const uint32_t i0 = d.indices ? d.indices[t] : t, i1 = d.indices ? d.indices[t + 1] : t + 1,
                       i2 = d.indices ? d.indices[t + 2] : t + 2;
        const Clip a = vertex(i0), b = vertex(i1), c = vertex(i2);
        if (std::isfinite(a.x + a.y + a.z + a.w + b.x + b.y + b.z + b.w + c.x + c.y + c.z + c.w))
            drawClipTriangle(occ->h, a, b, c); // a triangle with a NaN or infinite vertex is skipped
    }
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullOcclusionRasterizeBoxes(TcullOcclusion occ, const tmMat4* viewProj,
                                                    const tmAabb* boxes, uint32_t count) {
    if (occ == nullptr || viewProj == nullptr || !finiteMatrix(*viewProj) || count > kMaxItems ||
        (count > 0 && boxes == nullptr))
        return TCULL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i)
        if (!validBox(boxes[i]))
            return TCULL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) {
        Clip c[8];
        for (int k = 0; k < 8; ++k) {
            const tmVec3 p = corner(boxes[i], k);
            c[k] = toClip(*viewProj, p.x, p.y, p.z);
        }
        for (const auto& t : kBoxTris)
            drawClipTriangle(occ->h, c[t[0]], c[t[1]], c[t[2]]);
    }
    return TCULL_OK;
}

TcullResult TCULL_CALL tcullOcclusionTestBoxes(TcullOcclusion occ, const tmMat4* viewProj,
                                               const tmAabb* boxes, uint32_t count, uint8_t* inOutResults) {
    if (occ == nullptr || viewProj == nullptr || !finiteMatrix(*viewProj) || count > kMaxItems ||
        (count > 0 && (boxes == nullptr || inOutResults == nullptr)))
        return TCULL_ERROR_INVALID_ARGUMENT;
    const OccHeader& h = occ->h;
    for (uint32_t i = 0; i < count; ++i) {
        if (TCULL_IS_CULLED(inOutResults[i]))
            continue;
        const tmAabb& b = boxes[i];
        if (!validBox(b))
            continue; // a NaN box: no test can prove it hidden
        double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300, minD = 1e300;
        bool testable = true;
        for (int k = 0; k < 8 && testable; ++k) {
            const tmVec3 p = corner(b, k);
            const Clip c = toClip(*viewProj, p.x, p.y, p.z);
            if (!(nearDistance(h.flags, c) > 0.0 && c.w > kMinW)) {
                testable = false; // reaches the near plane (or is behind the eye): the rectangle is unbounded
                break;
            }
            const Screen s = toScreen(h, c);
            minX = std::min(minX, s.x), maxX = std::max(maxX, s.x);
            minY = std::min(minY, s.y), maxY = std::max(maxY, s.y);
            minD = std::min(minD, s.d);
        }
        if (!testable || !(minX < h.width && maxX >= 0 && minY < h.height && maxY >= 0))
            continue; // also false for NaN: off the screen is the frustum test's business
        const int x0 = static_cast<int>(std::max(std::floor(minX), 0.0));
        const int x1 = static_cast<int>(std::min(std::floor(maxX), h.width - 1.0));
        const int y0 = static_cast<int>(std::max(std::floor(minY), 0.0));
        const int y1 = static_cast<int>(std::min(std::floor(maxY), h.height - 1.0));
        bool hidden = true;
        for (int y = y0; y <= y1 && hidden; ++y) {
            const float* row = h.depth + static_cast<size_t>(y) * h.width;
            for (int x = x0; x <= x1; ++x)
                if (!(static_cast<double>(row[x]) < minD)) {
                    hidden = false;
                    break;
                }
        }
        if (hidden)
            inOutResults[i] = TCULL_CULLED_OCCLUDED;
    }
    return TCULL_OK;
}

#else // TCULL_WITH_OCCLUSION

TcullResult TCULL_CALL tcullOcclusionCreate(const TcullOcclusionDesc*, TcullOcclusion* outOcc) {
    if (outOcc != nullptr)
        *outOcc = nullptr;
    return TCULL_ERROR_UNSUPPORTED;
}
void TCULL_CALL tcullOcclusionDestroy(TcullOcclusion) {}
TcullResult TCULL_CALL tcullOcclusionClear(TcullOcclusion) {
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullOcclusionGetDepth(TcullOcclusion, const float** outDepth) {
    if (outDepth != nullptr)
        *outDepth = nullptr;
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullOcclusionRasterize(TcullOcclusion, const TcullOccluderDesc*) {
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullOcclusionRasterizeBoxes(TcullOcclusion, const tmMat4*, const tmAabb*, uint32_t) {
    return TCULL_ERROR_UNSUPPORTED;
}
TcullResult TCULL_CALL tcullOcclusionTestBoxes(TcullOcclusion, const tmMat4*, const tmAabb*, uint32_t,
                                               uint8_t*) {
    return TCULL_ERROR_UNSUPPORTED;
}

#endif // TCULL_WITH_OCCLUSION

} // extern "C"
