// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Offsets.h"
#include "core/Expression.h"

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

TEST_CASE("Arithmetic in number boxes", "[offsets][expression]") {
    CHECK(evaluateInteger("8*10") == 80);
    CHECK(evaluateInteger("8+10") == 18);
    CHECK(evaluateInteger("(8+10)*2") == 36);
    CHECK(evaluateInteger(" 2 + 3 * 4 ") == 14);
    CHECK(evaluateInteger("188*8 - 0x10") == 1488);
    CHECK(evaluateInteger("2^10") == 1024);
    CHECK(evaluateInteger("2**3**2") == 512);
    CHECK(evaluateInteger("-2^2") == -4);
    CHECK(evaluateInteger("1 << 12") == 4096);
    CHECK(evaluateInteger("1504/8") == 188);
    CHECK(evaluateInteger("7/2") == 3);
    CHECK(evaluateInteger("17 % 5") == 2);
    CHECK(evaluateInteger("0b1010 + 10h") == 26);
    CHECK(evaluateInteger("1_000 * 2") == 2000);
    CHECK(evaluateInteger("-(3-5)") == 2);
    std::string error;
    CHECK_FALSE(evaluateInteger("8/0", &error));
    CHECK(error == "Division by zero");
    CHECK_FALSE(evaluateInteger("(8+2", &error));
    CHECK_FALSE(evaluateInteger("8+", &error));
    CHECK_FALSE(evaluateInteger("8 10", &error));
    CHECK_FALSE(evaluateInteger("2^70", &error));
    CHECK_FALSE(evaluateInteger("", &error));
    CHECK(evaluateReal("1.5*4") == 6.0);
    CHECK(evaluateReal("-1e3/4") == -250.0);
    CHECK(evaluateReal("2^-1") == 0.5);
    CHECK(evaluateReal("0x10/4") == 4.0);

    CHECK(isExpression("8*10"));
    CHECK(isExpression("(5)"));
    CHECK(isExpression("0x1e-3"));
    CHECK_FALSE(isExpression("-5"));
    CHECK_FALSE(isExpression("1e-3"));
    CHECK_FALSE(isExpression("0x400"));

    CHECK(parseOffset("188*8", OffsetUnit::Bit) == 1504u);
    CHECK(parseOffset("(0x100+4)*2", OffsetUnit::Byte) == 520u * 8);
    CHECK(parseOffset("0x10+1.3", OffsetUnit::Byte) == 17u * 8 + 3);
    CHECK_FALSE(parseOffset("2-5", OffsetUnit::Bit));
}
