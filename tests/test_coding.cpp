// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Convolutional.h"
#include "coding/Lfsr.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd::coding;

namespace {
std::vector<std::uint8_t> randomBits(std::size_t n, unsigned seed) {
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> v(n);
    for (auto& b : v) {
        b = static_cast<std::uint8_t>(rng() & 1);
    }
    return v;
}
} // namespace

TEST_CASE("Polynomial parsing and formatting", "[coding][lfsr]") {
    auto p = parsePolynomial("x^7 + x^4 + 1");
    REQUIRE(p);
    CHECK(p->taps == std::vector<unsigned>{4, 7});
    CHECK(p->degree() == 7);
    CHECK(formatPolynomial(*p) == "x^7 + x^4 + 1");
    CHECK(parsePolynomial("1+x14+x^15")->taps == std::vector<unsigned>{14, 15});
    CHECK(parsePolynomial("x + 1")->taps == std::vector<unsigned>{1});
    CHECK(parsePolynomial("15 14 0")->taps == std::vector<unsigned>{14, 15});
    CHECK(parsePolynomial("15,14,0")->taps == parsePolynomial("x^15 + x^14 + 1")->taps);
    CHECK(parsePolynomial("[7 4 0]")->taps == std::vector<unsigned>{4, 7});
    CHECK_FALSE(parsePolynomial("0"));
    CHECK_FALSE(parsePolynomial("15 99 0"));
    CHECK_FALSE(parsePolynomial("15 a 0"));
    std::string err;
    CHECK_FALSE(parsePolynomial("x^7 + x^4", &err)); // no constant term
    CHECK_FALSE(parsePolynomial("y^3+1", &err));
    CHECK(parseSeed("1011101", 7)->size() == 7);
    CHECK(parseSeed("0x5D", 7) == parseSeed("1011101", 7));
    CHECK_FALSE(parseSeed("101", 7, &err));
}

TEST_CASE("Additive scrambler: scrambling twice restores the data", "[coding][lfsr]") {
    const auto poly = *parsePolynomial("x^7 + x^4 + 1");
    const auto seed = *parseSeed("1011101", 7);
    const auto data = randomBits(1000, 1);
    Scrambler s(poly, Scrambler::Type::Additive, false, seed);
    Scrambler d(poly, Scrambler::Type::Additive, true, seed);
    std::vector<std::uint8_t> scrambled, back;
    for (auto b : data) {
        scrambled.push_back(s.process(b));
    }
    CHECK(scrambled != data);
    for (auto b : scrambled) {
        back.push_back(d.process(b));
    }
    CHECK(back == data);
}

TEST_CASE("PRBS7 has period 127", "[coding][lfsr]") {
    // Scrambling zeros with the all-ones seed outputs the maximal-length sequence.
    Scrambler prbs(*parsePolynomial("x^7 + x^6 + 1"), Scrambler::Type::Additive, false, *parseSeed("1111111", 7));
    std::vector<std::uint8_t> seq;
    for (int i = 0; i < 254; ++i) {
        seq.push_back(prbs.process(false));
    }
    CHECK(std::equal(seq.begin(), seq.begin() + 127, seq.begin() + 127));
    int ones = 0;
    for (int i = 0; i < 127; ++i) {
        ones += seq[i];
    }
    CHECK(ones == 64); // m-sequence balance
}

TEST_CASE("Multiplicative descrambler synchronizes by itself", "[coding][lfsr]") {
    const auto poly = *parsePolynomial("x^23 + x^18 + 1");
    const auto data = randomBits(2000, 2);
    Scrambler s(poly, Scrambler::Type::Multiplicative, false, std::vector<std::uint8_t>(23, 0));
    std::vector<std::uint8_t> scrambled;
    for (auto b : data) {
        scrambled.push_back(s.process(b));
    }
    // Descrambler starts with a wrong (random) state: only the first 23 bits may be wrong.
    Scrambler d(poly, Scrambler::Type::Multiplicative, true, randomBits(23, 3));
    std::vector<std::uint8_t> back;
    for (auto b : scrambled) {
        back.push_back(d.process(b));
    }
    CHECK(std::equal(back.begin() + 23, back.end(), data.begin() + 23));
}

TEST_CASE("Berlekamp-Massey finds the scrambler polynomial", "[coding][lfsr]") {
    for (const char* text : {"x^7 + x^4 + 1", "x^15 + x^14 + 1", "x^8 + x^7 + x^5 + x^3 + 1"}) {
        const auto poly = *parsePolynomial(text);
        Scrambler gen(poly, Scrambler::Type::Additive, false, std::vector<std::uint8_t>(poly.degree(), 1));
        std::vector<std::uint8_t> seq;
        for (int i = 0; i < 500; ++i) {
            seq.push_back(gen.process(false));
        }
        const LfsrFit fit = berlekampMassey(seq);
        CHECK(fit.complexity == poly.degree());
        CHECK(formatPolynomial(fit.polynomial) == text);
    }
    CHECK(berlekampMassey(randomBits(400, 9)).complexity >= 190); // random data has no short LFSR
}

TEST_CASE("Any L bits of an LFSR sequence give the seed", "[coding][lfsr]") {
    std::mt19937_64 rng(5);
    for (const char* text : {"x^7 + x^4 + 1", "x^15 + x^14 + 1", "x^23 + x^18 + 1", "x^8 + x^7 + x^5 + x^3 + 1", "x^64 + x^63 + x^61 + x^60 + 1"}) {
        const auto poly = *parsePolynomial(text);
        const unsigned L = poly.degree();
        const std::uint64_t seed = (L >= 64 ? rng() : rng() & ((std::uint64_t{1} << L) - 1)) | 1;
        // The generator's own output (an additive scrambler on zeros) ...
        Scrambler gen(poly, Scrambler::Type::Additive, false, seedFromRegister(seed, L));
        std::vector<std::uint8_t> seq;
        for (int i = 0; i < 3000; ++i) seq.push_back(gen.process(false));
        CHECK(lfsrSequence(poly, seed, seq.size()) == seq);
        // ... and the seed again from windows anywhere in it.
        for (std::uint64_t at : {0, 1, 61, 1234, 2900}) {
            INFO(text << " at " << at);
            CHECK(seedForWindow(poly, seq.data() + at, at) == seed);
            CHECK(backStepMap(poly, at + L)(windowRegister(poly, seq.data() + at)) == seed);
        }
    }
}

TEST_CASE("Convolutional code parsing and impulse response", "[coding][viterbi]") {
    std::string err;
    auto code = parseCode("171, 133", "", "", &err);
    REQUIRE(code);
    CHECK(code->K == 7);
    CHECK(code->n() == 2);
    CHECK(code->symbolsPerPeriod() == 2);
    // Impulse: a single 1 followed by zeros reproduces the generator taps (MSB first), interleaved.
    ConvEncoder enc(*code);
    std::vector<std::uint8_t> out;
    enc.encode(true, out);
    for (int i = 0; i < 6; ++i) {
        enc.encode(false, out);
    }
    std::string g0, g1;
    for (std::size_t i = 0; i < out.size(); i += 2) {
        g0 += static_cast<char>('0' + out[i]);
        g1 += static_cast<char>('0' + out[i + 1]);
    }
    CHECK(g0 == "1111001"); // 171 octal
    CHECK(g1 == "1011011"); // 133 octal

    auto punct = parseCode("171 133", "101, 110", "", &err);
    REQUIRE(punct);
    CHECK(punct->period() == 3);
    CHECK(punct->symbolsPerPeriod() == 4); // rate 3/4
    CHECK_FALSE(parseCode("171", "", "", &err));
    CHECK_FALSE(parseCode("171,139", "", "", &err)); // 9 is not octal
    CHECK_FALSE(parseCode("171,133", "10,1", "", &err));
}

namespace {
/// Encodes, flips every `errorEvery`-th coded bit, decodes; returns the number of wrong decoded bits.
std::size_t roundTrip(const ConvCode& code, std::size_t n, std::size_t errorEvery, bool soft = false,
                      bool terminated = false) {
    auto data = randomBits(n, 7);
    if (terminated) {
        data.insert(data.end(), code.K - 1, 0);
    }
    ConvEncoder enc(code);
    std::vector<std::uint8_t> coded;
    for (auto b : data) {
        enc.encode(b, coded);
    }
    for (std::size_t i = errorEvery / 2; errorEvery && i < coded.size(); i += errorEvery) {
        coded[i] ^= 1;
    }
    ViterbiDecoder::Options o;
    o.soft = soft;
    ViterbiDecoder dec(code, o);
    std::vector<std::uint8_t> out;
    for (auto c : coded) {
        dec.push(soft ? static_cast<std::uint8_t>(c ? 200 : 55) : c, out);
    }
    dec.finish(out, terminated);
    if (terminated) {
        data.resize(n);
    }
    REQUIRE(out.size() == data.size());
    std::size_t wrong = 0;
    for (std::size_t i = 0; i < data.size(); ++i) {
        wrong += out[i] != data[i];
    }
    return wrong;
}
} // namespace

TEST_CASE("Viterbi corrects channel errors", "[coding][viterbi]") {
    const auto k7 = *parseCode("171,133", "", "");
    CHECK(roundTrip(k7, 5000, 0) == 0);
    CHECK(roundTrip(k7, 5000, 25) == 0);  // 4% bit errors, spread out
    CHECK(roundTrip(k7, 5000, 25, true) == 0);
    CHECK(roundTrip(k7, 3000, 30, false, true) == 0);

    const auto gsm = *parseCode("23,33", "", "");
    CHECK(gsm.K == 5);
    CHECK(roundTrip(gsm, 4000, 40) == 0);

    const auto r34 = *parseCode("171,133", "101,110", "");
    CHECK(roundTrip(r34, 6000, 0) == 0);
    CHECK(roundTrip(r34, 6000, 80) == 0);

    const auto ccsds = *parseCode("171,133", "", "01"); // inverted second output
    CHECK(roundTrip(ccsds, 3000, 30) == 0);

    const auto r13 = *parseCode("557,663,711", "", "");
    CHECK(r13.K == 9);
    CHECK(roundTrip(r13, 3000, 12) == 0);
}

#include "coding/Gf2.h"

namespace {
std::vector<std::uint64_t> row(const std::string& bits) {
    std::vector<std::uint64_t> w((bits.size() + 63) / 64, 0);
    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (bits[i] == '1') {
            w[i / 64] |= std::uint64_t{1} << (i % 64);
        }
    }
    return w;
}
} // namespace

TEST_CASE("GF(2) elimination keeps column order and finds dependent columns", "[coding][gf2]") {
    // Columns: c0, c1, c2 = c0^c1, c3 always 0, c4 independent, c5 = c1^c4
    Gf2Elimination g(6);
    for (const char* r : {"101000", "011001", "000011", "110010", "011001"}) {
        g.addRow(row(r).data());
    }
    g.reduce();
    CHECK(g.rank() == 3);
    CHECK(g.pivotColumns() == std::vector<std::size_t>{0, 1, 4});
    CHECK(g.relation(2) == std::vector<std::size_t>{0, 1});
    CHECK(g.relation(3).empty());
    CHECK(g.relation(5) == std::vector<std::size_t>{1, 4});
}

TEST_CASE("GF(2) elimination finds parity bits of a code over many rows", "[coding][gf2]") {
    // 70-bit rows: 64 random data bits + 6 parity bits over fixed subsets (crosses a word boundary).
    std::mt19937_64 rng(4);
    Gf2Elimination g(70);
    for (int i = 0; i < 500; ++i) {
        std::vector<std::uint64_t> r(2, 0);
        r[0] = rng();
        for (int p = 0; p < 6; ++p) {
            const std::uint64_t subset = 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(p + 1);
            r[1] |= static_cast<std::uint64_t>(std::popcount(r[0] & subset) & 1) << p;
        }
        g.addRow(r.data());
    }
    g.reduce();
    CHECK(g.rank() == 64);
    for (std::size_t p = 0; p < 6; ++p) {
        CHECK_FALSE(g.isPivot(64 + p));
        // The relation must be exactly the subset of data bits.
        const std::uint64_t subset = 0x9E3779B97F4A7C15ull * (p + 1);
        std::uint64_t got = 0;
        for (std::size_t c : g.relation(64 + p)) {
            got |= std::uint64_t{1} << c;
        }
        CHECK(got == subset);
    }
}
