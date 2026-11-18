// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace bd {

/// Qt scroll bars use 32-bit ints, but a 100 GB file at 8 bits per row has ~1e11 rows.
/// This maps a 64-bit top row to a slider value, scaling only when the range is too large.
class ScrollMapper {
public:
    static constexpr int kMaxSlider = 1 << 30;

    void setMaxTopRow(std::uint64_t maxTopRow) { m_maxTop = maxTopRow; }
    std::uint64_t maxTopRow() const { return m_maxTop; }

    bool isScaled() const { return m_maxTop > static_cast<std::uint64_t>(kMaxSlider); }
    int sliderMaximum() const { return isScaled() ? kMaxSlider : static_cast<int>(m_maxTop); }

    std::uint64_t topRowForSlider(int value) const;
    int sliderForTopRow(std::uint64_t row) const;

private:
    std::uint64_t m_maxTop = 0;
};

} // namespace bd
