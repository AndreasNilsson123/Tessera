/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* One program that uses ONE copy of Tessera through the public C header. modules/context/tests/prefix
 * compiles this file once per copy, with COPY_NAME=<alpha|beta|gamma|plain> and, for a prefixed copy,
 * TESSERA_SYMBOL_PREFIX=<name>_ (that comes with the library target). Every function is named
 * <COPY_NAME>_<step>; main.c calls the steps of all copies in an interleaved order, which is what would
 * expose any state two copies accidentally share:
 *
 *   phase1   build info is right (including TESSERA_BUILD_FLAG_SYMBOL_PREFIX), install this copy's log
 * callback phase2   TESSERA_BACKEND=bogus_<name>; init (the copy logs the unknown name through ITS callback);
 * terminate phase3   this copy's callback saw its own bogus name and nobody else's error    provoke an error
 * in this copy; this thread's last-error text is now set in this copy clean    this copy's last-error text is
 * empty (some other copy's error must not show here) ctx_*    only with TESSERA_SMOKE_CONTEXT set and a
 * working driver: the foreign-context rules, copy against copy
 *
 * Every step returns 0 for success, 1 for a failure (it prints why) and, for the ctx_ steps, 2 for "this
 * machine cannot make a context", which main.c reports and does not count as a failure.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200112L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tessera/tessera.h>

#ifndef COPY_NAME
#error "compile with -DCOPY_NAME=<name>"
#endif
#ifndef COPY_EXPECT_PREFIXED
#error "compile with -DCOPY_EXPECT_PREFIXED=0|1"
#endif

#define JOIN2_(a, b) a##b
#define JOIN_(a, b) JOIN2_(a, b)
#define STR2_(x) #x
#define STR_(x) STR2_(x)
#define STEP(n) JOIN_(COPY_NAME, n)
#define NAME STR_(COPY_NAME)

#ifdef USER_EXPORT_SHARED
#ifdef _WIN32
#define USER_API __declspec(dllexport)
#else
#define USER_API __attribute__((visibility("default")))
#endif
#else
#define USER_API
#endif

static char g_log[8192];
static TesseraContext g_ctx;
static char g_renderer[256];

static void TESSERA_CALL onLog(int32_t level, const char* message, void* userData) {
    (void)level;
    (void)userData;
    size_t used = strlen(g_log);
    size_t add = strlen(message);
    if (used + add + 2 < sizeof g_log) {
        memcpy(g_log + used, message, add);
        g_log[used + add] = '\n';
        g_log[used + add + 1] = '\0';
    }
}

static void setEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

static int count(const char* haystack, const char* needle) {
    int n = 0;
    for (const char* p = haystack; (p = strstr(p, needle)) != NULL; p += strlen(needle))
        ++n;
    return n;
}

USER_API int STEP(_phase1)(void) {
    int32_t major = -1, minor = -1, patch = -1;
    tesseraGetVersion(&major, &minor, &patch);
    if (major != TESSERA_VERSION_MAJOR || minor != TESSERA_VERSION_MINOR || patch != TESSERA_VERSION_PATCH ||
        tesseraGetAbiVersion() != TESSERA_ABI_VERSION) {
        printf("[%s] the library and the header disagree about the version\n", NAME);
        return 1;
    }
    TesseraBuildInfo bi = tesseraDefaultBuildInfo();
    if (tesseraGetBuildInfo(&bi) != TESSERA_SUCCESS) {
        printf("[%s] tesseraGetBuildInfo failed\n", NAME);
        return 1;
    }
    const int prefixed = (bi.flags & TESSERA_BUILD_FLAG_SYMBOL_PREFIX) != 0;
    if (prefixed != COPY_EXPECT_PREFIXED) {
        printf("[%s] TESSERA_BUILD_FLAG_SYMBOL_PREFIX is %d, expected %d: the copy this code is bound to is "
               "not the one it was "
               "meant to be\n",
               NAME, prefixed, COPY_EXPECT_PREFIXED);
        return 1;
    }
    if ((bi.flags & TESSERA_BUILD_FLAG_STATIC) == 0) {
        printf("[%s] an embedded copy must be a static build\n", NAME);
        return 1;
    }
    g_log[0] = '\0';
    tesseraSetLogCallback(onLog, NULL);
    printf("[%s] build: backends 0x%x, flags 0x%x\n", NAME, (unsigned)bi.backends, (unsigned)bi.flags);
    return 0;
}

USER_API int STEP(_phase2)(void) {
    setEnv("TESSERA_BACKEND", "bogus_" NAME);
    const TesseraResult r = tesseraInit();
    setEnv("TESSERA_BACKEND", "");
    if (r != TESSERA_SUCCESS) {
        printf("[%s] tesseraInit failed: %s\n", NAME, tesseraGetLastErrorMessage());
        return 1;
    }
    if (tesseraTerminate() != TESSERA_SUCCESS) {
        printf("[%s] tesseraTerminate failed\n", NAME);
        return 1;
    }
    return 0;
}

USER_API int STEP(_phase3)(void) {
    const int own = count(g_log, "bogus_" NAME);
    const int all = count(g_log, "bogus_");
    if (own < 1) {
        printf("[%s] this copy did not log its own unknown backend name (TESSERA_BACKEND=bogus_%s); log "
               "was:\n%s\n",
               NAME, NAME, g_log);
        return 1;
    }
    if (all != own) {
        printf("[%s] this copy's log callback received messages that belong to another copy:\n%s\n", NAME,
               g_log);
        return 1;
    }
    tesseraSetLogCallback(NULL, NULL);
    return 0;
}

USER_API int STEP(_error)(void) {
    TesseraContext ctx = TESSERA_NULL_HANDLE;
    if (tesseraCreateContext(NULL, &ctx) != TESSERA_ERROR_INVALID_ARGUMENT ||
        tesseraGetLastErrorMessage()[0] == '\0') {
        printf("[%s] a NULL config was not refused with a message\n", NAME);
        return 1;
    }
    return 0;
}

USER_API int STEP(_clean)(void) {
    if (tesseraGetLastErrorMessage()[0] != '\0') {
        printf("[%s] the last-error text is \"%s\": it belongs to another copy\n", NAME,
               tesseraGetLastErrorMessage());
        return 1;
    }
    return 0;
}

static int makeConfig(TesseraContextConfig* cfg) {
    *cfg = tesseraDefaultContextConfig();
    cfg->api = TESSERA_API_OPENGL;
    cfg->fallback = TESSERA_FALLBACK_BEST_EFFORT;
    return 0;
}

/* Make a context and leave it current on this thread. */
USER_API int STEP(_ctx_make_current)(void) {
    if (!getenv("TESSERA_SMOKE_CONTEXT"))
        return 2;
    TesseraContextConfig cfg;
    makeConfig(&cfg);
    if (tesseraInit() != TESSERA_SUCCESS)
        return 2;
    TesseraResult r = tesseraCreateContext(&cfg, &g_ctx);
    if (r != TESSERA_SUCCESS) {
        printf("[%s] no context on this machine: %s (%d)\n", NAME, tesseraResultString(r), (int)r);
        tesseraTerminate();
        return 2;
    }
    if (tesseraMakeCurrent(g_ctx) != TESSERA_SUCCESS) {
        printf("[%s] tesseraMakeCurrent failed: %s\n", NAME, tesseraGetLastErrorMessage());
        return 1;
    }
    typedef const unsigned char* (*GetString)(unsigned);
    GetString glGetString = (GetString)tesseraGetProcAddress("glGetString");
    const char* renderer = glGetString ? (const char*)glGetString(0x1F01u) : NULL;
    if (!renderer) {
        printf("[%s] a current context answers no glGetString(GL_RENDERER)\n", NAME);
        return 1;
    }
    strncpy(g_renderer, renderer, sizeof g_renderer - 1);
    printf("[%s] context current: %s\n", NAME, g_renderer);
    return 0;
}

/* This copy creates and destroys a context while ANOTHER copy's context is current on this thread. */
USER_API int STEP(_ctx_create_destroy)(void) {
    TesseraContextConfig cfg;
    TesseraContext other = TESSERA_NULL_HANDLE;
    makeConfig(&cfg);
    if (tesseraInit() != TESSERA_SUCCESS)
        return 2;
    TesseraResult r = tesseraCreateContext(&cfg, &other);
    if (r != TESSERA_SUCCESS) {
        printf("[%s] no context on this machine: %s (%d)\n", NAME, tesseraResultString(r), (int)r);
        tesseraTerminate();
        return 2;
    }
    if (tesseraDestroyContext(other) != TESSERA_SUCCESS || tesseraTerminate() != TESSERA_SUCCESS) {
        printf("[%s] destroying its context failed: %s\n", NAME, tesseraGetLastErrorMessage());
        return 1;
    }
    return 0;
}

/* The context this copy made current is still the one the thread has, whatever the other copies did
 * meanwhile. */
USER_API int STEP(_ctx_still_current)(void) {
    typedef const unsigned char* (*GetString)(unsigned);
    GetString glGetString = (GetString)tesseraGetProcAddress("glGetString");
    const char* renderer = glGetString ? (const char*)glGetString(0x1F01u) : NULL;
    if (!renderer || strcmp(renderer, g_renderer) != 0 || tesseraGetCurrentContext() != g_ctx) {
        printf("[%s] another copy disturbed this thread's current context\n", NAME);
        return 1;
    }
    return 0;
}

USER_API int STEP(_ctx_release)(void) {
    if (tesseraMakeCurrent(TESSERA_NULL_HANDLE) != TESSERA_SUCCESS ||
        tesseraDestroyContext(g_ctx) != TESSERA_SUCCESS || tesseraTerminate() != TESSERA_SUCCESS) {
        printf("[%s] releasing its context failed: %s\n", NAME, tesseraGetLastErrorMessage());
        return 1;
    }
    g_ctx = TESSERA_NULL_HANDLE;
    return 0;
}
