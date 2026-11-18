// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ColumnStats.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bd {

ColumnStats computeColumnStats(const BitSource& src, const RowGeometry& g, std::uint64_t firstRow,
                               std::uint64_t maxRows, JobControl& control) {
    ColumnStats s;
    s.rowBits = g.rowBits;
    s.shift = g.shift;
    const std::uint64_t total = g.rowCount();
    std::uint64_t last = std::min(total, firstRow + maxRows);
    while (last > firstRow && g.bitsInRow(last - 1) < g.rowBits) { // complete rows only
        --last;
    }
    s.rows = last > firstRow ? last - firstRow : 0;
    const std::uint64_t width = g.rowBits;
    std::vector<std::uint64_t> ones(width, 0), changes(width, 0);
    std::vector<std::uint64_t> prev((width + 63) / 64, 0), cur(prev.size(), 0);
    control.setTotal(s.rows);
    for (std::uint64_t r = 0; r < s.rows; ++r) {
        if ((r & 1023) == 1023) {
            control.advance(1024);
            if (control.cancelled()) {
                s.rows = r;
                break;
            }
        }
        const BitPos start = g.rowStart(firstRow + r);
        for (std::uint64_t w = 0; w < cur.size(); ++w) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, width - w * 64));
            const std::uint64_t v = readBits(src, start + w * 64, n) << (64 - n); // MSB = first column
            cur[w] = v;
            const std::uint64_t diff = r > 0 ? v ^ prev[w] : 0;
            std::uint64_t bitsOne = v, bitsDiff = diff;
            while (bitsOne) {
                const int k = std::countl_zero(bitsOne);
                ++ones[w * 64 + static_cast<unsigned>(k)];
                bitsOne &= ~(std::uint64_t{1} << (63 - k));
            }
            while (bitsDiff) {
                const int k = std::countl_zero(bitsDiff);
                ++changes[w * 64 + static_cast<unsigned>(k)];
                bitsDiff &= ~(std::uint64_t{1} << (63 - k));
            }
        }
        std::swap(prev, cur);
    }
    s.ones.resize(width);
    s.changes.resize(width);
    for (std::uint64_t c = 0; c < width; ++c) {
        s.ones[c] = s.rows ? float(double(ones[c]) / double(s.rows)) : 0.f;
        s.changes[c] = s.rows > 1 ? float(double(changes[c]) / double(s.rows - 1)) : 0.f;
    }
    return s;
}

namespace {
/// Marks counters: a column that changes in (almost) every row is a counter's LSB if the change rate halves
/// for at least two further bits in one direction.
void markCounters(const ColumnStats& s, std::vector<ColumnKind>& kinds, std::vector<std::uint8_t>& lsbFirst) {
    const auto width = static_cast<std::int64_t>(s.changes.size());
    const double pairs = s.rows > 1 ? double(s.rows - 1) : 1.0;
    auto run = [&](std::int64_t lsb, int dir) {
        std::int64_t c = lsb;
        std::int64_t n = 1;
        while (c + dir >= 0 && c + dir < width) {
            const double hi = s.changes[static_cast<std::size_t>(c)];
            const double next = s.changes[static_cast<std::size_t>(c + dir)];
            const double count = next * pairs; // number of changes seen
            // A counter's high bits change rarely, so their rates are noisy: be more tolerant there.
            const double tol = count < 16 ? 0.3 : 0.15;
            if (count < 0.5 || next < (0.5 - tol) * hi || next > (0.5 + tol) * hi) {
                break;
            }
            c += dir;
            ++n;
        }
        return n;
    };
    for (std::int64_t c = 0; c < width; ++c) {
        if (s.changes[static_cast<std::size_t>(c)] < 0.9) {
            continue;
        }
        const std::int64_t left = run(c, -1), right = run(c, +1);
        const std::int64_t n = std::max(left, right);
        if (n < 3) {
            continue;
        }
        const int dir = left >= right ? -1 : 1;
        for (std::int64_t k = 0; k < n; ++k) {
            kinds[static_cast<std::size_t>(c + dir * k)] = ColumnKind::Counter;
            lsbFirst[static_cast<std::size_t>(c + dir * k)] = dir > 0;
        }
    }
}
} // namespace

namespace {
std::vector<ColumnKind> classify(const ColumnStats& s, std::vector<std::uint8_t>& lsb) {
    std::vector<ColumnKind> kinds(s.ones.size(), ColumnKind::Varying);
    for (std::size_t c = 0; c < s.ones.size(); ++c) {
        const double p = s.ones[c], t = s.changes[c];
        if (p <= 0.01 || p >= 0.99) {
            kinds[c] = ColumnKind::Constant;
        } else if (std::abs(p - 0.5) < 0.1 && std::abs(t - 0.5) < 0.1) {
            kinds[c] = ColumnKind::Random;
        }
    }
    lsb.assign(s.ones.size(), 0);
    markCounters(s, kinds, lsb);
    return kinds;
}
} // namespace

std::vector<ColumnKind> classifyColumns(const ColumnStats& s) {
    std::vector<std::uint8_t> lsb;
    return classify(s, lsb);
}

std::vector<ColumnSegment> columnSegments(const ColumnStats& s) {
    std::vector<std::uint8_t> lsb;
    const std::vector<ColumnKind> kinds = classify(s, lsb);
    std::vector<ColumnSegment> out;
    for (std::size_t c = 0; c < kinds.size(); ++c) {
        const bool join = !out.empty() && out.back().kind == kinds[c] && out.back().offset + out.back().length == c &&
                          (kinds[c] != ColumnKind::Counter || (out.back().lsbFirst == (lsb[c] != 0) &&
                                                               // a new counter starts at an LSB (MSB-first) / ends at one
                                                               !(lsb[c] == 0 && s.changes[c - 1] >= 0.9) &&
                                                               !(lsb[c] != 0 && s.changes[c] >= 0.9)));
        if (!join) {
            ColumnSegment seg;
            seg.offset = c;
            seg.kind = kinds[c];
            seg.lsbFirst = lsb[c] != 0;
            out.push_back(seg);
        }
        ++out.back().length;
        if (kinds[c] == ColumnKind::Constant) {
            out.back().value += s.ones[c] >= 0.5f ? '1' : '0';
        }
    }
    return out;
}

const char* columnKindName(ColumnKind kind) {
    switch (kind) {
    case ColumnKind::Constant: return "constant";
    case ColumnKind::Counter: return "counter";
    case ColumnKind::Random: return "random";
    case ColumnKind::Varying: return "varying";
    }
    return "";
}

} // namespace bd
