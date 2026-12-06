// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The software occlusion rasterizer against a brute-force reference that shares none of its code: for every
// pixel a ray from the eye is intersected with every triangle in double precision, and the depth comes from
// the camera's own formula, not from the projection matrix. Box tests are bracketed by a strict and a lenient
// version of the same reference, so a pixel-edge rounding difference is not a failure but a wrong answer is.
// A fixed seed, no GPU.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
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

static uint32_t g_rng = 24681357u;
static double frand(double lo, double hi) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return lo + (hi - lo) * (static_cast<double>(g_rng >> 8) / 16777216.0);
}

struct V3 {
    double x, y, z;
};
static V3 operator+(V3 a, V3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
static V3 operator-(V3 a, V3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
static V3 operator*(V3 a, double k) {
    return {a.x * k, a.y * k, a.z * k};
}
static double dot(V3 a, V3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static V3 cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static V3 unit(V3 a) {
    return a * (1.0 / std::sqrt(dot(a, a)));
}

// A pinhole camera, described twice: by its numbers (the reference) and by its matrix (the library).
struct Cam {
    V3 eye, f, s, u;
    double tanY, aspect, n, far;
    tmMat4 vp;
    uint32_t occFlags;
};
static Cam makeCam(unsigned projFlags) {
    Cam c{};
    c.eye = {frand(-4, 4), frand(-4, 4), frand(-4, 4)};
    V3 dir = unit({frand(-1, 1), frand(-0.7, 0.7), frand(-1, 1)});
    c.f = dir;
    c.s = unit(cross(c.f, {0, 1, 0}));
    c.u = cross(c.s, c.f);
    const double fovY = frand(0.6, 1.6);
    c.tanY = std::tan(static_cast<float>(fovY) * 0.5f);
    c.aspect = frand(1.0, 1.8);
    c.n = frand(0.05, 0.5);
    c.far = frand(40, 200);
    const tmMat4 view = tmMat4LookAt(
        tmV3(static_cast<float>(c.eye.x), static_cast<float>(c.eye.y), static_cast<float>(c.eye.z)),
        tmV3(static_cast<float>(c.eye.x + c.f.x), static_cast<float>(c.eye.y + c.f.y),
             static_cast<float>(c.eye.z + c.f.z)),
        tmV3(0, 1, 0));
    const tmMat4 proj = tmMat4Perspective(static_cast<float>(fovY), static_cast<float>(c.aspect),
                                          static_cast<float>(c.n), static_cast<float>(c.far), projFlags);
    c.vp = tmMat4Mul(&proj, &view);
    c.occFlags = ((projFlags & TM_PROJ_REVERSE_Z) ? TCULL_OCCLUSION_REVERSE_Z : 0u) |
                 ((projFlags & TM_PROJ_CLIP_NEG_ONE) ? TCULL_OCCLUSION_CLIP_NEG_ONE : 0u);
    return c;
}
// Buffer depth of a point at forward distance z: 0 at the near plane, 1 at the far plane, whatever the flags.
static double depthOf(const Cam& c, double z) {
    return c.far * (z - c.n) / (z * (c.far - c.n));
}

struct Tri {
    V3 a, b, c;
};

static std::vector<Tri> randomTris(const Cam& c, int count, bool crossNear) {
    std::vector<Tri> v;
    for (int i = 0; i < count; ++i) {
        const double zc = frand(crossNear ? -2.0 : 0.6, 25.0);
        const double span = 0.15 * std::max(zc, 1.0) * c.tanY * 2 + 0.3;
        const V3 center = c.eye + c.f * zc + c.s * frand(-1, 1) * zc * c.tanY * c.aspect * 0.9 +
                          c.u * frand(-1, 1) * zc * c.tanY * 0.9;
        Tri t;
        auto vert = [&]() {
            return center + c.s * frand(-span, span) + c.u * frand(-span, span) + c.f * frand(-span, span);
        };
        t.a = vert();
        t.b = vert();
        t.c = vert();
        v.push_back(t);
    }
    return v;
}

// The reference. depth[] is 1 where nothing covers the pixel. uncertain[] marks the pixels where a triangle
// edge passes so close to the pixel centre (or the near plane to the hit) that rounding in the library's
// float matrix could legitimately decide differently.
static void referenceDepth(const Cam& c, const std::vector<Tri>& tris, int W, int H,
                           std::vector<double>& depth, std::vector<unsigned char>& uncertain) {
    depth.assign(static_cast<size_t>(W) * H, 1.0);
    uncertain.assign(static_cast<size_t>(W) * H, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double nx = (x + 0.5) / W * 2 - 1, ny = (y + 0.5) / H * 2 - 1;
            const V3 dir = c.f + c.s * (nx * c.tanY * c.aspect) + c.u * (ny * c.tanY); // dot(dir, f) == 1
            const size_t at = static_cast<size_t>(y) * W + x;
            for (const Tri& t : tris) {
                const V3 e1 = t.b - t.a, e2 = t.c - t.a, p = cross(dir, e2);
                const double det = dot(e1, p);
                if (std::fabs(det) < 1e-12)
                    continue;
                const V3 tv = c.eye - t.a;
                const double u = dot(tv, p) / det;
                const V3 q = cross(tv, e1);
                const double v = dot(dir, q) / det,
                             z = dot(e2, q) / det; // z: the forward distance of the hit
                const double m = std::min({u, v, 1 - u - v});
                if (m < -5e-3 || z < c.n * (1 - 1e-3))
                    continue; // clearly not covered (or clipped)
                if (m < 5e-3 || z < c.n * (1 + 1e-3)) {
                    uncertain[at] = 1;
                    continue;
                }
                depth[at] = std::min(depth[at], depthOf(c, z) < 1.0 ? depthOf(c, z) : 1.0);
            }
        }
}

static TcullOcclusion makeOcc(int W, int H, uint32_t flags) {
    TcullOcclusionDesc d{};
    d.structSize = sizeof(d);
    d.width = static_cast<uint32_t>(W);
    d.height = static_cast<uint32_t>(H);
    d.flags = flags;
    TcullOcclusion o = nullptr;
    CHECK(tcullOcclusionCreate(&d, &o) == TCULL_OK && o != nullptr);
    return o;
}

static std::vector<float> flatten(const std::vector<Tri>& tris) {
    std::vector<float> f;
    for (const Tri& t : tris)
        for (V3 p : {t.a, t.b, t.c}) {
            f.push_back(static_cast<float>(p.x));
            f.push_back(static_cast<float>(p.y));
            f.push_back(static_cast<float>(p.z));
        }
    return f;
}

static TcullResult rasterize(TcullOcclusion o, const tmMat4& vp, const float* pos, uint32_t verts,
                             const uint32_t* idx = nullptr, uint32_t idxCount = 0, uint32_t stride = 0) {
    TcullOccluderDesc d{};
    d.structSize = sizeof(d);
    d.viewProj = &vp;
    d.positions = pos;
    d.vertexCount = verts;
    d.positionStride = stride;
    d.indices = idx;
    d.indexCount = idxCount;
    return tcullOcclusionRasterize(o, &d);
}

static std::vector<float> depthOfBuffer(TcullOcclusion o, size_t n) {
    const float* d = nullptr;
    CHECK(tcullOcclusionGetDepth(o, &d) == TCULL_OK && d != nullptr);
    return std::vector<float>(d, d + n);
}

// ---- 1. the rasterizer against the reference, for every projection and with triangles that cross the near
// plane ----
static void testRasterizer() {
    const unsigned combos[4] = {0, TM_PROJ_REVERSE_Z, TM_PROJ_CLIP_NEG_ONE,
                                TM_PROJ_REVERSE_Z | TM_PROJ_CLIP_NEG_ONE};
    long pixels = 0, unsure = 0, drawn = 0;
    for (int round = 0; round < 48; ++round) {
        const Cam cam = makeCam(combos[round % 4]);
        const int W = 24 + round % 5 * 9, H = 20 + round % 3 * 11;
        const auto tris = randomTris(cam, 4 + round % 9, round % 2 == 0);
        std::vector<double> ref;
        std::vector<unsigned char> unc;
        referenceDepth(cam, tris, W, H, ref, unc);

        TcullOcclusion o = makeOcc(W, H, cam.occFlags);
        const std::vector<float> pos = flatten(tris);
        CHECK(rasterize(o, cam.vp, pos.data(), static_cast<uint32_t>(pos.size() / 3)) == TCULL_OK);
        const auto got = depthOfBuffer(o, static_cast<size_t>(W) * H);
        for (size_t i = 0; i < got.size(); ++i) {
            ++pixels;
            if (unc[i]) {
                ++unsure;
                continue;
            }
            if (ref[i] < 1.0)
                ++drawn;
            // the library's depth comes from a float matrix, the reference's from the camera: close, not
            // equal
            CHECK(std::fabs(got[i] - ref[i]) < 2e-3);
        }

        // the same triangles through an index list and through a stride give the same buffer, bit for bit
        const uint32_t nv = static_cast<uint32_t>(pos.size() / 3);
        std::vector<uint32_t> idx(nv);
        for (uint32_t i = 0; i < nv; ++i)
            idx[nv - 1 - i] =
                i; // reversed order: the winding flips and the order of drawing changes, the result does not
        std::vector<float> padded(static_cast<size_t>(nv) * 5);
        for (uint32_t i = 0; i < nv; ++i)
            std::memcpy(&padded[static_cast<size_t>(i) * 5], &pos[static_cast<size_t>(i) * 3],
                        3 * sizeof(float));
        CHECK(tcullOcclusionClear(o) == TCULL_OK);
        CHECK(rasterize(o, cam.vp, pos.data(), nv, idx.data(), nv) == TCULL_OK);
        const auto rev = depthOfBuffer(o, got.size());
        for (size_t i = 0; i < got.size(); ++i)
            CHECK(std::fabs(rev[i] - got[i]) < 1e-6f);
        CHECK(tcullOcclusionClear(o) == TCULL_OK);
        CHECK(rasterize(o, cam.vp, padded.data(), nv, nullptr, 0, 20) == TCULL_OK);
        CHECK(depthOfBuffer(o, got.size()) == got);
        tcullOcclusionDestroy(o);
    }
    CHECK(drawn > 3000);        // the scenes did draw something
    CHECK(unsure * 8 < pixels); // and the reference was sure about most pixels
}

// ---- 2. box occluders and box tests ----
static void testBoxes() {
    const unsigned combos[4] = {0, TM_PROJ_REVERSE_Z, TM_PROJ_CLIP_NEG_ONE,
                                TM_PROJ_REVERSE_Z | TM_PROJ_CLIP_NEG_ONE};
    long occluded = 0, visible = 0, tested = 0;
    for (int round = 0; round < 40; ++round) {
        const Cam cam = makeCam(combos[round % 4]);
        const int W = 64, H = 48;
        // occluders: a few big boxes in front; occludees: many small ones, some behind, some not
        auto randBox = [&](double zlo, double zhi, double size) {
            const double z = frand(zlo, zhi);
            const V3 c = cam.eye + cam.f * z + cam.s * frand(-1, 1) * z * cam.tanY * cam.aspect +
                         cam.u * frand(-1, 1) * z * cam.tanY;
            const V3 h = {frand(0.1, 1) * size, frand(0.1, 1) * size, frand(0.1, 1) * size};
            return tmAabb{tmV3(static_cast<float>(c.x - h.x), static_cast<float>(c.y - h.y),
                               static_cast<float>(c.z - h.z)),
                          tmV3(static_cast<float>(c.x + h.x), static_cast<float>(c.y + h.y),
                               static_cast<float>(c.z + h.z))};
        };
        std::vector<tmAabb> occ, objs;
        for (int i = 0; i < 6; ++i)
            occ.push_back(randBox(3, 12, 4.0));
        for (int i = 0; i < 300; ++i)
            objs.push_back(randBox(cam.n * 0.5, 40, 1.5));

        TcullOcclusion o = makeOcc(W, H, cam.occFlags);
        CHECK(tcullOcclusionRasterizeBoxes(o, &cam.vp, occ.data(), static_cast<uint32_t>(occ.size())) ==
              TCULL_OK);
        const auto depth = depthOfBuffer(o, static_cast<size_t>(W) * H);

        // rasterizing the boxes is the same as rasterizing their triangles
        {
            TcullOcclusion o2 = makeOcc(W, H, cam.occFlags);
            static const int T[12][3] = {{0, 1, 3}, {0, 3, 2}, {4, 6, 7}, {4, 7, 5}, {0, 4, 5}, {0, 5, 1},
                                         {2, 3, 7}, {2, 7, 6}, {0, 2, 6}, {0, 6, 4}, {1, 5, 7}, {1, 7, 3}};
            std::vector<float> pos;
            for (const tmAabb& b : occ)
                for (const auto& t : T)
                    for (int k : t) {
                        pos.push_back((k & 1) ? b.max.x : b.min.x);
                        pos.push_back((k & 2) ? b.max.y : b.min.y);
                        pos.push_back((k & 4) ? b.max.z : b.min.z);
                    }
            CHECK(rasterize(o2, cam.vp, pos.data(), static_cast<uint32_t>(pos.size() / 3)) == TCULL_OK);
            CHECK(depthOfBuffer(o2, depth.size()) == depth);
            tcullOcclusionDestroy(o2);
        }

        std::vector<uint8_t> res(objs.size(), TCULL_VISIBLE_PARTIAL);
        res[7] = TCULL_CULLED_DISTANCE; // already culled: left alone
        CHECK(tcullOcclusionTestBoxes(o, &cam.vp, objs.data(), static_cast<uint32_t>(objs.size()),
                                      res.data()) == TCULL_OK);
        CHECK(res[7] == TCULL_CULLED_DISTANCE);

        for (size_t i = 0; i < objs.size(); ++i) {
            if (i == 7)
                continue;
            CHECK(res[i] == TCULL_VISIBLE_PARTIAL || res[i] == TCULL_CULLED_OCCLUDED);
            // the reference, strict and lenient
            auto decide = [&](double pixelSlack, double depthSlack, bool& testable) {
                const tmAabb& b = objs[i];
                double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300, minD = 1e300;
                testable = true;
                for (int k = 0; k < 8; ++k) {
                    const V3 p = {(k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y,
                                  (k & 4) ? b.max.z : b.min.z};
                    const V3 r = p - cam.eye;
                    const double z = dot(r, cam.f);
                    if (z < cam.n * (1 + 1e-3)) {
                        testable = false;
                        return false;
                    }
                    const double sx = (dot(r, cam.s) / (z * cam.tanY * cam.aspect) * 0.5 + 0.5) * W;
                    const double sy = (dot(r, cam.u) / (z * cam.tanY) * 0.5 + 0.5) * H;
                    minX = std::min(minX, sx), maxX = std::max(maxX, sx);
                    minY = std::min(minY, sy), maxY = std::max(maxY, sy);
                    minD = std::min(minD, depthOf(cam, z));
                }
                if (!(minX < W && maxX >= 0 && minY < H && maxY >= 0))
                    return false;
                const int x0 = std::max(static_cast<int>(std::floor(minX - pixelSlack)), 0);
                const int x1 = std::min(static_cast<int>(std::floor(maxX + pixelSlack)), W - 1);
                const int y0 = std::max(static_cast<int>(std::floor(minY - pixelSlack)), 0);
                const int y1 = std::min(static_cast<int>(std::floor(maxY + pixelSlack)), H - 1);
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x)
                        if (!(depth[static_cast<size_t>(y) * W + x] < minD + depthSlack))
                            return false;
                return true;
            };
            bool t1, t2;
            const bool sure =
                decide(1e-3, -5e-5, t1); // occluded even with a rounder rectangle and a nearer box
            const bool maybe =
                decide(-1e-3, 5e-5, t2); // not occluded even with a smaller rectangle and a farther box
            if (!t1 || !t2)
                continue; // near the near plane the two disagree about "testable": no claim
            ++tested;
            const bool got = res[i] == TCULL_CULLED_OCCLUDED;
            CHECK(!sure || got);
            CHECK(!got || maybe);
            got ? ++occluded : ++visible;
        }
        tcullOcclusionDestroy(o);
    }
    CHECK(occluded > 200 && visible > 200); // both outcomes happened a lot
    CHECK(tested > 8000);
}

// ---- 3. hand-made scenes: what a person would expect ----
static void testScenes() {
    const tmMat4 view = tmMat4LookAt(tmV3(0, 0, 0), tmV3(0, 0, -1), tmV3(0, 1, 0));
    const tmMat4 proj = tmMat4Perspective(1.2f, 1.0f, 0.1f, 100.0f, 0);
    const tmMat4 vp = tmMat4Mul(&proj, &view);
    TcullOcclusion o = makeOcc(64, 64, 0);
    const tmAabb wall = {tmV3(-20, -20, -6), tmV3(20, 20, -5)}; // fills the view at 5 units
    CHECK(tcullOcclusionRasterizeBoxes(o, &vp, &wall, 1) == TCULL_OK);

    const tmAabb behind = {tmV3(-1, -1, -12), tmV3(1, 1, -10)};
    const tmAabb inFront = {tmV3(-1, -1, -3), tmV3(1, 1, -2)};
    const tmAabb poking = {tmV3(-1, -1, -10), tmV3(1, 1, -4)}; // reaches in front of the wall
    const tmAabb edge = {tmV3(3, -1, -12), tmV3(40, 1, -10)};  // behind the wall, and partly off the screen
    const tmAabb offscreen = {tmV3(500, 0, -10), tmV3(501, 1, -9)};
    const tmAabb nearPlane = {tmV3(-1, -1, -1), tmV3(1, 1, 3)}; // straddles the eye
    const tmAabb boxes[] = {behind, inFront, poking, edge, offscreen, nearPlane};
    uint8_t r[6];
    std::memset(r, TCULL_VISIBLE_PARTIAL, sizeof(r));
    CHECK(tcullOcclusionTestBoxes(o, &vp, boxes, 6, r) == TCULL_OK);
    CHECK(r[0] == TCULL_CULLED_OCCLUDED);
    CHECK(r[1] == TCULL_VISIBLE_PARTIAL);
    CHECK(r[2] == TCULL_VISIBLE_PARTIAL);
    CHECK(r[3] ==
          TCULL_CULLED_OCCLUDED); // the wall covers the whole view: what is behind it on the screen is hidden
    CHECK(r[4] == TCULL_VISIBLE_PARTIAL); // off the screen: not this test's business
    CHECK(r[5] == TCULL_VISIBLE_PARTIAL);

    // a wall with a hole: a triangle strip that leaves the middle open
    CHECK(tcullOcclusionClear(o) == TCULL_OK);
    const tmAabb left = {tmV3(-20, -20, -6), tmV3(-1, 20, -5)}, right = {tmV3(1, -20, -6), tmV3(20, 20, -5)};
    const tmAabb sides[] = {left, right};
    CHECK(tcullOcclusionRasterizeBoxes(o, &vp, sides, 2) == TCULL_OK);
    const tmAabb inHole = {tmV3(-0.2f, -0.2f, -12), tmV3(0.2f, 0.2f, -10)}; // seen through the gap
    const tmAabb wide = {tmV3(-3, -1, -12), tmV3(3, 1, -10)};               // wider than the gap
    const tmAabb hidden = {tmV3(-8, -1, -12), tmV3(-5, 1, -10)};
    const tmAabb boxes2[] = {inHole, wide, hidden};
    uint8_t r2[3] = {TCULL_VISIBLE_PARTIAL, TCULL_VISIBLE_PARTIAL, TCULL_VISIBLE_PARTIAL};
    CHECK(tcullOcclusionTestBoxes(o, &vp, boxes2, 3, r2) == TCULL_OK);
    CHECK(r2[0] == TCULL_VISIBLE_PARTIAL && r2[1] == TCULL_VISIBLE_PARTIAL && r2[2] == TCULL_CULLED_OCCLUDED);

    // clear forgets everything
    CHECK(tcullOcclusionClear(o) == TCULL_OK);
    uint8_t r3 = TCULL_VISIBLE_PARTIAL;
    CHECK(tcullOcclusionTestBoxes(o, &vp, &behind, 1, &r3) == TCULL_OK && r3 == TCULL_VISIBLE_PARTIAL);
    tcullOcclusionDestroy(o);
}

// ---- 4. argument validation, allocator, threads ----
struct CountingAlloc {
    int allocs = 0, frees = 0;
    bool fail = false, misalign = false;
};
static void* cAlloc(void* u, size_t size, size_t align) {
    auto* a = static_cast<CountingAlloc*>(u);
    if (a->fail)
        return nullptr;
    ++a->allocs;
    unsigned char* p = static_cast<unsigned char*>(::operator new(size + align));
    if (a->misalign)
        return p + 1;
    return p;
}
static void cFree(void* u, void* p, size_t) {
    auto* a = static_cast<CountingAlloc*>(u);
    ++a->frees;
    if (!a->misalign)
        ::operator delete(p);
    else
        ::operator delete(static_cast<unsigned char*>(p) - 1);
}

static void testValidation() {
    const tmMat4 vp = tmMat4Identity();
    TcullOcclusion o = nullptr;
    TcullOcclusionDesc d{};
    d.structSize = sizeof(d);
    d.width = d.height = 8;
    CHECK(tcullOcclusionCreate(nullptr, &o) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionCreate(&d, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    for (uint32_t bad : {0u, 8193u})
        for (int axis = 0; axis < 2; ++axis) {
            TcullOcclusionDesc e = d;
            (axis ? e.height : e.width) = bad;
            o = reinterpret_cast<TcullOcclusion>(1);
            CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_INVALID_ARGUMENT && o == nullptr);
        }
    {
        TcullOcclusionDesc e = d;
        e.width = e.height = 8192; // 2^26 pixels: over the limit
        CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_INVALID_ARGUMENT);
        e = d;
        e.flags = 0x80u;
        CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_UNSUPPORTED);
        e = d;
        e.structSize = 4;
        CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_INVALID_ARGUMENT);
    }
    tcullOcclusionDestroy(nullptr);
    CHECK(tcullOcclusionClear(nullptr) == TCULL_ERROR_INVALID_ARGUMENT);

    // allocator: one block, returned with the size it was asked for; failing and misaligned ones are refused
    CountingAlloc ca;
    tmAllocator ta = {cAlloc, cFree, &ca};
    TcullOcclusionDesc e = d;
    e.allocator = &ta;
    CHECK(tcullOcclusionCreate(&e, &o) == TCULL_OK && ca.allocs == 1);
    tcullOcclusionDestroy(o);
    CHECK(ca.frees == 1);
    ca.fail = true;
    CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_OUT_OF_MEMORY && o == nullptr);
    ca.fail = false;
    ca.misalign = true;
    CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_INVALID_ARGUMENT && o == nullptr && ca.frees == 2);
    tmAllocator bad = {nullptr, cFree, &ca};
    e.allocator = &bad;
    CHECK(tcullOcclusionCreate(&e, &o) == TCULL_ERROR_INVALID_ARGUMENT);

    o = makeOcc(8, 8, 0);
    const float tri[9] = {-0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0, 0.5f, 0.5f};
    TcullOccluderDesc od{};
    od.structSize = sizeof(od);
    od.viewProj = &vp;
    od.positions = tri;
    od.vertexCount = 3;
    CHECK(tcullOcclusionRasterize(nullptr, &od) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionRasterize(o, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    {
        TcullOccluderDesc x = od;
        x.viewProj = nullptr;
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        x = od;
        x.positionStride = 8; // less than 3 floats
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        x.positionStride = 13; // not a multiple of 4
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        x = od;
        x.positions = nullptr;
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        const uint32_t idx[3] = {0, 1, 3}; // 3 is out of range: nothing is drawn
        x = od;
        x.indices = idx;
        x.indexCount = 3;
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        x.indexCount = 4; // not a multiple of 3
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
        const auto buf = depthOfBuffer(o, 64);
        CHECK(std::all_of(buf.begin(), buf.end(), [](float f) { return f == 1.0f; }));
        tmMat4 nanM = vp;
        nanM.m[5] = NAN;
        x = od;
        x.viewProj = &nanM;
        CHECK(tcullOcclusionRasterize(o, &x) == TCULL_ERROR_INVALID_ARGUMENT);
    }
    CHECK(tcullOcclusionRasterize(o, &od) == TCULL_OK);
    const auto drawn = depthOfBuffer(o, 64);
    CHECK(std::any_of(drawn.begin(), drawn.end(), [](float f) { return f < 1.0f; }));

    // a triangle with a NaN vertex is skipped, and a short structSize reads as zero
    float nanTri[9];
    std::memcpy(nanTri, tri, sizeof(tri));
    nanTri[4] = NAN;
    CHECK(tcullOcclusionClear(o) == TCULL_OK);
    od.positions = nanTri;
    CHECK(tcullOcclusionRasterize(o, &od) == TCULL_OK);
    const auto none = depthOfBuffer(o, 64);
    CHECK(std::all_of(none.begin(), none.end(), [](float f) { return f == 1.0f; }));

    const tmAabb box = {tmV3(0, 0, 0), tmV3(1, 1, 1)}, inverted = {tmV3(1, 0, 0), tmV3(0, 1, 1)};
    uint8_t r = TCULL_VISIBLE_PARTIAL;
    CHECK(tcullOcclusionRasterizeBoxes(o, &vp, &inverted, 1) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionRasterizeBoxes(o, &vp, nullptr, 1) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionRasterizeBoxes(o, &vp, nullptr, 0) == TCULL_OK);
    CHECK(tcullOcclusionTestBoxes(o, &vp, nullptr, 1, &r) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionTestBoxes(o, &vp, &box, 1, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionTestBoxes(o, nullptr, &box, 1, &r) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionTestBoxes(nullptr, &vp, &box, 1, &r) == TCULL_ERROR_INVALID_ARGUMENT);
    CHECK(tcullOcclusionTestBoxes(o, &vp, nullptr, 0, nullptr) == TCULL_OK);
    CHECK(tcullOcclusionGetDepth(o, nullptr) == TCULL_ERROR_INVALID_ARGUMENT);
    tcullOcclusionDestroy(o);
}

static void testThreads() {
    const Cam cam = makeCam(0);
    TcullOcclusion o = makeOcc(64, 48, cam.occFlags);
    std::vector<tmAabb> occ(8), objs(2000);
    for (auto& b : occ) {
        const V3 c = cam.eye + cam.f * frand(3, 10) + cam.s * frand(-2, 2) + cam.u * frand(-2, 2);
        b = {tmV3(static_cast<float>(c.x - 2), static_cast<float>(c.y - 2), static_cast<float>(c.z - 2)),
             tmV3(static_cast<float>(c.x + 2), static_cast<float>(c.y + 2), static_cast<float>(c.z + 2))};
    }
    for (auto& b : objs) {
        const V3 c = cam.eye + cam.f * frand(1, 30) + cam.s * frand(-8, 8) + cam.u * frand(-8, 8);
        b = {tmV3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)),
             tmV3(static_cast<float>(c.x + 0.5), static_cast<float>(c.y + 0.5),
                  static_cast<float>(c.z + 0.5))};
    }
    CHECK(tcullOcclusionRasterizeBoxes(o, &cam.vp, occ.data(), 8) == TCULL_OK);
    std::vector<uint8_t> want(objs.size(), TCULL_VISIBLE_PARTIAL);
    CHECK(tcullOcclusionTestBoxes(o, &cam.vp, objs.data(), 2000, want.data()) == TCULL_OK);
    CHECK(std::count(want.begin(), want.end(), static_cast<uint8_t>(TCULL_CULLED_OCCLUDED)) > 0);
    std::vector<std::vector<uint8_t>> got(4, std::vector<uint8_t>(objs.size(), TCULL_VISIBLE_PARTIAL));
    std::vector<std::thread> th;
    for (auto& g : got)
        th.emplace_back([&] { tcullOcclusionTestBoxes(o, &cam.vp, objs.data(), 2000, g.data()); });
    for (auto& t : th)
        t.join();
    for (auto& g : got)
        CHECK(g == want);
    tcullOcclusionDestroy(o);
}

int main() {
    TcullBuildInfo info{};
    info.structSize = sizeof(info);
    CHECK(tcullGetBuildInfo(&info) == TCULL_OK && (info.features & TCULL_FEATURE_OCCLUSION) != 0);
    testRasterizer();
    testBoxes();
    testScenes();
    testValidation();
    testThreads();
    std::printf("tcull occlusion: %d checks, %s\n", g_checks, g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
