// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The vendoring project's own code, which wants C++20. If embedding Tessera leaked a lower language level into it, this stops
// compiling.
#if defined(_MSVC_LANG)
#define PARENT_CPLUSPLUS _MSVC_LANG
#else
#define PARENT_CPLUSPLUS __cplusplus
#endif
#if PARENT_CPLUSPLUS < 202002L
#error "the parent project is not being compiled as C++20"
#endif

extern "C" int parent_answer() {
    return 42;
}
