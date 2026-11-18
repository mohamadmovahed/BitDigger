// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ScrollMapper.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

TEST_CASE("ScrollMapper is exact for small ranges", "[scroll]") {
    ScrollMapper m;
    m.setMaxTopRow(1000);
    CHECK_FALSE(m.isScaled());
    CHECK(m.sliderMaximum() == 1000);
    CHECK(m.topRowForSlider(500) == 500);
    CHECK(m.sliderForTopRow(777) == 777);
    CHECK(m.sliderForTopRow(5000) == 1000);
}

TEST_CASE("ScrollMapper scales huge ranges", "[scroll]") {
    ScrollMapper m;
    const std::uint64_t rows = 100'000'000'000ull; // 100 GB at 8 bits per row
    m.setMaxTopRow(rows);
    CHECK(m.isScaled());
    CHECK(m.sliderMaximum() == ScrollMapper::kMaxSlider);
    CHECK(m.topRowForSlider(0) == 0);
    CHECK(m.topRowForSlider(ScrollMapper::kMaxSlider) == rows);
    CHECK(m.topRowForSlider(ScrollMapper::kMaxSlider / 2) == rows / 2);

    // Monotonic and close to round-trip.
    std::uint64_t prev = 0;
    for (int v = 0; v <= ScrollMapper::kMaxSlider; v += 9'999'991) {
        const std::uint64_t row = m.topRowForSlider(v);
        CHECK(row >= prev);
        prev = row;
        const int back = m.sliderForTopRow(row);
        CHECK(back >= v - 1);
        CHECK(back <= v + 1);
    }
}
