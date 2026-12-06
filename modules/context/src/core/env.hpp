// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera_export.h>

#include <string>

namespace tessera::context {

/*
 * Reads one of Tessera's own TESSERA_* environment variables (portable: MSVC deprecates getenv). False if
 * unset or empty.
 *
 * Every TESSERA_* variable is read through here and nowhere else (scripts/check-env-policy.py enforces it),
 * so that a build compiled with TESSERA_NO_ENV (for a product whose user's environment must not choose the
 * driver or library that gets loaded) ignores all of them by changing this one function. System variables
 * such as DISPLAY are not Tessera's and are read directly.
 */
bool readEnv(const char* name, std::string& out);

/* True if the TESSERA_* variable is set at all, even to an empty value (always false under TESSERA_NO_ENV).
 */
bool envIsSet(const char* name);

} // namespace tessera::context
