// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Bch.h"
#include "coding/Crc.h"
#include "coding/ReedSolomon.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd::coding;

TEST_CASE("CRC presets give their standard check values", "[coding][crc]") {
    const std::string text = "123456789";
    for (const CrcParams& p : crcPresets()) {
        INFO(p.name);
        CHECK(crcBytes(p, reinterpret_cast<const std::uint8_t*>(text.data()), text.size()) == p.check);
    }
}

TEST_CASE("CRC finder recovers the parameters from frames", "[coding][crc]") {
    std::mt19937 rng(4);
    auto make = [&](const CrcParams& p, CrcFieldOrder order, std::size_t bits) {
        std::vector<CrcSample> samples;
        for (int i = 0; i < 12; ++i) {
            CrcSample s;
            for (std::size_t k = 0; k < bits; ++k) s.data.push_back(rng() & 1);
            s.crc = applyFieldOrder(crcBits(p, s.data.data(), s.data.size()), p.width, order);
            samples.push_back(std::move(s));
        }
        return samples;
    };
    const auto& presets = crcPresets();
    auto byName = [&](const std::string& n) {
        for (const auto& p : presets) if (p.name.rfind(n, 0) == 0) return p;
        FAIL(n);
        return presets.front();
    };
    SECTION("CRC-16/X-25 stored little endian, exhaustive search") {
        const auto samples = make(byName("CRC-16/X-25"), CrcFieldOrder::ByteSwapped, 96);
        const auto found = findCrc(samples, 16);
        REQUIRE_FALSE(found.empty());
        CHECK(found.front().matches == samples.size());
        CHECK(found.front().preset.rfind("CRC-16/X-25", 0) == 0);
        CHECK(found.front().order == CrcFieldOrder::ByteSwapped);
    }
    SECTION("Unusual 12-bit CRC over 37 bits") {
        CrcParams p{"custom", 12, 0x80F, 0, false, false, 0x5A5, 0};
        const auto samples = make(p, CrcFieldOrder::Normal, 37);
        const auto found = findCrc(samples, 12);
        REQUIRE_FALSE(found.empty());
        CHECK(found.front().matches == samples.size());
        CHECK(found.front().params.poly == 0x80F);
        // Another init/xorOut pair can be equivalent; it must reproduce every CRC.
        for (const auto& s : samples) CHECK(crcBits(found.front().params, s.data.data(), s.data.size()) == s.crc);
    }
    SECTION("CRC-32 from the list of known polynomials") {
        const auto samples = make(byName("CRC-32 ("), CrcFieldOrder::Normal, 200);
        const auto found = findCrc(samples, 32);
        REQUIRE_FALSE(found.empty());
        CHECK(found.front().preset.rfind("CRC-32 (", 0) == 0);
    }
}

TEST_CASE("Reed-Solomon corrects up to t symbol errors", "[coding][rs]") {
    std::mt19937 rng(8);
    for (const RsParams& p : rsPresets()) {
        INFO(p.name);
        ReedSolomon rs(p);
        const unsigned t = p.parity / 2;
        const unsigned mask = (1u << p.symbolBits) - 1;
        for (int trial = 0; trial < 20; ++trial) {
            std::vector<std::uint16_t> data(rs.dataSymbols());
            for (auto& d : data) d = static_cast<std::uint16_t>(rng() & mask);
            const auto cw = rs.encode(data);
            auto rx = cw;
            const unsigned errors = trial % (t + 1);
            std::vector<unsigned> pos(p.length);
            for (unsigned i = 0; i < p.length; ++i) pos[i] = i;
            std::shuffle(pos.begin(), pos.end(), rng);
            for (unsigned e = 0; e < errors; ++e) rx[pos[e]] ^= static_cast<std::uint16_t>(1 + rng() % mask);
            CHECK(rs.decode(rx) == static_cast<int>(errors));
            CHECK(rx == cw);
        }
        // t + 1 errors are detected (or, rarely, miscorrected), never reported as fewer.
        std::vector<std::uint16_t> data(rs.dataSymbols(), 7);
        auto rx = rs.encode(data);
        for (unsigned e = 0; e <= t; ++e) rx[e * 3] ^= 1;
        CHECK(rs.decode(rx) != 0);
    }
}

TEST_CASE("BCH generator polynomials match the published ones", "[coding][bch]") {
    auto mask = [](const std::vector<std::uint8_t>& g) {
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < g.size(); ++i) v |= std::uint64_t{g[i]} << i;
        return v;
    };
    CHECK(mask(bchGenerator(4, 2, 0x13)) == 0x1D1);   // (15,7)
    CHECK(mask(bchGenerator(4, 3, 0x13)) == 0x537);   // (15,5)
    CHECK(mask(bchGenerator(5, 2, 0x25)) == 0x769);   // (31,21), POCSAG
    CHECK(mask(bchGenerator(6, 2, 0x43)) == 012471);  // (63,51)
    CHECK(mask(bchGenerator(3, 1, 0xB)) == 0xB);      // Hamming (7,4)
    CHECK(mask(parseGenerator("x^11 + x^10 + x^6 + x^5 + x^4 + x^2 + 1")) == 0xC75);
    CHECK(mask(parseGenerator("0xC75")) == 0xC75);
    CHECK(parseGenerator("x^2 + y").empty());
}

TEST_CASE("Block codes correct up to t bit errors", "[coding][bch]") {
    std::mt19937 rng(3);
    for (const BlockCodeParams& p : blockCodePresets()) {
        INFO(p.name);
        BlockCode code(p);
        CHECK(code.dataBits() + p.gen.size() - 1 == p.n);
        for (int trial = 0; trial < 30; ++trial) {
            std::vector<std::uint8_t> msg(code.dataBits());
            for (auto& b : msg) b = rng() & 1;
            const auto cw = code.encode(msg);
            CHECK(std::equal(msg.begin(), msg.end(), cw.begin())); // systematic
            auto rx = cw;
            const unsigned errors = trial % (p.t + 1);
            std::vector<unsigned> pos(code.codeBits());
            for (unsigned i = 0; i < pos.size(); ++i) pos[i] = i;
            std::shuffle(pos.begin(), pos.end(), rng);
            for (unsigned e = 0; e < errors; ++e) rx[pos[e]] ^= 1;
            CHECK(code.decode(rx) == static_cast<int>(errors));
            CHECK(rx == cw);
        }
        if (p.extended) { // t + 1 errors are detected
            std::vector<std::uint8_t> msg(code.dataBits(), 1);
            auto rx = code.encode(msg);
            for (unsigned e = 0; e <= p.t; ++e) rx[e * 2] ^= 1;
            CHECK(code.decode(rx) == -1);
        }
    }
    // Shortened code: BCH (31,21) shortened to (25,15).
    BlockCodeParams s = blockCodePresets()[8];
    s.n = 25;
    s.extended = false;
    BlockCode code(s);
    CHECK(code.dataBits() == 15);
    std::vector<std::uint8_t> msg(15, 0);
    msg[3] = msg[14] = 1;
    auto rx = code.encode(msg);
    const auto cw = rx;
    rx[0] ^= 1;
    rx[24] ^= 1;
    CHECK(code.decode(rx) == 2);
    CHECK(rx == cw);
}
