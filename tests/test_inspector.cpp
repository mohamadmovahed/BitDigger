// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Inspector.h"

#include <catch2/catch_test_macros.hpp>

#include <map>

using namespace bd;

namespace {
std::map<std::string, std::string> asMap(const std::vector<InspectorRow>& rows) {
    std::map<std::string, std::string> m;
    for (const auto& r : rows) {
        m[r.label] = r.value;
    }
    return m;
}
} // namespace

TEST_CASE("Helpers", "[inspector]") {
    CHECK(signExtend(0xFF, 8) == -1);
    CHECK(signExtend(0x7F, 8) == 127);
    CHECK(signExtend(0b100, 3) == -4);
    CHECK(swapBytes(0x1234, 2) == 0x3412);
    CHECK(swapBytes(0x11223344, 4) == 0x44332211);
    CHECK(formatFloat32(0x3F800000) == "1");
    CHECK(formatFloat64(0x4000000000000000ull) == "2");
}

TEST_CASE("inspectSelection on a 16-bit selection", "[inspector]") {
    MemorySource src({0xFF, 0xFE});
    const auto m = asMap(inspectSelection(src, 0, 16, BcdOptions{}));
    CHECK(m.at("Unsigned") == "65534");
    CHECK(m.at("Signed") == "-2");
    CHECK(m.at("Hex") == "0xFFFE");
    CHECK(m.at("Unsigned LE") == "65279");
    CHECK(m.at("Binary") == "11111111 11111110");
}

TEST_CASE("inspectSelection on unaligned and long selections", "[inspector]") {
    MemorySource src({0x0F, 0xF0});
    const auto m = asMap(inspectSelection(src, 4, 8, BcdOptions{}));
    CHECK(m.at("Unsigned") == "255");
    CHECK(m.count("Unsigned LE") == 0);

    std::vector<std::uint8_t> text(100, 'A');
    MemorySource longSrc(text);
    const auto l = asMap(inspectSelection(longSrc, 0, 800, BcdOptions{}));
    CHECK(l.at("Length") == "800 bits (100 bytes)");
    CHECK(l.at("ASCII").substr(0, 64) == std::string(64, 'A'));
}

TEST_CASE("inspectSelection decodes BCD and TBCD", "[inspector]") {
    MemorySource src({0x64, 0x00, 0x10, 0xF2});
    const auto m = asMap(inspectSelection(src, 0, 32, BcdOptions{}));
    CHECK(m.at("BCD") == "640010F2");
    CHECK(m.at("TBCD") == "4600012F");
    CHECK(m.count("Float32") == 1);
}

TEST_CASE("inspectAt gives fixed widths", "[inspector]") {
    MemorySource src({0x01, 0x02, 0x03, 0x04});
    const auto m = asMap(inspectAt(src, 0, BcdOptions{}));
    CHECK(m.at("UInt8") == "1");
    CHECK(m.at("UInt16 BE") == "258");
    CHECK(m.at("UInt16 LE") == "513");
    CHECK(m.at("UInt32 BE") == "16909060");
    CHECK(m.count("UInt64 BE") == 0);
}

#include "core/Export.h"

TEST_CASE("Copy formats", "[export]") {
    MemorySource src({'H', 'i', 0x0F});
    CHECK(bitsAsBinary(src, 0, 16, 1000) == "01001000 01101001");
    CHECK(bitsAsBinary(src, 4, 6, 1000) == "100001");
    CHECK(bitsAsHex(src, 0, 24, 1000) == "48 69 0F");
    CHECK(bitsAsHex(src, 4, 12, 1000) == "86 90"); // unaligned, last byte zero padded
    CHECK(bitsAsBase64(src, 0, 16, 1000) == "SGk=");
    CHECK(bitsAsBase64(src, 0, 24, 1000) == "SGkP");
    CHECK(bitsAsCArray(src, 0, 16, 1000) == "const unsigned char data[2] = {\n    0x48, 0x69\n};");
    bool cut = false;
    CHECK(bitsAsHex(src, 0, 24, 4, &cut).size() <= 6);
    CHECK(cut);
    bitsAsHex(src, 0, 8, 100, &cut);
    CHECK_FALSE(cut);
}
