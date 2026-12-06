// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#include "quirks.hpp"

#include <tessera/tessera.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <set>

#include "core/build_config.hpp"
#include "core/env.hpp"
#include "core/log.hpp"
#include "core/trace.hpp"

namespace tessera::context {

const std::vector<QuirkEntry>& quirkTable() {
    static const std::vector<QuirkEntry> table = {
#if TESSERA_WITH_QUIRKS
#define QUIRK(...) {__VA_ARGS__},
#include "quirks.def"
#undef QUIRK
#endif
    };
    return table;
}

std::vector<int> driverVersionOf(const std::string& glVersion) {
    // The number that follows the driver's own name; else the last dotted number group of the string.
    std::size_t start = std::string::npos;
    for (const char* marker : {"NVIDIA ", "Mesa ", "ATI ", "AMD ", "Intel "}) {
        const std::size_t at = glVersion.rfind(marker);
        if (at != std::string::npos) {
            start = at + std::strlen(marker);
            break;
        }
    }
    if (start == std::string::npos) {
        for (std::size_t i = glVersion.size(); i > 0; --i) { // the last "digits.digits" group
            if (std::isdigit(static_cast<unsigned char>(glVersion[i - 1])) &&
                (i == 1 || glVersion[i - 2] == ' ' || glVersion[i - 2] == '(')) {
                start = i - 1;
                if (glVersion.find('.', start) != std::string::npos)
                    break;
            }
        }
    }
    std::vector<int> out;
    if (start == std::string::npos)
        return out;
    int number = -1;
    for (std::size_t i = start; i <= glVersion.size(); ++i) {
        const char c = i < glVersion.size() ? glVersion[i] : '\0';
        if (std::isdigit(static_cast<unsigned char>(c))) {
            number = (number < 0 ? 0 : number * 10) + (c - '0');
        } else {
            if (number >= 0)
                out.push_back(number);
            number = -1;
            if (c != '.')
                break;
        }
    }
    return out;
}

namespace {

const char* currentOs() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

bool contains(const std::string& haystack, const char* needle) {
    return needle[0] == '\0' || haystack.find(needle) != std::string::npos;
}

std::vector<int> parseDotted(const char* text) {
    std::vector<int> v;
    int n = 0;
    bool any = false;
    for (const char* p = text;; ++p) {
        if (*p >= '0' && *p <= '9') {
            n = n * 10 + (*p - '0');
            any = true;
        } else {
            if (any)
                v.push_back(n);
            n = 0;
            any = false;
            if (*p == '\0')
                break;
        }
    }
    return v;
}

int compareVersions(const std::vector<int>& a, const std::vector<int>& b) {
    for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

} // namespace

bool quirkMatches(const QuirkEntry& e, const DriverIdentity& id) {
    if (e.backend[0] != '\0' && id.backend != e.backend)
        return false;
    if (e.os[0] != '\0' && std::strcmp(e.os, currentOs()) != 0)
        return false;
    if (!contains(id.vendor, e.vendor) || !contains(id.renderer, e.renderer))
        return false;
    if (e.driverMin[0] != '\0' || e.driverMax[0] != '\0') {
        const std::vector<int> driver = driverVersionOf(id.version);
        if (driver.empty())
            return false; // a bound that cannot be checked does not match
        if (e.driverMin[0] != '\0' && compareVersions(driver, parseDotted(e.driverMin)) < 0)
            return false;
        if (e.driverMax[0] != '\0' && compareVersions(driver, parseDotted(e.driverMax)) > 0)
            return false;
    }
    return true;
}

void parseQuirkSwitches(const std::string& value, bool& allOff, std::vector<std::string>& disabled,
                        std::vector<std::string>& forced) {
    allOff = false;
    disabled.clear();
    forced.clear();
    std::size_t pos = 0;
    while (pos <= value.size()) {
        std::size_t end = value.find(',', pos);
        if (end == std::string::npos)
            end = value.size();
        std::string token = value.substr(pos, end - pos);
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front())))
            token.erase(token.begin());
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back())))
            token.pop_back();
        if (token == "off")
            allOff = true;
        else if (token.size() > 1 && token[0] == '-')
            disabled.push_back(token.substr(1));
        else if (token.size() > 1 && token[0] == '+')
            forced.push_back(token.substr(1));
        pos = end + 1;
    }
}

bool quirkApplies(const char* id, const DriverIdentity& identity) {
    // Built without the quirk table (TESSERA_WITH_QUIRKS=0) it is empty and nothing ever applies.
    const QuirkEntry* entry = nullptr;
    for (const QuirkEntry& e : quirkTable())
        if (std::strcmp(e.id, id) == 0)
            entry = &e;
    if (!entry)
        return false;

    bool allOff = false;
    std::vector<std::string> disabled, forced;
    std::string env;
    if (readEnv("TESSERA_QUIRKS", env))
        parseQuirkSwitches(env, allOff, disabled, forced);
    const bool isForced = std::find(forced.begin(), forced.end(), id) != forced.end();
    if (!isForced) {
        if (allOff || std::find(disabled.begin(), disabled.end(), id) != disabled.end())
            return false;
        if (!quirkMatches(*entry, identity))
            return false;
    }

    static std::mutex mutex;
    static std::set<std::string> announced;
    bool first;
    {
        std::lock_guard<std::mutex> lock(mutex);
        first = announced.insert(id).second;
    }
    if (first)
        logf(TESSERA_LOG_INFO, "driver quirk '%s' applies%s: %s", id,
             isForced ? " (forced by TESSERA_QUIRKS)" : "", entry->symptom);
    traceAdd(TESSERA_ATTEMPT_QUIRK, TESSERA_SUCCESS, 0, 0, 0, 0, id);
    return true;
}

} // namespace tessera::context
