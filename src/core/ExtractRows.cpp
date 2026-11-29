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
                                                   JobControl& control, unsigned maxErrors) {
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
        if (same != keepEqual) continue;
        for (std::uint64_t i = 0; i < g.rowBits; i += 64) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, g.rowBits - i));
            out.writeBits(readBits(src, start + i, n), n);
        }
        ++kept;
    }
    return {kept, r};
}

} // namespace bd
