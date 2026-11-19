// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Template.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

namespace {
std::vector<TemplateField> decodeBits(const std::string& tmpl, const std::string& bits, std::string* err = nullptr) {
    StructureTemplate t;
    std::string e;
    REQUIRE(t.parse(tmpl, &e));
    return t.decode(bits.size(), [&](std::uint64_t off, unsigned n) {
        std::uint64_t v = 0;
        for (unsigned k = 0; k < n; ++k) v = (v << 1) | (off + k < bits.size() && bits[off + k] == '1');
        return v;
    });
    (void)err;
}
std::string bitsOf(std::uint64_t v, unsigned n) {
    std::string s;
    for (int k = int(n) - 1; k >= 0; --k) s += ((v >> k) & 1) ? '1' : '0';
    return s;
}
const TemplateField* find(const std::vector<TemplateField>& f, const std::string& name) {
    for (const auto& x : f) if (x.name == name) return &x;
    return nullptr;
}
} // namespace

TEST_CASE("Templates decode fixed and computed fields", "[template]") {
    const std::string tmpl = R"(
        # CCSDS-like header
        u2      version == 0
        u10     scid
        u3      vcid { 0: "real time", 7: idle }
        bool    ocf
        u8      count
        s8      temp
        le16    length
        hex(12) flags
        if (ocf) { bytes(2) clcw } else { skip(16) }
        ascii(length) name
        repeat (2) { u4 nib }
        tbcd(5) phone
        align(8)
        bits(remaining) rest
    )";
    std::string bits = bitsOf(0, 2) + bitsOf(42, 10) + bitsOf(7, 3) + "1" + bitsOf(200, 8) + bitsOf(0xF6, 8) /* -10 */
                       + bitsOf(0x0300, 16) /* le16 = 3 */ + bitsOf(0xABC, 12) + bitsOf(0xBEEF, 16) + bitsOf('a', 8) +
                       bitsOf('b', 8) + bitsOf('c', 8) + bitsOf(0x5, 4) + bitsOf(0xA, 4) + bitsOf(0x21, 8) +
                       bitsOf(0x43, 8) + bitsOf(0xF5, 8) /* tbcd 12345 */ + "0000" /* align */ + "1010";
    const auto f = decodeBits(tmpl, bits);
    CHECK(find(f, "version")->value == "0");
    CHECK_FALSE(find(f, "version")->problem);
    CHECK(find(f, "scid")->value == "42");
    CHECK(find(f, "scid")->offset == 2);
    CHECK(find(f, "vcid")->value == "7 (idle)");
    CHECK(find(f, "ocf")->value == "true");
    CHECK(find(f, "temp")->value == "-10");
    CHECK(find(f, "length")->value == "3");
    CHECK(find(f, "flags")->value == "0xABC");
    CHECK(find(f, "clcw")->value == "BE EF");
    CHECK(find(f, "name")->value == "abc");
    CHECK(find(f, "nib[0]")->value == "5");
    CHECK(find(f, "nib[1]")->value == "10");
    CHECK(find(f, "phone")->value == "12345");
    CHECK(find(f, "rest")->value == "1010");

    // Version mismatch and a field running past the row are flagged.
    std::string bad = bits;
    bad[1] = '1';
    CHECK(find(decodeBits(tmpl, bad), "version")->problem);
    const auto cut = decodeBits(tmpl, bits.substr(0, 60));
    CHECK(cut.back().problem);
    CHECK(cut.back().value == "past the end of the row");
}

TEST_CASE("Template parse errors give the line", "[template]") {
    StructureTemplate t;
    std::string e;
    CHECK_FALSE(t.parse("u8 a\nfloat32 b\n", &e));
    CHECK(e.find("line 2") != std::string::npos);
    CHECK_FALSE(t.parse("if (a { u8 b }", &e));
    CHECK_FALSE(t.parse("u65 x", &e));
    CHECK(t.parse("u8 a  u8 b  # two on one line", &e));
    // Unknown names are reported when decoding.
    REQUIRE(t.parse("bytes(n) data", &e));
    const auto f = t.decode(64, [](std::uint64_t, unsigned) { return std::uint64_t{0}; });
    REQUIRE(f.size() == 1);
    CHECK(f[0].problem);
    CHECK(f[0].value.find("unknown field n") != std::string::npos);
}
