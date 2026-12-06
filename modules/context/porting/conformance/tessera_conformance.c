/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/*
 * The conformance suite (ROADMAP 13.5): what every Tessera backend has to do, checked through the public C
 * API only.
 *
 * A port (docs/porting.md) is "working" when this program passes against it or documents each skip. It runs
 * against whatever backends the library it is linked with contains, one at a time, and writes the same JSON
 * shape tessera-diag writes (a `backends` array), with a `checks` list in each. Build it from this one file:
 *
 *   cc -std=c99 -Imodules/context/include tessera_conformance.c -o tessera-conformance
 *       -L<dir> -ltessera                       (shared library)
 *   cc -std=c99 -Imodules/context/include -DTESSERA_STATIC tessera_conformance.c libtessera.a
 *       -lstdc++ -ldl -pthread                  (static library)
 *
 *   tessera-conformance [--backend NAME]... [--json FILE] [--list]
 *
 * Without --backend it tries the backends the build says it contains (tesseraGetBuildInfo), plus nothing
 * else; a backend that is not in that list (one a port adds) is named with --backend. Exit status: 0 = every
 * check passed or was skipped with a reason, 1 = a check failed, 77 = no backend could make a context here
 * (nothing was checked).
 *
 * What it does NOT check, because it needs the platform's own GL API and so belongs to the backend's own
 * tests: that the caller's native current context survives everything Tessera does (the foreign-context
 * guard), that the context really renders, and the fault sweep (every native call failing in turn). Each
 * shipped backend has those in modules/context/tests/test_<backend>.cpp; a port writes its own.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tessera/tessera.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#define MAX_RESULTS 512

enum { R_PASS = 0, R_FAIL = 1, R_SKIP = 2 };
typedef struct {
    char id[40];
    int result;
    char message[300];
} Result;

typedef struct {
    char name[24];
    int usable;
    TesseraEnum api;
    char whyNot[300];
    Result results[MAX_RESULTS];
    int count;
} BackendRun;

static BackendRun g_run;
static int g_failures, g_passes, g_skips;
static TesseraBuildInfo g_build;
static const char* g_check = "";
static int g_decided;

/* ------------------------------------------------------------------------------------------------------------------
 * recording */

static void record(int result, const char* fmt, va_list ap) {
    if (g_decided) /* the first verdict of a check stands */
        return;
    g_decided = 1;
    if (g_run.count >= MAX_RESULTS)
        return;
    Result* r = &g_run.results[g_run.count++];
    snprintf(r->id, sizeof r->id, "%s", g_check);
    r->result = result;
    vsnprintf(r->message, sizeof r->message, fmt, ap);
    if (result == R_FAIL)
        ++g_failures;
    else if (result == R_PASS)
        ++g_passes;
    else
        ++g_skips;
}

static void fail(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    record(R_FAIL, fmt, ap);
    va_end(ap);
}

static void skip(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    record(R_SKIP, fmt, ap);
    va_end(ap);
}

static void pass(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    record(R_PASS, fmt, ap);
    va_end(ap);
}

/* An expectation: on failure, the check ends there with the message. */
#define EXPECT(cond, ...)                                                                                    \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            fail(__VA_ARGS__);                                                                               \
            return;                                                                                          \
        }                                                                                                    \
    } while (0)

/* The result of a call, with the library's own explanation when it is not the one expected. */
static const char* why(TesseraResult r) {
    static char text[400];
    snprintf(text, sizeof text, "%s (%d): %s", tesseraResultString(r), (int)r, tesseraGetLastErrorMessage());
    return text;
}

/* ------------------------------------------------------------------------------------------------------------------
 * helpers */

static void set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

static TesseraContextConfig base_config(void) {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    c.api = g_run.api;
    c.fallback = TESSERA_FALLBACK_STRICT;
    return c;
}

static TesseraContext make(const TesseraContextConfig* c, TesseraResult* out) {
    TesseraContext ctx = TESSERA_NULL_HANDLE;
    TesseraResult r = tesseraCreateContext(c, &ctx);
    if (out)
        *out = r;
    return r == TESSERA_SUCCESS ? ctx : TESSERA_NULL_HANDLE;
}

typedef struct {
    TesseraContext ctx;
    TesseraResult makeCurrent;
    int currentIsNull;
} ThreadJob;

#ifdef _WIN32
typedef HANDLE ThreadHandle;
static DWORD WINAPI thread_entry(LPVOID arg);
static ThreadHandle thread_start(ThreadJob* job) {
    return CreateThread(NULL, 0, thread_entry, job, 0, NULL);
}
static void thread_join(ThreadHandle h) {
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
#else
typedef pthread_t ThreadHandle;
static void* thread_entry(void* arg);
static ThreadHandle thread_start(ThreadJob* job) {
    pthread_t t;
    if (pthread_create(&t, NULL, thread_entry, job) != 0)
        memset(&t, 0, sizeof t);
    return t;
}
static void thread_join(ThreadHandle h) {
    pthread_join(h, NULL);
}
#endif

/* What another thread sees: it cannot make current a context this thread holds, and it has nothing current of
 * its own. */
static void job_body(ThreadJob* job) {
    job->makeCurrent = tesseraMakeCurrent(job->ctx);
    job->currentIsNull = tesseraGetCurrentContext() == TESSERA_NULL_HANDLE;
    if (job->makeCurrent == TESSERA_SUCCESS)
        tesseraMakeCurrent(TESSERA_NULL_HANDLE);
}
#ifdef _WIN32
static DWORD WINAPI thread_entry(LPVOID arg) {
    job_body((ThreadJob*)arg);
    return 0;
}
#else
static void* thread_entry(void* arg) {
    job_body((ThreadJob*)arg);
    return NULL;
}
#endif

static void run_on_other_thread(ThreadJob* job) {
    ThreadHandle h = thread_start(job);
    thread_join(h);
}

/* ------------------------------------------------------------------------------------------------------------------
 * checks that need no backend */

static void check_build_info(void) {
    g_check = "build_info";
    EXPECT(g_build.versionMajor == TESSERA_VERSION_MAJOR && g_build.versionMinor == TESSERA_VERSION_MINOR &&
               g_build.versionPatch == TESSERA_VERSION_PATCH,
           "the library is %d.%d.%d but the header says %d.%d.%d", g_build.versionMajor, g_build.versionMinor,
           g_build.versionPatch, TESSERA_VERSION_MAJOR, TESSERA_VERSION_MINOR, TESSERA_VERSION_PATCH);
    EXPECT(g_build.abiVersion == TESSERA_ABI_VERSION && tesseraGetAbiVersion() == TESSERA_ABI_VERSION,
           "ABI version mismatch");
    pass("Tessera %d.%d.%d, ABI %d, %s, %s", g_build.versionMajor, g_build.versionMinor, g_build.versionPatch,
         g_build.abiVersion, g_build.compiler, g_build.target);
}

static void check_lifecycle(void) {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    TesseraContext ctx = (TesseraContext)12345;
    g_check = "lifecycle";
    EXPECT(tesseraTerminate() == TESSERA_ERROR_NOT_INITIALIZED,
           "terminate before init must say NOT_INITIALIZED");
    c.api = TESSERA_API_OPENGL;
    EXPECT(tesseraCreateContext(&c, &ctx) == TESSERA_ERROR_NOT_INITIALIZED && ctx == TESSERA_NULL_HANDLE,
           "create before init must say NOT_INITIALIZED and zero the out handle");
    EXPECT(tesseraInit() == TESSERA_SUCCESS && tesseraInit() == TESSERA_SUCCESS, "init twice");
    EXPECT(tesseraTerminate() == TESSERA_SUCCESS, "first terminate (a reference is left)");
    EXPECT(tesseraCreateContext(&c, &ctx) != TESSERA_ERROR_NOT_INITIALIZED,
           "still initialised after one of two terminates");
    EXPECT(tesseraTerminate() == TESSERA_SUCCESS, "second terminate");
    EXPECT(tesseraTerminate() == TESSERA_ERROR_NOT_INITIALIZED, "a third terminate must say NOT_INITIALIZED");
    pass("reference counted, errors before init and after the last terminate");
}

/* ------------------------------------------------------------------------------------------------------------------
 * checks per backend */

static void check_create_info(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    TesseraContext ctx;
    TesseraContextInfo info = tesseraDefaultContextInfo();
    g_check = "create_info";
    ctx = make(&c, &r);
    EXPECT(ctx != TESSERA_NULL_HANDLE, "a default request failed: %s", why(r));
    EXPECT(tesseraGetContextInfo(ctx, &info) == TESSERA_SUCCESS, "tesseraGetContextInfo failed: %s",
           why(TESSERA_ERROR_UNKNOWN));
    EXPECT(info.api == c.api, "the context reports api %u, not the %u that was asked for", info.api, c.api);
    EXPECT(info.versionMajor >= 1, "the context reports version %d.%d", info.versionMajor, info.versionMinor);
    EXPECT(info.vendor[0] && info.renderer[0] && info.version[0],
           "vendor/renderer/version strings are empty");
    EXPECT(memchr(info.renderer, 0, sizeof info.renderer) != NULL, "renderer is not NUL-terminated");
    EXPECT(info.relaxed == 0, "a strict request that succeeded reports relaxed = 0x%x", info.relaxed);
    EXPECT(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE,
           "creating a context must not leave one current");
    EXPECT(tesseraDestroyContext(ctx) == TESSERA_SUCCESS, "destroy failed");
    pass("GL %d.%d on \"%s\"", info.versionMajor, info.versionMinor, info.renderer);
}

static void check_version_minimum(void) {
    TesseraContextConfig c = base_config();
    TesseraContextInfo info = tesseraDefaultContextInfo();
    TesseraResult r;
    TesseraContext ctx;
    g_check = "version_minimum";
    ctx = make(&c, &r);
    EXPECT(ctx != TESSERA_NULL_HANDLE, "a default request failed: %s", why(r));
    tesseraGetContextInfo(ctx, &info);
    tesseraDestroyContext(ctx);
    c.versionMajor = info.versionMajor;
    c.versionMinor = info.versionMinor;
    ctx = make(&c, &r);
    EXPECT(ctx != TESSERA_NULL_HANDLE, "asking for the version a default context got (%d.%d) failed: %s",
           info.versionMajor, info.versionMinor, why(r));
    tesseraDestroyContext(ctx);
    c.versionMajor = 9; /* the requested version is a minimum and is never relaxed, not even in best effort */
    c.versionMinor = 9;
    EXPECT(make(&c, &r) == TESSERA_NULL_HANDLE && r == TESSERA_ERROR_NO_MATCHING_CONFIG,
           "version 9.9 strict: %s", why(r));
    c.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    EXPECT(make(&c, &r) == TESSERA_NULL_HANDLE && r == TESSERA_ERROR_NO_MATCHING_CONFIG,
           "version 9.9 best effort: %s", why(r));
    pass("a requested version is a minimum, strict and best effort");
}

static void check_strict_refusal(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    g_check = "strict_refusal";
    c.samples = 64;
    EXPECT(make(&c, &r) == TESSERA_NULL_HANDLE, "64 samples strict must fail");
    EXPECT(r == TESSERA_ERROR_NO_MATCHING_CONFIG, "64 samples strict failed with %s, not NO_MATCHING_CONFIG",
           why(r));
    EXPECT(tesseraGetLastErrorMessage()[0] != '\0', "a failure must leave a message");
    pass("an impossible strict request: NO_MATCHING_CONFIG with a message");
}

static void check_best_effort(void) {
    TesseraContextConfig c = base_config();
    TesseraContextInfo info = tesseraDefaultContextInfo();
    TesseraResult r;
    TesseraContext ctx;
    g_check = "best_effort";
    c.fallback = TESSERA_FALLBACK_BEST_EFFORT;
    c.samples = 64;
    ctx = make(&c, &r);
    EXPECT(ctx != TESSERA_NULL_HANDLE, "64 samples best effort failed: %s", why(r));
    tesseraGetContextInfo(ctx, &info);
    tesseraDestroyContext(ctx);
    EXPECT(info.samples < 64, "the context claims 64 samples");
    EXPECT((info.relaxed & TESSERA_RELAXED_SAMPLES) != 0,
           "gave fewer samples but relaxed = 0x%x lacks TESSERA_RELAXED_SAMPLES", info.relaxed);
    pass("64 samples asked, %d granted, relaxed = 0x%x", info.samples, info.relaxed);
}

static void check_attribute_matrix(void) {
    static const int depths[] = {0, 16, 24, 32};
    static const int stencils[] = {0, 8};
    static const int samples[] = {0, 4};
    static const int alphas[] = {0, 8};
    int granted = 0, refused = 0, i, j, k, l;
    g_check = "attribute_matrix";
    for (i = 0; i < 4; ++i)
        for (j = 0; j < 2; ++j)
            for (k = 0; k < 2; ++k)
                for (l = 0; l < 2; ++l) {
                    TesseraContextConfig c = base_config();
                    TesseraContextInfo info = tesseraDefaultContextInfo();
                    TesseraResult r;
                    TesseraContext ctx;
                    c.depthBits = depths[i];
                    c.stencilBits = stencils[j];
                    c.samples = samples[k];
                    c.alphaBits = alphas[l];
                    ctx = make(&c, &r);
                    if (ctx == TESSERA_NULL_HANDLE) {
                        EXPECT(r == TESSERA_ERROR_NO_MATCHING_CONFIG,
                               "depth %d stencil %d samples %d alpha %d failed with %s", depths[i],
                               stencils[j], samples[k], alphas[l], why(r));
                        ++refused;
                        continue;
                    }
                    tesseraGetContextInfo(ctx, &info);
                    tesseraDestroyContext(ctx);
                    EXPECT(info.depthBits >= depths[i] && info.stencilBits >= stencils[j] &&
                               info.samples >= samples[k] && info.alphaBits >= alphas[l] && info.relaxed == 0,
                           "strict depth %d stencil %d samples %d alpha %d was granted depth %d stencil %d "
                           "samples %d alpha %d (relaxed 0x%x)",
                           depths[i], stencils[j], samples[k], alphas[l], info.depthBits, info.stencilBits,
                           info.samples, info.alphaBits, info.relaxed);
                    ++granted;
                }
    EXPECT(granted > 0, "not one of the 32 strict requests was granted");
    pass("32 strict requests: %d granted with at least what was asked, %d refused with NO_MATCHING_CONFIG",
         granted, refused);
}

static void check_enumerate_configs(void) {
    TesseraContextConfig c = base_config();
    TesseraConfigInfo* list = NULL;
    TesseraContextInfo info = tesseraDefaultContextInfo();
    TesseraResult r;
    TesseraContext ctx;
    int32_t total = -1, again = -1, i;
    g_check = "enumerate_configs";
    r = tesseraEnumerateConfigs(&c, NULL, 0, &total);
    if (r == TESSERA_ERROR_UNSUPPORTED) {
        skip("this backend does not list its formats");
        return;
    }
    EXPECT(r == TESSERA_SUCCESS && total >= 1, "tesseraEnumerateConfigs: %s (count %d)", why(r), (int)total);
    list = (TesseraConfigInfo*)calloc((size_t)total, sizeof *list);
    EXPECT(list != NULL, "out of memory");
    for (i = 0; i < total; ++i)
        list[i].structSize = (uint32_t)sizeof list[i];
    r = tesseraEnumerateConfigs(&c, list, total, &again);
    if (r != TESSERA_SUCCESS || again != total) {
        fail("the second call gave %s and count %d (first: %d)", why(r), (int)again, (int)total);
        free(list);
        return;
    }
    for (i = 0; i < total; ++i) {
        if (list[i].index != (uint32_t)i + 1 || list[i].relaxed != 0) {
            fail("entry %d: index %u (expected %d), relaxed 0x%x (a strict request lists only complete "
                 "formats)",
                 (int)i, list[i].index, (int)i + 1, list[i].relaxed);
            free(list);
            return;
        }
    }
    c.configIndex = 1;
    ctx = make(&c, &r);
    if (ctx == TESSERA_NULL_HANDLE) {
        fail("configIndex 1 failed: %s", why(r));
        free(list);
        return;
    }
    tesseraGetContextInfo(ctx, &info);
    tesseraDestroyContext(ctx);
    if (list[0].nativeId != 0 && info.configId != 0 && (uint64_t)info.configId != list[0].nativeId) {
        fail("configIndex 1 is native id %llu but the context reports configId %u",
             (unsigned long long)list[0].nativeId, info.configId);
        free(list);
        return;
    }
    c.configIndex = (uint32_t)total + 1;
    if (make(&c, &r) != TESSERA_NULL_HANDLE || r != TESSERA_ERROR_NO_MATCHING_CONFIG) {
        fail("configIndex beyond the list: %s", why(r));
        free(list);
        return;
    }
    free(list);
    pass("%d formats, ranked 1..%d, configIndex honoured", (int)total, (int)total);
}

static void check_threads(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    TesseraContext ctx = make(&c, &r);
    ThreadJob job;
    g_check = "threads";
    EXPECT(ctx != TESSERA_NULL_HANDLE, "create failed: %s", why(r));
    EXPECT(tesseraMakeCurrent(ctx) == TESSERA_SUCCESS, "make current failed: %s", why(TESSERA_ERROR_UNKNOWN));
    EXPECT(tesseraGetCurrentContext() == ctx,
           "tesseraGetCurrentContext is not the context just made current");
    memset(&job, 0, sizeof job);
    job.ctx = ctx;
    run_on_other_thread(&job);
    EXPECT(job.makeCurrent == TESSERA_ERROR_WRONG_THREAD,
           "another thread making it current got %s, not WRONG_THREAD", tesseraResultString(job.makeCurrent));
    EXPECT(job.currentIsNull, "another thread has a current context of its own");
    EXPECT(tesseraMakeCurrent(TESSERA_NULL_HANDLE) == TESSERA_SUCCESS &&
               tesseraGetCurrentContext() == TESSERA_NULL_HANDLE,
           "releasing failed");
    memset(&job, 0, sizeof job);
    job.ctx = ctx;
    run_on_other_thread(&job); /* released: now the other thread may have it */
    EXPECT(job.makeCurrent == TESSERA_SUCCESS, "the other thread could not take a released context: %s",
           tesseraResultString(job.makeCurrent));
    EXPECT(tesseraMakeCurrent(ctx) == TESSERA_SUCCESS, "it could not be made current again here");
    EXPECT(tesseraDestroyContext(ctx) == TESSERA_SUCCESS,
           "destroying a context that is current on this thread failed");
    EXPECT(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE,
           "destroying a current context must release it first");
    pass("one thread at a time (WRONG_THREAD otherwise), destroy releases");
}

static void check_sharing(void) {
    TesseraContextConfig c = base_config();
    TesseraContextConfig child = base_config();
    TesseraShareGroupInfo ga = tesseraDefaultShareGroupInfo(), gb = tesseraDefaultShareGroupInfo();
    TesseraContextInfo info = tesseraDefaultContextInfo();
    TesseraResult r;
    TesseraContext a, b;
    int32_t reason = -1;
    g_check = "sharing";
    a = make(&c, &r);
    EXPECT(a != TESSERA_NULL_HANDLE, "create failed: %s", why(r));
    child.shareWith = a;
    b = make(&child, &r);
    if (b == TESSERA_NULL_HANDLE) {
        tesseraDestroyContext(a);
        if (r == TESSERA_ERROR_UNSUPPORTED) {
            skip("this backend cannot share objects between contexts");
            return;
        }
        fail("a child that shares with the first failed: %s", why(r));
        return;
    }
    r = tesseraCanShare(&c, a, &reason);
    if (r != TESSERA_SUCCESS || reason != TESSERA_SHARE_OK) {
        fail("tesseraCanShare says %s, reason %d, for a pair that did share", tesseraResultString(r),
             (int)reason);
        tesseraDestroyContext(b);
        tesseraDestroyContext(a);
        return;
    }
    if (tesseraGetShareGroup(a, &ga) != TESSERA_SUCCESS || tesseraGetShareGroup(b, &gb) != TESSERA_SUCCESS ||
        ga.groupId != gb.groupId || ga.members != 2 || ga.alive != 2) {
        fail("share group: ids %llu and %llu, members %d, alive %d (expected one group of 2)",
             (unsigned long long)ga.groupId, (unsigned long long)gb.groupId, (int)ga.members, (int)ga.alive);
        tesseraDestroyContext(b);
        tesseraDestroyContext(a);
        return;
    }
    tesseraDestroyContext(a); /* the child holds its own reference: it keeps working */
    if (tesseraGetContextInfo(b, &info) != TESSERA_SUCCESS ||
        tesseraGetShareGroup(b, &gb) != TESSERA_SUCCESS || gb.members != 1) {
        fail("after the parent was destroyed the child reports %d members", (int)gb.members);
        tesseraDestroyContext(b);
        return;
    }
    tesseraDestroyContext(b);
    pass("a pair shares, one group of 2, the child outlives its parent");
}

static void check_swap(void) {
    TesseraContextConfig c = base_config();
    TesseraSwapControl sc = tesseraDefaultSwapControl();
    TesseraResult r, s;
    TesseraContext ctx = make(&c, &r);
    g_check = "swap";
    EXPECT(ctx != TESSERA_NULL_HANDLE, "create failed: %s", why(r));
    EXPECT(tesseraMakeCurrent(ctx) == TESSERA_SUCCESS, "make current failed");
    s = tesseraSetSwapInterval(ctx, 0);
    if (s != TESSERA_SUCCESS && s != TESSERA_ERROR_UNSUPPORTED) {
        fail("tesseraSetSwapInterval answered %s", why(s));
        tesseraDestroyContext(ctx);
        return;
    }
    r = tesseraGetSwapControl(ctx, &sc);
    if (r != TESSERA_SUCCESS) {
        fail("tesseraGetSwapControl answered %s", why(r));
        tesseraDestroyContext(ctx);
        return;
    }
    r = tesseraSwapBuffers(ctx);
    if (r != TESSERA_SUCCESS && r != TESSERA_ERROR_UNSUPPORTED) {
        fail("tesseraSwapBuffers answered %s", why(r));
        tesseraDestroyContext(ctx);
        return;
    }
    tesseraDestroyContext(ctx);
    pass("swap interval %s, swap buffers %s", tesseraResultString(s), tesseraResultString(r));
}

static void check_invalid_arguments(void) {
    TesseraContextConfig c = base_config();
    TesseraContextInfo info = tesseraDefaultContextInfo();
    TesseraResult r;
    TesseraContext ctx = TESSERA_NULL_HANDLE, stale;
    g_check = "invalid_arguments";
    EXPECT(tesseraCreateContext(NULL, &ctx) == TESSERA_ERROR_INVALID_ARGUMENT, "NULL config");
    EXPECT(tesseraCreateContext(&c, NULL) == TESSERA_ERROR_INVALID_ARGUMENT, "NULL out handle");
    c.structSize = 0;
    EXPECT(tesseraCreateContext(&c, &ctx) == TESSERA_ERROR_INVALID_ARGUMENT, "structSize 0");
    c = base_config();
    stale = make(&c, &r);
    EXPECT(stale != TESSERA_NULL_HANDLE, "create failed: %s", why(r));
    EXPECT(tesseraDestroyContext(stale) == TESSERA_SUCCESS, "destroy");
    EXPECT(tesseraDestroyContext(stale) == TESSERA_ERROR_INVALID_HANDLE,
           "destroying twice must be INVALID_HANDLE, not undefined");
    EXPECT(tesseraGetContextInfo(stale, &info) == TESSERA_ERROR_INVALID_HANDLE,
           "info of a destroyed context");
    EXPECT(tesseraMakeCurrent(stale) == TESSERA_ERROR_INVALID_HANDLE, "make current of a destroyed context");
    EXPECT(tesseraDestroyContext(TESSERA_NULL_HANDLE) == TESSERA_ERROR_INVALID_HANDLE,
           "destroying the NULL handle");
    pass("NULL pointers, structSize 0, stale and NULL handles");
}

static void check_probe(void) {
    TesseraContextConfig c = base_config();
    TesseraProbeReport report = tesseraDefaultProbeReport();
    TesseraResult r;
    TesseraContext ctx;
    g_check = "probe";
    r = tesseraProbe(&c, &report);
    EXPECT(r == TESSERA_SUCCESS && report.result == TESSERA_SUCCESS, "tesseraProbe: %s, report result %d",
           why(r), (int)report.result);
    EXPECT(report.backend[0] != '\0', "the probe report names no backend");
    EXPECT(tesseraGetCurrentContext() == TESSERA_NULL_HANDLE, "a probe must not leave a context current");
    c.samples = 64;
    report = tesseraDefaultProbeReport();
    tesseraProbe(&c, &report);
    EXPECT(report.result == TESSERA_ERROR_NO_MATCHING_CONFIG && report.message[0] != '\0',
           "probe of an impossible request: result %d, message \"%s\"", (int)report.result, report.message);
    ctx = tesseraGetCurrentContext();
    EXPECT(ctx == TESSERA_NULL_HANDLE, "a probe left a context current");
    pass("answers without creating a context you have to destroy; says why when it cannot");
}

static void check_attempts(void) {
    TesseraContextConfig c = base_config();
    TesseraAttempt attempts[TESSERA_MAX_ATTEMPTS];
    TesseraResult r;
    int32_t count = -1, i;
    g_check = "attempts";
    if (!(g_build.features & TESSERA_FEATURE_TRACE)) {
        skip("this build has no attempt trace (TESSERA_WITH_TRACE=0)");
        return;
    }
    c.samples = 64;
    make(&c, &r);
    for (i = 0; i < TESSERA_MAX_ATTEMPTS; ++i)
        attempts[i].structSize = (uint32_t)sizeof attempts[i];
    r = tesseraGetAttempts(attempts, TESSERA_MAX_ATTEMPTS, &count);
    EXPECT(r == TESSERA_SUCCESS && count >= 1,
           "after a failed create the attempt trace is empty: %s (count %d)", why(r), (int)count);
    pass("%d step(s) recorded for the failed request", (int)count);
}

static void check_pool(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    TesseraContext ctx;
    int32_t created = -1, before, after;
    g_check = "pool";
    if (!(g_build.features & TESSERA_FEATURE_POOL)) {
        skip("this build has no context pool (TESSERA_WITH_POOL=0)");
        return;
    }
    tesseraPoolClear();
    r = tesseraPoolTopUp(&c, 1, &created);
    EXPECT(r == TESSERA_SUCCESS && created == 1, "topping up to 1: %s (created %d)", why(r), (int)created);
    before = tesseraPooledContextCount();
    EXPECT(before == 1, "one pre-warmed context expected, found %d", (int)before);
    ctx = make(&c, &r);
    EXPECT(ctx != TESSERA_NULL_HANDLE, "create from the pool failed: %s", why(r));
    after = tesseraPooledContextCount();
    tesseraDestroyContext(ctx);
    tesseraPoolClear();
    EXPECT(after == 0, "the pre-warmed context was not used for the identical request (%d still pooled)",
           (int)after);
    pass("a pre-warmed context serves the identical request");
}

static void check_loss(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    TesseraContext ctx, fresh = TESSERA_NULL_HANDLE;
    int32_t lost = 0, cause = 0;
    g_check = "context_loss";
    if (!(g_build.flags & TESSERA_BUILD_FLAG_TEST_HOOKS) || (g_build.flags & TESSERA_BUILD_FLAG_NO_ENV)) {
        skip("needs a library built with TESSERA_TEST_HOOKS (TESSERA_TEST_LOSE_ON_SWAP) that reads the "
             "environment");
        return;
    }
    set_env("TESSERA_TEST_LOSE_ON_SWAP", "1");
    ctx = make(&c, &r);
    if (ctx == TESSERA_NULL_HANDLE) {
        set_env("TESSERA_TEST_LOSE_ON_SWAP", NULL);
        fail("create failed: %s", why(r));
        return;
    }
    tesseraMakeCurrent(ctx);
    r = tesseraSwapBuffers(ctx);
    set_env("TESSERA_TEST_LOSE_ON_SWAP", NULL);
    if (r != TESSERA_ERROR_CONTEXT_LOST || tesseraIsContextLost(ctx, &lost, &cause) != TESSERA_SUCCESS ||
        !lost) {
        tesseraMakeCurrent(TESSERA_NULL_HANDLE);
        tesseraDestroyContext(ctx);
        fail("a lost context was not reported: swap gave %s, lost = %d", tesseraResultString(r), (int)lost);
        return;
    }
    tesseraMakeCurrent(TESSERA_NULL_HANDLE);
    r = tesseraRecreateContext(ctx, &fresh, TESSERA_RECREATE_SAME_ADAPTER);
    tesseraDestroyContext(ctx);
    if (r != TESSERA_SUCCESS || fresh == TESSERA_NULL_HANDLE) {
        fail("tesseraRecreateContext after a loss: %s", why(r));
        return;
    }
    tesseraDestroyContext(fresh);
    pass("a lost context reports CONTEXT_LOST (cause %d) and can be recreated", (int)cause);
}

static void check_churn(void) {
    TesseraContextConfig c = base_config();
    TesseraResult r;
    int i;
    g_check = "churn";
    for (i = 0; i < 40; ++i) {
        TesseraContext ctx = make(&c, &r);
        EXPECT(ctx != TESSERA_NULL_HANDLE, "create #%d failed: %s", i, why(r));
        EXPECT(tesseraDestroyContext(ctx) == TESSERA_SUCCESS, "destroy #%d failed", i);
    }
    pass("40 creates and destroys in a row");
}

static void check_foreign_guard(void) {
    g_check = "foreign_context";
    skip("needs the platform's own GL API to make a context of its own current: "
         "modules/context/tests/test_<backend>.cpp for "
         "each shipped backend; a port adds its own");
}

static void check_fault_sweep(void) {
    g_check = "fault_sweep";
    skip("needs the backend's native calls to be made to fail one by one (a fake library or an injection "
         "hook): modules/context/tests/test_fault.cpp");
}

typedef void (*CheckFn)(void);
static const struct {
    const char* id;
    CheckFn fn;
} kBackendChecks[] = {
    {"create_info", check_create_info},
    {"version_minimum", check_version_minimum},
    {"strict_refusal", check_strict_refusal},
    {"best_effort", check_best_effort},
    {"attribute_matrix", check_attribute_matrix},
    {"enumerate_configs", check_enumerate_configs},
    {"threads", check_threads},
    {"sharing", check_sharing},
    {"swap", check_swap},
    {"invalid_arguments", check_invalid_arguments},
    {"probe", check_probe},
    {"attempts", check_attempts},
    {"pool", check_pool},
    {"context_loss", check_loss},
    {"churn", check_churn},
    {"foreign_context", check_foreign_guard},
    {"fault_sweep", check_fault_sweep},
};
#define N_BACKEND_CHECKS ((int)(sizeof kBackendChecks / sizeof kBackendChecks[0]))

/* ------------------------------------------------------------------------------------------------------------------
 * driver */

#define MAX_BACKENDS 16
static BackendRun* g_runs[MAX_BACKENDS];
static int g_runCount;

static void json_escape(FILE* f, const char* s) {
    fputc('"', f);
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\')
            fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 0x20)
            fprintf(f, "\\u%04x", (unsigned)*s);
        else
            fputc(*s, f);
    }
    fputc('"', f);
}

static void write_json(FILE* f) {
    static const char* const kResult[] = {"pass", "fail", "skip"};
    int i, j;
    fprintf(f,
            "{\n "
            "\"tessera\":\"%d.%d.%d\",\"abi\":%d,\"conformance\":1,\"build\":{\"backends\":%u,\"features\":%"
            "u,\"flags\":%u,"
            "\"compiler\":",
            g_build.versionMajor, g_build.versionMinor, g_build.versionPatch, g_build.abiVersion,
            g_build.backends, g_build.features, g_build.flags);
    json_escape(f, g_build.compiler);
    fprintf(f, ",\"target\":");
    json_escape(f, g_build.target);
    fprintf(f, "},\n \"summary\":{\"pass\":%d,\"fail\":%d,\"skip\":%d},\n \"backends\":[\n", g_passes,
            g_failures, g_skips);
    for (i = 0; i < g_runCount; ++i) {
        const BackendRun* b = g_runs[i];
        fprintf(f, "  {\"name\":");
        json_escape(f, b->name);
        fprintf(f, ",\"usable\":%s,\"why\":", b->usable ? "true" : "false");
        json_escape(f, b->whyNot);
        fprintf(f, ",\"api\":\"%s\",\"checks\":[", b->api == TESSERA_API_OPENGL_ES ? "opengles" : "opengl");
        for (j = 0; j < b->count; ++j) {
            fprintf(f, "%s\n   {\"id\":", j ? "," : "");
            json_escape(f, b->results[j].id);
            fprintf(f, ",\"result\":\"%s\",\"message\":", kResult[b->results[j].result]);
            json_escape(f, b->results[j].message);
            fputc('}', f);
        }
        fprintf(f, "]}%s\n", i + 1 < g_runCount ? "," : "");
    }
    fprintf(f, " ]\n}\n");
}

/* Can this backend make any context at all here? Desktop GL first, then OpenGL ES. */
static int probe_backend(void) {
    TesseraContextConfig c = tesseraDefaultContextConfig();
    TesseraResult r;
    TesseraContext ctx;
    static const TesseraEnum apis[2] = {TESSERA_API_OPENGL, TESSERA_API_OPENGL_ES};
    int i;
    g_run.whyNot[0] = '\0';
    for (i = 0; i < 2; ++i) {
        c.api = apis[i];
        c.fallback = TESSERA_FALLBACK_BEST_EFFORT;
        ctx = make(&c, &r);
        if (ctx != TESSERA_NULL_HANDLE) {
            tesseraDestroyContext(ctx);
            g_run.api = apis[i];
            return 1;
        }
        snprintf(g_run.whyNot, sizeof g_run.whyNot, "%s: %s", tesseraResultString(r),
                 tesseraGetLastErrorMessage());
    }
    return 0;
}

static void run_backend(const char* name) {
    BackendRun* copy;
    int i;
    memset(&g_run, 0, sizeof g_run);
    snprintf(g_run.name, sizeof g_run.name, "%s", name ? name : "default");
    if (name && !(g_build.flags & TESSERA_BUILD_FLAG_NO_ENV))
        set_env("TESSERA_BACKEND", name);
    if (tesseraInit() != TESSERA_SUCCESS) {
        snprintf(g_run.whyNot, sizeof g_run.whyNot, "tesseraInit failed: %s", tesseraGetLastErrorMessage());
    } else {
        g_run.usable = probe_backend();
        if (g_run.usable) {
            for (i = 0; i < N_BACKEND_CHECKS; ++i) {
                g_check = kBackendChecks[i].id;
                g_decided = 0;
                kBackendChecks[i].fn();
                if (!g_decided)
                    fail("the check ended without a verdict");
            }
        }
        tesseraTerminate();
    }
    set_env("TESSERA_BACKEND", NULL);
    copy = (BackendRun*)malloc(sizeof *copy);
    if (copy && g_runCount < MAX_BACKENDS) {
        *copy = g_run;
        g_runs[g_runCount++] = copy;
    }
}

int main(int argc, char** argv) {
    const char* jsonPath = NULL;
    const char* names[MAX_BACKENDS];
    int nameCount = 0, i, usable = 0;
    static const struct {
        uint32_t bit;
        const char* name;
    } kBuiltin[] = {{TESSERA_BACKEND_WGL, "wgl"},
                    {TESSERA_BACKEND_GLX, "glx"},
                    {TESSERA_BACKEND_EGL, "egl"},
                    {TESSERA_BACKEND_CGL, "cgl"},
                    {TESSERA_BACKEND_SOFTWARE, "software"}};
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--backend") && i + 1 < argc && nameCount < MAX_BACKENDS)
            names[nameCount++] = argv[++i];
        else if (!strcmp(argv[i], "--json") && i + 1 < argc)
            jsonPath = argv[++i];
        else {
            fprintf(stderr, "usage: %s [--backend NAME]... [--json FILE]\n", argv[0]);
            return 2;
        }
    }
    g_build = tesseraDefaultBuildInfo();
    if (tesseraGetBuildInfo(&g_build) != TESSERA_SUCCESS) {
        fprintf(stderr, "tesseraGetBuildInfo failed\n");
        return 2;
    }
    if (nameCount == 0) {
        if (g_build.flags & TESSERA_BUILD_FLAG_NO_ENV) {
            names[nameCount++] = NULL; /* the environment is ignored: only the default order can be tried */
        } else {
            for (i = 0; i < (int)(sizeof kBuiltin / sizeof kBuiltin[0]); ++i)
                if ((g_build.backends & kBuiltin[i].bit) && nameCount < MAX_BACKENDS)
                    names[nameCount++] = kBuiltin[i].name;
            if (nameCount == 0 && (g_build.flags & TESSERA_BUILD_FLAG_EXTRA_BACKENDS))
                names[nameCount++] = NULL;
        }
    }

    /* The checks that run before anything is initialised, once. */
    memset(&g_run, 0, sizeof g_run);
    snprintf(g_run.name, sizeof g_run.name, "(library)");
    g_run.usable = 1;
    g_run.api = TESSERA_API_OPENGL;
    g_decided = 0;
    check_build_info();
    g_decided = 0;
    check_lifecycle();
    {
        BackendRun* copy = (BackendRun*)malloc(sizeof *copy);
        if (copy) {
            *copy = g_run;
            g_runs[g_runCount++] = copy;
        }
    }

    for (i = 0; i < nameCount; ++i)
        run_backend(names[i]);

    for (i = 0; i < g_runCount; ++i) {
        const BackendRun* b = g_runs[i];
        int j;
        printf("%s: %s%s%s\n", b->name, b->usable ? "usable" : "not usable here", b->whyNot[0] ? " - " : "",
               b->whyNot);
        for (j = 0; j < b->count; ++j)
            printf("  %-18s %s  %s\n", b->results[j].id,
                   b->results[j].result == R_PASS   ? "pass"
                   : b->results[j].result == R_FAIL ? "FAIL"
                                                    : "skip",
                   b->results[j].message);
        if (i > 0 && b->usable)
            ++usable;
    }
    printf("\n%d passed, %d failed, %d skipped\n", g_passes, g_failures, g_skips);
    if (jsonPath) {
        FILE* f = fopen(jsonPath, "w");
        if (f) {
            write_json(f);
            fclose(f);
        }
    }
    if (g_failures)
        return 1;
    return usable ? 0 : 77;
}
