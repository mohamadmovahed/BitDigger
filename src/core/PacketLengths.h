// SPDX-License-Identifier: GPL-3.0-or-later
// Packet lengths: when the rows of a data are packets padded with zeros to one width, the true length of each row.
// They are metadata, not part of the bits, and they belong to one row geometry (the packet width and shift).
#pragma once

#include "core/RowLayout.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace bd {

struct PacketLengths {
    std::uint64_t rowBits = 0;       ///< the row width the lengths belong to
    std::uint64_t shift = 0;
    std::vector<std::uint64_t> bits; ///< length of each row in bits, in file order

    /// The lengths describe these rows (same width and shift).
    bool matches(const RowGeometry& g) const { return rowBits != 0 && g.rowBits == rowBits && g.shift == shift; }
    /// Length of a row; rows without an entry count as whole rows.
    std::uint64_t at(std::uint64_t row) const { return row < bits.size() ? bits[row] : rowBits; }

    /// The lengths of the rows `rows` (file order), e.g. after a filter or a sort into a new tab.
    std::shared_ptr<const PacketLengths> select(const std::vector<std::uint64_t>& rows, std::uint64_t newRowBits = 0) const;
};

/// Lengths for the rows of a new data: nullptr when `bits` is empty.
std::shared_ptr<const PacketLengths> makePacketLengths(std::uint64_t rowBits, std::vector<std::uint64_t> bits, std::uint64_t shift = 0);

} // namespace bd
