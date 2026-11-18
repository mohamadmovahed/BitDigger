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

} // namespace bd
