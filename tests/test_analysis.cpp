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

#include "core/Compare.h"

TEST_CASE("Side-by-side compare helpers") {
    using namespace bd;
    // 200 bytes of a pattern; b differs at bits 5, 100..169 and is 8 bits shorter.
    std::vector<std::uint8_t> bytesA(200);
    for (std::size_t i = 0; i < bytesA.size(); ++i) bytesA[i] = static_cast<std::uint8_t>(i * 37 + 11);
    std::vector<std::uint8_t> bytesB(bytesA.begin(), bytesA.end() - 1);
    auto flip = [&](BitPos p) { bytesB[p / 8] ^= static_cast<std::uint8_t>(0x80u >> (p % 8)); };
    flip(5);
    for (BitPos p = 100; p < 170; ++p) flip(p);
    const MemorySource a(bytesA), b(bytesB);

    std::vector<DiffRun> runs;
    differenceRuns(a, b, 0, a.bitSize(), runs);
    REQUIRE(runs == std::vector<DiffRun>{{5, 1}, {100, 70}, {1592, 8}});
    runs.clear();
    differenceRuns(a, b, 120, 130, runs); // clipped to the range
    CHECK(runs == std::vector<DiffRun>{{120, 10}});
    runs.clear();
    differenceRuns(a, b, 6, 100, runs);
    CHECK(runs.empty());

    CHECK(nextDifference(a, b, 0) == BitPos{5});
    CHECK(nextDifference(a, b, 6) == BitPos{100});
    CHECK(nextDifference(a, b, 170) == BitPos{1592});
    CHECK_FALSE(nextDifference(a, b, 1600).has_value());
    CHECK(previousDifference(a, b, 1600) == BitPos{1599});
    CHECK(previousDifference(a, b, 1592) == BitPos{169});
    CHECK(previousDifference(a, b, 100) == BitPos{5});
    CHECK_FALSE(previousDifference(a, b, 5).has_value());
    CHECK(differenceRunStart(a, b, 169) == 100);
    CHECK(differenceRunStart(a, b, 100) == 100);
    CHECK(differenceRunStart(a, b, 5) == 5);
    CHECK(differenceRunEnd(a, b, 100) == 170);
    CHECK(differenceRunEnd(a, b, 120) == 170);
    CHECK(differenceRunEnd(a, b, 50) == 50);
    CHECK(differenceRunEnd(a, b, 1595) == 1600);
    CHECK(countDifferences(a, b) == 1 + 70 + 8);
    CHECK(countDifferences(a, a) == 0);

    // Slices: byte-aligned shares the data, other offsets copy it.
    auto shared = std::make_shared<MemorySource>(bytesA);
    auto s16 = sliceSource(shared, 16);
    CHECK(s16->bitSize() == a.bitSize() - 16);
    CHECK(s16->data() == shared->data() + 2);
    auto s3 = sliceSource(shared, 3);
    REQUIRE(s3->bitSize() == a.bitSize() - 3);
    for (BitPos p = 0; p < s3->bitSize(); p += 7) CHECK(readBit(*s3, p) == readBit(a, p + 3));
    CHECK(sliceSource(shared, 0) == shared);
}
