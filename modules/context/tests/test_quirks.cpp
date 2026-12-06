// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The driver quirk table (ROADMAP 12.3, ADR 0020), white-box and without a GPU: the table's invariants, the
// matching, the version ranges, the TESSERA_QUIRKS switches and the trace step an applied quirk leaves. What
// a quirk DOES is tested where it acts (test_wgl: 'sharing quirk').
#include <tessera/tessera.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>

#include "core/trace.hpp"
#include "platform/common/quirks.hpp"

using namespace tessera::context;

static int g_failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                    \
            ++g_failures;                                                                                    \
        }                                                                                                    \
    } while (0)

static void setQuirkEnv(const char* value) {
#if defined(_WIN32)
    _putenv_s("TESSERA_QUIRKS", value ? value : "");
#else
    if (value)
        setenv("TESSERA_QUIRKS", value, 1);
    else
        unsetenv("TESSERA_QUIRKS");
#endif
}

static bool appliedInTrace(const char* id) {
    TesseraAttempt steps[8];
    for (TesseraAttempt& s : steps)
        s = tesseraDefaultAttempt();
    const int n = traceCopy(steps, 8);
    for (int i = 0; i < n; ++i)
        if (steps[i].kind == TESSERA_ATTEMPT_QUIRK && std::strcmp(steps[i].detail, id) == 0)
            return true;
    return false;
}

static void testTableInvariants() {
    const std::vector<QuirkEntry>& table = quirkTable();
    CHECK(!table.empty());
    std::set<std::string> ids;
    for (const QuirkEntry& e : table) {
        CHECK(e.id[0] != '\0' && ids.insert(e.id).second); // unique
        // "no entry without a reproducible symptom, evidence and a test"
        CHECK(e.symptom[0] != '\0' && e.evidence[0] != '\0' && e.test[0] != '\0' &&
              e.lastVerified[0] != '\0');
        CHECK(std::strcmp(e.action, "ReuseParentFormat") == 0); // the closed set of actions
        CHECK(e.backend[0] != '\0' || e.vendor[0] != '\0' ||
              e.renderer[0] != '\0'); // never matches every driver
        for (const char* p = e.id; *p; ++p)
            CHECK((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-');
    }
}

static void testDriverVersion() {
    CHECK((driverVersionOf("4.6.0 NVIDIA 546.30") == std::vector<int>{546, 30}));
    CHECK(
        (driverVersionOf("4.5 (Core Profile) Mesa 23.2.1-1ubuntu3.1~22.04.4") == std::vector<int>{23, 2, 1}));
    CHECK((driverVersionOf("OpenGL ES 3.2 Mesa 24.0.5") == std::vector<int>{24, 0, 5}));
    CHECK(driverVersionOf("").empty());
    CHECK(driverVersionOf("nothing numeric here").empty());
}

static void testMatching() {
    DriverIdentity gdi;
    gdi.backend = "wgl";
    gdi.vendor = "Microsoft Corporation";
    gdi.renderer = "GDI Generic";
    gdi.version = "1.1.0";
    DriverIdentity nvidia = gdi;
    nvidia.vendor = "NVIDIA Corporation";
    nvidia.renderer = "NVIDIA GeForce RTX 3060 Laptop GPU/PCIe/SSE2";
    nvidia.version = "4.6.0 NVIDIA 546.30";
    const QuirkEntry& seed = quirkTable()[0];
#if defined(_WIN32)
    CHECK(quirkMatches(seed, gdi));
#endif
    CHECK(!quirkMatches(seed, nvidia));
    DriverIdentity wrongBackend = gdi;
    wrongBackend.backend = "glx";
    CHECK(!quirkMatches(seed, wrongBackend));

    // Version ranges, on a synthetic entry.
    const QuirkEntry ranged = {"x", "wgl", "NVIDIA", "", "", "500.0", "546.30", "ReuseParentFormat",
                               "s", "e",   "t",      "v"};
    CHECK(quirkMatches(ranged, nvidia)); // 546.30 is the upper bound: included
    nvidia.version = "4.6.0 NVIDIA 546.31";
    CHECK(!quirkMatches(ranged, nvidia));
    nvidia.version = "4.6.0 NVIDIA 499.99";
    CHECK(!quirkMatches(ranged, nvidia));
    nvidia.version = "4.6.0 NVIDIA 520.1";
    CHECK(quirkMatches(ranged, nvidia));
    nvidia.version = "no version here";
    CHECK(!quirkMatches(ranged, nvidia)); // a bound that cannot be checked does not match
}

static void testSwitches() {
    bool off = true;
    std::vector<std::string> disabled, forced;
    parseQuirkSwitches("", off, disabled, forced);
    CHECK(!off && disabled.empty() && forced.empty());
    parseQuirkSwitches("off", off, disabled, forced);
    CHECK(off);
    parseQuirkSwitches(" -a , +b,-c ,junk,", off, disabled, forced);
    CHECK(!off && (disabled == std::vector<std::string>{"a", "c"}) &&
          (forced == std::vector<std::string>{"b"}));

    const char* id = quirkTable()[0].id;
    DriverIdentity nvidia;
    nvidia.backend = "wgl";
    nvidia.vendor = "NVIDIA Corporation";
    nvidia.renderer = "NVIDIA GeForce RTX 3060";
    nvidia.version = "4.6.0 NVIDIA 546.30";

    setQuirkEnv(nullptr);
    traceBegin();
    CHECK(!quirkApplies(id, nvidia)); // not this driver
    CHECK(!appliedInTrace(id));
    CHECK(!quirkApplies("no-such-quirk", nvidia));

    setQuirkEnv((std::string("+") + id).c_str()); // forced: applies anywhere, and is in the trace
    traceBegin();
    CHECK(quirkApplies(id, nvidia));
    CHECK(appliedInTrace(id));

    setQuirkEnv((std::string("+") + id + ",off")
                    .c_str()); // forced beats nothing: "off" only stops the automatic ones
    traceBegin();
    CHECK(quirkApplies(id, nvidia));

    setQuirkEnv("off");
    traceBegin();
    CHECK(!quirkApplies(id, nvidia));
    setQuirkEnv((std::string("-") + id).c_str());
    CHECK(!quirkApplies(id, nvidia));
    setQuirkEnv(nullptr);
}

int main() {
    testTableInvariants();
    testDriverVersion();
    testMatching();
    testSwitches();
    if (g_failures == 0)
        std::puts("test_quirks: OK");
    return g_failures == 0 ? 0 : 1;
}
