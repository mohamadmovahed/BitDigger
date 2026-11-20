// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Search.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bd {

namespace {

std::uint64_t swapBytes(std::uint64_t v, unsigned bytes) {
    std::uint64_t r = 0;
    for (unsigned i = 0; i < bytes; ++i) r = (r << 8) | ((v >> (8 * i)) & 0xFF);
    return r;
}

double decode(const BitSource& src, BitPos pos, bool dbl, bool little) {
    const unsigned w = dbl ? 64 : 32;
    std::uint64_t v = readBits(src, pos, w);
    if (little) v = swapBytes(v, w / 8);
    if (dbl) {
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }
    const auto u = static_cast<std::uint32_t>(v);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

struct Variant {
    bool dbl;
    bool little;
    unsigned bits() const { return dbl ? 64 : 32; }
};

} // namespace

JobResult findFloats(const BitSource& src, const FloatSearchOptions& o, ResultStore& store, JobControl& control) {
    const BitPos end = std::min(o.range.end, src.bitSize());
    const BitPos begin = std::min(o.range.begin, end);
    std::vector<Variant> variants;
    for (bool dbl : {false, true}) {
        if ((dbl && !o.float64) || (!dbl && !o.float32)) continue;
        for (bool little : {false, true}) {
            if ((little && o.littleEndian) || (!little && o.bigEndian)) variants.push_back({dbl, little});
        }
    }
    JobResult result;
    if (variants.empty() || end - begin < 32) {
        return result;
    }
    // Start positions: every bit, every byte (absolute), or every value size from the range start.
    const BitPos base = o.start == FloatSearchOptions::Start::Byte ? (begin + 7) / 8 * 8 : begin;
    const unsigned step = o.start == FloatSearchOptions::Start::AnyBit ? 1 : o.start == FloatSearchOptions::Start::Byte ? 8 : 32;
    auto valid = [&](BitPos pos, const Variant& v) {
        if (pos + v.bits() > end) return false;
        const double x = decode(src, pos, v.dbl, v.little);
        if (!std::isfinite(x)) return false;
        if (x == 0) return o.allowZero && x >= o.minValue && x <= o.maxValue;
        if (std::fpclassify(x) == FP_SUBNORMAL) return false;
        if (v.dbl ? false : std::fpclassify(static_cast<float>(x)) == FP_SUBNORMAL) return false;
        return std::abs(x) >= o.minAbs && x >= o.minValue && x <= o.maxValue;
    };
    const unsigned minCount = std::max(1u, o.minCount);
    const ChunkWork work = [&](std::uint64_t first, std::uint64_t last, std::vector<Hit>& out) {
        // first / last are indexes of start positions: pos = base + index * step.
        BitPos coveredUntil = 0; // end of the last result (shadows of a run read with another size or byte order)
        for (std::uint64_t i = first; i < last; ++i) {
            const BitPos pos = base + i * step;
            if (!o.allowOverlap && pos < coveredUntil) continue;
            for (std::size_t k = 0; k < variants.size(); ++k) {
                const Variant& v = variants[k];
                const unsigned w = v.bits();
                if (o.start == FloatSearchOptions::Start::ValueSize && (pos - base) % w != 0) continue;
                if (!valid(pos, v)) continue;
                // Report each run once, at its first number.
                if (pos >= base + w && pos - w >= begin && valid(pos - w, v)) continue;
                std::uint64_t count = 0;
                BitPos q = pos;
                while (count < 65535 && valid(q, v)) {
                    ++count;
                    q += w;
                }
                if (count >= minCount) {
                    const std::uint64_t bits = std::min<std::uint64_t>(count * w, 0xFFFFFFFFu);
                    out.push_back({pos, static_cast<std::uint32_t>(bits), static_cast<std::uint16_t>(count), HitFloat,
                                   static_cast<std::uint8_t>((v.dbl ? HitDouble : 0) | (v.little ? HitLittleEndian : 0))});
                    coveredUntil = std::max(coveredUntil, pos + count * w);
                    if (!o.allowOverlap) break; // other variants at this position would overlap too
                }
            }
        }
    };
    const std::uint64_t positions = end > base ? (end - base + step - 1) / step : 0;
    const std::uint64_t chunk = std::max<std::uint64_t>(1, o.chunkBits / step);
    return runChunked(0, positions, chunk, work, store, o.maxHits, control);
}

double floatHitValue(const BitSource& src, const Hit& hit, std::uint64_t index) {
    const bool dbl = hit.flags & HitDouble;
    return decode(src, hit.pos + index * (dbl ? 64 : 32), dbl, hit.flags & HitLittleEndian);
}

std::string floatHitText(const BitSource& src, const Hit& hit, std::size_t maxValues) {
    std::string s;
    const std::uint64_t n = std::min<std::uint64_t>(hit.count, maxValues);
    for (std::uint64_t i = 0; i < n; ++i) {
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.*g", (hit.flags & HitDouble) ? 12 : 7, floatHitValue(src, hit, i));
        if (!s.empty()) s += ", ";
        s += buf;
    }
    if (hit.count > n) s += ", ...";
    return s;
}

} // namespace bd
