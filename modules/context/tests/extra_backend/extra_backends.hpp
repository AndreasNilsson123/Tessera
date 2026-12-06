// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

// What a build hands to Tessera with -DTESSERA_EXTRA_BACKENDS_HEADER=extra_backends.hpp: the declaration of
// the one function Tessera calls, once per tesseraInit, after its own backends. Written for backend API
// version 1; a Tessera whose backend interface moved on does not compile this, which is the point.
#include <memory>
#include <vector>

#include "core/backend.hpp"

static_assert(TESSERA_BACKEND_API_VERSION == 1,
              "this backend list was written for another version of Tessera's backend interface");

namespace tessera::context {

void registerExtraBackends(std::vector<std::shared_ptr<Backend>>& out);

} // namespace tessera::context
