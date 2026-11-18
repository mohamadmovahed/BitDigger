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
