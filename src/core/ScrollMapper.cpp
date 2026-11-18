// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ScrollMapper.h"

#include <algorithm>
#include <cmath>

namespace bd {

std::uint64_t ScrollMapper::topRowForSlider(int value) const {
    if (value <= 0) {
        return 0;
    }
    if (!isScaled()) {
        return std::min<std::uint64_t>(static_cast<std::uint64_t>(value), m_maxTop);
    }
    if (value >= kMaxSlider) {
        return m_maxTop;
    }
    // floor(value * maxTop / kMaxSlider) without 128-bit overflow.
    const std::uint64_t v = static_cast<std::uint64_t>(value);
    const std::uint64_t q = m_maxTop / kMaxSlider;
    const std::uint64_t r = m_maxTop % kMaxSlider;
    return v * q + (v * r) / kMaxSlider;
}

int ScrollMapper::sliderForTopRow(std::uint64_t row) const {
    row = std::min(row, m_maxTop);
    if (!isScaled()) {
        return static_cast<int>(row);
    }
    // Nearest slider position; exact row positioning is kept by the view, not the slider.
    const double ratio = static_cast<double>(row) / static_cast<double>(m_maxTop);
    const auto value = static_cast<long long>(std::llround(ratio * kMaxSlider));
    return static_cast<int>(std::clamp<long long>(value, 0, kMaxSlider));
}

} // namespace bd
