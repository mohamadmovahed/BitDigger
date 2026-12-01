// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Timestamps.h"

#include "core/BitSource.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace bd {

namespace {
std::uint64_t swapBytes(std::uint64_t v, unsigned bits) {
    std::uint64_t out = 0;
    for (unsigned i = 0; i < bits / 8; ++i) out = (out << 8) | ((v >> (8 * i)) & 0xFF);
    return out;
}
bool littleEndian(TimeFormat f) {
    switch (f) {
    case TimeFormat::Unix32LE: case TimeFormat::Unix64LE: case TimeFormat::UnixMs64LE: case TimeFormat::UnixUs64LE:
    case TimeFormat::Gps32LE: case TimeFormat::FileTime64LE: return true;
    default: return false;
    }
}
/// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
long long daysFromCivil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}
double readTime(const BitSource& src, BitPos pos, TimeFormat f) {
    const unsigned bits = timeFormatBits(f);
    std::uint64_t v = readBits(src, pos, bits);
    if (littleEndian(f)) v = swapBytes(v, bits);
    return toUnixSeconds(f, v);
}
} // namespace

const std::vector<TimeFormat>& allTimeFormats() {
    static const std::vector<TimeFormat> all{TimeFormat::Unix32BE, TimeFormat::Unix32LE, TimeFormat::Unix64BE, TimeFormat::Unix64LE,
                                             TimeFormat::UnixMs64BE, TimeFormat::UnixMs64LE, TimeFormat::UnixUs64BE, TimeFormat::UnixUs64LE,
                                             TimeFormat::Ntp64BE, TimeFormat::Gps32BE, TimeFormat::Gps32LE, TimeFormat::FileTime64LE};
    return all;
}

const char* timeFormatName(TimeFormat f) {
    switch (f) {
    case TimeFormat::Unix32BE: return "Unix seconds, 32-bit big endian";
    case TimeFormat::Unix32LE: return "Unix seconds, 32-bit little endian";
    case TimeFormat::Unix64BE: return "Unix seconds, 64-bit big endian";
    case TimeFormat::Unix64LE: return "Unix seconds, 64-bit little endian";
    case TimeFormat::UnixMs64BE: return "Unix milliseconds, 64-bit big endian";
    case TimeFormat::UnixMs64LE: return "Unix milliseconds, 64-bit little endian";
    case TimeFormat::UnixUs64BE: return "Unix microseconds, 64-bit big endian";
    case TimeFormat::UnixUs64LE: return "Unix microseconds, 64-bit little endian";
    case TimeFormat::Ntp64BE: return "NTP timestamp (seconds since 1900 + fraction), 64-bit";
    case TimeFormat::Gps32BE: return "GPS seconds (since 1980-01-06), 32-bit big endian";
    case TimeFormat::Gps32LE: return "GPS seconds (since 1980-01-06), 32-bit little endian";
    case TimeFormat::FileTime64LE: return "Windows FILETIME (100 ns since 1601), 64-bit little endian";
    }
    return "";
}

unsigned timeFormatBits(TimeFormat f) {
    switch (f) {
    case TimeFormat::Unix32BE: case TimeFormat::Unix32LE: case TimeFormat::Gps32BE: case TimeFormat::Gps32LE: return 32;
    default: return 64;
    }
}

double toUnixSeconds(TimeFormat f, std::uint64_t v) {
    switch (f) {
    case TimeFormat::Unix32BE: case TimeFormat::Unix32LE: case TimeFormat::Unix64BE: case TimeFormat::Unix64LE: return double(v);
    case TimeFormat::UnixMs64BE: case TimeFormat::UnixMs64LE: return double(v) / 1e3;
    case TimeFormat::UnixUs64BE: case TimeFormat::UnixUs64LE: return double(v) / 1e6;
    case TimeFormat::Ntp64BE: return double(v >> 32) - 2208988800.0 + double(v & 0xFFFFFFFFu) / 4294967296.0;
    case TimeFormat::Gps32BE: case TimeFormat::Gps32LE: return double(v) + 315964800.0; // leap seconds ignored (18 s today)
    case TimeFormat::FileTime64LE: return double(v) / 1e7 - 11644473600.0;
    }
    return 0;
}

double unixSecondsOfYear(int year) {
    return double(daysFromCivil(year, 1, 1)) * 86400.0;
}

std::string formatUtc(double t) {
    const long long whole = static_cast<long long>(std::floor(t));
    long long days = whole / 86400, rem = whole % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }
    // civil_from_days
    const long long z = days + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const long long y = static_cast<long long>(yoe) + era * 400 + (m <= 2);
    char buf[64];
    const double frac = t - double(whole);
    if (frac > 1e-6)
        std::snprintf(buf, sizeof buf, "%04lld-%02u-%02u %02lld:%02lld:%06.3f UTC", y, m, d, rem / 3600, rem / 60 % 60, double(rem % 60) + frac);
    else
        std::snprintf(buf, sizeof buf, "%04lld-%02u-%02u %02lld:%02lld:%02lld UTC", y, m, d, rem / 3600, rem / 60 % 60, rem % 60);
    return buf;
}

std::vector<TimestampColumn> findTimestampColumns(const BitSource& src, const RowGeometry& g, std::uint64_t firstRow, std::uint64_t maxRows,
                                                  int fromYear, int toYear, JobControl& control) {
    std::vector<TimestampColumn> out;
    const double lo = unixSecondsOfYear(fromYear), hi = unixSecondsOfYear(toYear + 1);
    const std::uint64_t rows = g.rowCount() > firstRow ? std::min(maxRows, g.rowCount() - firstRow) : 0;
    if (rows < 4) return out;
    control.setTotal(g.rowBits / 8);
    for (std::uint64_t off = 0; off + 32 <= g.rowBits; off += 8) {
        control.advance(1);
        if (control.cancelled()) break;
        for (TimeFormat f : allTimeFormats()) {
            const unsigned bits = timeFormatBits(f);
            if (off + bits > g.rowBits) continue;
            std::uint64_t inRange = 0, pairs = 0, up = 0, used = 0;
            double prev = 0, first = 0, last = 0;
            std::vector<double> steps;
            bool have = false;
            bool changes = false;
            for (std::uint64_t r = firstRow; r < firstRow + rows; ++r) {
                if (g.bitsInRow(r) < off + bits) continue;
                ++used;
                const double t = readTime(src, g.rowStart(r) + off, f);
                if (t < lo || t >= hi) continue;
                ++inRange;
                if (have) {
                    ++pairs;
                    if (t >= prev) ++up;
                    if (t != prev) changes = true;
                    if (steps.size() < 4096) steps.push_back(t - prev);
                } else {
                    first = t;
                }
                prev = t;
                last = t;
                have = true;
            }
            if (used < 4 || double(inRange) < 0.9 * double(used) || !pairs || double(up) < 0.9 * double(pairs) || !changes) continue;
            TimestampColumn c;
            c.offset = off;
            c.format = f;
            c.rows = used;
            c.inRange = double(inRange) / double(used);
            c.nondecreasing = double(up) / double(pairs);
            c.first = first;
            c.last = last;
            std::nth_element(steps.begin(), steps.begin() + static_cast<std::ptrdiff_t>(steps.size() / 2), steps.end());
            c.typicalStep = steps[steps.size() / 2];
            out.push_back(c);
        }
    }
    // Overlapping readings: a field read one byte off still rises, but its step is 256 times larger (or the dates
    // break); the same bits in another format (GPS for Unix) rise the same way. Keep the smallest step, the
    // first format on ties, and note the same-bits alternatives.
    // A median step of 0 (mostly the same value) is the weakest evidence: such readings come last.
    auto stepKey = [](const TimestampColumn& c) { return c.typicalStep > 0 ? c.typicalStep : 1e300; };
    std::stable_sort(out.begin(), out.end(), [&](const TimestampColumn& a, const TimestampColumn& b) {
        if (stepKey(a) != stepKey(b)) return stepKey(a) < stepKey(b);
        return timeFormatBits(a.format) > timeFormatBits(b.format);
    });
    std::vector<TimestampColumn> kept;
    for (const TimestampColumn& c : out) {
        const std::uint64_t a0 = c.offset, a1 = c.offset + timeFormatBits(c.format);
        bool overlaps = false;
        for (TimestampColumn& k : kept) {
            const std::uint64_t b0 = k.offset, b1 = k.offset + timeFormatBits(k.format);
            if (a0 < b1 && b0 < a1) {
                overlaps = true;
                if (a0 == b0 && a1 == b1 && c.typicalStep == k.typicalStep) k.alsoAs.push_back(c.format);
                break;
            }
        }
        if (!overlaps) kept.push_back(c);
    }
    std::sort(kept.begin(), kept.end(), [](const TimestampColumn& a, const TimestampColumn& b) { return a.offset < b.offset; });
    return kept;
}

std::vector<TimestampRun> findTimestampRuns(const BitSource& src, BitPos begin, BitPos end, int fromYear, int toYear, unsigned minChain,
                                            JobControl& control) {
    std::vector<TimestampRun> out;
    end = std::min(end, src.bitSize());
    if (end <= begin + 64) return out;
    const double lo = unixSecondsOfYear(fromYear), hi = unixSecondsOfYear(toYear + 1);
    const std::uint64_t bytes = (end - begin) / 8;
    control.setTotal(allTimeFormats().size());
    for (TimeFormat f : allTimeFormats()) {
        control.advance(1);
        if (control.cancelled()) break;
        const unsigned bits = timeFormatBits(f);
        struct Cand {
            std::uint64_t pos;
            double t;
        };
        std::vector<Cand> cand;
        for (std::uint64_t i = 0; i + bits / 8 <= bytes; ++i) {
            const double t = readTime(src, begin + 8 * i, f);
            if (t >= lo && t < hi) cand.push_back({i, t});
        }
        std::vector<char> used(cand.size(), 0);
        for (std::size_t a = 0; a < cand.size(); ++a) {
            if (used[a]) continue;
            std::vector<std::size_t> chain{a};
            std::size_t cur = a;
            for (;;) {
                std::size_t next = cand.size();
                for (std::size_t b = cur + 1; b < cand.size() && cand[b].pos <= cand[cur].pos + 1024; ++b) {
                    if (cand[b].pos < cand[cur].pos + bits / 8) continue; // overlapping
                    if (cand[b].t >= cand[cur].t && cand[b].t <= cand[cur].t + 86400) {
                        next = b;
                        break;
                    }
                }
                if (next == cand.size()) break;
                chain.push_back(next);
                cur = next;
            }
            if (chain.size() < minChain) continue;
            // Constant "timestamps" (repeated bytes) are not interesting.
            if (cand[chain.front()].t == cand[chain.back()].t) continue;
            for (std::size_t k : chain) used[k] = 1;
            TimestampRun run;
            run.pos = begin + 8 * cand[chain.front()].pos;
            run.format = f;
            run.count = chain.size();
            run.first = cand[chain.front()].t;
            run.last = cand[chain.back()].t;
            std::map<std::uint64_t, std::uint64_t> gaps;
            for (std::size_t k = 1; k < chain.size(); ++k) ++gaps[cand[chain[k]].pos - cand[chain[k - 1]].pos];
            run.typicalGapBytes = std::max_element(gaps.begin(), gaps.end(), [](auto& x, auto& y) { return x.second < y.second; })->first;
            out.push_back(run);
        }
    }
    // A chain read a byte off overlaps the true one and rises 256 times faster: of overlapping chains keep the one
    // covering the shortest time.
    std::stable_sort(out.begin(), out.end(), [](const TimestampRun& a, const TimestampRun& b) {
        return (a.last - a.first) / double(a.count) < (b.last - b.first) / double(b.count);
    });
    std::vector<TimestampRun> kept;
    for (const TimestampRun& r : out) {
        const bool overlaps = std::any_of(kept.begin(), kept.end(), [&](const TimestampRun& k) {
            const BitPos width = timeFormatBits(k.format), mine = timeFormatBits(r.format);
            return r.pos < k.pos + width && k.pos < r.pos + mine;
        });
        if (!overlaps) kept.push_back(r);
    }
    std::stable_sort(kept.begin(), kept.end(), [](const TimestampRun& a, const TimestampRun& b) { return a.count > b.count; });
    return kept;
}

} // namespace bd
