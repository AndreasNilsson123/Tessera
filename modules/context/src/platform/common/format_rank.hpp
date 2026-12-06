// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
#pragma once

#include <tessera/tessera.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/boundary.hpp"

namespace tessera::context {

/*
 * Choosing the framebuffer format (ROADMAP 12.1, ADR 0019). Every backend lists the formats its driver offers
 * as FormatCandidates; ONE function here ranks them, so the driver's own ordering never decides and the same
 * request on the same driver always gives the same format. Pure logic, no driver: tested with shuffled and
 * adversarial candidate lists.
 *
 * A candidate meets a request when it has no less of everything that was asked for. What a best-effort
 * request may give up is a set of categories (TESSERA_RELAXED_*) in an order of expendability; the ranking
 * prefers the candidate that keeps the most expendable-LAST parts, then the one with the fewest caveats, then
 * the smallest excess, then the exact sample count over a larger one, then the lowest native id.
 */

/* One format the driver offers. `id` is the backend's native number and is unique within a list. */
struct FormatCandidate {
    int64_t id = 0;
    int red = 0, green = 0, blue = 0, alpha = 0, depth = 0, stencil = 0, samples = 0;
    bool srgb = false;
    bool floatColor = false;
    bool doubleBuffer = false;
    bool stereo = false;
    uint32_t caveats = 0;     // TESSERA_CAVEAT_*
    bool nativeVisual = true; // GLX: the config has an X visual, so a window can be made for it
};

/* The part of a request that shapes the format. */
struct FormatWish {
    int red = 0, green = 0, blue = 0, alpha = 0, depth = 0, stencil = 0, samples = 0;
    bool srgb = false;
    bool floatColor = false;
    bool doubleBuffer = false;
    bool stereo = false;
    bool strict = true;
    /* Categories that may be given up (best effort), most expendable first. Strict: empty. */
    std::vector<uint32_t> giveUp;
};

namespace rank_detail {
constexpr uint32_t kCategories[] = {TESSERA_RELAXED_SAMPLES, TESSERA_RELAXED_SRGB,  TESSERA_RELAXED_DEPTH,
                                    TESSERA_RELAXED_STENCIL, TESSERA_RELAXED_ALPHA, TESSERA_RELAXED_COLOR};
constexpr uint32_t kDefaultOrder[] = {TESSERA_RELAXED_SAMPLES, TESSERA_RELAXED_SRGB, TESSERA_RELAXED_DEPTH,
                                      TESSERA_RELAXED_STENCIL};
constexpr uint32_t kFormatMask = 0x3F;

inline int shortfall(uint32_t category, const FormatWish& w, const FormatCandidate& c) {
    auto less = [](int want, int have) { return want > have ? want - have : 0; };
    switch (category) {
    case TESSERA_RELAXED_SAMPLES:
        return less(w.samples, c.samples);
    case TESSERA_RELAXED_SRGB:
        return w.srgb && !c.srgb ? 1 : 0;
    case TESSERA_RELAXED_DEPTH:
        return less(w.depth, c.depth);
    case TESSERA_RELAXED_STENCIL:
        return less(w.stencil, c.stencil);
    case TESSERA_RELAXED_ALPHA:
        return less(w.alpha, c.alpha);
    case TESSERA_RELAXED_COLOR:
        return less(w.red, c.red) + less(w.green, c.green) + less(w.blue, c.blue);
    default:
        return 0;
    }
}

/* What the candidate lacks of the wish, as TESSERA_RELAXED_* bits. */
inline uint32_t missingOf(const FormatWish& w, const FormatCandidate& c) {
    uint32_t m = 0;
    for (uint32_t cat : kCategories)
        if (shortfall(cat, w, c) > 0)
            m |= cat;
    return m;
}

/* Never relaxable: the pixel type, stereo and (where the surface can have one) double buffering. */
inline bool passesHardRequirements(const FormatWish& w, const FormatCandidate& c) {
    if (w.floatColor != c.floatColor)
        return false;
    if (w.stereo && !c.stereo)
        return false;
    if (w.doubleBuffer && !c.doubleBuffer)
        return false;
    return true;
}

inline int caveatClass(uint32_t caveats) {
    if (caveats & TESSERA_CAVEAT_SOFTWARE)
        return 2;
    return (caveats & (TESSERA_CAVEAT_SLOW | TESSERA_CAVEAT_NON_CONFORMANT)) ? 1 : 0;
}

inline int positive(int v) {
    return v > 0 ? v : 0;
}

using Key = std::array<int64_t, 13>;

/* Smaller is better; compared lexicographically. */
inline Key keyOf(const FormatWish& w, const FormatCandidate& c, const std::vector<uint32_t>& preciousFirst) {
    Key k{};
    // 0..5: how much of each part is missing, the part given up LAST first. Parts that cannot be given up are
    // never missing in a candidate that survived the filter, so they only pad. There are six parts: never
    // write past the six slots whatever the caller passed.
    std::size_t n = 0;
    for (uint32_t cat : preciousFirst) {
        if (n >= 6)
            break;
        k[n++] = shortfall(cat, w, c);
    }
    k[6] = caveatClass(c.caveats);
    k[7] = positive(c.red - w.red) + positive(c.green - w.green) + positive(c.blue - w.blue) +
           positive(c.depth - w.depth) + positive(c.stencil - w.stencil);
    k[8] = positive(c.samples - w.samples);
    // a window is double-buffered unless the driver has nothing else (and when asked, always)
    k[9] = c.doubleBuffer ? 0 : 1;
    // unasked alpha: take it if offered
    k[10] = w.alpha == 0 ? (c.alpha > 0 ? 0 : 1) : positive(c.alpha - w.alpha);
    k[11] = c.nativeVisual ? 0 : 1;
    k[12] = c.id;
    return k;
}
} // namespace rank_detail

/* The wish of a request. `samples`/`srgb`/`doubleBuffer` are what survived the extension gating of the
 * backend (a missing extension drops them in best effort; the result then reports them as relaxed). */
inline FormatWish makeWish(const TesseraContextConfig& c, int samples, bool srgb, bool doubleBuffer) {
    FormatWish w;
    w.floatColor = (c.flags & TESSERA_FLAG_FLOAT_COLOR) != 0;
    w.red = c.redBits;
    w.green = c.greenBits;
    w.blue = c.blueBits;
    if (w.red == 0 && w.green == 0 && w.blue == 0)
        w.red = w.green = w.blue = w.floatColor ? 16 : 8; // "don't care" still means a usable colour buffer
    w.alpha = c.alphaBits;
    w.depth = c.depthBits;
    w.stencil = c.stencilBits;
    w.samples = samples;
    w.srgb = srgb;
    w.doubleBuffer = doubleBuffer;
    w.stereo = (c.flags & TESSERA_FLAG_STEREO) != 0;
    w.strict = c.fallback == TESSERA_FALLBACK_STRICT;
    if (!w.strict) {
        // What the caller listed comes first (most expendable first), then the default order for the rest.
        for (uint32_t v : c.relaxFirst)
            if (v != 0 && (v & (v - 1)) == 0 && (v & rank_detail::kFormatMask) &&
                std::find(w.giveUp.begin(), w.giveUp.end(), v) == w.giveUp.end())
                w.giveUp.push_back(v);
        for (uint32_t v : rank_detail::kDefaultOrder)
            if (std::find(w.giveUp.begin(), w.giveUp.end(), v) == w.giveUp.end())
                w.giveUp.push_back(v);
    }
    return w;
}

struct RankedFormat {
    FormatCandidate format;
    uint32_t missing = 0; // TESSERA_RELAXED_* bits: what this candidate gives up against the wish
};

/*
 * The candidates that can serve the wish, best first. Strict: only those that meet it completely. Best
 * effort: also those that lack only parts the wish may give up. Independent of the order of `in`.
 */
inline std::vector<RankedFormat> rankFormats(const FormatWish& w, const std::vector<FormatCandidate>& in) {
    using namespace rank_detail;
    // Categories from the one given up last to the one given up first, then every other category (never
    // missing in what survives the filter below, so only padding).
    std::vector<uint32_t> preciousFirst(w.giveUp.rbegin(), w.giveUp.rend());
    for (uint32_t cat : kCategories)
        if (std::find(preciousFirst.begin(), preciousFirst.end(), cat) == preciousFirst.end())
            preciousFirst.insert(preciousFirst.begin(), cat);
    uint32_t allowed = 0;
    for (uint32_t cat : w.giveUp)
        allowed |= cat;

    struct Entry {
        Key key;
        RankedFormat ranked;
    };
    std::vector<Entry> entries;
    for (const FormatCandidate& c : in) {
        if (!passesHardRequirements(w, c))
            continue;
        const uint32_t missing = missingOf(w, c);
        if (missing & ~allowed)
            continue;
        entries.push_back({keyOf(w, c, preciousFirst), {c, missing}});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    std::vector<RankedFormat> out;
    out.reserve(entries.size());
    for (Entry& e : entries)
        out.push_back(std::move(e.ranked));
    return out;
}

/* A ranked format as tesseraEnumerateConfigs lists it (`index` and `backend` are the core's). */
inline TesseraConfigInfo toConfigInfo(const RankedFormat& rf) {
    const FormatCandidate& f = rf.format;
    TesseraConfigInfo info = tesseraDefaultConfigInfo();
    info.nativeId = static_cast<uint64_t>(f.id);
    info.redBits = f.red;
    info.greenBits = f.green;
    info.blueBits = f.blue;
    info.alphaBits = f.alpha;
    info.depthBits = f.depth;
    info.stencilBits = f.stencil;
    info.samples = f.samples;
    info.flags = (f.srgb ? TESSERA_FLAG_SRGB : 0u) | (f.floatColor ? TESSERA_FLAG_FLOAT_COLOR : 0u) |
                 (f.doubleBuffer ? TESSERA_FLAG_DOUBLE_BUFFER : 0u) | (f.stereo ? TESSERA_FLAG_STEREO : 0u);
    info.caveats = f.caveats;
    info.accelerated = (f.caveats & TESSERA_CAVEAT_SOFTWARE) ? TESSERA_ACCEL_SOFTWARE : TESSERA_ACCEL_UNKNOWN;
    info.relaxed = rf.missing;
    return info;
}

/* The position TesseraContextConfig::configIndex names among `count` ranked formats (0 = the best). */
inline TesseraResult configAt(uint32_t configIndex, std::size_t count, std::size_t& at) {
    at = configIndex != 0 ? configIndex - 1 : 0;
    if (at >= count)
        return fail(TESSERA_ERROR_NO_MATCHING_CONFIG,
                    "configIndex is beyond the formats that serve the request");
    return TESSERA_SUCCESS;
}

/*
 * Why a list has no format for the wish, for the attempt trace and the error message: which requirement no
 * candidate has, and the best that is on offer.
 */
inline std::string explainNoFormat(const FormatWish& w, const std::vector<FormatCandidate>& in) {
    using namespace rank_detail;
    if (in.empty())
        return "the driver offers no framebuffer formats for this kind of drawable";
    std::vector<FormatCandidate> usable;
    for (const FormatCandidate& c : in)
        if (passesHardRequirements(w, c))
            usable.push_back(c);
    if (usable.empty()) {
        if (w.floatColor)
            return "the driver offers no floating-point colour formats";
        if (w.stereo)
            return "the driver offers no stereo formats";
        if (w.doubleBuffer)
            return "the driver offers no double-buffered formats";
        return "the driver offers no usable formats";
    }
    // The part of the wish that fails everywhere, with the most any format has of it.
    auto most = [&](int FormatCandidate::*field) {
        int m = 0;
        for (const FormatCandidate& c : usable)
            m = std::max(m, c.*field);
        return m;
    };
    std::string s;
    auto add = [&s](const std::string& t) {
        if (!s.empty())
            s += "; ";
        s += t;
    };
    uint32_t everywhere = kFormatMask;
    for (const FormatCandidate& c : usable)
        everywhere &= missingOf(w, c);
    if (everywhere & TESSERA_RELAXED_SAMPLES)
        add("no format has " + std::to_string(w.samples) + " samples (the most is " +
            std::to_string(most(&FormatCandidate::samples)) + ")");
    if (everywhere & TESSERA_RELAXED_SRGB)
        add("no format is sRGB-capable");
    if (everywhere & TESSERA_RELAXED_DEPTH)
        add("no format has " + std::to_string(w.depth) + " depth bits (the most is " +
            std::to_string(most(&FormatCandidate::depth)) + ")");
    if (everywhere & TESSERA_RELAXED_STENCIL)
        add("no format has " + std::to_string(w.stencil) + " stencil bits (the most is " +
            std::to_string(most(&FormatCandidate::stencil)) + ")");
    if (everywhere & TESSERA_RELAXED_ALPHA)
        add("no format has " + std::to_string(w.alpha) + " alpha bits (the most is " +
            std::to_string(most(&FormatCandidate::alpha)) + ")");
    if (everywhere & TESSERA_RELAXED_COLOR)
        add("no format has the requested colour bits");
    if (s.empty())
        s = "no single format has all of: the requested colour, alpha, depth, stencil, samples and sRGB "
            "together";
    return s;
}

/*
 * What a context lacks of its request, from the request and what the driver reports (TesseraContextInfo::
 * relaxed). Computed in one place from the facts, so it also reports a driver that grants less than the
 * format it advertised, and never depends on which backend or which code path made the context.
 */
inline uint32_t relaxedFrom(const TesseraContextConfig& c, const TesseraContextInfo& i) {
    uint32_t r = 0;
    if (i.samples < c.samples)
        r |= TESSERA_RELAXED_SAMPLES;
    if ((c.flags & TESSERA_FLAG_SRGB) && !(i.flags & TESSERA_FLAG_SRGB))
        r |= TESSERA_RELAXED_SRGB;
    if (i.depthBits < c.depthBits)
        r |= TESSERA_RELAXED_DEPTH;
    if (i.stencilBits < c.stencilBits)
        r |= TESSERA_RELAXED_STENCIL;
    if (i.alphaBits < c.alphaBits)
        r |= TESSERA_RELAXED_ALPHA;
    if (i.redBits < c.redBits || i.greenBits < c.greenBits || i.blueBits < c.blueBits)
        r |= TESSERA_RELAXED_COLOR;
    if (c.versionMajor != 0 && (i.versionMajor < c.versionMajor ||
                                (i.versionMajor == c.versionMajor && i.versionMinor < c.versionMinor)))
        r |= TESSERA_RELAXED_VERSION;
    constexpr uint32_t kReportedFlags = TESSERA_FLAG_DEBUG | TESSERA_FLAG_FORWARD_COMPATIBLE |
                                        TESSERA_FLAG_ROBUST_ACCESS | TESSERA_FLAG_RESET_NOTIFICATION |
                                        TESSERA_FLAG_NO_ERROR | TESSERA_FLAG_DOUBLE_BUFFER |
                                        TESSERA_FLAG_STEREO | TESSERA_FLAG_RELEASE_FLUSH;
    if ((c.flags & ~i.flags & kReportedFlags) != 0 ||
        (c.priority != TESSERA_PRIORITY_DEFAULT && i.priority != c.priority))
        r |= TESSERA_RELAXED_FLAGS;
    return r;
}

} // namespace tessera::context
