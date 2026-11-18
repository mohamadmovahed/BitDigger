// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Offsets.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

TEST_CASE("formatByteBitHex", "[offsets]") {
    CHECK(formatByteBitHex(0) == "0");
    CHECK(formatByteBitHex(0x1A2B * 8) == "1A2B");
    CHECK(formatByteBitHex(0x1A2B * 8 + 3, 8) == "00001A2B.3");
    CHECK(formatDecimal(42, 5) == "00042");
}

TEST_CASE("parseOffset", "[offsets]") {
    CHECK(parseOffset("1024", OffsetUnit::Byte) == 8192u);
    CHECK(parseOffset("0x400", OffsetUnit::Byte) == 8192u);
    CHECK(parseOffset("400h", OffsetUnit::Byte) == 8192u);
    CHECK(parseOffset(" 0x400.3 ", OffsetUnit::Byte) == 8195u);
    CHECK(parseOffset("1,000", OffsetUnit::Bit) == 1000u);
    CHECK(parseOffset("0x10", OffsetUnit::Bit) == 16u);
    CHECK_FALSE(parseOffset("", OffsetUnit::Byte));
    CHECK_FALSE(parseOffset("12.8", OffsetUnit::Byte));
    CHECK_FALSE(parseOffset("xyz", OffsetUnit::Bit));
    CHECK_FALSE(parseOffset("1.2", OffsetUnit::Bit));
}
