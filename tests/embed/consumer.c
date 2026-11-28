/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* A plain C consumer of the embedded static library: init, version, terminate. Needs no GPU. */
#include <stdio.h>
#include <tessera/tessera.h>

extern int parent_answer(void);

int main(void) {
    int32_t major = -1, minor = -1, patch = -1;
    tesseraGetVersion(&major, &minor, &patch);
    if (major != TESSERA_VERSION_MAJOR || minor != TESSERA_VERSION_MINOR || patch != TESSERA_VERSION_PATCH) {
        printf("version mismatch: header %d.%d.%d, library %d.%d.%d\n", TESSERA_VERSION_MAJOR, TESSERA_VERSION_MINOR,
               TESSERA_VERSION_PATCH, (int)major, (int)minor, (int)patch);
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
    printf("embedded Tessera %d.%d.%d works\n", (int)major, (int)minor, (int)patch);
    return 0;
}
