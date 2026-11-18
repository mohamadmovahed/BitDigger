// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <cstdint>

namespace bd {

/// Maps the data to rows (frames). Rows start at `shift` and are `rowBits` long; bits before
/// `shift` are skipped. The last row may be shorter.
struct RowGeometry {
    std::uint64_t totalBits = 0;
    std::uint64_t rowBits = 8;
    std::uint64_t shift = 0;

    std::uint64_t rowCount() const;
    BitPos rowStart(std::uint64_t row) const { return shift + row * rowBits; }
    /// Number of bits actually present in a row (rowBits except for the last row).
    std::uint64_t bitsInRow(std::uint64_t row) const;
    /// Row containing `pos`. Positions before `shift` map to row 0.
    std::uint64_t rowOf(BitPos pos) const { return pos < shift ? 0 : (pos - shift) / rowBits; }
};

/// Character columns inside one row. Each unit is one character; a one-character gap separates groups.
struct RowLayout {
    unsigned unitBits = 1;
    std::uint64_t rowBits = 8;
    std::uint64_t groupBits = 0; ///< 0 = no grouping

    std::uint64_t unitsPerRow() const { return (rowBits + unitBits - 1) / unitBits; }
    /// Units per group, 0 if grouping is off or the group is smaller than one unit.
    std::uint64_t groupUnits() const { return groupBits / unitBits; }
    std::uint64_t columnOfUnit(std::uint64_t unit) const;
    /// Total character columns of a full row.
    std::uint64_t columns() const;
    /// Unit under a character column; gaps snap to the following unit, columns past the end to the last unit.
    std::uint64_t unitAtColumn(std::uint64_t column) const;
};

} // namespace bd
