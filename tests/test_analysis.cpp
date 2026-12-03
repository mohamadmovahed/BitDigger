// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Analysis.h"
#include "core/FrameFinder.h"
#include "core/Randomness.h"
#include "core/Compressed.h"
#include "core/Timestamps.h"
#include <catch2/catch_approx.hpp>
#include "core/BitWriter.h"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <map>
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

#include "core/BitEdit.h"

TEST_CASE("Editable copy: overwrite, insert, delete, undo and redo", "[edit]") {
    std::vector<std::uint8_t> bytes(64);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(i * 29 + 3);
    const MemorySource original(bytes);
    EditableSource e(original, "copy");
    REQUIRE(e.bitSize() == 512);
    auto same = [&](BitPos from, BitPos origFrom, std::uint64_t n) {
        for (std::uint64_t i = 0; i < n; ++i) {
            if (readBit(e, from + i) != readBit(original, origFrom + i)) return false;
        }
        return true;
    };

    // Invert bits 10..29 and 100..104 in one step.
    const auto ranges = mergeRanges({{100, 5}, {10, 15}, {20, 10}});
    REQUIRE(ranges == std::vector<DiffRun>{{10, 20}, {100, 5}});
    e.apply("Invert", invertEdits(e, ranges));
    for (BitPos p = 0; p < 512; ++p) {
        const bool flipped = (p >= 10 && p < 30) || (p >= 100 && p < 105);
        REQUIRE(readBit(e, p) == (readBit(original, p) != flipped));
    }
    CHECK(e.editedRanges() == ranges);
    CHECK(bytes == std::vector<std::uint8_t>(original.data(), original.data() + 64)); // the original stays

    // Insert 13 bits at 3 (unaligned): everything after moves.
    Bits ins;
    REQUIRE(parseBits("1 0110 0111 0001", ins, false));
    REQUIRE(ins.size == 13);
    e.apply("Insert", {{3, 0, ins, {}}});
    CHECK(e.bitSize() == 525);
    CHECK(Bits::read(e, 3, 13) == ins);
    CHECK(same(0, 0, 3));
    CHECK(same(30 + 13, 30, 70));
    CHECK(e.editedRanges() == std::vector<DiffRun>{{3, 13}, {23, 20}, {113, 5}});

    // Delete two ranges (last first).
    e.apply("Delete", deleteEdits({{0, 2}, {200, 100}}));
    CHECK(e.bitSize() == 423);
    CHECK(e.deletionPoints() == std::vector<BitPos>{0, 198});

    // Undo all, back to the original bits; redo all.
    const Bits afterAll = Bits::read(e, 0, e.bitSize());
    CHECK(e.undoLabel() == "Delete");
    e.undo();
    CHECK(e.bitSize() == 525);
    e.undo();
    e.undo();
    CHECK_FALSE(e.canUndo());
    CHECK(e.bitSize() == 512);
    CHECK(same(0, 0, 512));
    CHECK(e.editedRanges().empty());
    CHECK(e.redoLabel() == "Invert");
    e.redo();
    e.redo();
    e.redo();
    CHECK(Bits::read(e, 0, e.bitSize()) == afterAll);
    CHECK(e.deletionPoints() == std::vector<BitPos>{0, 198});

    // A new edit clears redo; fill and overwrite past the end is clipped.
    e.undo();
    e.apply("Set", fillEdits({{0, 8}}, true));
    CHECK_FALSE(e.canRedo());
    CHECK(readBits(e, 0, 8) == 0xFF);
    e.apply("Write", {{520, 100, Bits::filled(false, 4), {}}});
    CHECK(e.bitSize() == 524);

    // Hex parsing and repeating.
    Bits hex;
    REQUIRE(parseBits("0xA5_f", hex, false));
    CHECK(hex.size == 12);
    CHECK(hex.word(0, 12) == 0xA5F);
    CHECK(Bits::repeated(hex, 30).word(0, 30) == ((0xA5FA5FULL << 6) | 0x29));
    CHECK_FALSE(parseBits("012", hex, false));
    CHECK_FALSE(parseBits("xyz", hex, true));
}

#include "core/Audio.h"

TEST_CASE("G.711 and PCM audio decoding", "[audio]") {
    // Known G.711 values.
    CHECK(alawToLinear(0xD5) == 8);
    CHECK(alawToLinear(0x55) == -8);
    CHECK(alawToLinear(0xAA) == 32256);
    CHECK(alawToLinear(0x2A) == -32256);
    CHECK(mulawToLinear(0xFF) == 0);
    CHECK(mulawToLinear(0x80) == 32124);
    CHECK(mulawToLinear(0x00) == -32124);
    // Every code survives decode then encode.
    for (int c = 0; c < 256; ++c) {
        CHECK(linearToAlaw(alawToLinear(static_cast<std::uint8_t>(c))) == c);
        if (c != 0x7F) CHECK(linearToMulaw(mulawToLinear(static_cast<std::uint8_t>(c))) == c); // 0x7F and 0xFF are both 0
    }
    // Encoding is monotonic around zero and close to the input.
    for (int v = -32768; v < 32768; v += 97) {
        const auto s = static_cast<std::int16_t>(v);
        CHECK(std::abs(alawToLinear(linearToAlaw(s)) - v) <= std::max(16, std::abs(v) / 16));
        CHECK(std::abs(mulawToLinear(linearToMulaw(s)) - v) <= std::max(16, std::abs(v) / 14));
    }

    // PCM of several widths, byte orders and bit orders round-trips through encodeSample / decodeSample.
    for (AudioEncoding enc : {AudioEncoding::SignedPcm, AudioEncoding::UnsignedPcm}) {
        for (unsigned bits : {8u, 12u, 16u, 24u, 32u}) {
            for (bool le : {false, true}) {
                for (bool rev : {false, true}) {
                    AudioFormat f;
                    f.encoding = enc;
                    f.bitsPerSample = bits;
                    f.littleEndian = le;
                    f.reverseBits = rev;
                    for (int v : {0, 256, -256, 32512, -32768, 12800}) {
                        CHECK(decodeSample(encodeSample(static_cast<std::int16_t>(v), f), f) == v);
                    }
                }
            }
        }
    }
    AudioFormat le16;
    le16.littleEndian = true;
    CHECK(decodeSample(0x3412, le16) == 0x1234);
    AudioFormat u8;
    u8.encoding = AudioEncoding::UnsignedPcm;
    u8.bitsPerSample = 8;
    CHECK(decodeSample(0x80, u8) == 0);
    CHECK(decodeSample(0x00, u8) == -32768);

    // A TDM-like stream: rows of 24 bits, an A-law sample in bits 8..15 of each row.
    BitWriter w;
    std::vector<std::int16_t> want;
    for (int i = 0; i < 100; ++i) {
        const auto code = static_cast<std::uint8_t>(i * 7);
        want.push_back(alawToLinear(code));
        w.writeBits(0xAB, 8);
        w.writeBits(code, 8);
        w.writeBits(0xCD, 8);
    }
    const auto src = w.finish("tdm");
    std::vector<DiffRun> ranges;
    for (int i = 0; i < 100; ++i) ranges.push_back({static_cast<BitPos>(i * 24 + 8), 8});
    AudioFormat alaw;
    alaw.encoding = AudioEncoding::ALaw;
    alaw.bitsPerSample = 8;
    AudioData audio = decodeAudio(*src, ranges, alaw, 1'000'000);
    CHECK(audio.samples == want);
    CHECK(streamToDataBit(ranges, 17) == 2 * 24 + 8 + 1);
    // Slots: 12-bit samples in 16-bit slots across ranges, two channels, limited frames.
    AudioFormat slot;
    slot.bitsPerSample = 4;
    slot.slotBits = 6;
    slot.channels = 2;
    audio = decodeAudio(*src, {{0, 2400}}, slot, 10);
    CHECK(audio.truncated);
    CHECK(audio.frames() == 10);
    CHECK(audio.samples[0] == static_cast<std::int16_t>(-6 * 4096)); // 1010 -> -6
    CHECK(audio.samples[1] == static_cast<std::int16_t>(-4 * 4096)); // bits 6..9: 11 of 0xAB, 00 of 0x00 -> -4
    CHECK(slot.check().empty());
    slot.slotBits = 3;
    CHECK_FALSE(slot.check().empty());

    // WAV header and resampling.
    AudioData tone;
    tone.sampleRate = 8000;
    tone.samples = {0, 1000, 2000, 3000};
    const auto wav = wavFile(tone);
    REQUIRE(wav.size() == 44 + 8);
    CHECK(std::string(wav.begin(), wav.begin() + 4) == "RIFF");
    CHECK(wav[24] == 0x40); // 8000 = 0x1F40
    CHECK(wav[25] == 0x1F);
    CHECK(wav[44 + 2] == 0xE8); // 1000 little-endian
    const AudioData up = resample(tone, 16000);
    CHECK(up.samples.size() == 8);
    CHECK(up.samples[1] == 500);
}

#include "core/Autocorrelation.h"

TEST_CASE("Autocorrelation of bits as -1 / +1", "[autocorr]") {
    // A random 100-bit frame repeated: peaks at multiples of 100, near zero elsewhere.
    std::mt19937 rng(7);
    std::vector<int> frame(100);
    for (int& b : frame) b = static_cast<int>(rng() & 1);
    BitWriter w;
    for (int rep = 0; rep < 300; ++rep) for (int b : frame) w.writeBit(b != 0);
    const auto src = w.finish("p");
    const PackedBits bits = packBits(*src, {{0, src->bitSize()}}, ~std::uint64_t{0});
    REQUIRE(bits.size == 30000);
    for (std::uint64_t i = 0; i < 30000; i += 997) CHECK(bits.at(i) == readBit(*src, i));
    JobControl c;
    const auto r = autocorrelation(bits, 350, c, 3);
    REQUIRE(r.size() == 351);
    CHECK(r[0] == 1.0);
    CHECK(r[100] == 1.0);
    CHECK(r[300] == 1.0);
    for (int k = 1; k < 100; ++k) CHECK(std::abs(r[static_cast<std::size_t>(k)]) < 0.45);
    // Against the direct sum, for odd lags too.
    for (std::uint64_t k : {1ull, 63ull, 64ull, 65ull, 127ull, 333ull}) {
        double sum = 0;
        for (std::uint64_t i = 0; i + k < bits.size; ++i) sum += (bits.at(i) ? 1 : -1) * (bits.at(i + k) ? 1 : -1);
        CHECK(std::abs(r[k] - sum / static_cast<double>(bits.size - k)) < 1e-12);
    }
    // All ones: +1 at every lag (bias-free form: a constant still correlates fully). Alternating: -1 / +1.
    BitWriter alt;
    for (int i = 0; i < 1000; ++i) alt.writeBit(i & 1);
    const auto a = alt.finish("a");
    const auto ra = autocorrelation(packBits(*a, {{0, 1000}}, 1000), 4, c);
    CHECK(ra[1] == -1.0);
    CHECK(ra[2] == 1.0);
    // Removing the mean: 75 % ones random data sits near 0.25 without it, near 0 with it; checked by the direct sum.
    std::mt19937 rng2(11);
    BitWriter biased;
    for (int i = 0; i < 20000; ++i) biased.writeBit(rng2() % 4 != 0);
    const auto bsrc = biased.finish("b");
    const PackedBits bb = packBits(*bsrc, {{0, 20000}}, 20000);
    const auto plain = autocorrelation(bb, 50, c);
    const auto centred = autocorrelation(bb, 50, c, 2, true);
    CHECK(std::abs(plain[37] - 0.25) < 0.05);
    CHECK(std::abs(centred[37]) < 0.05);
    CHECK(std::abs(centred[0] - 1.0) < 1e-9);
    double m = 0;
    for (std::uint64_t i = 0; i < bb.size; ++i) m += bb.at(i) ? 1 : -1;
    m /= static_cast<double>(bb.size);
    for (std::uint64_t k : {1ull, 37ull, 50ull}) {
        double sum = 0;
        for (std::uint64_t i = 0; i + k < bb.size; ++i) sum += ((bb.at(i) ? 1 : -1) - m) * ((bb.at(i + k) ? 1 : -1) - m);
        CHECK(std::abs(centred[k] - sum / (static_cast<double>(bb.size - k) * (1 - m * m))) < 1e-9);
    }
    // FFT and direct give the same values (also near the end, lag close to N, and with the mean removed).
    for (std::uint64_t lag : {5ull, 700ull, 5000ull, 19999ull}) {
        INFO("max lag " << lag);
        const auto d = autocorrelation(bb, lag, c, 3, false, AutocorrMethod::Direct);
        const auto f = autocorrelation(bb, lag, c, 3, false, AutocorrMethod::Fft);
        REQUIRE(d.size() == f.size());
        for (std::size_t k = 0; k < d.size(); ++k) REQUIRE(d[k] == f[k]); // exact: the sums are rounded to integers
        const auto dm = autocorrelation(bb, lag, c, 2, true, AutocorrMethod::Direct);
        const auto fm = autocorrelation(bb, lag, c, 2, true, AutocorrMethod::Fft);
        for (std::size_t k = 0; k < dm.size(); ++k) REQUIRE(dm[k] == fm[k]);
    }
    CHECK(autocorrelation(bits, 350, c, 4, false, AutocorrMethod::Fft) == r);
    CHECK(chooseAutocorrMethod(1'000'000, 8) == AutocorrMethod::Direct);
    CHECK(chooseAutocorrMethod(1'000'000, 100'000) == AutocorrMethod::Fft);
    // Ranges are joined; maxBits cuts.
    const PackedBits part = packBits(*src, {{5, 10}, {200, 7}}, 12);
    CHECK(part.size == 12);
    CHECK(part.at(10) == readBit(*src, 200));
}

TEST_CASE("Frame structure: period, start and sync word", "[analysis][frames]") {
    std::mt19937 rng(11);
    std::vector<std::uint8_t> bytes;
    for (int i = 0; i < 23; ++i) bytes.push_back(static_cast<std::uint8_t>(rng())); // junk before the first frame
    for (int f = 0; f < 300; ++f) {
        for (std::uint8_t b : {0x1A, 0xCF, 0xFC, 0x1D}) bytes.push_back(b);        // CCSDS ASM
        bytes.push_back(static_cast<std::uint8_t>(f));                             // counter
        for (int i = 0; i < 123; ++i) bytes.push_back(static_cast<std::uint8_t>(rng()));
    }
    MemorySource src(bytes);
    JobControl control;
    const auto found = findFrameStructure(src, FrameFinderOptions{}, control);
    REQUIRE_FALSE(found.empty());
    const FrameCandidate& c = found.front();
    CHECK(c.period == 1024);
    CHECK(c.shift == 23 * 8);
    REQUIRE(c.sync.size() >= 32);
    CHECK(c.sync.substr(0, 32) == "00011010110011111111110000011101");
    CHECK(c.syncHits > 0.99);
    CHECK(c.confidence > 0.8);

    // Random bits: nothing.
    std::vector<std::uint8_t> noise(100000);
    for (auto& b : noise) b = static_cast<std::uint8_t>(rng());
    MemorySource random(noise);
    CHECK(findFrameStructure(random, FrameFinderOptions{}, control).empty());
}

namespace {
std::vector<std::uint8_t> bitsOf(const char* text) {
    std::vector<std::uint8_t> v;
    for (const char* c = text; *c; ++c) v.push_back(static_cast<std::uint8_t>(*c == '1'));
    return v;
}
} // namespace

TEST_CASE("NIST SP 800-22 tests match the worked examples", "[analysis][randomness]") {
    using Catch::Approx;
    CHECK(nist::monobit(bitsOf("1011010101")) == Approx(0.527089).epsilon(1e-5));
    CHECK(nist::blockFrequency(bitsOf("0110011010"), 3) == Approx(0.801252).epsilon(1e-5));
    CHECK(nist::runs(bitsOf("1001101011")) == Approx(0.147232).epsilon(1e-5));
    CHECK(nist::cumulativeSums(bitsOf("1011010111"), true) == Approx(0.4116588).epsilon(1e-5));
    CHECK(nist::approximateEntropy(bitsOf("0100110101"), 3) == Approx(0.261961).epsilon(1e-5));
    const auto [p1, p2] = nist::serial(bitsOf("0011011101"), 3);
    CHECK(p1 == Approx(0.808792).epsilon(1e-5));
    CHECK(p2 == Approx(0.670320).epsilon(1e-5));
    CHECK(nist::linearComplexityOf(bitsOf("1101011110001").data(), 13) == 4);
    CHECK(nist::igamc(1, 1) == Approx(std::exp(-1.0)));
}

TEST_CASE("Randomness tests: random passes, an LFSR and text fail", "[analysis][randomness]") {
    std::mt19937_64 rng(42);
    std::vector<std::uint8_t> bytes(250000);
    for (auto& b : bytes) b = static_cast<std::uint8_t>(rng());
    MemorySource random(bytes);
    JobControl c;
    const auto good = randomnessTests(random, 0, random.bitSize(), c);
    INFO(good.verdict());
    CHECK(good.failed() <= 1);
    CHECK(good.tests.size() == 9);

    // A PRBS-15 passes the simple tests but its linear complexity is 15.
    std::vector<std::uint8_t> prbs(250000);
    std::uint16_t reg = 0x7FFF;
    for (auto& b : prbs) {
        std::uint8_t v = 0;
        for (int k = 0; k < 8; ++k) {
            const int bit = ((reg >> 14) ^ (reg >> 13)) & 1;
            reg = static_cast<std::uint16_t>(((reg << 1) | bit) & 0x7FFF);
            v = static_cast<std::uint8_t>((v << 1) | bit);
        }
        b = v;
    }
    MemorySource lfsr(prbs);
    const auto bad = randomnessTests(lfsr, 0, lfsr.bitSize(), c);
    const auto lc = std::find_if(bad.tests.begin(), bad.tests.end(), [](const RandomnessTest& t) { return t.name.rfind("Linear", 0) == 0; });
    REQUIRE(lc != bad.tests.end());
    CHECK_FALSE(lc->passed());

    std::string text;
    while (text.size() < 200000) text += "The quick brown fox jumps over the lazy dog. ";
    MemorySource ascii(std::vector<std::uint8_t>(text.begin(), text.end()));
    const auto plain = randomnessTests(ascii, 0, ascii.bitSize(), c);
    CHECK(plain.failed() >= 3);
    CHECK(plain.verdict().rfind("not random", 0) == 0);
}

namespace {
std::vector<std::uint8_t> fromHex(const char* hex) {
    std::vector<std::uint8_t> out;
    for (const char* c = hex; c[0] && c[1]; c += 2) out.push_back(static_cast<std::uint8_t>(std::stoi(std::string(c, 2), nullptr, 16)));
    return out;
}
std::vector<std::uint8_t> sampleText() {
    std::string t;
    for (int i = 0; i < 40; ++i) t += "BitDigger finds compressed data. ";
    std::vector<std::uint8_t> v(t.begin(), t.end());
    for (int i = 0; i < 256; ++i) v.push_back(static_cast<std::uint8_t>(i));
    return v;
}
// Made with Python's zlib, gzip and zipfile modules.
const char* kZlib9 =
    "78DA73CA2C71C94C4F4F2D5248CBCC4B295648CECF2D284A2D2E4E4D5148492C49D453701A5530AA6054C1A88291AD808191"
    "899985958D9D83938B9B87978F5F4050485844544C5C42524A5A46564E5E4151495945554D5D43534B5B47574FDFC0D0C8D8"
    "C4D4CCDCC2D2CADAC6D6CEDEC1D1C9D9C5D5CDDDC3D3CBDBC7D7CF3F2030283824342C3C22322A3A26362E3E213129392535"
    "2D3D23332B3B27372FBFA0B0A8B8A4B4ACBCA2B2AABAA6B6AEBEA1B1A9B9A5B5ADBDA3B3ABBBA7B7AF7FC2C44993A74C9D36"
    "7DC6CC59B3E7CC9D377FC1C2458B972C5DB67CC5CA55ABD7AC5DB77EC3C64D9BB76CDDB67DC7CE5DBBF7ECDDB7FFC0C14387"
    "8F1C3D76FCC4C953A7CF9C3D77FEC2C54B97AF5CBD76FDC6CD5BB7EFDCBD77FFC1C3478F9F3C7DF6FCC5CB57AFDFBC7DF7FE"
    "C3C74F9FBF7CFDF6FDC7CF5FBFFFFCFDF71F006C055FEF";
const char* kZlibStored = "7801011100EEFF73746F72656420626C6F636B20686572653BE90681";
const char* kZlibFixed = "78014BCBAC484D51C8284D4BCB4DCC5348CE4F492DD65148C3145404003F200EF4";
const char* kGzip =
    "1F8B08080000000002FF6E6F7465732E7478740073CA2C71C94C4F4F2D5248CBCC4B295648CECF2D284A2D2E4E4D5148492C"
    "49D453701A5530AA6054C1A88291AD808191899985958D9D83938B9B87978F5F4050485844544C5C42524A5A46564E5E4151"
    "495945554D5D43534B5B47574FDFC0D0C8D8C4D4CCDCC2D2CADAC6D6CEDEC1D1C9D9C5D5CDDDC3D3CBDBC7D7CF3F20302838"
    "24342C3C22322A3A26362E3E2131293925352D3D23332B3B27372FBFA0B0A8B8A4B4ACBCA2B2AABAA6B6AEBEA1B1A9B9A5B5"
    "ADBDA3B3ABBBA7B7AF7FC2C44993A74C9D367DC6CC59B3E7CC9D377FC1C2458B972C5DB67CC5CA55ABD7AC5DB77EC3C64D9B"
    "B76CDDB67DC7CE5DBBF7ECDDB7FFC0C143878F1C3D76FCC4C953A7CF9C3D77FEC2C54B97AF5CBD76FDC6CD5BB7EFDCBD77FF"
    "C1C3478F9F3C7DF6FCC5CB57AFDFBC7DF7FEC3C74F9FBF7CFDF6FDC7CF5FBFFFFCFDF71F00818C2FBB28060000";
const char* kZip =
    "504B030414000000080000002158818C2FBB3D0100002806000005000000612E74787473CA2C71C94C4F4F2D5248CBCC4B29"
    "5648CECF2D284A2D2E4E4D5148492C49D453701A5530AA6054C1A88291AD808191899985958D9D83938B9B87978F5F405048"
    "5844544C5C42524A5A46564E5E4151495945554D5D43534B5B47574FDFC0D0C8D8C4D4CCDCC2D2CADAC6D6CEDEC1D1C9D9C5"
    "D5CDDDC3D3CBDBC7D7CF3F2030283824342C3C22322A3A26362E3E2131293925352D3D23332B3B27372FBFA0B0A8B8A4B4AC"
    "BCA2B2AABAA6B6AEBEA1B1A9B9A5B5ADBDA3B3ABBBA7B7AF7FC2C44993A74C9D367DC6CC59B3E7CC9D377FC1C2458B972C5D"
    "B67CC5CA55ABD7AC5DB77EC3C64D9BB76CDDB67DC7CE5DBBF7ECDDB7FFC0C143878F1C3D76FCC4C953A7CF9C3D77FEC2C54B"
    "97AF5CBD76FDC6CD5BB7EFDCBD77FFC1C3478F9F3C7DF6FCC5CB57AFDFBC7DF7FEC3C74F9FBF7CFDF6FDC7CF5FBFFFFCFDF7"
    "1F00504B03041400000000000000215868C8E9260C0000000C00000005000000622E62696E706C61696E2073746F72656450"
    "4B0102140314000000080000002158818C2FBB3D01000028060000050000000000000000000000800100000000612E747874"
    "504B010214031400000000000000215868C8E9260C0000000C000000050000000000000000000000800160010000622E6269"
    "6E504B05060000000002000200660000008F0100000000";
} // namespace

TEST_CASE("Inflate and the compressed data finder", "[analysis][compressed]") {
    const auto text = sampleText();
    for (const char* hex : {kZlib9, kZlibFixed, kZlibStored}) {
        const auto z = fromHex(hex);
        std::size_t used = 0;
        std::string err;
        const auto out = inflateRaw(z.data() + 2, z.size() - 2, &used, 1 << 20, &err);
        INFO(err);
        REQUIRE(out);
        CHECK(used == z.size() - 6);
        CHECK(adler32(out->data(), out->size()) == ((std::uint32_t(z[z.size() - 4]) << 24) | (z[z.size() - 3] << 16) | (z[z.size() - 2] << 8) | z[z.size() - 1]));
    }
    CHECK(*inflateRaw(fromHex(kZlib9).data() + 2, fromHex(kZlib9).size() - 2, nullptr) == text);
    CHECK(crc32(reinterpret_cast<const std::uint8_t*>("123456789"), 9) == 0xCBF43926u);
    CHECK(adler32(reinterpret_cast<const std::uint8_t*>("Wikipedia"), 9) == 0x11E60398u);

    // Everything embedded in random bytes.
    std::mt19937 rng(8);
    std::vector<std::uint8_t> blob;
    auto noise = [&](int n) {
        for (int i = 0; i < n; ++i) blob.push_back(static_cast<std::uint8_t>(rng()));
    };
    noise(1000);
    const std::size_t zlibAt = blob.size();
    for (auto b : fromHex(kZlib9)) blob.push_back(b);
    noise(777);
    const std::size_t gzipAt = blob.size();
    for (auto b : fromHex(kGzip)) blob.push_back(b);
    noise(500);
    const std::size_t zipAt = blob.size();
    for (auto b : fromHex(kZip)) blob.push_back(b);
    noise(300);
    for (int b : {0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00}) blob.push_back(static_cast<std::uint8_t>(b));
    noise(200000);
    JobControl c;
    const auto found = findCompressed(blob, c);
    std::vector<const CompressedStream*> verified;
    for (const auto& s : found)
        if (s.verified) verified.push_back(&s);
    REQUIRE(verified.size() == 4);
    CHECK(verified[0]->byteOffset == zlibAt);
    CHECK(verified[0]->format == "zlib");
    CHECK(verified[0]->data == text);
    CHECK(verified[1]->byteOffset == gzipAt);
    CHECK(verified[1]->format == "gzip");
    CHECK(verified[1]->detail == "name \"notes.txt\"");
    CHECK(verified[1]->data == text);
    CHECK(verified[2]->byteOffset == zipAt);
    CHECK(verified[2]->detail == "\"a.txt\"");
    CHECK(verified[2]->data == text);
    CHECK(verified[3]->format == "ZIP entry (stored)");
    CHECK(std::string(verified[3]->data.begin(), verified[3]->data.end()) == "plain stored");
    CHECK(std::any_of(found.begin(), found.end(), [](const CompressedStream& s) { return s.format == "xz"; }));
    // Random bytes alone: no verified stream.
    std::vector<std::uint8_t> random(300000);
    for (auto& b : random) b = static_cast<std::uint8_t>(rng());
    const auto none = findCompressed(random, c);
    CHECK(std::none_of(none.begin(), none.end(), [](const CompressedStream& s) { return s.verified; }));
}

TEST_CASE("Timestamps in columns and in a stream", "[analysis][timestamps]") {
    CHECK(formatUtc(1714521600) == "2024-05-01 00:00:00 UTC");
    CHECK(formatUtc(0) == "1970-01-01 00:00:00 UTC");
    CHECK(formatUtc(951782400) == "2000-02-29 00:00:00 UTC");
    CHECK(toUnixSeconds(TimeFormat::Ntp64BE, std::uint64_t{3923510400} << 32) == 1714521600.0);
    CHECK(toUnixSeconds(TimeFormat::FileTime64LE, 133590528000000000ull) == 1714579200.0);

    // 64-byte records: Unix seconds (big endian) at byte 8, FILETIME (little endian) at byte 20, random elsewhere.
    std::mt19937 rng(12);
    std::vector<std::uint8_t> bytes;
    for (int r = 0; r < 300; ++r) {
        std::vector<std::uint8_t> rec(64);
        for (auto& b : rec) b = static_cast<std::uint8_t>(rng());
        const std::uint32_t t = 1714521600 + 60 * static_cast<std::uint32_t>(r);
        for (int k = 0; k < 4; ++k) rec[static_cast<std::size_t>(8 + k)] = static_cast<std::uint8_t>(t >> (24 - 8 * k));
        const std::uint64_t ft = (std::uint64_t(t) + 11644473600ull) * 10000000ull;
        for (int k = 0; k < 8; ++k) rec[static_cast<std::size_t>(20 + k)] = static_cast<std::uint8_t>(ft >> (8 * k));
        bytes.insert(bytes.end(), rec.begin(), rec.end());
    }
    MemorySource src(bytes);
    JobControl c;
    const auto cols = findTimestampColumns(src, RowGeometry{src.bitSize(), 512, 0}, 0, 100000, 1995, 2040, c);
    REQUIRE(cols.size() == 2);
    CHECK(cols[0].offset == 64);
    CHECK(cols[0].format == TimeFormat::Unix32BE);
    CHECK(cols[0].typicalStep == 60);
    CHECK(formatUtc(cols[0].first) == "2024-05-01 00:00:00 UTC");
    CHECK(cols[1].offset == 160);
    CHECK(cols[1].format == TimeFormat::FileTime64LE);
    REQUIRE(cols[0].alsoAs.size() == 1);
    CHECK(cols[0].alsoAs[0] == TimeFormat::Gps32BE);

    // A stream: random bytes with little-endian Unix times every ~100 bytes for a stretch.
    std::vector<std::uint8_t> stream(400000);
    for (auto& b : stream) b = static_cast<std::uint8_t>(rng());
    std::size_t at = 50000;
    for (int k = 0; k < 12; ++k, at += 90 + rng() % 20) {
        const std::uint32_t t = 1700000000 + 5 * static_cast<std::uint32_t>(k);
        for (int i = 0; i < 4; ++i) stream[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(t >> (8 * i));
    }
    MemorySource s2(stream);
    const auto runs = findTimestampRuns(s2, 0, s2.bitSize(), 2000, 2035, 6, c);
    REQUIRE_FALSE(runs.empty());
    CHECK(runs[0].format == TimeFormat::Unix32LE);
    CHECK(runs[0].pos == 50000u * 8);
    CHECK(runs[0].count >= 12);
    // Random bytes alone: no chains of six.
    std::vector<std::uint8_t> random(400000);
    for (auto& b : random) b = static_cast<std::uint8_t>(rng());
    MemorySource s3(random);
    CHECK(findTimestampRuns(s3, 0, s3.bitSize(), 2000, 2035, 6, c).empty());
}

#include "core/Geo.h"
#include "core/Positions.h"

TEST_CASE("Geodesy: UTM, MGRS, ECEF, Plus Codes", "[analysis][positions]") {
    using Catch::Approx;
    // The White House (checked against an independent Krueger-series computation: 323390.07 E, 4307393.06 N).
    CHECK(*geo::toMgrs({38.897676, -77.036548}) == "18SUJ2339007393");
    const auto wh = *geo::fromMgrs("18S UJ 23390 07393", true);
    CHECK(wh.lat == Approx(38.897676).margin(2e-5));
    CHECK(wh.lon == Approx(-77.036548).margin(2e-5));
    // Round trips north and south, and the zone exceptions.
    for (geo::LatLon p : {geo::LatLon{-33.856784, 151.215297}, geo::LatLon{60.39, 5.32}, geo::LatLon{78.22, 15.65},
                          geo::LatLon{-79.9, -179.9}, geo::LatLon{83.9, 179.9}, geo::LatLon{0.0001, 0.0001}}) {
        const auto ref = geo::toMgrs(p);
        REQUIRE(ref);
        const auto back = geo::fromMgrs(*ref, true);
        INFO(*ref);
        REQUIRE(back);
        CHECK(back->lat == Approx(p.lat).margin(2e-5));
        CHECK(back->lon == Approx(p.lon).margin(2e-5));
    }
    CHECK(geo::toUtm({60.39, 5.32})->zone == 32);   // Norway
    CHECK(geo::toUtm({78.22, 15.65})->zone == 33);  // Svalbard
    CHECK_FALSE(geo::fromMgrs("18SUJ233710651"));   // odd number of digits
    CHECK_FALSE(geo::toMgrs({85, 0}));              // polar: UPS, not MGRS

    double x, y, z;
    geo::toEcef({0, 0, 0}, x, y, z);
    CHECK(x == Approx(6378137.0));
    geo::toEcef({48.1173, 11.5167, 545.4}, x, y, z);
    const auto g = geo::fromEcef(x, y, z);
    CHECK(g.lat == Approx(48.1173).margin(1e-9));
    CHECK(g.lon == Approx(11.5167).margin(1e-9));
    CHECK(g.height == Approx(545.4).margin(1e-3));

    const auto zurich = *geo::fromPlusCode("8FVC9G8F+6W");
    CHECK(zurich.lat == Approx(47.365562).margin(1e-6));
    CHECK(zurich.lon == Approx(8.524813).margin(1e-6));
}

namespace {
std::vector<std::uint8_t> ubx(std::uint8_t cls, std::uint8_t id, std::vector<std::uint8_t> payload) {
    std::vector<std::uint8_t> m{0xB5, 0x62, cls, id, static_cast<std::uint8_t>(payload.size()), static_cast<std::uint8_t>(payload.size() >> 8)};
    m.insert(m.end(), payload.begin(), payload.end());
    std::uint8_t a = 0, b = 0;
    for (std::size_t i = 2; i < m.size(); ++i) {
        a = static_cast<std::uint8_t>(a + m[i]);
        b = static_cast<std::uint8_t>(b + a);
    }
    m.push_back(a);
    m.push_back(b);
    return m;
}
void putLe32(std::vector<std::uint8_t>& v, std::size_t at, std::int32_t x) {
    for (int k = 0; k < 4; ++k) v[at + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(x) >> (8 * k));
}
} // namespace

TEST_CASE("Position reports in text and binary data", "[analysis][positions]") {
    using Catch::Approx;
    std::string text = std::string("log start\n") +
        "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n"
        "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n"
        "$GPGLL,4916.45,N,12311.12,W,225444,A,*1D\r\n"
        "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48\r\n" // wrong checksum
        "N0CALL>APRS,WIDE2-1:!4903.50N/07201.75W-Test /A=001234\n"
        "Target at " + *geo::toMgrs({48.137, 11.575}) + " confirmed\n"
        "Plus code 8FVC9G8F+6W near the station\n"
        "Peak at 48\xC2\xB0" "07'02.3\"N 11\xC2\xB0" "31'00.1\"E\n"
        "WPT N48 07.038 E011 31.000\n"
        "fix 48.117300, 11.516667\n"
        "MSG,3,1,1,4840D6,1,2026/12/01,10:00:00.000,2026/12/01,10:00:00.000,,38000,,,52.25720,3.91937,,,0,0,0,0\n"
        "<trkpt lat=\"48.1\" lon=\"11.5\"><ele>520.5</ele><time>2026-12-01T10:00:00Z</time></trkpt>\n"
        "<coordinates>11.5,48.1,500 11.6,48.2,510</coordinates>\n"
        "<event><point lat=\"38.8977\" lon=\"-77.0365\" hae=\"10.0\" ce=\"9999999.0\" le=\"9999999.0\"/></event>\n";
    const geo::Utm u = *geo::toUtm({48.137, 11.575});
    char utmText[64];
    std::snprintf(utmText, sizeof utmText, "grid %d%c %06.0f %07.0f\n", u.zone, u.band, u.easting, u.northing);
    text += utmText;
    std::vector<std::uint8_t> bytes(text.begin(), text.end());

    // Binary: UBX NAV-PVT and NAV-POSLLH, RTCM 3 message 1005 (the standard's example).
    std::vector<std::uint8_t> pvt(92, 0);
    pvt[4] = 0xEA;
    pvt[5] = 0x07; // 2026
    pvt[6] = 12;
    pvt[7] = 1;
    pvt[8] = 10;
    pvt[20] = 3; // 3D fix
    pvt[23] = 14;
    putLe32(pvt, 24, 115166670);  // lon 11.516667
    putLe32(pvt, 28, 481173000);  // lat 48.1173
    putLe32(pvt, 32, 592300);     // ellipsoid 592.3 m
    putLe32(pvt, 36, 545400);     // MSL 545.4 m
    const auto m1 = ubx(0x01, 0x07, pvt);
    bytes.insert(bytes.end(), {0x00, 0x13, 0x37});
    bytes.insert(bytes.end(), m1.begin(), m1.end());
    std::vector<std::uint8_t> llh(28, 0);
    putLe32(llh, 4, -770365000);
    putLe32(llh, 8, 388977000);
    putLe32(llh, 16, 10000);
    const auto m2 = ubx(0x01, 0x02, llh);
    bytes.insert(bytes.end(), m2.begin(), m2.end());
    for (unsigned v : {0xD3, 0x00, 0x13, 0x3E, 0xD7, 0xD3, 0x02, 0x02, 0x98, 0x0E, 0xDE, 0xEF, 0x34, 0xB4, 0xBD, 0x62, 0xAC, 0x09,
                       0x41, 0x98, 0x6F, 0x33, 0x36, 0x0B, 0x98})
        bytes.push_back(static_cast<std::uint8_t>(v));

    JobControl c;
    const auto found = findPositionReports(bytes, c);
    std::map<std::string, std::vector<const PositionReport*>> by;
    for (const auto& r : found) by[r.protocol].push_back(&r);
    for (const auto& [k, v] : by) UNSCOPED_INFO(k << " x" << v.size());

    REQUIRE(by["NMEA GGA (GP)"].size() == 1); // the one with the wrong checksum is dropped
    const auto& gga = *by["NMEA GGA (GP)"][0];
    CHECK(gga.checked);
    CHECK(gga.lat == Approx(48.1173));
    CHECK(gga.lon == Approx(11.516667).margin(1e-6));
    CHECK(*gga.altitude == Approx(545.4));
    CHECK(gga.detail == "GPS fix, 08 satellites, HDOP 0.9");
    REQUIRE(by["NMEA RMC (GP)"].size() == 1);
    CHECK(by["NMEA RMC (GP)"][0]->time == "1994-03-23 12:35:19 UTC"); // two-digit year 94: 1994
    REQUIRE(by["NMEA GLL (GP)"].size() == 1);
    CHECK(by["NMEA GLL (GP)"][0]->lat == Approx(49.274167).margin(1e-6));
    CHECK(by["NMEA GLL (GP)"][0]->lon == Approx(-123.185333).margin(1e-6));
    REQUIRE(by["APRS"].size() == 1);
    CHECK(by["APRS"][0]->lat == Approx(49.058333).margin(1e-6));
    CHECK(by["APRS"][0]->lon == Approx(-72.029167).margin(1e-6));
    CHECK(*by["APRS"][0]->altitude == Approx(376.1232));
    CHECK(by["APRS"][0]->detail == "station N0CALL, symbol /-");
    REQUIRE(by["MGRS"].size() == 1);
    CHECK(*geo::toMgrs({by["MGRS"][0]->lat, by["MGRS"][0]->lon}) == *geo::toMgrs({48.137, 11.575}));
    REQUIRE(by["UTM"].size() == 1);
    CHECK(by["UTM"][0]->lat == Approx(48.137).margin(1e-5));
    REQUIRE(by["Plus Code"].size() == 1);
    REQUIRE(by["degrees, minutes, seconds"].size() == 1);
    CHECK(by["degrees, minutes, seconds"][0]->lat == Approx(48.117306).margin(1e-6));
    CHECK(by["degrees, minutes, seconds"][0]->lon == Approx(11.516694).margin(1e-6));
    REQUIRE(by["degrees and decimal minutes"].size() == 1);
    CHECK(by["degrees and decimal minutes"][0]->lat == Approx(48.1173));
    REQUIRE(by["decimal degrees (lat, lon)"].size() == 1);
    REQUIRE(by["SBS-1 (BaseStation)"].size() == 1);
    CHECK(*by["SBS-1 (BaseStation)"][0]->altitude == Approx(38000 * 0.3048));
    REQUIRE(by["GPX trkpt"].size() == 1);
    CHECK(*by["GPX trkpt"][0]->altitude == Approx(520.5));
    CHECK(by["GPX trkpt"][0]->time == "2026-12-01T10:00:00Z");
    CHECK(by["KML"].size() == 2);
    REQUIRE(by["Cursor on Target"].size() == 1);
    CHECK(*by["Cursor on Target"][0]->altitude == Approx(10.0));
    REQUIRE(by["UBX NAV-PVT"].size() == 1);
    CHECK(by["UBX NAV-PVT"][0]->lat == Approx(48.1173));
    CHECK(by["UBX NAV-PVT"][0]->time == "2026-12-01 10:00:00 UTC");
    REQUIRE(by["UBX NAV-POSLLH"].size() == 1);
    CHECK(by["UBX NAV-POSLLH"][0]->lon == Approx(-77.0365));
    REQUIRE(by["RTCM 3 message 1005 (reference station)"].size() == 1);
    const auto& st = *by["RTCM 3 message 1005 (reference station)"][0];
    CHECK(st.detail == "station 2003");
    CHECK(st.altitudeNote.find("ECEF 1114104.5999, -4850729.7108, 3975521.4643") != std::string::npos);

    // Random bytes: nothing.
    std::mt19937 rng(77);
    std::vector<std::uint8_t> noise(500000);
    for (auto& b : noise) b = static_cast<std::uint8_t>(rng());
    CHECK(findPositionReports(noise, c).empty());
}

TEST_CASE("Coordinate columns in binary records", "[analysis][positions]") {
    using Catch::Approx;
    std::mt19937 rng(21);
    std::vector<std::uint8_t> bytes;
    for (int r = 0; r < 200; ++r) {
        std::vector<std::uint8_t> rec(40);
        for (auto& b : rec) b = static_cast<std::uint8_t>(rng());
        putLe32(rec, 12, static_cast<std::int32_t>((-33.8568 + r * 1e-4) * 1e7)); // lat, 1e-7 degree, little endian
        putLe32(rec, 16, static_cast<std::int32_t>((151.2153 + r * 2e-4) * 1e7)); // lon
        double alt = 30.5 + r;
        std::uint64_t bits;
        std::memcpy(&bits, &alt, 8);
        for (int k = 0; k < 8; ++k) rec[static_cast<std::size_t>(24 + k)] = static_cast<std::uint8_t>(bits >> (56 - 8 * k));
        bytes.insert(bytes.end(), rec.begin(), rec.end());
    }
    MemorySource src(bytes);
    JobControl c;
    const auto cols = findCoordinateColumns(src, RowGeometry{src.bitSize(), 320, 0}, 0, 10000, c);
    REQUIRE_FALSE(cols.empty());
    CHECK(cols[0].latOffset == 96);
    CHECK(cols[0].lonOffset == 128);
    CHECK(cols[0].format == CoordFormat::Int32e7LE);
    REQUIRE(cols[0].alsoAs.size() == 1);
    CHECK(cols[0].alsoAs[0] == CoordFormat::SemicircleLE);
    CHECK(cols[0].firstLat == Approx(-33.8568).margin(1e-6));
    CHECK(cols[0].maxLon == Approx(151.2153 + 199 * 2e-4).margin(1e-6));
    std::vector<std::uint8_t> noise(8000);
    for (auto& b : noise) b = static_cast<std::uint8_t>(rng());
    MemorySource random(noise);
    CHECK(findCoordinateColumns(random, RowGeometry{random.bitSize(), 320, 0}, 0, 10000, c).empty());
}

#include "core/Signatures.h"

TEST_CASE("Format signatures recognise data", "[analysis][signatures]") {
    std::mt19937 rng(31);
    auto noise = [&](std::vector<std::uint8_t>& v, int n) {
        for (int i = 0; i < n; ++i) v.push_back(static_cast<std::uint8_t>(rng()));
    };
    JobControl c;
    const auto& lib = builtinSignatures();
    auto best = [&](const BitSource& s) {
        const auto m = matchSignatures(s, 0, s.bitSize(), lib, c);
        return m.empty() ? std::string("none") : lib[m.front().index].id;
    };

    // Transport stream behind 13 junk bytes.
    std::vector<std::uint8_t> ts;
    noise(ts, 13);
    for (int p = 0; p < 400; ++p) {
        ts.push_back(0x47);
        ts.push_back(0x01);
        ts.push_back(0x00);
        ts.push_back(static_cast<std::uint8_t>(0x10 | (p & 15)));
        noise(ts, 184);
    }
    MemorySource tsSrc(ts);
    const auto m = matchSignatures(tsSrc, 0, tsSrc.bitSize(), lib, c);
    REQUIRE_FALSE(m.empty());
    CHECK(lib[m.front().index].id == "builtin.mpeg-ts");
    CHECK(m.front().score > 0.9);
    CHECK(m.front().shift == 13 * 8);
    INFO(m.front().evidence);
    CHECK(m.front().evidence.find("400 of about 400 frames at the same place") != std::string::npos);

    // CCSDS frames: ASM + 1111 random bytes.
    std::vector<std::uint8_t> tm;
    for (int f = 0; f < 60; ++f) {
        for (std::uint8_t b : {0x1A, 0xCF, 0xFC, 0x1D}) tm.push_back(b);
        noise(tm, 1111);
    }
    MemorySource tmSrc(tm);
    CHECK(best(tmSrc) == "builtin.ccsds-asm");

    // GPS subframes: preamble every 300 bits.
    std::string gps;
    for (int s = 0; s < 300; ++s) {
        gps += "10001011";
        for (int k = 8; k < 300; ++k) gps += (rng() & 1) ? '1' : '0';
    }
    BitWriter w;
    for (char ch : gps) w.writeBit(ch == '1');
    const auto gpsSrc = w.finish("gps");
    CHECK(best(*gpsSrc) == "builtin.gps-lnav");

    // Random bytes: nothing.
    std::vector<std::uint8_t> random;
    noise(random, 400000);
    MemorySource rnd(random);
    CHECK(matchSignatures(rnd, 0, rnd.bitSize(), lib, c).empty());

    // A custom format learned from its layout is recognised in new data.
    auto custom = [&](int frames) {
        std::vector<std::uint8_t> v;
        for (int f = 0; f < frames; ++f) {
            v.push_back(0xC3);
            v.push_back(0x5A);
            v.push_back(static_cast<std::uint8_t>(f));
            noise(v, 125);
        }
        return v;
    };
    const auto a = custom(300);
    MemorySource aSrc(a);
    FormatSignature learned = signatureFromLayout(aSrc, 0, aSrc.bitSize(), 1024, 0, {{"sync", 0, 16, "Hex", ""}, {"count", 16, 8, "Unsigned", ""}}, c);
    learned.id = "user.custom";
    learned.name = "Customer X telemetry";
    CHECK(learned.sync == "1100001101011010");
    CHECK(learned.columns.size() >= 3);
    std::vector<FormatSignature> withMine = lib;
    withMine.push_back(learned);
    std::vector<std::uint8_t> b;
    noise(b, 51);
    const auto more = custom(200);
    b.insert(b.end(), more.begin(), more.end());
    MemorySource bSrc(b);
    const auto mm = matchSignatures(bSrc, 0, bSrc.bitSize(), withMine, c);
    REQUIRE_FALSE(mm.empty());
    CHECK(withMine[mm.front().index].id == "user.custom");
    CHECK(mm.front().shift == 51 * 8);
    INFO(mm.front().evidence);
    CHECK(mm.front().evidence.find("200 of about 200 frames at the same place of the 1024-bit frame") != std::string::npos);
    CHECK(mm.front().score > 0.9);
}
