// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ExtractRows.h"

#include <algorithm>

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

} // namespace bd
