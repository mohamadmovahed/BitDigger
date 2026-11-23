// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace bd {

/// Indexes shown to the user (bit numbers, row numbers, bits in a row, field offsets) count from this:
/// 1 (the default) or 0. Internally everything counts from 0. Hex byte addresses are file offsets and always
/// start at 0x0.
int indexBase();
void setIndexBase(int base);

/// A 0-based index as the user sees it.
inline std::uint64_t shownIndex(std::uint64_t index) {
    return index + static_cast<std::uint64_t>(indexBase());
}
/// A user-entered index back to 0-based; false if it is below the base.
inline bool fromShownIndex(std::uint64_t shown, std::uint64_t& index) {
    const auto base = static_cast<std::uint64_t>(indexBase());
    if (shown < base) return false;
    index = shown - base;
    return true;
}

} // namespace bd
