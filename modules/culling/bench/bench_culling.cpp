// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// A micro-benchmark for tcull. It prints nanoseconds per object for each operation and, in an optimised
// build, compares them with the recorded baseline (bench/baseline.txt): a result more than three times slower
// is reported as REGRESSION, but the program always exits 0, because timings on a shared machine are noisy.
// `tcull_bench --record` writes the baseline for this machine.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "tcull/tcull.h"

#ifndef TCULL_BASELINE_FILE
#define TCULL_BASELINE_FILE "baseline.txt"
#endif

static uint32_t g_rng = 424242u;
static float frand(float lo, float hi) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return lo + (hi - lo) * (static_cast<float>(g_rng >> 8) / 16777216.0f);
}

template <class F> static double nsPerObject(size_t objects, F&& f) {
    double best = 1e30;
    for (int rep = 0; rep < 7; ++rep) { // the fastest of several runs: noise only ever slows a run down
        const auto t0 = std::chrono::steady_clock::now();
        f();
        const double ns =
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        if (ns < best)
            best = ns;
    }
    return best / static_cast<double>(objects);
}

int main(int argc, char** argv) {
    const bool record = argc > 1 && std::strcmp(argv[1], "--record") == 0;
    const uint32_t n = 100000;
    std::vector<tmAabb> boxes(n);
    std::vector<tmSphere> spheres(n);
    for (uint32_t i = 0; i < n; ++i) {
        boxes[i].min = tmV3(frand(-200, 200), frand(-200, 200), frand(-200, 200));
        boxes[i].max = tmV3Add(boxes[i].min, tmV3(frand(0.1f, 4), frand(0.1f, 4), frand(0.1f, 4)));
        spheres[i].center = tmAabbCenter(boxes[i]);
        spheres[i].radius = 1.5f;
    }
    const tmMat4 view = tmMat4LookAt(tmV3(0, 0, 250), tmV3(0, 0, 0), tmV3(0, 1, 0));
    const tmMat4 proj = tmMat4Perspective(1.0f, 1.6f, 0.5f, 600.0f, 0);
    const tmMat4 vp = tmMat4Mul(&proj, &view);
    const tmFrustum fr = tmFrustumFromMatrix(&vp, 0);
    TcullCullDesc d{};
    d.structSize = sizeof(d);
    d.tests = TCULL_TEST_FRUSTUM;
    d.frustum = &fr;
    std::vector<uint8_t> out(n);
    std::vector<uint32_t> idx(n);
    uint32_t visible = 0;

    std::map<std::string, double> r;
    r["spheres_frustum"] = nsPerObject(n, [&] { tcullCullSpheres(&d, spheres.data(), n, out.data()); });
    r["boxes_frustum"] = nsPerObject(n, [&] { tcullCullBoxes(&d, boxes.data(), n, out.data()); });
    TcullBvhDesc bd{};
    bd.structSize = sizeof(bd);
    bd.bounds = boxes.data();
    bd.count = n;
    TcullBvh bvh = nullptr;
    r["bvh_build"] = nsPerObject(n, [&] {
        tcullBvhDestroy(bvh);
        tcullBvhCreate(&bd, &bvh);
    });
    r["bvh_refit"] = nsPerObject(n, [&] { tcullBvhRefit(bvh, boxes.data(), n); });
    r["bvh_cull_frustum"] = nsPerObject(n, [&] { tcullBvhCull(bvh, &d, idx.data(), n, &visible); });
    tcullBvhDestroy(bvh);

    // Occlusion: a 320 x 180 buffer, 20 large boxes as occluders (the rasterizer's cost is per occluder, not
    // per object), then every box tested against it.
    TcullOcclusionDesc od{};
    od.structSize = sizeof(od);
    od.width = 320;
    od.height = 180;
    TcullOcclusion occ = nullptr;
    tcullOcclusionCreate(&od, &occ);
    std::vector<tmAabb> occluders(20);
    for (auto& o : occluders) {
        o.min = tmV3(frand(-60, 40), frand(-40, 30), frand(-60, 60));
        o.max = tmV3Add(o.min, tmV3(frand(20, 40), frand(20, 40), frand(20, 40)));
    }
    r["occlusion_rasterize_box"] = nsPerObject(20, [&] {
        tcullOcclusionClear(occ);
        tcullOcclusionRasterizeBoxes(occ, &vp, occluders.data(), 20);
    });
    r["occlusion_test_boxes"] = nsPerObject(n, [&] {
        std::fill(out.begin(), out.end(), static_cast<uint8_t>(TCULL_VISIBLE_PARTIAL));
        tcullOcclusionTestBoxes(occ, &vp, boxes.data(), n, out.data());
    });
    tcullOcclusionDestroy(occ);

    std::map<std::string, double> base;
    {
        std::ifstream in(TCULL_BASELINE_FILE);
        std::string line;
        while (std::getline(in, line)) {
            std::istringstream ls(line);
            std::string name;
            double v = 0.0;
            if (!line.empty() && line[0] != '#' && ls >> name >> v)
                base[name] = v;
        }
    }
    bool optimised =
#ifdef NDEBUG
        true;
#else
        false;
#endif
    int regressions = 0;
    for (const auto& kv : r) {
        const auto b = base.find(kv.first);
        std::printf("%-20s %9.2f ns/object", kv.first.c_str(), kv.second);
        if (b != base.end() && optimised) {
            const bool slow = kv.second > 3.0 * b->second;
            regressions += slow;
            std::printf("   baseline %.2f (%.2fx)%s", b->second, kv.second / b->second,
                        slow ? "   REGRESSION" : "");
        }
        std::printf("\n");
    }
    std::printf("(%u of %u boxes visible; %s build%s)\n", visible, n,
                optimised ? "optimised" : "debug: no comparison",
                regressions ? "; slower than 3x the baseline: see above, not a failure" : "");
    if (record) {
        if (!optimised) {
            std::printf("not recording: this is not an optimised build\n");
        } else {
            std::ofstream outFile(TCULL_BASELINE_FILE);
            outFile << "# nanoseconds per object, Release build; written by `tcull_bench --record` (see "
                       "docs/culling.md)\n";
            for (const auto& kv : r)
                outFile << kv.first << ' ' << kv.second << '\n';
            std::printf("baseline written to %s\n", TCULL_BASELINE_FILE);
        }
    }
    return 0;
}
