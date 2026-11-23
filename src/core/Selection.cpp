// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Selection.h"

#include <algorithm>

namespace bd {

void forEachSegment(const BitSelection& sel, const RowGeometry& rows, const FrameOrder* order,
                    const std::function<bool(BitPos, std::uint64_t)>& segment) {
    if (sel.mode == SelectionMode::Linear) {
        if (sel.end > sel.start) {
            segment(sel.start, sel.end - sel.start);
        }
        return;
    }
    const std::uint64_t rowTotal = order ? order->rowCount() : rows.rowCount();
    if (rowTotal == 0 || sel.firstRow > sel.lastRow) {
        return;
    }
    const std::uint64_t last = std::min(sel.lastRow, rowTotal - 1);
    auto frameOf = [&](std::uint64_t row) { return order ? order->frameAt(row) : row; };

    if (sel.mode == SelectionMode::Rows && !order) {
        // Consecutive rows in file order form one contiguous range.
        const BitPos start = rows.rowStart(sel.firstRow);
        segment(start, rows.rowStart(last) + rows.bitsInRow(last) - start);
        return;
    }
    for (std::uint64_t row = sel.firstRow; row <= last; ++row) {
        const std::uint64_t frame = frameOf(row);
        const BitPos rs = rows.rowStart(frame);
        const std::uint64_t bits = rows.bitsInRow(frame);
        bool more = true;
        if (sel.mode == SelectionMode::Rows) {
            more = segment(rs, bits);
        } else if (sel.column < bits) {
            more = segment(rs + sel.column, std::min(sel.columnBits, bits - sel.column));
        }
        if (!more) {
            return;
        }
    }
}

std::uint64_t selectedBits(const BitSelection& sel, const RowGeometry& rows, const FrameOrder* order) {
    std::uint64_t total = 0;
    forEachSegment(sel, rows, order, [&](BitPos, std::uint64_t bits) {
        total += bits;
        return true;
    });
    return total;
}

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

std::uint64_t writeWithoutSelection(const BitSource& src, const BitSelection& sel, const RowGeometry& g,
                                    const FrameOrder* order, BitWriter& out, JobControl& control) {
    return writeWithoutSelections(src, {sel}, g, order, out, control);
}

std::uint64_t writeWithoutSelections(const BitSource& src, const std::vector<BitSelection>& sels, const RowGeometry& g,
                                     const FrameOrder* order, BitWriter& out, JobControl& control) {
    const BitPos size = src.bitSize();
    control.setTotal(size);
    const std::uint64_t rows = g.rowCount();
    // Rows / columns selections refer to display rows; with a sorted view map them to file rows.
    std::vector<std::vector<std::uint8_t>> member(sels.size());
    for (std::size_t k = 0; k < sels.size(); ++k) {
        const BitSelection& s = sels[k];
        if (s.mode == SelectionMode::Linear || !order) continue;
        member[k].assign(rows, 0);
        for (std::uint64_t r = s.firstRow; r <= s.lastRow && r < order->rowCount(); ++r) {
            const std::uint64_t frame = order->frameAt(r);
            if (frame < rows) member[k][frame] = 1;
        }
    }
    auto inRows = [&](std::size_t k, std::uint64_t row) {
        return order ? member[k][row] != 0 : row >= sels[k].firstRow && row <= sels[k].lastRow;
    };
    // Bits left out of [from, to): the union of every selection's part of it, then copy the rest.
    std::vector<std::pair<BitPos, BitPos>> cut;
    auto copyRange = [&](BitPos from, BitPos to, std::uint64_t row, bool isRow) {
        cut.clear();
        for (std::size_t k = 0; k < sels.size(); ++k) {
            const BitSelection& s = sels[k];
            if (s.mode == SelectionMode::Linear) {
                const BitPos a = std::max(from, s.start), b = std::min(to, s.end);
                if (a < b) cut.emplace_back(a, b);
            } else if (isRow && inRows(k, row)) {
                if (s.mode == SelectionMode::Rows) {
                    cut.emplace_back(from, to);
                } else {
                    const BitPos a = std::min(to, from + s.column), b = std::min(to, from + s.column + s.columnBits);
                    if (a < b) cut.emplace_back(a, b);
                }
            }
        }
        std::sort(cut.begin(), cut.end());
        BitPos pos = from;
        for (const auto& [a, b] : cut) {
            if (a > pos) copyBits(src, pos, a - pos, out);
            pos = std::max(pos, b);
        }
        if (pos < to) copyBits(src, pos, to - pos, out);
    };
    copyRange(0, std::min(g.shift, size), 0, false); // bits before the first row
    for (std::uint64_t r = 0; r < rows; ++r) {
        if ((r & 4095) == 4095) {
            control.advance(4096 * g.rowBits);
            if (control.cancelled()) break;
        }
        const BitPos start = g.rowStart(r);
        copyRange(start, start + g.bitsInRow(r), r, true);
    }
    return out.bitCount();
}
} // namespace bd
