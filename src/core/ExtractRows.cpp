// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ExtractRows.h"

#include <algorithm>
#include <bit>

namespace bd {

namespace {
void copyBits(const BitSource& src, BitPos pos, std::uint64_t bits, BitWriter& out) {
    while (bits > 0) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
        out.writeBits(readBits(src, pos, n), n);
        pos += n;
        bits -= n;
    }
}
} // namespace

std::uint64_t extractRows(const BitSource& src, const ResultStore& results, const RowGeometry& frames,
                          RowExtraction mode, BitWriter& out, JobControl& control) {
    const std::uint64_t hits = results.size();
    const std::uint64_t total = src.bitSize();
    control.setTotal(hits);
    std::uint64_t rows = 0;
    std::uint64_t nextFrame = 0; // frames below this are already written (ContainingResults)
    for (std::uint64_t i = 0; i < hits; ++i) {
        if ((i & 0xFFF) == 0) {
            control.advance(i == 0 ? 0 : 0x1000);
            if (control.cancelled()) {
                return rows;
            }
        }
        const Hit h = results.at(i);
        if (mode == RowExtraction::StartAtResult) {
            if (h.pos >= total) {
                continue;
            }
            copyBits(src, h.pos, std::min<std::uint64_t>(frames.rowBits, total - h.pos), out);
            ++rows;
            continue;
        }
        if (h.pos < frames.shift || frames.rowCount() == 0) {
            continue; // before the first frame
        }
        const std::uint64_t first = std::max(frames.rowOf(h.pos), nextFrame);
        const std::uint64_t last = std::min(frames.rowOf(h.pos + std::max<std::uint32_t>(h.bits, 1) - 1),
                                            frames.rowCount() - 1);
        for (std::uint64_t f = first; f <= last; ++f) {
            copyBits(src, frames.rowStart(f), frames.bitsInRow(f), out);
            ++rows;
        }
        nextFrame = std::max(nextFrame, last + 1);
    }
    control.advance(hits & 0xFFF);
    return rows;
}

std::pair<std::uint64_t, std::uint64_t> filterRows(const BitSource& src, const RowGeometry& g, std::uint64_t column,
                                                   const std::vector<std::uint8_t>& value,
                                                   const std::vector<std::uint8_t>& care, bool keepEqual, BitWriter& out,
                                                   JobControl& control, unsigned maxErrors,
                                                   const std::function<bool(std::uint64_t row)>& rowFilter,
                                                   std::vector<std::uint64_t>* keptRows) {
    struct Piece {
        std::uint64_t offset;
        unsigned bits;
        std::uint64_t value, mask;
    };
    std::vector<Piece> pieces;
    for (std::size_t i = 0; i < value.size(); i += 64) {
        Piece p{column + i, static_cast<unsigned>(std::min<std::size_t>(64, value.size() - i)), 0, 0};
        for (unsigned k = 0; k < p.bits; ++k) {
            p.value = (p.value << 1) | (value[i + k] & care[i + k] & 1u);
            p.mask = (p.mask << 1) | (care[i + k] & 1u);
        }
        pieces.push_back(p);
    }
    std::uint64_t rows = g.rowCount();
    while (rows > 0 && g.bitsInRow(rows - 1) < g.rowBits) --rows; // complete rows only
    control.setTotal(rows);
    std::uint64_t kept = 0, r = 0;
    for (; r < rows; ++r) {
        if ((r & 4095) == 4095) {
            control.advance(4096);
            if (control.cancelled()) break;
        }
        const BitPos start = g.rowStart(r);
        bool same = column + value.size() <= g.rowBits;
        unsigned errors = 0;
        for (const Piece& p : pieces) {
            if (!same) break;
            errors += static_cast<unsigned>(std::popcount((readBits(src, start + p.offset, p.bits) & p.mask) ^ p.value));
            same = errors <= maxErrors;
        }
        if (!value.empty() && same != keepEqual) continue;
        if (rowFilter && !rowFilter(r)) continue;
        if (keptRows) keptRows->push_back(r);
        for (std::uint64_t i = 0; i < g.rowBits; i += 64) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, g.rowBits - i));
            out.writeBits(readBits(src, start + i, n), n);
        }
        ++kept;
    }
    return {kept, r};
}

namespace {
/// Writes `count` bits of `src` from `pos`, then zeros up to `width` (bits past the end of `src` are zeros too).
void copyPadded(const BitSource& src, BitPos pos, std::uint64_t count, std::uint64_t width, BitWriter& out) {
    const BitPos end = std::min<BitPos>(pos + std::min(count, width), src.bitSize());
    for (BitPos p = pos; p < end;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, end - p));
        out.writeBits(readBits(src, p, n), n);
        p += n;
    }
    for (std::uint64_t z = end > pos ? end - pos : 0; z < width;) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, width - z));
        out.writeBits(0, n);
        z += n;
    }
}
} // namespace

std::uint64_t insertData(const BitSource& a, const RowGeometry& ga, const BitSource& b, const RowGeometry& gb,
                         const InsertSpec& spec, BitWriter& out, JobControl& control) {
    const std::uint64_t wa = ga.rowBits, wb = gb.rowBits;
    const std::uint64_t na = ga.rowCount(), nb = gb.rowCount();
    copyPadded(a, 0, std::min<BitPos>(ga.shift, a.bitSize()), std::min<BitPos>(ga.shift, a.bitSize()), out); // A's shift
    auto rowA = [&](std::uint64_t r, std::uint64_t width) {
        if (r < na) copyPadded(a, ga.rowStart(r), ga.bitsInRow(r), width, out);
        else copyPadded(a, a.bitSize(), 0, width, out);
    };
    auto rowB = [&](std::uint64_t r, std::uint64_t width) {
        if (r < nb) copyPadded(b, gb.rowStart(r), gb.bitsInRow(r), width, out);
        else copyPadded(b, b.bitSize(), 0, width, out);
    };
    auto progress = [&](std::uint64_t r) {
        if ((r & 4095) == 4095) control.advance(4096);
        return !control.cancelled();
    };
    switch (spec.mode) {
    case InsertMode::RowsAt: {
        const std::uint64_t at = std::min(na, spec.index + (spec.after ? 1 : 0)); // rows of A before B
        control.setTotal(na);
        for (std::uint64_t r = 0; r < at; ++r) {
            if (!progress(r)) return wa;
            rowA(r, wa);
        }
        // All of B (after its shift), cut into rows of A's width; the last one padded with zeros.
        const BitPos from = std::min<BitPos>(gb.shift, b.bitSize());
        const std::uint64_t bits = b.bitSize() - from;
        const std::uint64_t padded = (bits + wa - 1) / wa * wa;
        copyPadded(b, from, bits, padded, out);
        for (std::uint64_t r = at; r < na; ++r) {
            if (!progress(r)) return wa;
            rowA(r, wa);
        }
        return wa;
    }
    case InsertMode::ColumnsAt: {
        const std::uint64_t col = std::min(wa, spec.index + (spec.after ? 1 : 0)); // bits of A's row before B
        const std::uint64_t rows = std::max(na, nb);
        control.setTotal(rows);
        for (std::uint64_t r = 0; r < rows; ++r) {
            if (!progress(r)) break;
            const std::uint64_t have = r < na ? ga.bitsInRow(r) : 0;
            const BitPos start = r < na ? ga.rowStart(r) : a.bitSize();
            copyPadded(a, start, std::min(have, col), col, out);
            rowB(r, wb);
            copyPadded(a, start + col, have > col ? have - col : 0, wa - col, out);
        }
        return wa + wb;
    }
    case InsertMode::Interleave: {
        const std::uint64_t w = std::max(wa, wb), rows = std::max(na, nb);
        control.setTotal(rows);
        for (std::uint64_t r = 0; r < rows; ++r) {
            if (!progress(r)) break;
            if (spec.after) { rowA(r, w); rowB(r, w); }
            else { rowB(r, w); rowA(r, w); }
        }
        return w;
    }
    case InsertMode::EveryN: {
        const std::uint64_t w = std::max(wa, wb), n = std::max<std::uint64_t>(1, spec.everyN);
        control.setTotal(na);
        std::uint64_t next = 0; // the next row of B
        for (std::uint64_t r = 0; r < na; r += n) {
            if (!progress(r)) break;
            if (!spec.after) rowB(next++, w);
            for (std::uint64_t k = r; k < std::min(na, r + n); ++k) rowA(k, w);
            if (spec.after) rowB(next++, w);
        }
        return w;
    }
    }
    return wa;
}

} // namespace bd
