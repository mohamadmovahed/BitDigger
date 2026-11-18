// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitWriter.h"
#include "core/ColumnStats.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;

TEST_CASE("Column statistics find constant, counter and random fields", "[columnstats]") {
    // Rows: 16-bit constant 0xA55A | 12-bit counter (MSB first) | 32 random bits | 8-bit LSB-first counter |
    // 6 mostly-zero bits.
    std::mt19937 rng(1);
    BitWriter w;
    const unsigned rows = 3000;
    for (unsigned r = 0; r < rows; ++r) {
        w.writeBits(0xA55A, 16);
        w.writeBits(r & 0xFFF, 12);
        w.writeBits(rng(), 32);
        unsigned c = r & 0xFF, rev = 0;
        for (int k = 0; k < 8; ++k) rev |= ((c >> k) & 1u) << (7 - k);
        w.writeBits(rev, 8);
        w.writeBits((rng() % 10 == 0) ? 0x21 : 0, 6);
    }
    w.writeBits(1, 3); // incomplete last row is ignored
    const auto src = w.finish("rows");
    JobControl control;
    const ColumnStats s = computeColumnStats(*src, RowGeometry{src->bitSize(), 74, 0}, 0, 1'000'000, control);
    CHECK(s.rows == rows);
    REQUIRE(s.ones.size() == 74);
    CHECK(s.changes[27] == 1.0f); // counter LSB changes every row

    const auto seg = columnSegments(s);
    REQUIRE(seg.size() >= 5);
    CHECK(seg[0].kind == ColumnKind::Constant);
    CHECK(seg[0].offset == 0);
    CHECK(seg[0].length == 16);
    CHECK(seg[0].value == "1010010101011010");
    CHECK(seg[1].kind == ColumnKind::Counter);
    CHECK(seg[1].offset == 16);
    CHECK(seg[1].length == 12);
    CHECK_FALSE(seg[1].lsbFirst);
    CHECK(seg[2].kind == ColumnKind::Random);
    CHECK(seg[2].offset == 28);
    CHECK(seg[2].length == 32);
    CHECK(seg[3].kind == ColumnKind::Counter);
    CHECK(seg[3].offset == 60);
    CHECK(seg[3].length == 8);
    CHECK(seg[3].lsbFirst);
    CHECK(seg[4].kind == ColumnKind::Varying);
    CHECK(seg[4].offset == 68);
}
