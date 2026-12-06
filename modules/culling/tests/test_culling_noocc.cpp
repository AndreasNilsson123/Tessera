// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The library built without the occlusion rasterizer (TCULL_WITH_OCCLUSION=0): the entry points stay and
// answer TCULL_ERROR_UNSUPPORTED, the build says so, and the rest (batches, the hierarchy) is untouched.
#include <cstdio>

#include "tcull/tcull.h"

static int g_fail;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            ++g_fail;                                                                                        \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);                                \
        }                                                                                                    \
    } while (0)

int main() {
    TcullBuildInfo info{};
    info.structSize = sizeof(info);
    CHECK(tcullGetBuildInfo(&info) == TCULL_OK && (info.features & TCULL_FEATURE_OCCLUSION) == 0 &&
          (info.features & TCULL_FEATURE_BVH) != 0);

    TcullOcclusionDesc d{};
    d.structSize = sizeof(d);
    d.width = d.height = 8;
    TcullOcclusion o = reinterpret_cast<TcullOcclusion>(1);
    CHECK(tcullOcclusionCreate(&d, &o) == TCULL_ERROR_UNSUPPORTED && o == nullptr);
    const float* depth = reinterpret_cast<const float*>(1);
    CHECK(tcullOcclusionGetDepth(nullptr, &depth) == TCULL_ERROR_UNSUPPORTED && depth == nullptr);
    CHECK(tcullOcclusionClear(nullptr) == TCULL_ERROR_UNSUPPORTED);
    const tmMat4 vp = tmMat4Identity();
    const tmAabb box = {tmV3(0, 0, 0), tmV3(1, 1, 1)};
    TcullOccluderDesc od{};
    od.structSize = sizeof(od);
    uint8_t r = TCULL_VISIBLE_PARTIAL;
    CHECK(tcullOcclusionRasterize(nullptr, &od) == TCULL_ERROR_UNSUPPORTED);
    CHECK(tcullOcclusionRasterizeBoxes(nullptr, &vp, &box, 1) == TCULL_ERROR_UNSUPPORTED);
    CHECK(tcullOcclusionTestBoxes(nullptr, &vp, &box, 1, &r) == TCULL_ERROR_UNSUPPORTED &&
          r == TCULL_VISIBLE_PARTIAL);
    tcullOcclusionDestroy(nullptr);

    TcullBvhDesc bd{};
    bd.structSize = sizeof(bd);
    bd.bounds = &box;
    bd.count = 1;
    TcullBvh bvh = nullptr;
    CHECK(tcullBvhCreate(&bd, &bvh) == TCULL_OK && bvh != nullptr);
    tcullBvhDestroy(bvh);

    std::printf("tcull without occlusion: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
