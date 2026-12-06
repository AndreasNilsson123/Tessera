// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

// The "null" backend: a complete Tessera backend that talks to no driver. It exists to be copied. A port to a
// platform Tessera does not ship starts from this file pair (modules/context/porting/null_backend/), renames
// it, and replaces the places marked PORT: with calls to the platform's own GL API. It already passes the
// conformance suite (modules/context/porting/conformance/), so a port starts from something that works and
// breaks it, if it does, in a place the suite can point at. docs/porting.md explains every method.
//
// It is a C++ source interface (modules/context/src/core/backend.hpp), NOT part of the C ABI: it is not
// exported from shared builds, carries its own version number (TESSERA_BACKEND_API_VERSION) and may change
// between minor versions of Tessera.

#include <memory>

#include "core/backend.hpp"

namespace tessera_null {

// The factory a build hands to Tessera (see TESSERA_EXTRA_BACKENDS_HEADER in docs/sdk.md).
std::shared_ptr<tessera::context::Backend> makeNullBackend();

} // namespace tessera_null
