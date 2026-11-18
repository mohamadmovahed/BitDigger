// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/RowLayout.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

TEST_CASE("RowGeometry splits data into rows", "[layout]") {
    RowGeometry g{100, 30, 0};
    CHECK(g.rowCount() == 4);
    CHECK(g.bitsInRow(0) == 30);
    CHECK(g.bitsInRow(3) == 10);
    CHECK(g.rowOf(59) == 1);
    CHECK(g.rowOf(60) == 2);

    g.shift = 5;
    CHECK(g.rowCount() == 4); // 95 bits -> 30,30,30,5
    CHECK(g.rowStart(1) == 35);
    CHECK(g.bitsInRow(3) == 5);
    CHECK(g.rowOf(2) == 0);

    CHECK(RowGeometry{0, 8, 0}.rowCount() == 0);
    CHECK(RowGeometry{8, 8, 8}.rowCount() == 0);
}

TEST_CASE("RowLayout places groups with gaps", "[layout]") {
    RowLayout l{1, 20, 8}; // binary, 20 bits, group 8: "xxxxxxxx xxxxxxxx xxxx"
    CHECK(l.unitsPerRow() == 20);
    CHECK(l.columns() == 22);
    CHECK(l.columnOfUnit(7) == 7);
    CHECK(l.columnOfUnit(8) == 9);
    CHECK(l.columnOfUnit(16) == 18);
    CHECK(l.unitAtColumn(8) == 8); // gap snaps to the next unit
    CHECK(l.unitAtColumn(9) == 8);
    CHECK(l.unitAtColumn(21) == 19);
    CHECK(l.unitAtColumn(500) == 19);

    RowLayout hex{4, 30, 8}; // 8 hex digits, last one partial, groups of 2 digits
    CHECK(hex.unitsPerRow() == 8);
    CHECK(hex.groupUnits() == 2);
    CHECK(hex.columns() == 11);

    RowLayout none{8, 64, 0};
    CHECK(none.columns() == 8);
    CHECK(none.unitAtColumn(3) == 3);
}
