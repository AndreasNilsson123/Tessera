// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// Phase 0 smoke + ABI-shape tests. Intentionally dependency-free (no test framework yet).
#include <tessera/tessera.h>

#include <cstdio>
#include <cstring>
#include <thread>

static int g_failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                    \
            ++g_failures;                                                                                    \
        }                                                                                                    \
    } while (0)

// Layout guards: these sizes are part of the ABI. Changing them is an ABI break.
static_assert(sizeof(TesseraHandle) == 8, "handles are 64-bit");
static_assert(sizeof(TesseraResult) == 4, "results are 32-bit");
static_assert(sizeof(TesseraContextInfo) == 504, "TesseraContextInfo layout");
static_assert(offsetof(TesseraContextInfo, priority) == 440 && offsetof(TesseraContextConfig, priority) == 84,
              "priority offsets (the Java FFM binding hard-codes them)");
static_assert(offsetof(TesseraContextConfig, adapter) == 88 &&
                  sizeof(((TesseraContextConfig*)0)->adapter) == 48,
              "adapter id offset in the config (the Java bindings hard-code it)");
static_assert(offsetof(TesseraContextInfo, adapterClass) == 444 &&
                  offsetof(TesseraContextInfo, adapter) == 448,
              "adapter fields of the info (the Java FFM binding hard-codes the offsets)");
static_assert(sizeof(TesseraShareGroupInfo) == 56 && offsetof(TesseraShareGroupInfo, groupId) == 8 &&
                  offsetof(TesseraShareGroupInfo, members) == 16 &&
                  offsetof(TesseraShareGroupInfo, alive) == 20,
              "TesseraShareGroupInfo layout (the Java FFM binding hard-codes it)");
static_assert(sizeof(TesseraAdapterInfo) == 248 && offsetof(TesseraAdapterInfo, luid) == 16 &&
                  offsetof(TesseraAdapterInfo, backend) == 24 && offsetof(TesseraAdapterInfo, id) == 40 &&
                  offsetof(TesseraAdapterInfo, name) == 88,
              "TesseraAdapterInfo layout (the Java FFM binding hard-codes it)");
static_assert(sizeof(TesseraAttempt) == 224 && offsetof(TesseraAttempt, configId) == 24 &&
                  offsetof(TesseraAttempt, backend) == 32 && offsetof(TesseraAttempt, detail) == 48,
              "TesseraAttempt layout (the Java FFM binding hard-codes it)");
static_assert(sizeof(TesseraProbeReport) == 832 + 8 + 16 * 224 &&
                  offsetof(TesseraProbeReport, attemptCount) == 832 &&
                  offsetof(TesseraProbeReport, attempts) == 840,
              "TesseraProbeReport layout (0.16.0 appended the attempts)");
static_assert(offsetof(TesseraContextInfo, configId) == 496 && offsetof(TesseraContextInfo, relaxed) == 500 &&
                  offsetof(TesseraContextInfo, accelerated) == 502,
              "the 0.16.0 info fields took the reserved space (the Java FFM binding hard-codes the offsets)");
static_assert(sizeof(TesseraConfigInfo) == 112 && offsetof(TesseraConfigInfo, nativeId) == 8 &&
                  offsetof(TesseraConfigInfo, flags) == 44 && offsetof(TesseraConfigInfo, backend) == 64,
              "TesseraConfigInfo layout (the Java FFM binding hard-codes it)");
static_assert(sizeof(TesseraWindowFormat) == 80 && offsetof(TesseraWindowFormat, nativeId) == 8 &&
                  offsetof(TesseraWindowFormat, configId) == 24 &&
                  offsetof(TesseraWindowFormat, backend) == 32,
              "TesseraWindowFormat layout (the Java FFM binding hard-codes it)");
static_assert(offsetof(TesseraContextConfig, adapterLuid) == 72 &&
                  offsetof(TesseraContextConfig, gpuPreference) == 80,
              "TesseraContextConfig GPU fields (the Java FFM binding hard-codes the offsets)");
static_assert(sizeof(TesseraNativeHandles) == 88,
              "TesseraNativeHandles layout (the Java FFM binding hard-codes it)");
static_assert(offsetof(TesseraProbeReport, info) == 8 && offsetof(TesseraProbeReport, backend) == 512 &&
                  offsetof(TesseraProbeReport, message) == 544,
              "TesseraProbeReport offsets (the Java FFM binding hard-codes them)");
static_assert(sizeof(TesseraContextConfig) == 176 && offsetof(TesseraContextConfig, configIndex) == 136 &&
                  offsetof(TesseraContextConfig, relaxFirst) == 144,
              "TesseraContextConfig layout (0.16.0 appended configIndex and relaxFirst)");

static_assert(sizeof(TesseraBuildInfo) == 176 && offsetof(TesseraBuildInfo, backends) == 20 &&
                  offsetof(TesseraBuildInfo, flags) == 24 && offsetof(TesseraBuildInfo, cxxStandard) == 28 &&
                  offsetof(TesseraBuildInfo, compiler) == 32 && offsetof(TesseraBuildInfo, target) == 96 &&
                  offsetof(TesseraBuildInfo, features) == 128 && offsetof(TesseraBuildInfo, reserved) == 136,
              "TesseraBuildInfo layout (0.17.0; 0.18.0 took 8 bytes of its reserved space for `features`)");

// tesseraGetBuildInfo describes whatever build of the library this test is linked against, so it checks what
// is true of every build; which backends a particular configuration has is checked by
// modules/context/tests/embed (TESSERA_EXPECT_BACKENDS).
static void testBuildInfo() {
    TesseraBuildInfo info = tesseraDefaultBuildInfo();
    CHECK(tesseraGetBuildInfo(&info) == TESSERA_SUCCESS);
    CHECK(info.structSize == sizeof(TesseraBuildInfo));
    CHECK(info.versionMajor == TESSERA_VERSION_MAJOR && info.versionMinor == TESSERA_VERSION_MINOR &&
          info.versionPatch == TESSERA_VERSION_PATCH);
    CHECK(info.abiVersion == TESSERA_ABI_VERSION);
    constexpr uint32_t kAllBackends = TESSERA_BACKEND_WGL | TESSERA_BACKEND_GLX | TESSERA_BACKEND_EGL |
                                      TESSERA_BACKEND_CGL | TESSERA_BACKEND_SOFTWARE;
    CHECK((info.backends & ~kAllBackends) == 0);
    CHECK(((info.backends & TESSERA_BACKEND_SOFTWARE) == 0) || (info.backends & TESSERA_BACKEND_EGL));
    CHECK(info.cxxStandard >= 201703);
    CHECK(info.compiler[0] != '\0' && std::strlen(info.compiler) < sizeof info.compiler);
    CHECK(std::strchr(info.target, '-') != nullptr);
    constexpr uint32_t kAllFeatures = TESSERA_FEATURE_POOL | TESSERA_FEATURE_WINDOW_ATTACH |
                                      TESSERA_FEATURE_DXGI | TESSERA_FEATURE_TRACE | TESSERA_FEATURE_QUIRKS;
    CHECK((info.features & ~kAllFeatures) == 0);
    CHECK(info.reserved0 == 0);
    for (uint64_t r : info.reserved)
        CHECK(r == 0);

    CHECK(tesseraGetBuildInfo(nullptr) == TESSERA_ERROR_INVALID_ARGUMENT);
    TesseraBuildInfo bad = tesseraDefaultBuildInfo();
    bad.structSize = 0;
    CHECK(tesseraGetBuildInfo(&bad) == TESSERA_ERROR_INVALID_ARGUMENT);

    // A caller built against an older, shorter struct gets only what fits and nothing is written past it.
    unsigned char guarded[sizeof(TesseraBuildInfo) + 16];
    std::memset(guarded, 0xAB, sizeof guarded);
    auto* shortInfo = reinterpret_cast<TesseraBuildInfo*>(guarded);
    shortInfo->structSize = 24; // up to and including `backends`
    CHECK(tesseraGetBuildInfo(shortInfo) == TESSERA_SUCCESS);
    CHECK(shortInfo->structSize == 24);
    CHECK(shortInfo->backends == info.backends);
    CHECK(guarded[24] == 0xAB &&
          guarded[sizeof(TesseraBuildInfo) + 8] == 0xAB); // untouched beyond structSize

    // Works without tesseraInit (this test never calls it) and from another thread.
    std::thread([&] {
        TesseraBuildInfo other = tesseraDefaultBuildInfo();
        CHECK(tesseraGetBuildInfo(&other) == TESSERA_SUCCESS);
        CHECK(other.backends == info.backends);
    }).join();
}

int main() {
    int32_t major = -1, minor = -1, patch = -1;
    tesseraGetVersion(&major, &minor, &patch);
    CHECK(major == TESSERA_VERSION_MAJOR);
    CHECK(minor == TESSERA_VERSION_MINOR);
    CHECK(patch == TESSERA_VERSION_PATCH);
    tesseraGetVersion(nullptr, nullptr, nullptr); // must not crash

    CHECK(tesseraGetAbiVersion() == TESSERA_ABI_VERSION);

    CHECK(std::strcmp(tesseraResultString(TESSERA_SUCCESS), "success") == 0);
    CHECK(tesseraResultString(-12345) != nullptr);
    CHECK(tesseraGetLastErrorMessage() != nullptr);
    CHECK(tesseraGetLastErrorMessage()[0] == '\0');

    // Last-error storage is thread-local: a fresh thread starts empty.
    std::thread([] { CHECK(tesseraGetLastErrorMessage()[0] == '\0'); }).join();

    testBuildInfo(); // last: it makes calls that fail on purpose, which set the last-error message

    if (g_failures == 0)
        std::puts("test_abi: OK");
    return g_failures == 0 ? 0 : 1;
}
