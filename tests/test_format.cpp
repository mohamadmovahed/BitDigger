// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/DisplayFormat.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

TEST_CASE("renderRow renders each format", "[format]") {
    MemorySource src({'H', 'i', 0x00, 0xFF});
    std::string text, flags;

    renderRow(src, 0, 16, DisplayFormat::Binary, text);
    CHECK(text == "0100100001101001");

    renderRow(src, 0, 32, DisplayFormat::Hex, text);
    CHECK(text == "486900FF");

    renderRow(src, 0, 32, DisplayFormat::Ascii, text, &flags);
    CHECK(text == "Hi..");
    CHECK(flags == std::string{UnitNormal, UnitNormal, UnitNonPrintable, UnitNonPrintable});

    // 0x48 0x69 = 010 010 000 110 100 1 -> 2 2 0 6 4 + partial "1"
    renderRow(src, 0, 16, DisplayFormat::Octal, text, &flags);
    CHECK(text == "220641");
    CHECK(flags.back() == UnitPartial);
}

TEST_CASE("renderRow handles unaligned starts and partial units", "[format]") {
    MemorySource src({0xAB, 0xCD});
    std::string text, flags;
    renderRow(src, 4, 8, DisplayFormat::Hex, text);
    CHECK(text == "BC");

    renderRow(src, 0, 10, DisplayFormat::Hex, text, &flags); // A B + 2 bits "11"
    CHECK(text == "AB3");
    CHECK(flags == std::string{UnitNormal, UnitNormal, UnitPartial});
}

TEST_CASE("renderRow clips at end of data", "[format]") {
    MemorySource src({0xF0});
    std::string text;
    renderRow(src, 4, 100, DisplayFormat::Binary, text);
    CHECK(text == "0000");
    renderRow(src, 8, 8, DisplayFormat::Binary, text);
    CHECK(text.empty());
}

TEST_CASE("grayLevel maps n-bit values linearly", "[format][image]") {
    CHECK(grayLevel(0, 1, true) == 0);
    CHECK(grayLevel(1, 1, true) == 255);
    CHECK(grayLevel(1, 1, false) == 0);
    CHECK(grayLevel(0, 1, false) == 255);
    CHECK(grayLevel(0, 2, true) == 0);
    CHECK(grayLevel(1, 2, true) == 85);
    CHECK(grayLevel(2, 2, true) == 170);
    CHECK(grayLevel(3, 2, true) == 255);
    CHECK(grayLevel(0x80, 8, true) == 128);
    CHECK(grayLevel(0xFFFF, 16, true) == 255);
}

TEST_CASE("renderGray produces one pixel per unit", "[format][image]") {
    MemorySource src({0b1010'0000, 0xFF});
    std::uint8_t px[16] = {};

    CHECK(renderGray(src, 0, 4, 1, true, px) == 4);
    CHECK(px[0] == 255);
    CHECK(px[1] == 0);
    CHECK(px[2] == 255);
    CHECK(px[3] == 0);

    CHECK(renderGray(src, 0, 4, 1, false, px) == 4); // 1 = black
    CHECK(px[0] == 0);
    CHECK(px[1] == 255);

    CHECK(renderGray(src, 0, 16, 4, true, px) == 4); // nibbles A 0 F F
    CHECK(px[0] == 170);
    CHECK(px[1] == 0);
    CHECK(px[2] == 255);

    CHECK(renderGray(src, 6, 10, 3, true, px) == 4); // 001 111 111 1(partial)
    CHECK(px[0] == grayLevel(1, 3, true));
    CHECK(px[1] == 255);
    CHECK(px[3] == 255);

    CHECK(renderGray(src, 12, 100, 8, true, px) == 1); // clipped: 4 bits left
    CHECK(px[0] == 255);
}
