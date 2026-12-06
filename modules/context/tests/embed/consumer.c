/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
// A plain C consumer of the embedded static library. Needs no GPU. It checks that the library says what
// it contains (tesseraGetBuildInfo), driven by these environment variables of
// modules/context/tests/embed/run.cmake:
//   TESSERA_EXPECT_BACKENDS     the TESSERA_BACKEND_* mask this configuration must report (decimal)
//   TESSERA_EXPECT_NO_ENV       1: built with TESSERA_NO_ENV, the environment must be inert;
//                               0: it must be honoured
//   TESSERA_EXPECT_PINNED       1: the build carries a compiled-in backend list or library path
//                               (TESSERA_BUILD_FLAG_PINNED_DEFAULTS); 0: it carries none
//   TESSERA_EXPECT_FEATURES     the TESSERA_FEATURE_* mask this configuration must report (decimal); the
//   entry
//                               points of every feature that is left out must then return UNSUPPORTED
//   TESSERA_EXPECT_LOG          text the library must log while it initialises and is asked for a
//                               context (the compiled-in defaults at work)
//   TESSERA_EXPECT_UNSUPPORTED  1: that request must fail with UNSUPPORTED (a pinned backend or
//                               library that is not there is not replaced by the system's)
#ifndef _WIN32
#define _POSIX_C_SOURCE 200112L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tessera/tessera.h>

extern int parent_answer(void);

static int g_sawBackendVariable;

static void TESSERA_CALL onLog(int32_t level, const char* message, void* userData) {
    (void)level;
    (void)userData;
    if (strstr(message, "TESSERA_BACKEND"))
        g_sawBackendVariable = 1;
}

static char g_allLog[16384];

static void TESSERA_CALL onLogAll(int32_t level, const char* message, void* userData) {
    (void)level;
    (void)userData;
    size_t used = strlen(g_allLog);
    size_t add = strlen(message);
    if (used + add + 2 < sizeof g_allLog) {
        memcpy(g_allLog + used, message, add);
        g_allLog[used + add] = 10;
        g_allLog[used + add + 1] = 0;
    }
}

static void setEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

/* What a library that was told to ignore the environment must do with TESSERA_BACKEND=bogus: nothing. A
 * library that honours it says so in its log ("no backend named 'bogus'"), which is what makes this check
 * independent of any GPU. */
static int checkEnvironmentPolicy(int expectNoEnv) {
    g_sawBackendVariable = 0;
    setEnv("TESSERA_BACKEND", "bogus");
    tesseraSetLogCallback(onLog, NULL);
    if (tesseraInit() != TESSERA_SUCCESS) {
        printf("tesseraInit failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
    }
    tesseraTerminate();
    tesseraSetLogCallback(NULL, NULL);
    setEnv("TESSERA_BACKEND", "");
    if (expectNoEnv && g_sawBackendVariable) {
        printf("TESSERA_NO_ENV build: TESSERA_BACKEND still had an effect\n");
        return 1;
    }
    if (!expectNoEnv && !g_sawBackendVariable) {
        printf("a build that honours the environment ignored TESSERA_BACKEND\n");
        return 1;
    }
    return 0;
}

static int checkBuildInfo(uint32_t* outBackends) {
    TesseraBuildInfo bi = tesseraDefaultBuildInfo();
    if (tesseraGetBuildInfo(&bi) != TESSERA_SUCCESS || bi.versionMinor != TESSERA_VERSION_MINOR ||
        bi.abiVersion != TESSERA_ABI_VERSION || bi.cxxStandard < 201703) {
        printf("tesseraGetBuildInfo is wrong\n");
        return 1;
    }
    printf("build: backends 0x%x, flags 0x%x, C++%d, %s, %s\n", (unsigned)bi.backends, (unsigned)bi.flags,
           (int)bi.cxxStandard, bi.compiler, bi.target);
    *outBackends = bi.backends;
    const char* expectBackends = getenv("TESSERA_EXPECT_BACKENDS");
    if (expectBackends && (unsigned)atoi(expectBackends) != (unsigned)bi.backends) {
        printf("this configuration should contain backends %s but the library reports %u\n", expectBackends,
               (unsigned)bi.backends);
        return 1;
    }
    const char* expectNoEnv = getenv("TESSERA_EXPECT_NO_ENV");
    if (expectNoEnv) {
        const int noEnv = (bi.flags & TESSERA_BUILD_FLAG_NO_ENV) != 0;
        if (noEnv != (atoi(expectNoEnv) != 0)) {
            printf("TESSERA_BUILD_FLAG_NO_ENV is %d, expected %s\n", noEnv, expectNoEnv);
            return 1;
        }
        if (checkEnvironmentPolicy(noEnv))
            return 1;
    }
    return 0;
}

/* The compiled-in defaults (TESSERA_DEFAULT_*): initialise, ask for a context, and look at what the library
 * said. Runs with the environment as the test harness left it, which has no TESSERA_* variable set. */
static int checkLoaderDefaults(const char* expectLog, int expectUnsupported) {
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    TesseraContext ctx = TESSERA_NULL_HANDLE;
    cfg.api = TESSERA_API_OPENGL;
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    g_allLog[0] = 0;
    tesseraSetLogCallback(onLogAll, NULL);
    if (tesseraInit() != TESSERA_SUCCESS) {
        printf("tesseraInit failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
    }
    const TesseraResult r = tesseraCreateContext(&cfg, &ctx);
    if (r == TESSERA_SUCCESS)
        tesseraDestroyContext(ctx);
    tesseraTerminate();
    tesseraSetLogCallback(NULL, NULL);
    if (expectLog && !strstr(g_allLog, expectLog)) {
        printf("the library did not log \"%s\"; it logged:\n%s\n", expectLog, g_allLog);
        return 1;
    }
    if (expectUnsupported && r != TESSERA_ERROR_UNSUPPORTED) {
        printf("a context request that only a missing pinned backend or library could serve returned %s "
               "(%d), not UNSUPPORTED\n",
               tesseraResultString(r), (int)r);
        return 1;
    }
    return 0;
}

/* The optional parts of the library (TESSERA_WITH_POOL, ...): the build must say which it has, and a part
 * that is left out must answer UNSUPPORTED (or 0) instead of working or failing in some other way. */
static int checkFeatures(unsigned expected) {
    TesseraBuildInfo bi = tesseraDefaultBuildInfo();
    tesseraGetBuildInfo(&bi);
    if (bi.features != expected) {
        printf("this configuration should contain features 0x%x but the library reports 0x%x\n", expected,
               (unsigned)bi.features);
        return 1;
    }
    if (tesseraInit() != TESSERA_SUCCESS) {
        printf("tesseraInit failed\n");
        return 1;
    }
    TesseraContextConfig cfg = tesseraDefaultContextConfig();
    cfg.api = TESSERA_API_OPENGL;
    cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    int bad = 0;
    TesseraContext ctx = TESSERA_NULL_HANDLE;

    /* Window attach: with the feature, a window handle of 0 is an invalid argument; without it, UNSUPPORTED.
     */
    TesseraResult r = tesseraCreateContextForWindow(&cfg, 0, 0, &ctx);
    if (r != ((expected & TESSERA_FEATURE_WINDOW_ATTACH) ? TESSERA_ERROR_INVALID_ARGUMENT
                                                         : TESSERA_ERROR_UNSUPPORTED)) {
        printf("tesseraCreateContextForWindow answered %d\n", (int)r);
        bad = 1;
    }
    if (!(expected & TESSERA_FEATURE_WINDOW_ATTACH)) {
        TesseraWindowFormat wf = tesseraDefaultWindowFormat();
        if (tesseraChooseWindowFormat(&cfg, TESSERA_WINDOW_X11, &wf) != TESSERA_ERROR_UNSUPPORTED ||
            tesseraResizeWindow(TESSERA_NULL_HANDLE, 1, 1) != TESSERA_ERROR_UNSUPPORTED) {
            printf("window functions are not UNSUPPORTED in a build without window attach\n");
            bad = 1;
        }
    }
    /* Pool: with the feature, topping up to 0 is a success; without it UNSUPPORTED, and nothing is ever
     * pooled. */
    int32_t created = -1;
    r = tesseraPoolTopUp(&cfg, 0, &created);
    if (r != ((expected & TESSERA_FEATURE_POOL) ? TESSERA_SUCCESS : TESSERA_ERROR_UNSUPPORTED) ||
        created != 0) {
        printf("tesseraPoolTopUp answered %d\n", (int)r);
        bad = 1;
    }
    if (!(expected & TESSERA_FEATURE_POOL) && (tesseraPrewarmContexts(&cfg, 1) != TESSERA_ERROR_UNSUPPORTED ||
                                               tesseraPooledContextCount() != 0 || tesseraPoolClear() != 0)) {
        printf("pool functions misbehave in a build without the pool\n");
        bad = 1;
    }
    /* Trace: UNSUPPORTED without it, an (empty or not) list with it. */
    int32_t count = -1;
    r = tesseraGetAttempts(NULL, 0, &count);
    if (r != ((expected & TESSERA_FEATURE_TRACE) ? TESSERA_SUCCESS : TESSERA_ERROR_UNSUPPORTED)) {
        printf("tesseraGetAttempts answered %d\n", (int)r);
        bad = 1;
    }
    /* DXGI is Windows only; without it no adapter is known. */
#ifdef _WIN32
    if (!(expected & TESSERA_FEATURE_DXGI)) {
        count = -1;
        r = tesseraEnumerateAdapters(NULL, 0, &count);
        if (r != TESSERA_SUCCESS || count != 0) {
            printf("a build without DXGI lists %d adapter(s) (result %d)\n", (int)count, (int)r);
            bad = 1;
        }
    }
#endif
    tesseraTerminate();
    return bad;
}

int main(void) {
    int32_t major = -1, minor = -1, patch = -1;
    uint32_t backends = 0;
    tesseraGetVersion(&major, &minor, &patch);
    if (major != TESSERA_VERSION_MAJOR || minor != TESSERA_VERSION_MINOR || patch != TESSERA_VERSION_PATCH) {
        printf("version mismatch: header %d.%d.%d, library %d.%d.%d\n", TESSERA_VERSION_MAJOR,
               TESSERA_VERSION_MINOR, TESSERA_VERSION_PATCH, (int)major, (int)minor, (int)patch);
        return 1;
    }
    if (tesseraGetAbiVersion() != TESSERA_ABI_VERSION) {
        printf("ABI version mismatch\n");
        return 1;
    }
    if (checkBuildInfo(&backends))
        return 1;
    {
        const char* expectPinned = getenv("TESSERA_EXPECT_PINNED");
        if (expectPinned) {
            TesseraBuildInfo bi = tesseraDefaultBuildInfo();
            tesseraGetBuildInfo(&bi);
            const int pinned = (bi.flags & TESSERA_BUILD_FLAG_PINNED_DEFAULTS) != 0;
            if (pinned != (atoi(expectPinned) != 0)) {
                printf("TESSERA_BUILD_FLAG_PINNED_DEFAULTS is %d, expected %s\n", pinned, expectPinned);
                return 1;
            }
        }
        const char* expectFeatures = getenv("TESSERA_EXPECT_FEATURES");
        if (expectFeatures && checkFeatures((unsigned)atoi(expectFeatures)))
            return 1;
        const char* expectLog = getenv("TESSERA_EXPECT_LOG");
        const char* expectUnsupported = getenv("TESSERA_EXPECT_UNSUPPORTED");
        if ((expectLog || expectUnsupported) &&
            checkLoaderDefaults(expectLog, expectUnsupported && atoi(expectUnsupported) != 0))
            return 1;
    }
    if (tesseraInit() != TESSERA_SUCCESS) {
        printf("tesseraInit failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
    }
    if (backends == 0) {
        /* A build with every backend left out still links, initialises and answers: it just cannot serve
         * anything. */
        TesseraContextConfig cfg = tesseraDefaultContextConfig();
        TesseraContext ctx = TESSERA_NULL_HANDLE;
        cfg.api = TESSERA_API_OPENGL;
        if (tesseraCreateContext(&cfg, &ctx) != TESSERA_ERROR_UNSUPPORTED || ctx != TESSERA_NULL_HANDLE) {
            printf("a build without backends created a context, or refused it with another error\n");
            return 1;
        }
    }
    if (tesseraTerminate() != TESSERA_SUCCESS) {
        printf("tesseraTerminate failed\n");
        return 1;
    }
    if (parent_answer() != 42)
        return 1;
    /* Only for scripts/sdk-smoke.py: on a machine that has some OpenGL, make a context from the library built
     * out of the SDK archive. Whatever a machine without a driver answers is reported, never a failure. */
    if (getenv("TESSERA_SMOKE_CONTEXT")) {
        TesseraContextConfig cfg = tesseraDefaultContextConfig();
        TesseraContext ctx = TESSERA_NULL_HANDLE;
        cfg.api = TESSERA_API_OPENGL; /* a zeroed config selects no API and is refused as INVALID_ARGUMENT */
        cfg.fallback = TESSERA_FALLBACK_BEST_EFFORT;
        if (tesseraInit() == TESSERA_SUCCESS) {
            TesseraResult r = tesseraCreateContext(&cfg, &ctx);
            if (r == TESSERA_SUCCESS) {
                TesseraContextInfo info = tesseraDefaultContextInfo();
                if (tesseraGetContextInfo(ctx, &info) != TESSERA_SUCCESS || info.versionMajor < 1) {
                    printf("context created but its info is empty\n");
                    return 1;
                }
                printf("context: GL %d.%d, renderer \"%s\\n", (int)info.versionMajor, (int)info.versionMinor,
                       info.renderer);
                tesseraDestroyContext(ctx);
            } else {
                printf("no context on this machine: %s (%d)\n", tesseraResultString(r), (int)r);
            }
            tesseraTerminate();
        }
    }
    printf("embedded Tessera %d.%d.%d works\n", (int)major, (int)minor, (int)patch);
    return 0;
}
