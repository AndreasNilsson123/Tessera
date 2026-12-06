// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// tcull against references written out longhand, against the geometry itself (sample points inside an
// object), and against each other (the hierarchy must agree with the batched call). A fixed seed, no GPU.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

#include "tcull/tcull.h"

static int g_checks, g_fail;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        ++g_checks;                                                                                          \
        if (!(c)) {                                                                                          \
            ++g_fail;                                                                                        \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);                                \
        }                                                                                                    \
    } while (0)

static uint32_t g_rng = 987654321u;
static float frand(float lo, float hi) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return lo + (hi - lo) * (static_cast<float>(g_rng >> 8) / 16777216.0f);
}
static tmVec3 rvec(float lo, float hi) {
    return tmV3(frand(lo, hi), frand(lo, hi), frand(lo, hi));
}

static std::vector<tmAabb> randomBoxes(size_t n, float world, float maxSize) {
    std::vector<tmAabb> v(n);
    for (auto& b : v) {
        b.min = rvec(-world, world);
        b.max = tmV3Add(b.min, rvec(0.01f, maxSize));
    }
    return v;
}
static std::vector<tmSphere> randomSpheres(size_t n, float world, float maxRadius) {
    std::vector<tmSphere> v(n);
    for (auto& s : v) {
        s.center = rvec(-world, world);
        s.radius = frand(0.01f, maxRadius);
    }
    return v;
}

struct View {
    tmFrustum frustum;
    TcullCullDesc desc;
};
static View randomView(unsigned tests, float maxDistance = 60.0f, float minPixels = 6.0f) {
    View v{};
    const unsigned flags = static_cast<unsigned>(frand(0.0f, 8.0f)) & 7u;
    const tmVec3 eye = rvec(-10, 10), at = rvec(-30, 30);
    const tmMat4 view = tmMat4LookAt(eye, at, tmV3(0, 1, 0));
    const tmMat4 proj = tmMat4Perspective(frand(0.6f, 1.5f), frand(0.8f, 2.0f), 0.5f, 80.0f, flags);
    const tmMat4 vp = tmMat4Mul(&proj, &view);
    v.frustum = tmFrustumFromMatrix(&vp, flags);
    v.desc.structSize = sizeof(TcullCullDesc);
    v.desc.tests = tests;
    v.desc.frustum = &v.frustum;
    v.desc.eye[0] = eye.x;
    v.desc.eye[1] = eye.y;
    v.desc.eye[2] = eye.z;
    v.desc.maxDistance = maxDistance;
    v.desc.minPixels = minPixels;
    v.desc.pixelsPerUnit =
        540.0f / std::tan(0.5f * 1.0f); // a 1080-pixel-high viewport with a 1 radian field of view
    return v;
}
static void fixFrustumPointer(View& v) {
    v.desc.frustum = &v.frustum;
}

// ---- the reference: the rules of docs/culling.md written out as plainly as possible ----
static uint8_t refSphere(const View& v, const tmSphere& s) {
    const float dx = s.center.x - v.desc.eye[0], dy = s.center.y - v.desc.eye[1],
                dz = s.center.z - v.desc.eye[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if ((v.desc.tests & TCULL_TEST_DISTANCE) && dist - s.radius > v.desc.maxDistance)
        return TCULL_CULLED_DISTANCE;
    if ((v.desc.tests & TCULL_TEST_SIZE) && dist > s.radius &&
        2.0f * s.radius * v.desc.pixelsPerUnit / dist < v.desc.minPixels)
        return TCULL_CULLED_SIZE;
    if (!(v.desc.tests & TCULL_TEST_FRUSTUM))
        return TCULL_VISIBLE_PARTIAL;
    bool allInside = true;
    for (unsigned i = 0; i < 6; ++i) {
        const tmPlane& p = v.frustum.planes[i];
        const float d = p.normal.x * s.center.x + p.normal.y * s.center.y + p.normal.z * s.center.z + p.d;
        if (d < -s.radius)
            return static_cast<uint8_t>(TCULL_CULLED_LEFT + i);
        if (!(d > s.radius))
            allInside = false;
    }
    return allInside ? TCULL_VISIBLE_INSIDE : TCULL_VISIBLE_PARTIAL;
}
static uint8_t refBox(const View& v, const tmAabb& b) {
    const float* e = v.desc.eye;
    const float cx = (b.min.x + b.max.x) * 0.5f, cy = (b.min.y + b.max.y) * 0.5f,
                cz = (b.min.z + b.max.z) * 0.5f;
    const float hx = (b.max.x - b.min.x) * 0.5f, hy = (b.max.y - b.min.y) * 0.5f,
                hz = (b.max.z - b.min.z) * 0.5f;
    const float nx = std::max({b.min.x - e[0], 0.0f, e[0] - b.max.x}),
                ny = std::max({b.min.y - e[1], 0.0f, e[1] - b.max.y}),
                nz = std::max({b.min.z - e[2], 0.0f, e[2] - b.max.z});
    if ((v.desc.tests & TCULL_TEST_DISTANCE) && std::sqrt(nx * nx + ny * ny + nz * nz) > v.desc.maxDistance)
        return TCULL_CULLED_DISTANCE;
    if (v.desc.tests & TCULL_TEST_SIZE) {
        const float r = std::sqrt(hx * hx + hy * hy + hz * hz);
        const float dist =
            std::sqrt((cx - e[0]) * (cx - e[0]) + (cy - e[1]) * (cy - e[1]) + (cz - e[2]) * (cz - e[2]));
        if (dist > r && 2.0f * r * v.desc.pixelsPerUnit / dist < v.desc.minPixels)
            return TCULL_CULLED_SIZE;
    }
    if (!(v.desc.tests & TCULL_TEST_FRUSTUM))
        return TCULL_VISIBLE_PARTIAL;
    bool allInside = true;
    for (unsigned i = 0; i < 6; ++i) {
        const tmPlane& p = v.frustum.planes[i];
        const float r = hx * std::fabs(p.normal.x) + hy * std::fabs(p.normal.y) + hz * std::fabs(p.normal.z);
        const float d = p.normal.x * cx + p.normal.y * cy + p.normal.z * cz + p.d;
        if (d < -r)
            return static_cast<uint8_t>(TCULL_CULLED_LEFT + i);
        if (!(d > r))
            allInside = false;
    }
    return allInside ? TCULL_VISIBLE_INSIDE : TCULL_VISIBLE_PARTIAL;
}

static std::vector<uint32_t> visibleOf(const std::vector<uint8_t>& r) {
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < r.size(); ++i)
        if (!TCULL_IS_CULLED(r[i]))
            out.push_back(i);
    return out;
}

// The layouts are part of the ABI (docs/abi/culling.json holds them for the checker; these pin them for the
// compiler)
static_assert(sizeof(TcullBuildInfo) == 32 && offsetof(TcullBuildInfo, features) == 8,
              "TcullBuildInfo layout");
static_assert(sizeof(TcullCullDesc) == 64 && offsetof(TcullCullDesc, frustum) == 8 &&
                  offsetof(TcullCullDesc, eye) == 16 && offsetof(TcullCullDesc, pixelsPerUnit) == 36,
              "TcullCullDesc layout");
static_assert(sizeof(TcullBvhDesc) == 48 && offsetof(TcullBvhDesc, bounds) == 8 &&
                  offsetof(TcullBvhDesc, count) == 16 && offsetof(TcullBvhDesc, allocator) == 24,
              "TcullBvhDesc layout");
static_assert(sizeof(TcullBvhInfo) == 56 && offsetof(TcullBvhInfo, boundsMin) == 16, "TcullBvhInfo layout");

static void testApi() {
    int32_t a = -1, b = -1, c = -1;
    tcullGetVersion(&a, &b, &c);
    CHECK(a == TCULL_VERSION_MAJOR && b == TCULL_VERSION_MINOR && c == TCULL_VERSION_PATCH);
    tcullGetVersion(nullptr, nullptr, nullptr); // allowed
    CHECK(tcullGetAbiVersion() == TCULL_ABI_VERSION);
    TcullBuildInfo info{};
    CHECK(tcullGetBuildInfo(&info) == TCULL_ERROR_INVALID_ARGUMENT); // structSize not set
    info.structSize = sizeof(info);
    CHECK(tcullGetBuildInfo(&info) == TCULL_OK && info.abiVersion == TCULL_ABI_VERSION &&
          (info.features & TCULL_FEATURE_BVH));
    CHECK(tcullGetBuildInfo(nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    // a caller with an older, shorter struct: only what it declared is written
    struct Short {
        uint32_t structSize, abiVersion, features;
        uint32_t guard;
    } sh = {12, 0, 0, 0xDEADBEEFu};
    CHECK(tcullGetBuildInfo(reinterpret_cast<TcullBuildInfo*>(&sh)) == TCULL_OK && sh.guard == 0xDEADBEEFu &&
          sh.abiVersion == TCULL_ABI_VERSION);
}

static void testArguments() {
    View v = randomView(TCULL_TEST_FRUSTUM);
    fixFrustumPointer(v);
    const tmSphere s = {tmV3(0, 0, 0), 1};
    const tmAabb b = {tmV3(0, 0, 0), tmV3(1, 1, 1)};
    uint8_t out[4];
    CHECK(tcullCullSpheres(&v.desc, &s, 1, out) == TCULL_OK);
    CHECK(tcullCullBoxes(&v.desc, &b, 1, out) == TCULL_OK);
    CHECK(tcullCullSpheres(nullptr, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullCullSpheres(&v.desc, nullptr, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullCullSpheres(&v.desc, &s, 1, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullCullSpheres(&v.desc, nullptr, 0, nullptr) == TCULL_OK); // nothing to do needs no memory
    CHECK(tcullCullBoxes(&v.desc, nullptr, 0, nullptr) == TCULL_OK);
    {
        View w = v;
        fixFrustumPointer(w);
        w.desc.structSize = 4; // not even the first field after structSize
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.structSize = sizeof(TcullCullDesc);
        w.desc.tests = 0x80u;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) ==
              TCULL_ERROR_UNSUPPORTED); // a test this version does not have
        w.desc.tests = TCULL_TEST_FRUSTUM;
        w.desc.frustum = nullptr;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.tests = TCULL_TEST_DISTANCE;
        w.desc.maxDistance = -1.0f;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.maxDistance = NAN;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.maxDistance = INFINITY; // "no limit" is legal
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_OK && !TCULL_IS_CULLED(out[0]));
        w.desc.eye[1] = NAN;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.eye[1] = 0.0f;
        w.desc.tests = TCULL_TEST_SIZE;
        w.desc.pixelsPerUnit = 0.0f;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
        w.desc.pixelsPerUnit = 100.0f;
        w.desc.minPixels = -1.0f;
        CHECK(tcullCullSpheres(&w.desc, &s, 1, out) == TCULL_ERROR_INVALID_ARGUMENT);
    }
    { // a struct shorter than ours: the fields it does not have read as zero, and nothing past structSize is
      // read
        struct Old {
            uint32_t structSize, tests;
            const tmFrustum* frustum;
            float eye[3];
            float maxDistance;
            float garbage[8];
        } old{};
        old.structSize = offsetof(Old, maxDistance); // a caller from before maxDistance existed
        old.tests = TCULL_TEST_DISTANCE;
        old.eye[0] = old.eye[1] = old.eye[2] = 0.0f;
        old.maxDistance = 1000.0f; // beyond what it declared: must not be seen
        const tmSphere far_ = {tmV3(5, 0, 0), 0.5f};
        uint8_t r = 0;
        CHECK(tcullCullSpheres(reinterpret_cast<const TcullCullDesc*>(&old), &far_, 1, &r) == TCULL_OK);
        CHECK(r == TCULL_CULLED_DISTANCE); // maxDistance was read as 0, not 1000
    }
}

static void testBatches() {
    const unsigned testSets[] = {TCULL_TEST_FRUSTUM,
                                 TCULL_TEST_DISTANCE,
                                 TCULL_TEST_SIZE,
                                 TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE,
                                 TCULL_TEST_FRUSTUM | TCULL_TEST_SIZE,
                                 TCULL_TEST_DISTANCE | TCULL_TEST_SIZE,
                                 TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE | TCULL_TEST_SIZE,
                                 0u};
    int culledByFrustum = 0, culledByDistance = 0, culledBySize = 0, inside = 0, partial = 0;
    for (const unsigned tests : testSets) {
        for (int round = 0; round < 6; ++round) {
            View v = randomView(tests);
            fixFrustumPointer(v);
            const auto spheres = randomSpheres(700, 45.0f, 5.0f);
            const auto boxes = randomBoxes(700, 45.0f, 6.0f);
            std::vector<uint8_t> rs(spheres.size()), rb(boxes.size());
            CHECK(tcullCullSpheres(&v.desc, spheres.data(), static_cast<uint32_t>(spheres.size()),
                                   rs.data()) == TCULL_OK);
            CHECK(tcullCullBoxes(&v.desc, boxes.data(), static_cast<uint32_t>(boxes.size()), rb.data()) ==
                  TCULL_OK);
            for (size_t i = 0; i < spheres.size(); ++i) {
                CHECK(rs[i] == refSphere(v, spheres[i]));
                CHECK(rb[i] == refBox(v, boxes[i]));
                for (const uint8_t r : {rs[i], rb[i]}) {
                    culledByFrustum += r >= TCULL_CULLED_LEFT && r <= TCULL_CULLED_DEPTH1;
                    culledByDistance += r == TCULL_CULLED_DISTANCE;
                    culledBySize += r == TCULL_CULLED_SIZE;
                    inside += r == TCULL_VISIBLE_INSIDE;
                    partial += r == TCULL_VISIBLE_PARTIAL;
                }
            }
            // the geometry itself: a sphere culled by a plane has every one of its points behind that plane;
            // one reported wholly inside has every point inside all six; one culled by distance has every
            // point farther than maxDistance
            for (size_t i = 0; i < spheres.size(); i += 7) {
                const tmSphere& s = spheres[i];
                for (int k = 0; k < 8; ++k) {
                    const tmVec3 p =
                        tmV3Add(s.center, tmV3Scale(tmV3Normalize(rvec(-1, 1)), s.radius * frand(0, 1)));
                    if (rs[i] >= TCULL_CULLED_LEFT && rs[i] <= TCULL_CULLED_DEPTH1)
                        CHECK(tmPlaneDistance(v.frustum.planes[rs[i] - TCULL_CULLED_LEFT], p) < 1e-3f);
                    if (rs[i] == TCULL_VISIBLE_INSIDE)
                        for (int pl = 0; pl < 6; ++pl)
                            CHECK(tmPlaneDistance(v.frustum.planes[pl], p) > -1e-3f);
                    if (rs[i] == TCULL_CULLED_DISTANCE)
                        CHECK(std::sqrt(tmV3LengthSq(
                                  tmV3Sub(p, tmV3(v.desc.eye[0], v.desc.eye[1], v.desc.eye[2])))) >
                              v.desc.maxDistance - 1e-3f);
                }
            }
        }
    }
    // every kind of answer happened, or the comparisons above proved less than they seem to
    CHECK(culledByFrustum > 500 && culledByDistance > 100 && culledBySize > 100 && inside > 100 &&
          partial > 100);

    // distance and size, by hand
    View v = randomView(TCULL_TEST_DISTANCE | TCULL_TEST_SIZE, 10.0f, 10.0f);
    v.desc.eye[0] = v.desc.eye[1] = v.desc.eye[2] = 0.0f;
    v.desc.pixelsPerUnit = 100.0f;
    const tmSphere cases[] = {
        {tmV3(20, 0, 0), 1},       // nearest point 19 away: distance
        {tmV3(10.5f, 0, 0), 1},    // 9.5 away: not culled by distance; 2*1*100/10.5 = 19 px: kept
        {tmV3(9, 0, 0), 0.01f},    // 2*0.01*100/9 = 0.22 px: size
        {tmV3(0.5f, 0, 0), 2.0f}}; // the eye is inside it: never "too small"
    uint8_t r[4];
    CHECK(tcullCullSpheres(&v.desc, cases, 4, r) == TCULL_OK);
    CHECK(r[0] == TCULL_CULLED_DISTANCE && !TCULL_IS_CULLED(r[1]) && r[2] == TCULL_CULLED_SIZE &&
          !TCULL_IS_CULLED(r[3]));
    // a NaN object is reported visible, never culled
    const tmSphere nan = {tmV3(NAN, 0, 0), NAN};
    View w = randomView(TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE | TCULL_TEST_SIZE);
    fixFrustumPointer(w);
    uint8_t rn = 0;
    CHECK(tcullCullSpheres(&w.desc, &nan, 1, &rn) == TCULL_OK && !TCULL_IS_CULLED(rn));
}

static void testCompact() {
    const std::vector<uint8_t> r = {TCULL_VISIBLE_INSIDE,  TCULL_CULLED_LEFT, TCULL_VISIBLE_PARTIAL,
                                    TCULL_CULLED_DISTANCE, TCULL_CULLED_SIZE, TCULL_VISIBLE_PARTIAL};
    uint32_t out[8], n = 99;
    CHECK(tcullCompactVisible(r.data(), 6, out, 8, &n) == TCULL_OK && n == 3 && out[0] == 0 && out[1] == 2 &&
          out[2] == 5);
    uint32_t small[4] = {7, 7, 7, 7};
    CHECK(tcullCompactVisible(r.data(), 6, small, 2, &n) == TCULL_ERROR_BUFFER_TOO_SMALL && n == 3 &&
          small[0] == 0 && small[1] == 2 && small[2] == 7 &&
          small[3] == 7); // nothing written past the capacity
    CHECK(tcullCompactVisible(r.data(), 6, nullptr, 0, &n) == TCULL_ERROR_BUFFER_TOO_SMALL &&
          n == 3); // asking how many
    CHECK(tcullCompactVisible(nullptr, 0, nullptr, 0, &n) == TCULL_OK && n == 0);
    CHECK(tcullCompactVisible(r.data(), 6, out, 8, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullCompactVisible(nullptr, 6, out, 8, &n) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullCompactVisible(r.data(), 6, nullptr, 3, &n) == TCULL_ERROR_INVALID_ARGUMENT);
}

static TcullBvh makeBvh(const std::vector<tmAabb>& boxes, uint32_t leaf, const tmAllocator* alloc = nullptr) {
    TcullBvhDesc d{};
    d.structSize = sizeof(d);
    d.maxLeafSize = leaf;
    d.bounds = boxes.data();
    d.count = static_cast<uint32_t>(boxes.size());
    d.allocator = alloc;
    TcullBvh bvh = nullptr;
    const TcullResult r = tcullBvhCreate(&d, &bvh);
    CHECK(r == TCULL_OK && bvh != nullptr);
    return bvh;
}

static std::vector<uint32_t> bvhVisible(TcullBvh bvh, const TcullCullDesc& desc,
                                        TcullResult* result = nullptr) {
    uint32_t n = 0;
    TcullResult r = tcullBvhCull(bvh, &desc, nullptr, 0, &n);
    std::vector<uint32_t> out(n);
    if (n > 0)
        r = tcullBvhCull(bvh, &desc, out.data(), n, &n);
    else if (r == TCULL_ERROR_BUFFER_TOO_SMALL)
        r = TCULL_OK;
    if (result)
        *result = r;
    return out;
}

static void testBvh() {
    const uint32_t counts[] = {0, 1, 2, 3, 5, 17, 100, 1000, 6000};
    const uint32_t leaves[] = {0, 1, 4, 16};
    int compared = 0;
    for (const uint32_t n : counts) {
        for (const uint32_t leaf : leaves) {
            const auto boxes = randomBoxes(n, 40.0f, 5.0f);
            TcullBvh bvh = makeBvh(boxes, leaf);
            TcullBvhInfo info{};
            info.structSize = sizeof(info);
            CHECK(tcullBvhGetInfo(bvh, &info) == TCULL_OK && info.itemCount == n);
            CHECK(info.nodeCount <= 2 * std::max(n, 1u));
            uint32_t bound = 0;
            for (uint32_t m = std::max(n, 1u); m > 1; m = (m + 1) / 2)
                ++bound; // halving: the tree cannot be deeper than ceil(log2 n) + 1
            CHECK(info.depth <= bound + 2);
            if (n > 0) {
                tmAabb all = tmAabbEmpty();
                for (const auto& b : boxes)
                    all = tmAabbMerge(all, b);
                CHECK(info.boundsMin[0] == all.min.x && info.boundsMax[2] == all.max.z);
            } else {
                CHECK(info.boundsMin[0] > info.boundsMax[0]);
            }
            const unsigned testSets[] = {TCULL_TEST_FRUSTUM,
                                         TCULL_TEST_DISTANCE,
                                         TCULL_TEST_SIZE,
                                         TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE,
                                         TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE | TCULL_TEST_SIZE,
                                         0u};
            for (const unsigned tests : testSets) {
                View v = randomView(tests);
                fixFrustumPointer(v);
                std::vector<uint8_t> batch(boxes.size());
                CHECK(tcullCullBoxes(&v.desc, boxes.data(), n, batch.data()) == TCULL_OK);
                const auto expected = visibleOf(batch);
                TcullResult r = TCULL_OK;
                auto got = bvhVisible(bvh, v.desc, &r);
                CHECK(r == TCULL_OK);
                const auto again = bvhVisible(bvh, v.desc);
                CHECK(got == again); // deterministic
                std::sort(got.begin(), got.end());
                CHECK(got == expected); // the hierarchy and the batch agree
                CHECK(std::adjacent_find(got.begin(), got.end()) == got.end()); // no object twice
                compared += static_cast<int>(expected.size());
            }
            tcullBvhDestroy(bvh);
        }
    }
    CHECK(compared > 10000);
}

static void testRefit() {
    for (const float motion : {0.05f, 1.0f, 30.0f}) { // a little, some, and so far the tree no longer fits
        auto boxes = randomBoxes(2000, 40.0f, 4.0f);
        TcullBvh bvh = makeBvh(boxes, 4);
        for (int step = 0; step < 4; ++step) {
            for (auto& b : boxes) {
                const tmVec3 d = rvec(-motion, motion);
                b.min = tmV3Add(b.min, d);
                b.max = tmV3Add(b.max, d);
            }
            CHECK(tcullBvhRefit(bvh, boxes.data(), static_cast<uint32_t>(boxes.size())) == TCULL_OK);
            View v = randomView(TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE);
            fixFrustumPointer(v);
            std::vector<uint8_t> batch(boxes.size());
            CHECK(tcullCullBoxes(&v.desc, boxes.data(), static_cast<uint32_t>(boxes.size()), batch.data()) ==
                  TCULL_OK);
            auto got = bvhVisible(bvh, v.desc);
            std::sort(got.begin(), got.end());
            CHECK(got == visibleOf(batch));
        }
        tcullBvhDestroy(bvh);
    }
    // refusals leave the tree as it was
    auto boxes = randomBoxes(300, 20.0f, 3.0f);
    TcullBvh bvh = makeBvh(boxes, 4);
    View v = randomView(TCULL_TEST_FRUSTUM);
    fixFrustumPointer(v);
    const auto before = bvhVisible(bvh, v.desc);
    auto moved = boxes;
    moved[17].min.x = NAN;
    CHECK(tcullBvhRefit(bvh, moved.data(), 300) == TCULL_ERROR_INVALID_ARGUMENT);
    moved = boxes;
    std::swap(moved[3].min, moved[3].max); // min > max
    CHECK(tcullBvhRefit(bvh, moved.data(), 300) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhRefit(bvh, boxes.data(), 299) == TCULL_ERROR_INVALID_ARGUMENT); // the count is the tree's
    CHECK(tcullBvhRefit(bvh, nullptr, 300) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhRefit(nullptr, boxes.data(), 300) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(bvhVisible(bvh, v.desc) == before);
    tcullBvhDestroy(bvh);
}

struct CountingAllocator {
    int allocs = 0, frees = 0;
    size_t lastSize = 0, lastAlign = 0;
    bool fail = false, misaligned = false;
    std::vector<unsigned char> storage;
};
static void* countingAlloc(void* user, size_t size, size_t align) {
    auto* c = static_cast<CountingAllocator*>(user);
    ++c->allocs;
    c->lastSize = size;
    c->lastAlign = align;
    if (c->fail)
        return nullptr;
    c->storage.assign(size + 64, 0);
    uintptr_t p = reinterpret_cast<uintptr_t>(c->storage.data());
    p = (p + 63) & ~uintptr_t{63};
    if (c->misaligned)
        p += 4;
    return reinterpret_cast<void*>(p);
}
static void countingFree(void* user, void*, size_t size) {
    auto* c = static_cast<CountingAllocator*>(user);
    ++c->frees;
    CHECK(size == c->lastSize); // freed with the size it was allocated with
}

static void testBvhCreation() {
    const auto boxes = randomBoxes(100, 10.0f, 2.0f);
    TcullBvhDesc d{};
    d.structSize = sizeof(d);
    d.bounds = boxes.data();
    d.count = 100;
    TcullBvh bvh = reinterpret_cast<TcullBvh>(1);
    CHECK(tcullBvhCreate(&d, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhCreate(nullptr, &bvh) == TCULL_ERROR_INVALID_ARGUMENT &&
          bvh == nullptr); // the output is cleared on every path
    TcullBvhDesc bad = d;
    bad.structSize = 3;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT);
    bad = d;
    bad.bounds = nullptr;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT);
    bad = d;
    bad.count = 0x40000000u; // more than the library takes: refused before any box is read
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT);
    auto broken = boxes;
    broken[50].max.y = INFINITY;
    bad = d;
    bad.bounds = broken.data();
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT && bvh == nullptr);
    CHECK(tcullBvhGetInfo(nullptr, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    tcullBvhDestroy(nullptr); // allowed

    CountingAllocator ca;
    tmAllocator al = {countingAlloc, countingFree, &ca};
    bad = d;
    bad.allocator = &al;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_OK && bvh != nullptr);
    CHECK(ca.allocs == 1 && ca.frees == 0 && ca.lastAlign == 16); // one block, with the alignment it needs
    tcullBvhDestroy(bvh);
    CHECK(ca.allocs == 1 && ca.frees == 1);
    ca = CountingAllocator{};
    ca.fail = true;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_OUT_OF_MEMORY && bvh == nullptr && ca.frees == 0);
    ca = CountingAllocator{};
    ca.misaligned = true;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT && bvh == nullptr &&
          ca.frees == 1); // given back, not leaked
    tmAllocator half = {countingAlloc, nullptr, &ca};
    bad.allocator = &half;
    CHECK(tcullBvhCreate(&bad, &bvh) == TCULL_ERROR_INVALID_ARGUMENT);

    // an empty BVH is valid and culls everything
    const std::vector<tmAabb> none;
    TcullBvh empty = makeBvh(none, 4);
    View v = randomView(TCULL_TEST_FRUSTUM);
    fixFrustumPointer(v);
    uint32_t n = 5;
    CHECK(tcullBvhCull(empty, &v.desc, nullptr, 0, &n) == TCULL_OK && n == 0);
    tcullBvhDestroy(empty);

    // query arguments, and the capacity rule
    TcullBvh t = makeBvh(boxes, 4);
    TcullCullDesc cd = v.desc;
    uint32_t out[4], count = 0;
    CHECK(tcullBvhCull(nullptr, &cd, out, 4, &count) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhCull(t, nullptr, out, 4, &count) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhCull(t, &cd, out, 4, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullBvhCull(t, &cd, nullptr, 4, &count) == TCULL_ERROR_INVALID_ARGUMENT);
    cd.tests = 0x80u;
    CHECK(tcullBvhCull(t, &cd, out, 4, &count) == TCULL_ERROR_UNSUPPORTED);
    cd.tests = TCULL_TEST_DISTANCE;
    cd.maxDistance = 1e9f; // everything is near enough: all 100 are visible
    uint32_t guard[5] = {9, 9, 9, 9, 9};
    CHECK(tcullBvhCull(t, &cd, guard, 4, &count) == TCULL_ERROR_BUFFER_TOO_SMALL && count == 100 &&
          guard[4] == 9);
    tcullBvhDestroy(t);
}

static void testThreads() {
    const auto boxes = randomBoxes(4000, 40.0f, 4.0f);
    TcullBvh bvh = makeBvh(boxes, 4);
    View v = randomView(TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE);
    fixFrustumPointer(v);
    const auto expected = bvhVisible(bvh, v.desc);
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 50; ++i)
                if (bvhVisible(bvh, v.desc) != expected)
                    ++wrong;
        });
    for (auto& t : threads)
        t.join();
    CHECK(wrong == 0);
    tcullBvhDestroy(bvh);
}

int main() {
    testApi();
    testArguments();
    testBatches();
    testCompact();
    testBvh();
    testRefit();
    testBvhCreation();
    testThreads();
    std::printf("tcull %d.%d.%d (ABI %d): %d checks, %d failed\n", TCULL_VERSION_MAJOR, TCULL_VERSION_MINOR,
                TCULL_VERSION_PATCH, TCULL_ABI_VERSION, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
