// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "env.hpp"

#include <cstdlib>

namespace tessera::context {

bool readEnv(const char* name, std::string& out) {
    out.clear();
#if defined(TESSERA_NO_ENV)
    (void)name;
    return false;
#elif defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
        return false;
    out.assign(value);
    std::free(value);
    return !out.empty();
#else
    const char* value = std::getenv(name);
    if (!value)
        return false;
    out.assign(value);
    return !out.empty();
#endif
}

bool envIsSet(const char* name) {
#if defined(TESSERA_NO_ENV)
    (void)name;
    return false;
#elif defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    const bool set = _dupenv_s(&value, &length, name) == 0 && value != nullptr;
    std::free(value);
    return set;
#else
    return std::getenv(name) != nullptr;
#endif
}

} // namespace tessera::context
