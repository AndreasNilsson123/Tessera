/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* A plain C consumer of the embedded static library. Needs no GPU. It checks that the library says what it
 * contains (tesseraGetBuildInfo), driven by the environment of tests/embed/run.cmake: TESSERA_EXPECT_BACKENDS
 * the TESSERA_BACKEND_* mask this configuration must report, as a decimal number TESSERA_EXPECT_NO_ENV    1:
 * built with TESSERA_NO_ENV, the environment must be inert; 0: it must be honoured */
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
                printf("context: GL %d.%d, renderer \"%s\"\n", (int)info.versionMajor, (int)info.versionMinor,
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
