// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace tessera::context {

/*
 * Driver quirks (ROADMAP 12.3, ADR 0020): a table of known driver behaviours and what Tessera does about
 * them, matched against who the driver is. The table is quirks.def. An applied quirk is logged once at INFO,
 * recorded in the attempt trace of the call that used it (TESSERA_ATTEMPT_QUIRK, so it is in
 * TesseraProbeReport and in tessera-diag), and can be switched off:
 *
 *   TESSERA_QUIRKS=off            no quirk applies
 *   TESSERA_QUIRKS=-id[,-id...]   these do not apply
 *   TESSERA_QUIRKS=+id[,+id...]   these apply on every driver (to find out whether a quirk would help, or to
 * test it)
 *
 * so that a host can tell whether a quirk is the cause of a problem.
 */

/* Who the driver is, as far as it is known where the quirk is decided. GL strings are empty where no context
 * exists yet. */
struct DriverIdentity {
    std::string backend;  // "wgl", "glx", "egl", "cgl"
    std::string vendor;   // GL_VENDOR
    std::string renderer; // GL_RENDERER
    std::string version;  // GL_VERSION
};

/* The closed set of things a quirk can make the code do. */
enum class QuirkAction {
    ReuseParentFormat, // sharing: the child takes the parent's pixel format when that serves the request
};

struct QuirkEntry {
    const char* id;
    const char* backend;
    const char* vendor;
    const char* renderer;
    const char* os;
    const char* driverMin;
    const char* driverMax;
    const char* action;
    const char* symptom;
    const char* evidence;
    const char* test;
    const char* lastVerified;
};

/* The whole table. */
const std::vector<QuirkEntry>& quirkTable();

/* The numbers of the driver version in a GL_VERSION string ("4.6.0 NVIDIA 546.30" -> 546, 30; "4.5 (Core
 * Profile) Mesa 23.2.1" -> 23, 2, 1); empty when there is none. */
std::vector<int> driverVersionOf(const std::string& glVersion);

/* True when the table entry `id` applies to `identity` (and TESSERA_QUIRKS allows it). Applying it is logged
 * once per process and added to the calling thread's attempt trace. Unknown ids are a programming error and
 * never apply. */
bool quirkApplies(const char* id, const DriverIdentity& identity);

/* The matching alone, with the environment given as a string: for tests. `forced`/`disabled` come from
 * TESSERA_QUIRKS. */
bool quirkMatches(const QuirkEntry& entry, const DriverIdentity& identity);
void parseQuirkSwitches(const std::string& value, bool& allOff, std::vector<std::string>& disabled,
                        std::vector<std::string>& forced);

} // namespace tessera::context
