/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* An ordinary program: it links the shared library `engine` and calls the Tessera C API through it
 * (modules/context/tests/reexport). */
#include <stdio.h>
#include <tessera/tessera.h>

#ifdef _WIN32
#define ENGINE_API __declspec(dllimport)
#else
#define ENGINE_API
#endif

ENGINE_API int engine_answer(void);

int main(void) {
    int32_t major = -1, minor = -1, patch = -1;
    tesseraGetVersion(&major, &minor, &patch);
    if (major != TESSERA_VERSION_MAJOR || minor != TESSERA_VERSION_MINOR || patch != TESSERA_VERSION_PATCH) {
        printf("the engine's Tessera is %d.%d.%d, the header says %d.%d.%d\n", (int)major, (int)minor,
               (int)patch, TESSERA_VERSION_MAJOR, TESSERA_VERSION_MINOR, TESSERA_VERSION_PATCH);
        return 1;
    }
    TesseraBuildInfo bi = tesseraDefaultBuildInfo();
    if (tesseraGetBuildInfo(&bi) != TESSERA_SUCCESS || !(bi.flags & TESSERA_BUILD_FLAG_STATIC)) {
        printf("tesseraGetBuildInfo is wrong or says the engine's copy is not static\n");
        return 1;
    }
    if (tesseraInit() != TESSERA_SUCCESS || tesseraTerminate() != TESSERA_SUCCESS) {
        printf("init/terminate through the engine failed: %s\n", tesseraGetLastErrorMessage());
        return 1;
    }
    if (engine_answer() != 42)
        return 1;
    printf("the engine re-exports Tessera %d.%d.%d\n", (int)major, (int)minor, (int)patch);
    return 0;
}
