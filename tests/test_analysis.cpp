// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Analysis.h"
#include "core/BitWriter.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;

TEST_CASE("Block entropy separates zeros, text-like and random data", "[analysis]") {
    std::mt19937 rng(2);
    BitWriter w;
    for (int i = 0; i < 4096; ++i) w.writeBits(0, 8);
    for (int i = 0; i < 4096; ++i) w.writeBits(static_cast<unsigned>('a' + i % 4), 8); // 2 bits per byte
    for (int i = 0; i < 4096; ++i) w.writeBits(rng() & 0xFF, 8);
    const auto src = w.finish("e");
    JobControl c;
    const auto e = blockEntropy(*src, 0, src->bitSize(), 3, 1 << 20, c);
    REQUIRE(e.size() == 3);
    CHECK(e[0] == 0.0f);
    CHECK(std::abs(e[1] - 2.0f) < 1e-4f);
    CHECK(e[2] > 7.9f);
}

TEST_CASE("Diff finds runs of differing bits across chunks", "[analysis]") {
    std::mt19937 rng(6);
    std::vector<int> bits(300000);
    for (auto& b : bits) b = rng() & 1;
    auto other = bits;
    // Runs: [10, 13), [64, 65), [70000, 70100) and at the very end of a 64-bit word boundary.
    for (int i : {10, 11, 12, 64}) other[i] ^= 1;
    for (int i = 70000; i < 70100; ++i) other[i] ^= 1;
    for (int i = 127; i < 130; ++i) other[i] ^= 1;
    BitWriter wa, wb;
    for (int b : bits) wa.writeBit(b);
    wa.writeBits(5, 7); // `a` is 7 bits longer
    for (int b : other) wb.writeBit(b);
    const auto a = wa.finish("a"), b = wb.finish("b");
    ResultStore store;
    JobControl c;
    diffSources(*a, *b, 0, store, 1000, c);
    REQUIRE(store.size() == 5);
    CHECK(store.at(0).pos == 10);
    CHECK(store.at(0).bits == 3);
    CHECK(store.at(1).pos == 64);
    CHECK(store.at(1).bits == 1);
    CHECK(store.at(2).pos == 127);
    CHECK(store.at(2).bits == 3);
    CHECK(store.at(3).pos == 70000);
    CHECK(store.at(3).bits == 100);
    CHECK(store.at(4).pos == 300000);
    CHECK(store.at(4).bits == 7);
    CHECK(store.at(4).flags == HitOnlyHere);
    // With an offset: b shifted by 3 bits.
    BitWriter ws;
    ws.writeBits(0b101, 3);
    for (int b : bits) ws.writeBit(b);
    const auto shifted = ws.finish("s");
    ResultStore s2;
    diffSources(*a, *shifted, 3, s2, 1000, c);
    REQUIRE(s2.size() == 1);
    CHECK(s2.at(0).flags == HitOnlyHere);
}
