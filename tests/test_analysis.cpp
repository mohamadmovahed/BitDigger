// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Analysis.h"
#include "core/FrameFinder.h"
#include "core/Randomness.h"
#include <catch2/catch_approx.hpp>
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
