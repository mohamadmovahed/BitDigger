// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/FrameSort.h"
#include "core/RowLayout.h"

#include <functional>

namespace bd {

enum class SelectionMode {
    Linear,  ///< a bit range of the data, from start to end
    Rows,    ///< whole rows (frames) from the first to the last selected row
    Columns  ///< a block: the same bit columns in every row from the first to the last selected row
};

/// What is selected. Rows are display rows (the same as frames unless the view is sorted).
struct BitSelection {
    SelectionMode mode = SelectionMode::Linear;
    BitPos start = 0; ///< Linear: [start, end)
    BitPos end = 0;
    std::uint64_t firstRow = 0; ///< Rows / Columns
    std::uint64_t lastRow = 0;
    std::uint64_t column = 0;     ///< Columns: first bit inside the row
    std::uint64_t columnBits = 0; ///< Columns: width in bits

    std::uint64_t rowCount() const { return lastRow - firstRow + 1; }
};

/// Calls `segment(pos, bits)` for each contiguous piece of the selection, in display order (rows top to bottom).
/// Stops early when `segment` returns false. `order` is the sorted row order, or nullptr for file order.
void forEachSegment(const BitSelection& selection, const RowGeometry& rows, const FrameOrder* order,
                    const std::function<bool(BitPos pos, std::uint64_t bits)>& segment);

/// Total number of selected bits.
std::uint64_t selectedBits(const BitSelection& selection, const RowGeometry& rows, const FrameOrder* order);

} // namespace bd
