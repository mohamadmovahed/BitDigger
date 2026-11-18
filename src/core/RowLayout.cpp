// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/RowLayout.h"

#include <algorithm>

namespace bd {

std::uint64_t RowGeometry::rowCount() const {
    if (rowBits == 0 || totalBits <= shift) {
        return 0;
    }
    return (totalBits - shift + rowBits - 1) / rowBits;
}

std::uint64_t RowGeometry::bitsInRow(std::uint64_t row) const {
    const BitPos start = rowStart(row);
    if (start >= totalBits) {
        return 0;
    }
    return std::min(rowBits, totalBits - start);
}

std::uint64_t RowLayout::columnOfUnit(std::uint64_t unit) const {
    const std::uint64_t gu = groupUnits();
    return gu ? unit + unit / gu : unit;
}

std::uint64_t RowLayout::columns() const {
    const std::uint64_t units = unitsPerRow();
    if (units == 0) {
        return 0;
    }
    return columnOfUnit(units - 1) + 1;
}

std::uint64_t RowLayout::unitAtColumn(std::uint64_t column) const {
    const std::uint64_t units = unitsPerRow();
    if (units == 0) {
        return 0;
    }
    std::uint64_t unit = column;
    if (const std::uint64_t gu = groupUnits()) {
        const std::uint64_t block = gu + 1;
        const std::uint64_t group = column / block;
        const std::uint64_t inGroup = column % block;
        unit = group * gu + std::min(inGroup, gu); // the gap (inGroup == gu) snaps to the next unit
    }
    return std::min(unit, units - 1);
}

} // namespace bd
