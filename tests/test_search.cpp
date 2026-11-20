// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Search.h"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <random>
#include <set>

using namespace bd;

namespace {
std::vector<Hit> all(const ResultStore& s) {
    std::vector<Hit> v;
    for (std::uint64_t i = 0; i < s.size(); ++i) {
        v.push_back(s.at(i));
    }
    return v;
}

std::vector<std::uint8_t> bytesOf(const std::string& s) {
    return {s.begin(), s.end()};
}

/// Bytes shifted right by `shift` bits (0..7), i.e. the data appears at bit offset `shift`.
std::vector<std::uint8_t> shifted(const std::vector<std::uint8_t>& in, unsigned shift) {
    std::vector<std::uint8_t> out(in.size() + 1, 0);
    for (std::size_t i = 0; i < in.size(); ++i) {
        out[i] |= static_cast<std::uint8_t>(in[i] >> shift);
        out[i + 1] |= static_cast<std::uint8_t>(shift ? in[i] << (8 - shift) : 0);
    }
    return out;
}

std::vector<std::string> texts(const BitSource& src, const ResultStore& store, const StringFinderOptions& o) {
    std::vector<std::string> v;
    for (const Hit& h : all(store)) {
        v.push_back(stringHitText(src, h, o));
    }
    return v;
}
} // namespace

TEST_CASE("ResultStore spills to disk and reads back", "[results]") {
    ResultStore store(64); // tiny memory budget forces spilling
    std::vector<Hit> hits;
    for (std::uint32_t i = 0; i < 10'000; ++i) {
        hits.push_back(Hit{i * 10ull, i % 50, 0, HitPattern, 0});
    }
    store.append(hits.data(), hits.size());
    REQUIRE(store.size() == 10'000);
    CHECK(store.at(0).pos == 0);
    CHECK(store.at(4321).pos == 43'210);
    CHECK(store.at(9'999).pos == 99'990);
    CHECK(store.maxBits() == 49);
    CHECK(store.lowerBound(43'205) == 4321);
    CHECK(store.lowerBound(0) == 0);
    CHECK(store.lowerBound(1'000'000) == 10'000);
}

TEST_CASE("runChunked commits in order and honours the hit limit", "[job]") {
    ResultStore store;
    JobControl control;
    ChunkWork work = [](std::uint64_t a, std::uint64_t b, std::vector<Hit>& out) {
        for (std::uint64_t p = a; p < b; p += 7) {
            out.push_back(Hit{p, 1, 0, HitPattern, 0});
        }
    };
    auto r = runChunked(0, 100'000, 1000, work, store, 0, control, 8);
    CHECK_FALSE(r.cancelled);
    const auto v = all(store);
    REQUIRE_FALSE(v.empty());
    for (std::size_t i = 1; i < v.size(); ++i) {
        REQUIRE(v[i - 1].pos < v[i].pos);
    }
    CHECK(control.done() == 100'000);

    ResultStore limited;
    JobControl c2;
    r = runChunked(0, 100'000, 1000, work, limited, 50, c2, 4);
    CHECK(r.limitReached);
    CHECK(limited.size() == 50);
}

TEST_CASE("String finder: byte-aligned ASCII with minimum length", "[strings]") {
    MemorySource src(bytesOf(std::string("\x01hello\x02hi\x03world!\x7f", 18)));
    StringFinderOptions o;
    o.minAscii = 3;
    ResultStore store;
    JobControl control;
    findStrings(src, o, store, control);
    CHECK(texts(src, store, o) == std::vector<std::string>{"hello", "world!"});
    CHECK(store.at(0).pos == 8);
    CHECK(store.at(0).count == 5);
}

TEST_CASE("String finder: unaligned ASCII is found only with any-bit alignment", "[strings]") {
    const auto data = shifted(bytesOf(std::string("\x01\x02SECRET\x01\x02", 10)), 3);
    MemorySource src(data);
    StringFinderOptions o;
    o.minAscii = 6;
    {
        ResultStore store;
        JobControl c;
        findStrings(src, o, store, c);
        CHECK(store.size() == 0);
    }
    o.alignment = Alignment::AnyBit;
    ResultStore store;
    JobControl c;
    findStrings(src, o, store, c);
    const auto t = texts(src, store, o);
    REQUIRE(std::find(t.begin(), t.end(), "SECRET") != t.end());
    const auto hits = all(store);
    const auto it = std::find_if(hits.begin(), hits.end(), [&](const Hit& h) { return h.pos == 2 * 8 + 3; });
    CHECK(it != hits.end());
}

TEST_CASE("String finder: LSB-first and UTF-16", "[strings]") {
    std::vector<std::uint8_t> lsb;
    for (char ch : std::string("\x01" "ABCD" "\x01")) {
        auto b = static_cast<std::uint8_t>(ch);
        std::uint8_t r = 0;
        for (int i = 0; i < 8; ++i) {
            r = static_cast<std::uint8_t>(r | (((b >> i) & 1) << (7 - i)));
        }
        lsb.push_back(r);
    }
    MemorySource src(lsb);
    StringFinderOptions o;
    o.lsbFirst = true;
    ResultStore store;
    JobControl c;
    findStrings(src, o, store, c);
    CHECK(texts(src, store, o) == std::vector<std::string>{"ABCD"});

    MemorySource u16(std::vector<std::uint8_t>{0xFF, 'T', 0, 'e', 0, 's', 0, 't', 0, 0xFF, 0xFF});
    StringFinderOptions o16;
    o16.encoding = TextEncoding::Utf16LE;
    ResultStore s16;
    JobControl c16;
    findStrings(u16, o16, s16, c16);
    CHECK(texts(u16, s16, o16) == std::vector<std::string>{"Test"});
    CHECK(s16.at(0).pos == 8);
}

TEST_CASE("String finder: TBCD with filler and packed BCD", "[strings][bcd]") {
    // junk, TBCD "4600012345F" (64 00 10 32 F4 with F filler), junk
    MemorySource src(std::vector<std::uint8_t>{0xAB, 0x64, 0x00, 0x10, 0x32, 0xF4, 0xEE});
    StringFinderOptions o;
    o.findAscii = false;
    o.findBcd = true;
    o.minBcd = 6;
    o.bcd.swapNibbles = true;
    ResultStore store;
    JobControl c;
    findStrings(src, o, store, c);
    REQUIRE(store.size() == 1);
    CHECK(store.at(0).pos == 8);
    CHECK(store.at(0).count == 9);
    CHECK(stringHitText(src, store.at(0), o) == "460001234F");

    // Packed BCD: run starts mid-byte; byte alignment drops the first digit.
    MemorySource packed(std::vector<std::uint8_t>{0xA1, 0x23, 0x45, 0x67, 0xEE});
    StringFinderOptions p;
    p.findAscii = false;
    p.findBcd = true;
    p.minBcd = 4;
    ResultStore ps;
    JobControl pc;
    findStrings(packed, p, ps, pc);
    REQUIRE(ps.size() == 1);
    CHECK(ps.at(0).pos == 8);
    CHECK(stringHitText(packed, ps.at(0), p) == "234567");

    p.alignment = Alignment::Nibble;
    ResultStore ns;
    JobControl nc;
    findStrings(packed, p, ns, nc);
    REQUIRE(ns.size() == 1);
    CHECK(ns.at(0).pos == 4);
    CHECK(stringHitText(packed, ns.at(0), p) == "1234567");
}

TEST_CASE("String finder: results are identical for any chunk size", "[strings][job]") {
    std::mt19937 rng(7);
    std::vector<std::uint8_t> data(20'000);
    for (auto& b : data) {
        b = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0x01 : 0x41 + rng() % 26);
    }
    MemorySource src(data);
    StringFinderOptions o;
    o.minAscii = 3;
    o.findBcd = true;
    o.alignment = Alignment::AnyBit;
    ResultStore reference;
    JobControl c0;
    o.chunkBits = 1u << 30;
    findStrings(src, o, reference, c0);

    for (std::uint64_t chunk : {64ull, 1000ull, 4096ull, 77777ull}) {
        o.chunkBits = chunk;
        ResultStore store;
        JobControl c;
        findStrings(src, o, store, c);
        REQUIRE(store.size() == reference.size());
        for (std::uint64_t i = 0; i < store.size(); ++i) {
            REQUIRE(store.at(i).pos == reference.at(i).pos);
            REQUIRE(store.at(i).bits == reference.at(i).bits);
        }
    }
}

TEST_CASE("Pattern parsing", "[pattern]") {
    auto b = parseBinaryPattern("01x1 0");
    REQUIRE(b);
    CHECK(b->value == std::vector<std::uint8_t>{0, 1, 0, 1, 0});
    CHECK(b->care == std::vector<std::uint8_t>{1, 1, 0, 1, 1});
    std::string err;
    CHECK_FALSE(parseBinaryPattern("012", &err));
    CHECK_FALSE(err.empty());

    auto h = parseHexPattern("0x1A ?F");
    REQUIRE(h);
    CHECK(h->size() == 16);
    CHECK(h->care[8] == 0);
    CHECK(h->care[12] == 1);

    auto t = textPattern("aB", TextEncoding::Ascii8, true, false);
    REQUIRE(t);
    CHECK(t->size() == 16);
    CHECK(t->care[2] == 0); // bit 5 (0x20) of the first byte is don't care

    BcdOptions tbcd;
    tbcd.swapNibbles = true;
    auto d = bcdPattern("460", tbcd);
    REQUIRE(d);
    CHECK(d->size() == 16); // 64 ?0 -> nibbles 6,4 then (dc),0
    CHECK(d->care[8] == 0);
    CHECK_FALSE(bcdPattern("12a", BcdOptions{}));
}

TEST_CASE("Pattern search finds unaligned, tolerant and inverted matches", "[pattern]") {
    // Sync word 1ACFFC1D at bit offset 13, inverted copy at a later byte.
    std::vector<std::uint8_t> raw(64, 0x55);
    std::vector<std::uint8_t> base = {0x1A, 0xCF, 0xFC, 0x1D};
    auto sh = shifted(base, 5);
    std::memcpy(raw.data() + 1, sh.data(), sh.size());     // bit 8 + 5 = 13
    raw[30] = 0xE5; raw[31] = 0x30; raw[32] = 0x03; raw[33] = 0xE2; // inverted
    raw[50] = 0x1A; raw[51] = 0xCF; raw[52] = 0xFD; raw[53] = 0x1D; // one bit error
    MemorySource src(raw);

    PatternSearchOptions o;
    o.pattern = *parseHexPattern("1ACFFC1D");
    ResultStore exact;
    JobControl c;
    searchPattern(src, o, exact, c);
    REQUIRE(exact.size() == 1);
    CHECK(exact.at(0).pos == 13);

    o.maxErrors = 1;
    o.alsoInverted = true;
    ResultStore loose;
    JobControl c2;
    searchPattern(src, o, loose, c2);
    std::set<BitPos> positions;
    for (const Hit& hit : all(loose)) {
        positions.insert(hit.pos);
    }
    CHECK(positions == std::set<BitPos>{13, 30 * 8, 50 * 8});
    CHECK((loose.at(1).flags & HitInverted) != 0);
    CHECK(loose.at(2).count == 1);

    o.alignment = Alignment::Byte;
    ResultStore aligned;
    JobControl c3;
    searchPattern(src, o, aligned, c3);
    CHECK(aligned.size() == 2); // the unaligned copy is skipped
}

TEST_CASE("Pattern search handles long patterns and chunk boundaries", "[pattern][job]") {
    std::mt19937 rng(3);
    std::vector<std::uint8_t> data(5000);
    for (auto& b : data) {
        b = static_cast<std::uint8_t>(rng());
    }
    // Take a 100-bit needle from an unaligned position and search for it.
    MemorySource src(data);
    std::string needle;
    for (int i = 0; i < 100; ++i) {
        needle += readBit(src, 12345 + i) ? '1' : '0';
    }
    PatternSearchOptions o;
    o.pattern = *parseBinaryPattern(needle);
    for (std::uint64_t chunk : {1ull << 29, 4096ull, 12346ull}) {
        o.chunkBits = chunk;
        ResultStore store;
        JobControl c;
        searchPattern(src, o, store, c);
        REQUIRE(store.size() == 1);
        CHECK(store.at(0).pos == 12345);
    }
    CHECK(bitsText(src, 0, 8) == bitsText(src, 0, 8));
    CHECK(bitsText(MemorySource({0xAB}), 0, 8) == "AB");
    CHECK(bitsText(MemorySource({0xAB}), 0, 3) == "101");
}

TEST_CASE("Text pattern is case-insensitive", "[pattern]") {
    MemorySource src(bytesOf("xx Hello HELLO hello"));
    PatternSearchOptions o;
    o.pattern = *textPattern("hello", TextEncoding::Ascii8, true, false);
    o.alignment = Alignment::Byte;
    ResultStore store;
    JobControl c;
    searchPattern(src, o, store, c);
    CHECK(store.size() == 3);
}

#include "core/ExtractRows.h"

TEST_CASE("Extract the rows that contain search results", "[search][extract]") {
    // Five 8-bit frames; the pattern 0xAA occurs in frames 1 and 3 (and once spanning frames 3/4).
    MemorySource src({0x00, 0xAA, 0x11, 0x0A, 0xA0});
    PatternSearchOptions o;
    o.pattern = *parseHexPattern("AA");
    o.alignment = Alignment::Nibble;
    ResultStore store;
    JobControl c;
    searchPattern(src, o, store, c);
    REQUIRE(store.size() == 2); // bit 8 and bit 28

    const RowGeometry frames{src.bitSize(), 8, 0};
    BitWriter rows;
    JobControl c1;
    CHECK(extractRows(src, store, frames, RowExtraction::ContainingResults, rows, c1) == 3); // frames 1, 3, 4
    auto out = rows.finish("rows");
    REQUIRE(out->bitSize() == 24);
    CHECK(readBits(*out, 0, 24) == 0xAA0AA0);

    BitWriter aligned;
    JobControl c2;
    CHECK(extractRows(src, store, frames, RowExtraction::StartAtResult, aligned, c2) == 2);
    auto a = aligned.finish("aligned");
    REQUIRE(a->bitSize() == 16); // 8 bits from bit 8 and 8 bits from bit 28
    CHECK(readBits(*a, 0, 16) == 0xAAAA);   // both rows start with the match
}

TEST_CASE("Float search finds runs of numbers in range", "[search][float]") {
    std::mt19937 rng(77);
    std::vector<std::uint8_t> data(4000);
    for (auto& b : data) b = static_cast<std::uint8_t>(rng());
    auto putF32le = [&](std::size_t at, float f) {
        std::uint32_t u;
        std::memcpy(&u, &f, 4);
        for (int k = 0; k < 4; ++k) data[at + k] = static_cast<std::uint8_t>(u >> (8 * k));
    };
    auto putF64be = [&](std::size_t at, double d) {
        std::uint64_t u;
        std::memcpy(&u, &d, 8);
        for (int k = 0; k < 8; ++k) data[at + k] = static_cast<std::uint8_t>(u >> (56 - 8 * k));
    };
    for (int i = 0; i < 6; ++i) putF32le(37 + 4 * i, 20.5f + float(i));     // 6 floats, little endian
    for (int i = 0; i < 5; ++i) putF64be(1000 + 8 * i, 3.25 * (i + 1));    // 5 doubles, big endian
    for (int i = 0; i < 3; ++i) putF32le(2001 + 4 * i, 50.0f);              // too short
    const auto src = std::make_shared<MemorySource>(data, "floats");
    FloatSearchOptions o;
    o.minValue = 0;
    o.maxValue = 100;
    o.minAbs = 0.01;
    o.minCount = 4;
    ResultStore store;
    JobControl control;
    findFloats(*src, o, store, control);
    std::vector<Hit> hits;
    for (std::uint64_t i = 0; i < store.size(); ++i) hits.push_back(store.at(i));
    for (const Hit& h : hits) UNSCOPED_INFO(h.pos / 8 << " +" << h.pos % 8 << " count " << h.count << " flags " << int(h.flags) << ": " << floatHitText(*src, h, 8));
    REQUIRE(hits.size() == 2);
    CHECK(hits[0].pos == 37 * 8);
    CHECK(hits[0].count == 6);
    CHECK(hits[0].flags == HitLittleEndian);
    CHECK(floatHitText(*src, hits[0], 3) == "20.5, 21.5, 22.5, ...");
    CHECK(hits[1].pos == 1000 * 8);
    CHECK(hits[1].count == 5);
    CHECK(hits[1].flags == HitDouble);
    CHECK(floatHitValue(*src, hits[1], 4) == 16.25);

    // Only every 4 / 8 bytes from the start: the run at byte 37 is not aligned and is not found.
    o.start = FloatSearchOptions::Start::ValueSize;
    ResultStore aligned;
    findFloats(*src, o, aligned, control);
    // (Bytes 40.. read big endian are also in range: that shadow is aligned and is reported here.)
    REQUIRE(aligned.size() >= 1);
    for (std::uint64_t i = 0; i < aligned.size(); ++i) CHECK(aligned.at(i).pos != 37 * 8);
    CHECK(aligned.at(aligned.size() - 1).pos == 1000 * 8);
    // Any bit: same results on data shifted by 3 bits.
    std::vector<std::uint8_t> shifted(data.size() + 1, 0);
    for (std::size_t i = 0; i < data.size(); ++i) {
        shifted[i] |= static_cast<std::uint8_t>(data[i] >> 3);
        shifted[i + 1] |= static_cast<std::uint8_t>(data[i] << 5);
    }
    const auto src2 = std::make_shared<MemorySource>(shifted, "shifted");
    o.start = FloatSearchOptions::Start::AnyBit;
    ResultStore anyBit;
    findFloats(*src2, o, anyBit, control);
    REQUIRE(anyBit.size() == 2);
    CHECK(anyBit.at(0).pos == 37 * 8 + 3);
    CHECK(anyBit.at(1).pos == 1000 * 8 + 3);
}

TEST_CASE("Float search can report overlapping runs", "[search][float]") {
    std::vector<std::uint8_t> data(64, 0xFF);
    for (int i = 0; i < 6; ++i) {
        const float f = 20.5f + float(i);
        std::uint32_t u;
        std::memcpy(&u, &f, 4);
        for (int k = 0; k < 4; ++k) data[8 + 4 * i + k] = static_cast<std::uint8_t>(u >> (8 * k));
    }
    const auto src = std::make_shared<MemorySource>(data, "f");
    FloatSearchOptions o;
    o.minValue = 0;
    o.maxValue = 100;
    o.minAbs = 0.01;
    ResultStore a, b;
    JobControl c;
    findFloats(*src, o, a, c);
    o.allowOverlap = true;
    findFloats(*src, o, b, c);
    CHECK(a.size() == 1);
    CHECK(b.size() > 1); // e.g. the same bytes read big endian one byte later
}
