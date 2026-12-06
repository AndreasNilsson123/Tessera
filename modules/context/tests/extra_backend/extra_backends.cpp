// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "extra_backends.hpp"

#include "null_backend.hpp"

namespace tessera::context {

void registerExtraBackends(std::vector<std::shared_ptr<Backend>>& out) {
    out.push_back(tessera_null::makeNullBackend());
}

} // namespace tessera::context
