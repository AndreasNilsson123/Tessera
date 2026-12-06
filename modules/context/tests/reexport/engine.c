/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* A shared library of somebody else's that has a static copy of Tessera inside and offers its C API
 * (modules/context/tests/reexport). It also has an API of its own. */
#include <tessera/tessera.h>

#ifdef _WIN32
#define ENGINE_API __declspec(dllexport)
#else
#define ENGINE_API __attribute__((visibility("default")))
#endif

ENGINE_API int engine_answer(void) {
    int32_t major = 0, minor = 0, patch = 0;
    tesseraGetVersion(&major, &minor, &patch); /* the library's own use of the copy inside it */
    return 42;
}
