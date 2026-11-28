// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
/*
 * Symbol prefix for the Tessera C ABI (ROADMAP 13.3). Included by tessera_export.h; nothing here has any
 * effect unless TESSERA_SYMBOL_PREFIX is defined.
 *
 * Why: two copies of Tessera in one process (a host with its own embedded copy plus a plugin with another, or
 * an embedded copy next to the shared library a Java binding loads) must not share symbols. Build each copy
 * with a different prefix and give the code that uses a copy the same -DTESSERA_SYMBOL_PREFIX=<prefix> (any C
 * identifier fragment, e.g. `acme_`): every exported function is then called <prefix>tesseraInit,
 * <prefix>tesseraCreateContext, and so on. The names are renamed by the preprocessor, so the sources are not
 * edited and a program written against tessera.h compiles unchanged. Types and macros are not renamed: they
 * are the same in every copy.
 *
 * The list is checked against the declarations in tessera.h by `scripts/abi-check.py` (ctest abi_check), and
 * against the exports of a prefixed library by `abi-check.py --lib <file> --prefix <prefix>`.
 */
#ifndef TESSERA_PREFIX_H
#define TESSERA_PREFIX_H

#if defined(TESSERA_SYMBOL_PREFIX)

#define TESSERA_PFX_JOIN2_(a, b) a##b
#define TESSERA_PFX_JOIN_(a, b) TESSERA_PFX_JOIN2_(a, b)
#define tesseraCanShare TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraCanShare)
#define tesseraChooseWindowFormat TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraChooseWindowFormat)
#define tesseraCreateContext TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraCreateContext)
#define tesseraCreateContextForNativeWindow                                                                  \
    TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraCreateContextForNativeWindow)
#define tesseraCreateContextForWindow TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraCreateContextForWindow)
#define tesseraDestroyContext TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraDestroyContext)
#define tesseraEnumerateAdapters TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraEnumerateAdapters)
#define tesseraEnumerateConfigs TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraEnumerateConfigs)
#define tesseraGetAbiVersion TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetAbiVersion)
#define tesseraGetAttempts TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetAttempts)
#define tesseraGetBuildInfo TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetBuildInfo)
#define tesseraGetContextInfo TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetContextInfo)
#define tesseraGetCurrentContext TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetCurrentContext)
#define tesseraGetLastErrorMessage TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetLastErrorMessage)
#define tesseraGetLossCause TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetLossCause)
#define tesseraGetNativeHandles TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetNativeHandles)
#define tesseraGetPooledCount TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetPooledCount)
#define tesseraGetProcAddress TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetProcAddress)
#define tesseraGetResetStatus TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetResetStatus)
#define tesseraGetShareGroup TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetShareGroup)
#define tesseraGetSwapControl TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetSwapControl)
#define tesseraGetVersion TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraGetVersion)
#define tesseraInit TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraInit)
#define tesseraIsContextLost TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraIsContextLost)
#define tesseraMakeCurrent TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraMakeCurrent)
#define tesseraPoolClear TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraPoolClear)
#define tesseraPoolTopUp TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraPoolTopUp)
#define tesseraPooledContextCount TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraPooledContextCount)
#define tesseraPrewarmContexts TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraPrewarmContexts)
#define tesseraProbe TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraProbe)
#define tesseraRecreateContext TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraRecreateContext)
#define tesseraRecreateContextWithPolicy                                                                     \
    TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraRecreateContextWithPolicy)
#define tesseraResizeWindow TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraResizeWindow)
#define tesseraResultString TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraResultString)
#define tesseraSetContextLostCallback TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraSetContextLostCallback)
#define tesseraSetLogCallback TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraSetLogCallback)
#define tesseraSetSwapInterval TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraSetSwapInterval)
#define tesseraSwapBuffers TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraSwapBuffers)
#define tesseraTerminate TESSERA_PFX_JOIN_(TESSERA_SYMBOL_PREFIX, tesseraTerminate)

#endif /* TESSERA_SYMBOL_PREFIX */

#endif /* TESSERA_PREFIX_H */
