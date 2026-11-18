// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitSource.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;

namespace {
// Reference implementation: one bit at a time.
std::uint64_t slowReadBits(const std::vector<std::uint8_t>& d, BitPos pos, unsigned count) {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < count; ++i) {
        const BitPos p = pos + i;
        v = (v << 1) | ((d[p >> 3] >> (7 - (p & 7))) & 1u);
    }
    return v;
}
} // namespace

TEST_CASE("readBits reads MSB-first", "[bits]") {
    MemorySource src({0b1010'0011, 0xFF, 0x00, 0x5A});
    CHECK(readBits(src, 0, 1) == 1);
    CHECK(readBits(src, 1, 1) == 0);
    CHECK(readBits(src, 0, 4) == 0b1010);
    CHECK(readBits(src, 4, 8) == 0b0011'1111);
    CHECK(readBits(src, 0, 32) == 0xA3FF005A);
    CHECK(readBits(src, 28, 4) == 0xA);
    CHECK(readBits(src, 5, 0) == 0);
    CHECK(readBit(src, 2));
    CHECK_FALSE(readBit(src, 3));
}

TEST_CASE("readBits matches reference at every offset and length", "[bits]") {
    std::mt19937 rng(1234);
    std::vector<std::uint8_t> bytes(40);
    for (auto& b : bytes) {
        b = static_cast<std::uint8_t>(rng());
    }
    MemorySource src(bytes);
    const std::uint64_t total = src.bitSize();
    for (BitPos pos = 0; pos < total; ++pos) {
        for (unsigned n = 0; n <= 64 && pos + n <= total; ++n) {
            REQUIRE(readBits(src, pos, n) == slowReadBits(bytes, pos, n));
        }
    }
}

TEST_CASE("TransformSource reverses bit order and inverts", "[bits][transform]") {
    auto base = std::make_shared<MemorySource>(std::vector<std::uint8_t>{0b1100'0001, 0x0F});
    auto lsb = applyTransform(base, {true, false});
    CHECK(readBits(*lsb, 0, 8) == 0b1000'0011);
    CHECK(readBits(*lsb, 8, 8) == 0xF0);
    CHECK(readBits(*lsb, 4, 8) == 0b0011'1111); // fast and slow paths agree across bytes

    auto inv = applyTransform(base, {false, true});
    CHECK(readBits(*inv, 0, 16) == 0x3EF0);
    CHECK_FALSE(readBit(*inv, 0));

    auto both = applyTransform(base, {true, true});
    CHECK(readBits(*both, 0, 8) == 0b0111'1100);

    CHECK(applyTransform(base, {}) == base); // identity: no wrapper
    // Transforms compose when stacked.
    auto twice = applyTransform(lsb, {true, false});
    CHECK(readBits(*twice, 0, 16) == 0xC10F);
}
