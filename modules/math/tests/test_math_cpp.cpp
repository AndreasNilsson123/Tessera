// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The header from C++17: it must compile and behave the same, with the strict warnings of the build and no
// C-only constructs.
#include <cstdio>

#include "tmath/tmath.h"

int main() {
    const tmMat4 m =
        tmMat4Compose(tmV3(1.0f, 2.0f, 3.0f), tmQuatFromAxisAngle(tmV3(0.0f, 0.0f, 1.0f), TM_PI * 0.5f),
                      tmV3(2.0f, 2.0f, 2.0f));
    const tmVec3 p = tmMat4TransformPoint(
        &m, tmV3(1.0f, 0.0f, 0.0f)); // scaled to (2,0,0), turned to (0,2,0), moved to (1,4,3)
    unsigned char storage[256];
    tmLinear arena;
    tmLinearInit(&arena, storage, sizeof storage);
    void* block = tmLinearAlloc(&arena, 16, 16);
    const bool ok = p.x > 0.99f && p.x < 1.01f && p.y > 3.99f && p.y < 4.01f && p.z > 2.99f && p.z < 3.01f &&
                    block != nullptr;
    std::printf("tmath from C++: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
