// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The vendoring project's own code, at the C++ level it chose (PARENT_EXPECTED_CPLUSPLUS: C++17 or C++20),
// using Tessera's public header. If embedding Tessera leaked a different language level into it, this stops
// compiling.
#include <tessera/tessera.h>

#if defined(_MSVC_LANG)
#define PARENT_CPLUSPLUS _MSVC_LANG
#else
#define PARENT_CPLUSPLUS __cplusplus
#endif
#if PARENT_CPLUSPLUS != PARENT_EXPECTED_CPLUSPLUS
#error "the parent project is not being compiled at the C++ level it asked for"
#endif

extern "C" int parent_answer() {
    const TesseraContextConfig config = tesseraDefaultContextConfig();
    return config.structSize == sizeof(TesseraContextConfig) ? 42 : 0;
}
