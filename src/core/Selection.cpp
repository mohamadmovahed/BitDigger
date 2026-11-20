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
    const BitPos size = src.bitSize();
    control.setTotal(size);
    if (sel.mode == SelectionMode::Linear) {
        const BitPos s = std::min(sel.start, size), e = std::min(std::max(sel.end, s), size);
        copyBits(src, 0, s, out);
        copyBits(src, e, size - e, out);
        control.advance(size);
        return out.bitCount();
    }
    const std::uint64_t rows = g.rowCount();
    // Which file rows are selected (a sorted view selects display rows).
    std::vector<std::uint8_t> selected;
    if (order) {
        selected.assign(rows, 0);
        for (std::uint64_t r = sel.firstRow; r <= sel.lastRow && r < order->rowCount(); ++r) {
            const std::uint64_t frame = order->frameAt(r);
            if (frame < rows) selected[frame] = 1;
        }
    }
    auto isSelected = [&](std::uint64_t row) {
        return order ? selected[row] != 0 : row >= sel.firstRow && row <= sel.lastRow;
    };
    copyBits(src, 0, std::min(g.shift, size), out); // bits before the first row
    for (std::uint64_t r = 0; r < rows; ++r) {
        if ((r & 4095) == 4095) {
            control.advance(4096 * g.rowBits);
            if (control.cancelled()) break;
        }
        const BitPos start = g.rowStart(r);
        const std::uint64_t bits = g.bitsInRow(r);
        if (!isSelected(r)) {
            copyBits(src, start, bits, out);
        } else if (sel.mode == SelectionMode::Columns) {
            const std::uint64_t a = std::min(sel.column, bits), b = std::min(sel.column + sel.columnBits, bits);
            copyBits(src, start, a, out);
            copyBits(src, start + b, bits - b, out);
        }
    }
    return out.bitCount();
}

} // namespace bd
