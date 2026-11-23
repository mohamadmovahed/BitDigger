// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitWriter.h"
#include "core/FrameSort.h"
#include "core/RowLayout.h"

#include <functional>
#include <vector>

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

/// Writes all the data except the selection to `out`, in file order: Linear removes the bit range, Rows removes
/// those rows, Columns removes those bits from each selected row (when the block covers every row the rows get
/// narrower by its width). Bits before the first row (the shift) are kept. Returns the bits written.
std::uint64_t writeWithoutSelection(const BitSource& src, const BitSelection& selection, const RowGeometry& rows,
                                    const FrameOrder* order, BitWriter& out, JobControl& control);
/// The same for several selections at once (any mix of modes): every selected bit is left out.
std::uint64_t writeWithoutSelections(const BitSource& src, const std::vector<BitSelection>& selections,
                                     const RowGeometry& rows, const FrameOrder* order, BitWriter& out, JobControl& control);

/// Total number of selected bits.
std::uint64_t selectedBits(const BitSelection& selection, const RowGeometry& rows, const FrameOrder* order);

} // namespace bd
