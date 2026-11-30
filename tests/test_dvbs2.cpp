// SPDX-License-Identifier: GPL-3.0-or-later
// DVB-S2 BBFrames, their IP encapsulations and transport stream tables, on synthetic captures.
#include "core/DvbS2.h"
#include "core/TsAnalysis.h"
#include "DvbTestData.h"

#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace bd;
using namespace dvbtest;


TEST_CASE("BBFrame search and GSE in all four variants", "[dvbs2]") {
    std::vector<Bytes> ips;
    for (unsigned i = 0; i < 12; ++i) ips.push_back(ipv4Udp(i, 60 + i * 97 % 1300));
    struct Case { Encapsulation kind; bool len2, split; };
    for (Case c : {Case{Encapsulation::GseStd, false, false}, Case{Encapsulation::GseStdSplit, false, true},
                   Case{Encapsulation::GseLen2, true, false}, Case{Encapsulation::GseLen2Split, true, true}}) {
        INFO(encapsulationName(c.kind));
        // GSE packets of all PDUs (fragments of at most 400 bytes), spread over 600-byte data fields.
        Bytes stream;
        for (unsigned i = 0; i < ips.size(); ++i) {
            for (const Bytes& g : gsePackets(ips[i], i % 4 + 1, 400, c.len2, c.split, i)) stream.insert(stream.end(), g.begin(), g.end());
        }
        // Fill frames with whole GSE packets (a packet never crosses a frame).
        Bytes capture(37, 0x5A); // junk first
        std::vector<Bytes> packets;
        for (std::size_t at = 0; at < stream.size();) {
            const std::size_t len = ((stream[at] & 15u) << 8 | stream[at + 1]) - (c.len2 ? 2u : 0u) + 2;
            packets.emplace_back(stream.begin() + static_cast<std::ptrdiff_t>(at), stream.begin() + static_cast<std::ptrdiff_t>(at + len));
            at += len;
        }
        Bytes field;
        std::size_t frames = 0;
        for (std::size_t i = 0; i <= packets.size(); ++i) {
            if (i == packets.size() || field.size() + packets[i].size() > 600) {
                const Bytes f = bbFrame(field, 600, 0, 0, 0, 5);
                capture.insert(capture.end(), f.begin(), f.end());
                capture.insert(capture.end(), 4, 0x00); // zero gap
                ++frames;
                field.clear();
            }
            if (i < packets.size()) field.insert(field.end(), packets[i].begin(), packets[i].end());
        }
        const auto src = source(capture);
        JobControl control;
        BbOptions o;
        const BbAnalysis a = analyzeBbFrames(*src, 0, src->bitSize(), o, control);
        REQUIRE(a.frames.size() == frames);
        CHECK(a.frames[0].pos == 37 * 8);
        CHECK(a.frames[0].header.isi() == 5);
        CHECK(a.frames[0].header.tsGs() == 0);
        CHECK(a.frames[0].dataLength == 600);
        CHECK(a.zeroGaps == frames - 1);
        REQUIRE(a.best >= 0);
        for (const EncapResult& x : a.results) {
            UNSCOPED_INFO(encapsulationId(x.kind) << ": units " << x.units << " ip " << x.ip.size() << " bytes " << x.ipBytes
                                                  << " reassembled " << x.gse.reassembled << " crc ok " << x.gse.reassembledCrcOk
                                                  << " skipped " << x.skipped << " whole " << x.gse.whole << " start " << x.gse.start
                                                  << " end " << x.gse.end << " orphans " << x.gse.orphans);
        }
        const EncapResult& best = a.results[static_cast<std::size_t>(a.best)];
        CHECK(best.kind == c.kind);
        REQUIRE(best.ip.size() == ips.size());
        for (std::size_t i = 0; i < ips.size(); ++i) CHECK(best.ip[i] == ips[i]);
        CHECK(best.gse.reassembledCrcOk == best.gse.reassembled);
        CHECK(best.gse.reassembled > 0);
        CHECK(best.gse.protocols.at(0x0800) == best.gse.whole + best.gse.start);
        CHECK(best.gse.padding == frames);
    }
}

TEST_CASE("BBFrames: raw IP, reversed IP, TFTP-like blocks and the trailing CRC-32", "[dvbs2]") {
    // Raw IP across frames, including blocks "00 03 + n + 512 bytes" on UDP.
    Bytes stream;
    std::vector<Bytes> ips;
    for (unsigned i = 0; i < 6; ++i) {
        Bytes block{0x00, 0x03, 0x00, static_cast<std::uint8_t>(5 - i)};
        for (int k = 0; k < 512; ++k) block.push_back(static_cast<std::uint8_t>((5 - i) * 7 + k));
        ips.push_back(ipv4Udp(100 + i, 516, 69, block));
        stream.insert(stream.end(), ips.back().begin(), ips.back().end());
    }
    Bytes capture;
    for (std::size_t at = 0; at < stream.size(); at += 700) {
        Bytes f = bbFrame(Bytes(stream.begin() + static_cast<std::ptrdiff_t>(at), stream.begin() + static_cast<std::ptrdiff_t>(std::min(at + 700, stream.size()))), 704);
        // The last 4 bytes of the frame: CRC-32 (initial value 0) over the rest.
        const std::uint32_t crc = crc32Mpeg2(f.data(), f.size() - 4, 0);
        f[f.size() - 4] = static_cast<std::uint8_t>(crc >> 24); f[f.size() - 3] = static_cast<std::uint8_t>(crc >> 16);
        f[f.size() - 2] = static_cast<std::uint8_t>(crc >> 8); f[f.size() - 1] = static_cast<std::uint8_t>(crc);
        capture.insert(capture.end(), f.begin(), f.end());
    }
    JobControl control;
    BbAnalysis a = analyzeBbFrames(*source(capture), 0, capture.size() * 8, {}, control);
    CHECK(a.trailingCrcFrames == a.frames.size());
    REQUIRE(a.best >= 0);
    const EncapResult& raw = a.results[static_cast<std::size_t>(a.best)];
    CHECK(raw.kind == Encapsulation::RawIp);
    CHECK(raw.ip == ips);
    REQUIRE(raw.transfers.size() == 1);
    CHECK(raw.transfers[0].blocks == 6);
    CHECK(raw.transfers[0].blockSize == 512);
    CHECK(raw.transfers[0].data.size() == 6 * 512);
    CHECK(raw.transfers[0].data[0] == 0);       // block 0 first
    CHECK(raw.transfers[0].data[512] == 7);     // then block 1
    CHECK(raw.transfers[0].flow == "10.11.12.13:1234 > 192.191.190.189:69");
    const Bytes pcap = pcapFile(raw.ip);
    CHECK(pcap.size() == 24 + 6 * 16 + 6 * ips[0].size());

    // Reversed: each data field swapped in pairs after 2 leading bytes.
    Bytes rev;
    for (std::size_t at = 0; at < stream.size(); at += 600) {
        Bytes field{0xAB, 0xCD};
        field.insert(field.end(), stream.begin() + static_cast<std::ptrdiff_t>(at), stream.begin() + static_cast<std::ptrdiff_t>(std::min(at + 600, stream.size())));
        if (field.size() % 2) field.push_back(0);
        for (std::size_t i = 0; i + 1 < field.size(); i += 2) std::swap(field[i], field[i + 1]);
        const Bytes f = bbFrame(field, static_cast<unsigned>(field.size()));
        rev.insert(rev.end(), f.begin(), f.end());
    }
    a = analyzeBbFrames(*source(rev), 0, rev.size() * 8, {}, control);
    REQUIRE(a.best >= 0);
    CHECK(a.results[static_cast<std::size_t>(a.best)].kind == Encapsulation::ReversedIp);
    CHECK(a.results[static_cast<std::size_t>(a.best)].ip.size() == ips.size());

    // Any-bit search finds frames 3 bits off a byte.
    Bytes shifted(capture.size() + 1, 0);
    for (std::size_t i = 0; i < capture.size(); ++i) {
        shifted[i] = static_cast<std::uint8_t>(shifted[i] | capture[i] >> 3);
        shifted[i + 1] = static_cast<std::uint8_t>(capture[i] << 5);
    }
    BbOptions anyBit;
    anyBit.anyBit = true;
    anyBit.encapsulations = {Encapsulation::RawIp};
    a = analyzeBbFrames(*source(shifted), 0, shifted.size() * 8, anyBit, control);
    REQUIRE(!a.frames.empty());
    CHECK(a.frames[0].pos == 3);
    CHECK(a.results[0].ip.size() == ips.size());
}

TEST_CASE("BBFrames: TS with CRC-8 in place of the sync byte, by SYNCD and generic", "[dvbs2][ts]") {
    const Bytes ts = sampleTs();
    // Mode adaptation: each packet's first byte = CRC-8 of the previous packet's 187 bytes.
    Bytes ups;
    std::uint8_t prev = 0;
    for (std::size_t i = 0; i < ts.size(); i += 188) {
        ups.push_back(prev);
        ups.insert(ups.end(), ts.begin() + static_cast<std::ptrdiff_t>(i + 1), ts.begin() + static_cast<std::ptrdiff_t>(i + 188));
        prev = crc8DvbS2(ts.data() + i + 1, 187);
    }
    // Data fields of 1000 bytes: packets cross frames, SYNCD gives the first packet start.
    Bytes capture;
    for (std::size_t at = 100; at < ups.size(); at += 1000) { // the capture starts inside a packet
        const std::size_t n = std::min<std::size_t>(1000, ups.size() - at);
        const std::size_t syncd = (188 - at % 188) % 188;
        const Bytes f = bbFrame(Bytes(ups.begin() + static_cast<std::ptrdiff_t>(at), ups.begin() + static_cast<std::ptrdiff_t>(at + n)),
                                static_cast<unsigned>(n), 3, 188, static_cast<unsigned>(syncd * 8));
        capture.insert(capture.end(), f.begin(), f.end());
    }
    JobControl control;
    const BbAnalysis a = analyzeBbFrames(*source(capture), 0, capture.size() * 8, {}, control);
    REQUIRE(a.best >= 0);
    const EncapResult& r = a.results[static_cast<std::size_t>(a.best)];
    CHECK(r.kind == Encapsulation::TsCrcSyncd);
    CHECK(a.frames[0].header.tsGs() == 3);
    CHECK(r.tsPackets() == ts.size() / 188 - 1); // the first, cut, packet is skipped
    CHECK(r.verified == ts.size() / 188 - 2);    // and the next one has no previous packet to check against
    CHECK(Bytes(r.ts.begin(), r.ts.end()) == Bytes(ts.begin() + 188, ts.end()));
    // The generic variant (no SYNCD) only works when packets start each field: here it finds few.
    for (const EncapResult& x : a.results) {
        if (x.kind == Encapsulation::TsCrcGeneric) CHECK(x.verified < r.verified);
    }
}

TEST_CASE("Transport stream tables: PAT, PMT, SDT, NIT, EIT, TDT and PIDs", "[ts]") {
    Bytes ts(55, 0x12); // junk before the first packet
    const Bytes body = sampleTs();
    ts.insert(ts.end(), body.begin(), body.end());
    const auto src = source(ts);
    JobControl control;
    const TsAnalysis a = analyzeTransportStream(*src, 0, src->bitSize(), control);
    REQUIRE(a.packetSize == 188);
    CHECK(a.firstPos == 55 * 8);
    CHECK(a.packets == body.size() / 188);
    CHECK(a.havePat);
    CHECK(a.tsid == 7);
    CHECK(a.nitPid == 0x10);
    REQUIRE(a.programs.size() == 2);
    const TsProgram& p1 = a.programs.at(101);
    CHECK(p1.havePmt);
    CHECK(p1.pmtPid == 0x100);
    CHECK(p1.pcrPid == 0x101);
    REQUIRE(p1.streams.size() == 2);
    CHECK(p1.streams[0].kind() == "H.264 / AVC video");
    CHECK(p1.streams[1].kind() == "AC-3 audio");
    CHECK(p1.streams[1].language() == "eng");
    REQUIRE(p1.descriptors.size() == 1);
    CHECK(p1.descriptors[0].summary() == "0x0B00 Conax, ECM/EMM PID 0x0300");
    CHECK(p1.name == "Channel One HD");
    CHECK(p1.provider == "Test Provider");
    CHECK(p1.serviceType == 0x19);
    CHECK(p1.scrambled());
    CHECK(p1.presentEvent == "Evening Nw");
    CHECK(p1.presentStart.find("20:00:00 UTC, 1:30:00") != std::string::npos);
    const TsProgram& p2 = a.programs.at(102);
    CHECK(p2.name == "Radio Two");
    CHECK(TsProgram::serviceTypeName(p2.serviceType) == "Radio");
    CHECK(p2.streams.at(0).kind() == "MPEG-1 audio");
    CHECK(a.haveNit);
    CHECK(a.network.name == "SatNet1");
    CHECK(a.network.id == 0x1234);
    REQUIRE(a.network.transportStreams.size() == 1);
    CHECK(a.network.transportStreams[0].descriptors.at(0).summary() ==
          "11.74950 GHz V, 19.2°E, DVB-S2 8PSK, roll-off 0.35, 27500.0 kS/s, FEC 3/4");
    CHECK(a.utcTime.find("12:34:56 UTC") != std::string::npos);
    CHECK(a.tables.at(0x00).sections == 3);
    CHECK(a.tables.at(0x02).crcErrors == 0);
    CHECK(a.pids.at(0x101).pcrs == 9);
    CHECK(a.pids.at(0x101).pesStarts == 9);
    CHECK(a.pids.at(0x101).streamId == 0xE0);
    CHECK(a.pids.at(0x101).ccErrors == 0);
    CHECK(a.pids.at(0x101).use == "H.264 / AVC video of \"Channel One HD\"");
    CHECK(a.pids.count(0x300) == 0); // the ECM PID is announced but has no packets here
    CHECK(a.pids.at(0x1FFF).use == "Null packets");
    CHECK(a.bitrate > 0);
    CHECK(dvbText(reinterpret_cast<const std::uint8_t*>("\x15" "caf\xC3\xA9"), 6) == "caf\xC3\xA9");
    CHECK(dvbText(reinterpret_cast<const std::uint8_t*>("caf\xE9"), 4) == "caf\xC3\xA9");
}

TEST_CASE("BBFrames one per row", "[dvbs2]") {
    // Three frames with data fields of 20, 50 and 30 bytes, junk and gaps between them.
    Bytes capture(13, 0x5A);
    std::vector<Bytes> frames;
    for (unsigned n : {20u, 50u, 30u}) {
        Bytes field(n);
        for (unsigned i = 0; i < n; ++i) field[i] = static_cast<std::uint8_t>(n + i);
        frames.push_back(bbFrame(field, n, 3, 188, 0, 7));
        capture.insert(capture.end(), frames.back().begin(), frames.back().end());
        capture.insert(capture.end(), {0x00, 0x11, 0x22});
    }
    const auto src = source(capture);
    JobControl control;
    BbOptions o;
    o.decode = false;
    const BbAnalysis a = analyzeBbFrames(*src, 0, src->bitSize(), o, control);
    REQUIRE(a.frames.size() == 3);
    CHECK(a.results.empty()); // nothing decoded
    BitWriter w;
    const std::uint64_t width = writeFrameRows(*src, a.frames, true, w);
    CHECK(width == (10 + 50) * 8);
    const auto rows = w.finish("rows");
    REQUIRE(rows->bitSize() == 3 * width);
    for (std::size_t r = 0; r < 3; ++r) {
        Bytes row = frames[r];
        row.resize(60, 0);
        for (std::size_t i = 0; i < 60; ++i) CHECK(readBits(*rows, r * width + i * 8, 8) == row[i]);
    }
    BitWriter d;
    CHECK(writeFrameRows(*src, a.frames, false, d) == 50 * 8);
    const auto fields = d.finish("fields");
    CHECK(readBits(*fields, 0, 8) == 20);      // first data field byte of frame 1
    CHECK(readBits(*fields, 400, 8) == 50);    // frame 2 starts the second row
}
