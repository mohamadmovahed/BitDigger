// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Bcd.h"
#include "core/DisplayFormat.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

namespace {
std::string render(const std::vector<std::uint8_t>& bytes, const BcdOptions& o, std::string* flags = nullptr) {
    MemorySource src(bytes);
    const BcdTable table = makeBcdTable(o);
    std::string text;
    renderRow(src, 0, src.bitSize(), DisplayFormat::Bcd, text, flags, &table);
    if (o.swapNibbles) {
        swapUnitPairs(text);
        if (flags) {
            swapUnitPairs(*flags);
        }
    }
    return text;
}
} // namespace

TEST_CASE("BCD 8421 decodes digits and marks invalid nibbles", "[bcd]") {
    std::string flags;
    BcdOptions o;
    o.fillerF = false;
    CHECK(render({0x12, 0x9A}, o, &flags) == "129A");
    CHECK(flags == std::string{UnitNormal, UnitNormal, UnitNormal, UnitInvalid});
}

TEST_CASE("TBCD swaps nibbles and treats F as filler", "[bcd]") {
    // IMSI 46000123 encoded as TBCD: 64 00 10 32, with a trailing filler F
    BcdOptions o;
    o.swapNibbles = true;
    std::string flags;
    CHECK(render({0x64, 0x00, 0x10, 0x32, 0xF5}, o, &flags) == "460001235F");
    CHECK(flags.back() == UnitSpecial);
}

TEST_CASE("BCD sign nibbles", "[bcd]") {
    BcdOptions o;
    o.signCD = true;
    CHECK(render({0x12, 0x3C, 0x45, 0x6D}, o) == "123+456-");
}

TEST_CASE("Other BCD codes", "[bcd]") {
    BcdOptions o;
    o.code = BcdCode::Excess3;
    o.fillerF = false;
    CHECK(render({0x34, 0xC0}, o) == "0190"); // 3->0 4->1 C->9 0->invalid "0"
    std::string flags;
    render({0x34, 0xC0}, o, &flags);
    CHECK(flags[3] == UnitInvalid);

    o.code = BcdCode::Aiken2421;
    CHECK(render({0x4B, 0xF0}, o) == "4590");

    o.code = BcdCode::Bcd5421;
    CHECK(render({0x48, 0xC0}, o) == "4590");

    o.code = BcdCode::Custom;
    o.custom = "0123456789*#abc.";
    CHECK(render({0x0A, 0xBF}, o) == "0*#F"); // F invalid in table, filler disabled -> hex
}

TEST_CASE("Custom BCD table validation", "[bcd]") {
    CHECK(isValidCustomBcd("0123456789......"));
    CHECK_FALSE(isValidCustomBcd("0123"));
}
