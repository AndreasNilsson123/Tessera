// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include <algorithm>
#include <string>

#include "core/build_config.hpp"
#include "core/env.hpp"
#include "core/log.hpp"
#include "core/runtime.hpp"

#if TESSERA_WITH_CGL
#include "cgl/cgl_backend.hpp"
#endif
#if TESSERA_WITH_EGL
#include "egl/egl_backend.hpp"
#endif
#if TESSERA_WITH_GLX
#include "x11/glx_backend.hpp"
#endif
#if TESSERA_WITH_WGL
#include "win32/wgl_backend.hpp"
#endif
#if defined(TESSERA_EXTRA_BACKENDS_HEADER)
#include TESSERA_EXTRA_BACKENDS_HEADER // declares tessera::context::registerExtraBackends (docs/porting.md)
#endif

namespace tessera::context {
namespace {

/*
 * TESSERA_BACKEND=<name>[,<name>...] restricts and orders the backends (names: wgl, glx, egl, cgl, software).
 * A build can carry the same list as TESSERA_DEFAULT_BACKENDS, used when the variable is not set (or
 * ignored). Without it the platform default order applies and the first backend able to serve a request wins;
 * one that cannot serve it at all reports UNSUPPORTED and the next is tried. `software` (the CPU renderer,
 * ADR 0015) is known by name only: it is never part of the default order, so asking for "wgl,software" means
 * "the GPU, else the CPU".
 */
void applyBackendSelection(std::vector<std::shared_ptr<Backend>>& backends,
                           const std::vector<std::shared_ptr<Backend>>& byNameOnly) {
    // The environment first (unless this build ignores it); else the list this build was compiled with, if
    // any.
    std::string list;
    const char* source = "TESSERA_BACKEND";
    if (!readEnv("TESSERA_BACKEND", list)) {
        if (!isSet(TESSERA_DEFAULT_BACKENDS))
            return;
        list = TESSERA_DEFAULT_BACKENDS;
        source = "TESSERA_DEFAULT_BACKENDS";
    }

    std::vector<std::shared_ptr<Backend>> selected;
    for (std::size_t start = 0; start <= list.size();) {
        std::size_t end = list.find(',', start);
        if (end == std::string::npos)
            end = list.size();
        const std::string name = list.substr(start, end - start);
        start = end + 1;
        if (name.empty())
            continue;
        auto matches = [&](const std::shared_ptr<Backend>& b) { return name == b->name(); };
        auto it = std::find_if(backends.begin(), backends.end(), matches);
        std::shared_ptr<Backend> found = it != backends.end() ? *it : nullptr;
        if (!found) {
            auto extra = std::find_if(byNameOnly.begin(), byNameOnly.end(), matches);
            if (extra != byNameOnly.end())
                found = *extra;
        }
        if (!found)
            logf(TESSERA_LOG_WARN, "%s: no backend named '%s' in this build", source, name.c_str());
        else if (std::find(selected.begin(), selected.end(), found) == selected.end())
            selected.push_back(found);
    }
    backends = std::move(selected);
}

} // namespace

// Which backends exist is decided when Tessera is compiled (core/build_config.hpp); this registers exactly
// those.
void registerBuiltinBackends(std::vector<std::shared_ptr<Backend>>& out, std::shared_ptr<Backend>* software) {
    std::vector<std::shared_ptr<Backend>> byNameOnly;
#if TESSERA_WITH_WGL
    out.push_back(win32::makeWglBackend());
#endif
#if TESSERA_WITH_GLX
    out.push_back(x11::makeGlxBackend());
#endif
#if TESSERA_WITH_EGL
#if defined(_WIN32)
    // EGL on Windows exists only through a libEGL the user names (TESSERA_EGL_LIBRARY, i.e. ANGLE): never in
    // the default order.
    byNameOnly.push_back(egl::makeEglBackend());
#else
    out.push_back(egl::makeEglBackend());
#endif
#endif
#if TESSERA_WITH_SOFTWARE
    byNameOnly.push_back(egl::makeSoftwareBackend());
#endif
#if TESSERA_WITH_CGL
    out.push_back(cgl::makeCglBackend());
#endif
    if (software) { // the CPU backend is also the last resort of
                    // tesseraRecreateContextWithPolicy(ALLOW_SOFTWARE)
        for (const auto& b : byNameOnly)
            if (std::string(b->name()) == "software")
                *software = b;
    }
#if defined(TESSERA_EXTRA_BACKENDS_HEADER)
    // Backends of the embedder's own, after the built-in ones (a port to a platform Tessera does not ship has
    // no others).
    registerExtraBackends(out);
#endif
    applyBackendSelection(out, byNameOnly);
}

} // namespace tessera::context
