/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* A plain C consumer of the embedded static library: init, version, terminate. Needs no GPU. */
#include <stdio.h>
#include <stdlib.h>
#include <tessera/tessera.h>

extern int parent_answer(void);

int main(void) {
    int32_t major = -1, minor = -1, patch = -1;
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
    if (tesseraInit() != TESSERA_SUCCESS) {
        printf("tesseraInit failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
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
