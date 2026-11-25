// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic DVB-S2 captures for the tests: IP packets, GSE packets, BBFrames and a transport stream with tables.
#pragma once

#include "core/BitSource.h"
#include "core/DvbS2.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace dvbtest {

using namespace bd;
using Bytes = std::vector<std::uint8_t>;


inline void put16(Bytes& b, unsigned v) { b.push_back(static_cast<std::uint8_t>(v >> 8)); b.push_back(static_cast<std::uint8_t>(v)); }
inline void put32(Bytes& b, std::uint32_t v) { put16(b, v >> 16); put16(b, v & 0xFFFF); }

/// An IPv4 / UDP packet with a valid header checksum.
inline Bytes ipv4Udp(unsigned id, std::size_t payload, unsigned dport = 5000, Bytes body = {}) {
    Bytes p{0x45, 0x00};
    put16(p, static_cast<unsigned>(20 + 8 + payload));
    put16(p, id);
    put16(p, 0);
    p.push_back(64);
    p.push_back(17);
    put16(p, 0);
    for (int i = 0; i < 4; ++i) p.push_back(static_cast<std::uint8_t>(10 + i));
    for (int i = 0; i < 4; ++i) p.push_back(static_cast<std::uint8_t>(192 - i));
    std::uint32_t sum = 0;
    for (int i = 0; i < 20; i += 2) sum += static_cast<std::uint32_t>(p[i] << 8 | p[i + 1]);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    p[10] = static_cast<std::uint8_t>(~sum >> 8);
    p[11] = static_cast<std::uint8_t>(~sum);
    put16(p, 1234);
    put16(p, dport);
    put16(p, static_cast<unsigned>(8 + payload));
    put16(p, 0); // no UDP checksum
    if (body.empty()) for (std::size_t i = 0; i < payload; ++i) p.push_back(static_cast<std::uint8_t>(id + i));
    else p.insert(p.end(), body.begin(), body.end());
    return p;
}

/// A BBFrame: header (TS/GS, UPL, SYNCD) + data field padded with zeros to dfl bytes.
inline Bytes bbFrame(Bytes field, unsigned dflBytes, unsigned tsgs = 0, unsigned upl = 0, unsigned syncd = 0, unsigned isi = 0) {
    field.resize(dflBytes, 0);
    Bytes h{static_cast<std::uint8_t>(tsgs << 6 | 0x30 | 0x01), static_cast<std::uint8_t>(isi)};
    put16(h, upl * 8);
    put16(h, dflBytes * 8);
    h.push_back(tsgs == 3 ? 0x47 : 0);
    put16(h, syncd);
    h.push_back(crc8DvbS2(h.data(), 9));
    h.insert(h.end(), field.begin(), field.end());
    return h;
}

/// GSE packets of a PDU: whole when it fits, otherwise start / middle / end fragments of at most `maxPart` bytes.
inline std::vector<Bytes> gsePackets(const Bytes& pdu, unsigned fragId, std::size_t maxPart, bool len2, bool split, unsigned counter = 0) {
    std::vector<Bytes> out;
    auto header = [&](unsigned s, unsigned e, unsigned lt, std::size_t payload) {
        Bytes h;
        const std::size_t len = payload + (len2 ? 2 : 0);
        h.push_back(static_cast<std::uint8_t>(s << 7 | e << 6 | lt << 4 | (len >> 8)));
        h.push_back(static_cast<std::uint8_t>(len));
        return h;
    };
    // Split IDs: 6-bit ID + a 2-bit counter that counts the fragments.
    auto id = [&] { return static_cast<std::uint8_t>(split ? (fragId << 2 | (counter++ & 3)) : fragId); };
    if (pdu.size() + 2 <= maxPart) {
        Bytes p = header(1, 1, 2, pdu.size() + 2);
        put16(p, 0x0800);
        p.insert(p.end(), pdu.begin(), pdu.end());
        out.push_back(p);
        return out;
    }
    // CRC-32 over total length, protocol type and the PDU.
    Bytes crcIn;
    put16(crcIn, static_cast<unsigned>(pdu.size() + 2 + 4));
    put16(crcIn, 0x0800);
    crcIn.insert(crcIn.end(), pdu.begin(), pdu.end());
    const std::uint32_t crc = crc32Mpeg2(crcIn.data(), crcIn.size());
    std::size_t at = 0;
    const std::size_t first = maxPart - 5;
    {
        Bytes p = header(1, 0, 2, 5 + first);
        p.push_back(id());
        put16(p, static_cast<unsigned>(pdu.size() + 2 + 4));
        put16(p, 0x0800);
        p.insert(p.end(), pdu.begin(), pdu.begin() + static_cast<std::ptrdiff_t>(first));
        out.push_back(p);
        at = first;
    }
    while (pdu.size() - at > maxPart - 5) {
        const std::size_t n = maxPart - 1;
        Bytes p = header(0, 0, 0, 1 + n);
        p.push_back(id());
        p.insert(p.end(), pdu.begin() + static_cast<std::ptrdiff_t>(at), pdu.begin() + static_cast<std::ptrdiff_t>(at + n));
        out.push_back(p);
        at += n;
    }
    Bytes p = header(0, 1, 0, 1 + (pdu.size() - at) + 4);
    p.push_back(id());
    p.insert(p.end(), pdu.begin() + static_cast<std::ptrdiff_t>(at), pdu.end());
    put32(p, crc);
    out.push_back(p);
    return out;
}

inline std::shared_ptr<MemorySource> source(const Bytes& b) { return std::make_shared<MemorySource>(b); }

// ---- TS ------------------------------------------------------------------------------------------------

inline Bytes section(unsigned tid, unsigned ext, const Bytes& body, unsigned version = 3) {
    Bytes s{static_cast<std::uint8_t>(tid)};
    const std::size_t len = 5 + body.size() + 4;
    s.push_back(static_cast<std::uint8_t>(0xB0 | len >> 8));
    s.push_back(static_cast<std::uint8_t>(len));
    put16(s, ext);
    s.push_back(static_cast<std::uint8_t>(0xC1 | version << 1));
    s.push_back(0);
    s.push_back(0);
    s.insert(s.end(), body.begin(), body.end());
    put32(s, crc32Mpeg2(s.data(), s.size()));
    return s;
}

/// TS packets carrying a section on a PID (pointer field 0), padded with 0xFF.
inline void psiPackets(Bytes& ts, unsigned pid, const Bytes& sec, unsigned& cc) {
    for (std::size_t at = 0; at < sec.size() || at == 0;) {
        Bytes p{0x47, static_cast<std::uint8_t>((at == 0 ? 0x40 : 0) | pid >> 8), static_cast<std::uint8_t>(pid), static_cast<std::uint8_t>(0x10 | (cc++ & 15))};
        if (at == 0) p.push_back(0);
        const std::size_t n = std::min(sec.size() - at, 188 - p.size());
        p.insert(p.end(), sec.begin() + static_cast<std::ptrdiff_t>(at), sec.begin() + static_cast<std::ptrdiff_t>(at + n));
        p.resize(188, 0xFF);
        ts.insert(ts.end(), p.begin(), p.end());
        at += n;
        if (at >= sec.size()) break;
    }
}


inline Bytes sampleTs() {
    Bytes ts;
    unsigned cc[8] = {};
    // PAT: NIT on 0x10, program 101 -> PMT 0x100, program 102 -> PMT 0x200
    Bytes pat;
    put16(pat, 0); put16(pat, 0xE010);
    put16(pat, 101); put16(pat, 0xE100);
    put16(pat, 102); put16(pat, 0xE200);
    // PMT 101: PCR 0x101, H.264 0x101, AC-3 (stream type 6 + descriptor) 0x102 with language "eng", CA descriptor
    Bytes pmt1;
    put16(pmt1, 0xE101);
    Bytes ca{0x09, 4, 0x0B, 0x00, 0xE3, 0x00}; // Conax, ECM 0x300
    put16(pmt1, 0xF000 | static_cast<unsigned>(ca.size()));
    pmt1.insert(pmt1.end(), ca.begin(), ca.end());
    pmt1.push_back(0x1B); put16(pmt1, 0xE101); put16(pmt1, 0xF000);
    Bytes ac3{0x6A, 1, 0x00, 0x0A, 4, 'e', 'n', 'g', 0};
    pmt1.push_back(0x06); put16(pmt1, 0xE102); put16(pmt1, 0xF000 | static_cast<unsigned>(ac3.size()));
    pmt1.insert(pmt1.end(), ac3.begin(), ac3.end());
    Bytes pmt2;
    put16(pmt2, 0xE201); put16(pmt2, 0xF000);
    pmt2.push_back(0x03); put16(pmt2, 0xE201); put16(pmt2, 0xF000);
    // SDT: two services
    Bytes sdt;
    put16(sdt, 0x0001); sdt.push_back(0xFF);
    auto service = [&](unsigned id, unsigned type, const std::string& prov, const std::string& name, bool ca) {
        Bytes d{0x48, 0, static_cast<std::uint8_t>(type), static_cast<std::uint8_t>(prov.size())};
        d.insert(d.end(), prov.begin(), prov.end());
        d.push_back(static_cast<std::uint8_t>(name.size()));
        d.insert(d.end(), name.begin(), name.end());
        d[1] = static_cast<std::uint8_t>(d.size() - 2);
        put16(sdt, id);
        sdt.push_back(0xFD);
        put16(sdt, 0x8000 | (ca ? 0x1000u : 0u) | static_cast<unsigned>(d.size()));
        sdt.insert(sdt.end(), d.begin(), d.end());
    };
    service(101, 0x19, "Test Provider", "Channel One HD", true);
    service(102, 0x02, "Test Provider", "Radio Two", false);
    // NIT: network name + one TS with a satellite delivery descriptor
    Bytes nit;
    Bytes nn{0x40, 7, 'S', 'a', 't', 'N', 'e', 't', '1'};
    put16(nit, 0xF000 | static_cast<unsigned>(nn.size()));
    nit.insert(nit.end(), nn.begin(), nn.end());
    Bytes sat{0x43, 11, 0x01, 0x17, 0x49, 0x50, 0x01, 0x92, 0x80 | 0x20 | 0x04 | 0x02, 0x02, 0x75, 0x00, 0x03}; // 11.7495 GHz, 19.2E, V, S2 8PSK, 27500, 3/4
    put16(nit, 0xF000 | static_cast<unsigned>(6 + sat.size()));
    put16(nit, 7); put16(nit, 1); put16(nit, 0xF000 | static_cast<unsigned>(sat.size()));
    nit.insert(nit.end(), sat.begin(), sat.end());
    // EIT present for 101
    Bytes eit;
    put16(eit, 7); put16(eit, 1); eit.push_back(0); eit.push_back(0x4E);
    put16(eit, 1); put16(eit, 0xEC4F); eit.push_back(0x20); eit.push_back(0x00); eit.push_back(0x00); // 2024-... 20:00:00
    eit.push_back(0x01); eit.push_back(0x30); eit.push_back(0x00);
    Bytes se{0x4D, 0, 'e', 'n', 'g', 10, 'E', 'v', 'e', 'n', 'i', 'n', 'g', ' ', 'N', 'w', 0};
    se[1] = static_cast<std::uint8_t>(se.size() - 2);
    put16(eit, 0x8000 | static_cast<unsigned>(se.size()));
    eit.insert(eit.end(), se.begin(), se.end());
    // TDT
    Bytes tdt{0x70, 0x70, 0x05, 0xEC, 0x4F, 0x12, 0x34, 0x56};

    for (int round = 0; round < 3; ++round) {
        psiPackets(ts, 0x0000, section(0x00, 7, pat), cc[0]);
        psiPackets(ts, 0x0100, section(0x02, 101, pmt1), cc[1]);
        psiPackets(ts, 0x0200, section(0x02, 102, pmt2), cc[2]);
        psiPackets(ts, 0x0011, section(0x42, 7, sdt), cc[3]);
        psiPackets(ts, 0x0010, section(0x40, 0x1234, nit), cc[4]);
        psiPackets(ts, 0x0012, section(0x4E, 101, eit), cc[5]);
        psiPackets(ts, 0x0014, tdt, cc[6]);
        // Video with a PCR every 10 packets, 40 ms apart, and PES starts.
        for (int k = 0; k < 30; ++k) {
            Bytes p{0x47, static_cast<std::uint8_t>((k % 10 == 0 ? 0x40 : 0) | 0x01), 0x01, static_cast<std::uint8_t>(0x30 | (cc[7]++ & 15))};
            const std::uint64_t pcr = static_cast<std::uint64_t>(round * 30 + k) / 10 * 27'000'000ull / 25 / 300 + 1;
            p.push_back(7);
            p.push_back(k % 10 == 0 ? 0x10 : 0x00);
            p.push_back(static_cast<std::uint8_t>(pcr >> 25)); p.push_back(static_cast<std::uint8_t>(pcr >> 17));
            p.push_back(static_cast<std::uint8_t>(pcr >> 9)); p.push_back(static_cast<std::uint8_t>(pcr >> 1));
            p.push_back(static_cast<std::uint8_t>((pcr & 1) << 7 | 0x7E)); p.push_back(0);
            if (k % 10 == 0) { p.push_back(0); p.push_back(0); p.push_back(1); p.push_back(0xE0); }
            p.resize(188, 0xAA);
            ts.insert(ts.end(), p.begin(), p.end());
        }
    }
    // A null packet
    Bytes nul{0x47, 0x1F, 0xFF, 0x10};
    nul.resize(188, 0xFF);
    ts.insert(ts.end(), nul.begin(), nul.end());
    return ts;
}

} // namespace dvbtest
