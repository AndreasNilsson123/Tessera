// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// An application on C++11 includes Tessera's C header: it is plain C99 with extern "C", and must not need
// anything newer.
#include <tessera/tessera.h>

// (MSVC has no mode below C++14, so there the header is only proven for C++14.)
#if !defined(_MSVC_LANG) && __cplusplus >= 201402L
#error "this file is meant to be compiled as C++11"
#endif

int header_cxx11_probe() {
    TesseraContextConfig config = tesseraDefaultContextConfig();
    TesseraContextInfo info = tesseraDefaultContextInfo();
    return static_cast<int>(config.structSize + info.structSize) > 0 ? 0 : 1;
}
