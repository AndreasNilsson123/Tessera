/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Four copies of Tessera in one process (ROADMAP 13.3, symbol prefix):
 *
 *   plain   no prefix, static, linked into this executable (the host application's own copy)
 *   alpha   prefix alpha_, static, linked into this executable
 *   beta    prefix beta_, static, linked into this executable
 *   gamma   prefix gamma_, static, inside the shared library "plugin" (a game-engine-style plugin with its
 * own copy)
 *
 * The three static copies share one executable, so they only link if no exported or internal symbol is
 * defined twice; the calls below then show that no state is shared either: each copy's log callback,
 * last-error text, initialisation and, where the machine has a driver, native context handling are its own.
 * See user.c for the steps. */
#include <stdio.h>
#include <stdlib.h>
#include <tessera/tessera.h>

#define STEPS(c)                                                                                             \
    int c##_phase1(void);                                                                                    \
    int c##_phase2(void);                                                                                    \
    int c##_phase3(void);                                                                                    \
    int c##_error(void);                                                                                     \
    int c##_clean(void);                                                                                     \
    int c##_ctx_make_current(void);                                                                          \
    int c##_ctx_create_destroy(void);                                                                        \
    int c##_ctx_still_current(void);                                                                         \
    int c##_ctx_release(void);

STEPS(plain)
STEPS(alpha)
STEPS(beta)
STEPS(gamma)

typedef int (*Step)(void);
#define COPIES 4
static const char* const kNames[COPIES] = {"plain", "alpha", "beta", "gamma"};
#define LIST(s) {plain_##s, alpha_##s, beta_##s, gamma_##s}
static const Step kPhase1[COPIES] = LIST(phase1);
static const Step kPhase2[COPIES] = LIST(phase2);
static const Step kPhase3[COPIES] = LIST(phase3);
static const Step kError[COPIES] = LIST(error);
static const Step kClean[COPIES] = LIST(clean);
static const Step kMake[COPIES] = LIST(ctx_make_current);
static const Step kCreateDestroy[COPIES] = LIST(ctx_create_destroy);
static const Step kStill[COPIES] = LIST(ctx_still_current);
static const Step kRelease[COPIES] = LIST(ctx_release);

static int runAll(const char* what, const Step* steps) {
    for (int i = 0; i < COPIES; ++i) {
        if (steps[i]()) {
            printf("%s failed for the copy '%s'\n", what, kNames[i]);
            return 1;
        }
    }
    return 0;
}

int main(void) {
    if (runAll("phase 1 (build info, log callback)", kPhase1))
        return 1;
    /* Each copy initialises with its own TESSERA_BACKEND value; each must log only its own. */
    if (runAll("phase 2 (init with its own environment)", kPhase2))
        return 1;
    if (runAll("phase 3 (only its own log lines)", kPhase3))
        return 1;

    /* The last-error text is per copy: an error in copy i must not show in a copy that has not had one. */
    for (int i = 0; i < COPIES; ++i) {
        if (kError[i]()) {
            printf("provoking an error failed for the copy '%s'\n", kNames[i]);
            return 1;
        }
        for (int j = i + 1; j < COPIES; ++j) {
            if (kClean[j]()) {
                printf("the error of '%s' showed in '%s'\n", kNames[i], kNames[j]);
                return 1;
            }
        }
    }

    /* Does this machine have a driver at all? Only the unprefixed copy may answer "no": once it can make a
     * context, a prefixed copy that cannot is a failure of the prefix (a class name, a library, a handle
     * shared with another copy), not a missing driver. */
    int r = kMake[0]();
    int pairs = 0;
    if (r == 1)
        return 1;
    if (r == 2) {
        printf("context checks skipped: this machine has no driver (or TESSERA_SMOKE_CONTEXT is not set)\n");
    } else {
        /* The probe's context stays current for the first pair: the first thing a second copy does is then to
         * start up next to a live first copy, when both are at the same point of their (per-copy) counters,
         * which is where names that are only unique per copy collide. */
        /* A context that copy a made current on this thread must survive anything copy b does (the
         * foreign-context rule, applied to Tessera next to Tessera). */
        for (int a = 0; a < COPIES; ++a) {
            for (int b = 0; b < COPIES; ++b) {
                if (a == b)
                    continue;
                const int alreadyCurrent = (a == 0 && b == 1); /* the probe's context */
                if (!alreadyCurrent && kMake[a]()) {
                    printf("'%s' could not make a context current although '%s' can\n", kNames[a], kNames[0]);
                    return 1;
                }
                if (kCreateDestroy[b]()) {
                    printf("'%s' could not create and destroy a context while '%s' had one current (it can "
                           "alone)\n",
                           kNames[b], kNames[a]);
                    kRelease[a]();
                    return 1;
                }
                if (kStill[a]()) {
                    printf("'%s' disturbed the context '%s' had current\n", kNames[b], kNames[a]);
                    kRelease[a]();
                    return 1;
                }
                if (kRelease[a]())
                    return 1;
                ++pairs;
            }
        }
        printf("context checks: %d ordered pairs of copies, no disturbance\n", pairs);
    }

    printf("%d copies of Tessera work side by side in one process\n", COPIES);
    return 0;
}
