// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <memory>

#include "core/backend.hpp"

namespace tessera::context::win32 {

/* Windows backend: WGL with the ARB_create_context / ARB_pixel_format family. */
std::shared_ptr<Backend> makeWglBackend();

} // namespace tessera::context::win32
