// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The library built without the hierarchy (TCULL_WITH_BVH=0): the entry points stay and answer
// TCULL_ERROR_UNSUPPORTED, the build says so, and the batched calls are untouched.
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
    CHECK(tcullGetBuildInfo(&info) == TCULL_OK && (info.features & TCULL_FEATURE_BVH) == 0);

    const tmAabb box = {tmV3(0, 0, 0), tmV3(1, 1, 1)};
    TcullBvhDesc d{};
    d.structSize = sizeof(d);
    d.bounds = &box;
    d.count = 1;
    TcullBvh bvh = reinterpret_cast<TcullBvh>(1);
    CHECK(tcullBvhCreate(&d, &bvh) == TCULL_ERROR_UNSUPPORTED && bvh == nullptr);
    TcullCullDesc cd{};
    cd.structSize = sizeof(cd);
    uint32_t n = 7, idx[1];
    CHECK(tcullBvhCull(nullptr, &cd, idx, 1, &n) == TCULL_ERROR_UNSUPPORTED && n == 0);
    CHECK(tcullBvhRefit(nullptr, &box, 1) == TCULL_ERROR_UNSUPPORTED);
    TcullBvhInfo bi{};
    CHECK(tcullBvhGetInfo(nullptr, &bi) == TCULL_ERROR_UNSUPPORTED);
    tcullBvhDestroy(nullptr);

    uint8_t r = 0;
    cd.tests = TCULL_TEST_DISTANCE;
    cd.maxDistance = 1.0f;
    cd.eye[0] = 10.0f;
    CHECK(tcullCullBoxes(&cd, &box, 1, &r) == TCULL_OK && r == TCULL_CULLED_DISTANCE);

    std::printf("tcull without the hierarchy: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
