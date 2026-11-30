// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/DvbS2.h"

#include "core/PacketDecode.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace bd {

// ---- CRCs ----------------------------------------------------------------------------------------------

namespace {
struct Crc8Table {
    std::array<std::uint8_t, 256> t{};
    Crc8Table() {
        for (int i = 0; i < 256; ++i) {
            std::uint8_t c = static_cast<std::uint8_t>(i);
            for (int k = 0; k < 8; ++k) c = static_cast<std::uint8_t>((c & 0x80) ? (c << 1) ^ 0xD5 : c << 1);
            t[static_cast<std::size_t>(i)] = c;
        }
    }
};
struct Crc32Table {
    std::array<std::uint32_t, 256> t{};
    Crc32Table() {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            t[i] = c;
        }
    }
};
const Crc8Table kCrc8;
const Crc32Table kCrc32;
} // namespace

std::uint8_t crc8DvbS2(const std::uint8_t* data, std::size_t size, std::uint8_t crc) {
    for (std::size_t i = 0; i < size; ++i) crc = kCrc8.t[static_cast<std::uint8_t>(crc ^ data[i])];
    return crc;
}

std::uint32_t crc32Mpeg2(const std::uint8_t* data, std::size_t size, std::uint32_t crc) {
    for (std::size_t i = 0; i < size; ++i) crc = (crc << 8) ^ kCrc32.t[((crc >> 24) ^ data[i]) & 0xFF];
    return crc;
}

// ---- BBHEADER ------------------------------------------------------------------------------------------

bool BbHeader::parse(const std::uint8_t* b) {
    upl = static_cast<std::uint16_t>(b[2] << 8 | b[3]);
    dfl = static_cast<std::uint16_t>(b[4] << 8 | b[5]);
    if (dfl == 0 || dfl > 58112 || dfl % 8 != 0 || upl % 8 != 0) return false;
    const std::uint8_t c = crc8DvbS2(b, 9);
    if (b[9] != c && b[9] != (c ^ 1)) return false;
    bool zero = true;
    for (int i = 0; i < 10 && zero; ++i) zero = b[i] == 0;
    if (zero) return false;
    matype1 = b[0];
    matype2 = b[1];
    sync = b[6];
    syncd = static_cast<std::uint16_t>(b[7] << 8 | b[8]);
    crc = b[9];
    highEfficiency = b[9] != c;
    return true;
}

const char* BbHeader::tsGsName(unsigned v) {
    static const char* n[] = {"Generic packetized", "Generic continuous", "GSE-Lite / reserved", "Transport stream"};
    return n[v & 3];
}

const char* BbHeader::rollOffName(unsigned v) {
    static const char* n[] = {"0.35", "0.25", "0.20", "reserved (S2X)"};
    return n[v & 3];
}

const char* encapsulationName(Encapsulation e) {
    switch (e) {
    case Encapsulation::RawIp: return "IP in the data field";
    case Encapsulation::ReversedIp: return "Byte-swapped (reversed) IP";
    case Encapsulation::Ts: return "MPEG-TS (sync byte 0x47)";
    case Encapsulation::TsCrcSyncd: return "MPEG-TS with CRC-8, aligned by SYNCD (standard / Newtec)";
    case Encapsulation::TsCrcGeneric: return "MPEG-TS with CRC-8, from the data field start (generic)";
    case Encapsulation::GseStd: return "GSE, standard length, 8-bit fragment ID";
    case Encapsulation::GseStdSplit: return "GSE, standard length, 6-bit fragment ID + counter";
    case Encapsulation::GseLen2: return "GSE, length - 2, 8-bit fragment ID";
    case Encapsulation::GseLen2Split: return "GSE, length - 2, 6-bit fragment ID + counter";
    }
    return "";
}

const char* encapsulationId(Encapsulation e) {
    static const char* ids[] = {"ip", "rev-ip", "mpegts", "mpegts-crc-syncd", "mpegts-crc-generic",
                                "gse-stdlen-std", "gse-stdlen-split", "gse-len2-std", "gse-len2-split"};
    return ids[static_cast<int>(e)];
}

std::uint64_t EncapResult::score() const {
    // TS: packets with a verified sync / CRC. IP: packets weighted by their transport checksum. GSE also gets
    // credit for fragments that reassembled with a correct CRC-32, so it wins over a raw IP search that finds
    // the same headers inside GSE packets.
    if (isTs(kind)) return verified * 188;
    if (!isGse(kind)) return weightedIpBytes;
    const std::uint64_t wholeWithIp = std::min<std::uint64_t>(gse.whole, ip.size());
    return weightedIpBytes + tsPackets() * 188 + gse.reassembledCrcOk * 64 + wholeWithIp * 16;
}

// ---- IP ------------------------------------------------------------------------------------------------

namespace {
bool ipv4HeaderOk(const std::uint8_t* p, std::size_t avail, std::size_t& length) {
    if (avail < 20 || (p[0] >> 4) != 4) return false;
    const std::size_t ihl = (p[0] & 15u) * 4u;
    if (ihl < 20 || ihl > avail) return false;
    length = static_cast<std::size_t>(p[2] << 8 | p[3]);
    if (length < ihl || length > avail) return false;
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < ihl; i += 2) sum += static_cast<std::uint32_t>(p[i] << 8 | p[i + 1]);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return sum == 0xFFFF;
}

bool ipv6PacketOk(const std::uint8_t* p, std::size_t avail, std::size_t& length) {
    if (avail < 48 || (p[0] >> 4) != 6) return false;
    length = 40 + static_cast<std::size_t>(p[4] << 8 | p[5]);
    if (length > avail || length < 48) return false;
    const std::uint8_t next = p[6];
    if (next != 6 && next != 17 && next != 58) return false;
    return ipv6TransportChecksumOk(p, length) == 1;
}
} // namespace

std::vector<std::pair<std::size_t, std::size_t>> findIpPackets(const std::uint8_t* data, std::size_t size, bool ipv6) {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (std::size_t pos = 0; pos + 20 <= size;) {
        std::size_t len = 0;
        const unsigned v = data[pos] >> 4;
        if ((v == 4 && ipv4HeaderOk(data + pos, size - pos, len)) || (ipv6 && v == 6 && ipv6PacketOk(data + pos, size - pos, len))) {
            out.emplace_back(pos, len);
            pos += len;
        } else {
            ++pos;
        }
    }
    return out;
}

std::vector<std::uint8_t> pcapFile(const std::vector<std::vector<std::uint8_t>>& packets, std::uint32_t linkType) {
    std::vector<std::uint8_t> f;
    auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) f.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
    auto u16 = [&](std::uint16_t v) { f.push_back(static_cast<std::uint8_t>(v)); f.push_back(static_cast<std::uint8_t>(v >> 8)); };
    u32(0xA1B2C3D4); u16(2); u16(4); u32(0); u32(0); u32(65535); u32(linkType);
    std::uint32_t i = 0;
    for (const auto& p : packets) {
        u32(i / 1000); u32((i % 1000) * 1000); // 1 ms apart, so tools keep the order
        u32(static_cast<std::uint32_t>(p.size())); u32(static_cast<std::uint32_t>(p.size()));
        f.insert(f.end(), p.begin(), p.end());
        ++i;
    }
    return f;
}

namespace {

/// Collects valid IP packets of a byte stream into the result.
void collectIp(EncapResult& r, const std::uint8_t* data, std::size_t size, bool ipv6) {
    for (const auto& [off, len] : findIpPackets(data, size, ipv6)) {
        r.ip.emplace_back(data + off, data + off + len);
        r.ipBytes += len;
        const std::uint8_t* p = data + off;
        const int ok = (p[0] >> 4) == 4 ? ipv4TransportChecksumOk(p, len) : ipv6TransportChecksumOk(p, len);
        r.transportOk += ok == 1;
        r.transportBad += ok == 0;
        r.weightedIpBytes += ok == 1 ? len : ok < 0 ? len / 2 : 0;
        ++r.ipProtocols[(p[0] >> 4) == 4 ? p[9] : p[6]];
    }
}

std::string ipText(const std::uint8_t* a, bool v6) {
    std::ostringstream s;
    if (!v6) {
        s << int(a[0]) << '.' << int(a[1]) << '.' << int(a[2]) << '.' << int(a[3]);
    } else {
        s << std::hex;
        for (int i = 0; i < 16; i += 2) s << (i ? ":" : "") << (a[i] << 8 | a[i + 1]);
    }
    return s.str();
}

/// TFTP-like data blocks in UDP packets: 00 03, block number, 512 or 1024 bytes.
void collectTransfers(EncapResult& r) {
    struct Flow { unsigned size = 0; std::map<std::uint16_t, std::vector<std::uint8_t>> blocks; std::uint64_t dup = 0; };
    std::map<std::string, Flow> flows;
    for (const auto& p : r.ip) {
        const bool v6 = (p[0] >> 4) == 6;
        const std::size_t hl = v6 ? 40 : (p[0] & 15u) * 4u;
        if ((v6 ? p[6] : p[9]) != 17 || p.size() < hl + 8) continue;
        const std::uint8_t* u = p.data() + hl;
        const std::size_t payload = p.size() - hl - 8;
        if ((payload != 516 && payload != 1028) || u[8] != 0 || u[9] != 3) continue;
        std::ostringstream key;
        key << ipText(p.data() + (v6 ? 8 : 12), v6) << ':' << (u[0] << 8 | u[1]) << " > "
            << ipText(p.data() + (v6 ? 24 : 16), v6) << ':' << (u[2] << 8 | u[3]);
        Flow& f = flows[key.str()];
        f.size = static_cast<unsigned>(payload - 4);
        const auto block = static_cast<std::uint16_t>(u[10] << 8 | u[11]);
        if (!f.blocks.emplace(block, std::vector<std::uint8_t>(u + 12, u + 8 + payload)).second) ++f.dup;
    }
    for (auto& [key, f] : flows) {
        BlockTransfer t;
        t.flow = key;
        t.blockSize = f.size;
        t.blocks = f.blocks.size();
        t.duplicates = f.dup;
        for (auto& [n, b] : f.blocks) t.data.insert(t.data.end(), b.begin(), b.end());
        r.transfers.push_back(std::move(t));
    }
}

/// Plain TS: 0x47 every 188 bytes (locks after 3 packets).
void findTs(EncapResult& r, const std::vector<std::uint8_t>& d) {
    const std::size_t n = d.size();
    for (std::size_t pos = 0; pos + 188 <= n;) {
        if (!(d[pos] == 0x47 && pos + 3 * 188 <= n && d[pos + 188] == 0x47 && d[pos + 376] == 0x47)) {
            ++pos;
            ++r.skipped;
            continue;
        }
        while (pos + 188 <= n && d[pos] == 0x47) {
            r.ts.insert(r.ts.end(), d.begin() + static_cast<std::ptrdiff_t>(pos), d.begin() + static_cast<std::ptrdiff_t>(pos + 188));
            ++r.units;
            ++r.verified;
            pos += 188;
        }
    }
}

/// TS packets whose sync byte carries the CRC-8 of the previous packet's 187 bytes (DVB-S2 mode adaptation).
void findCrcTs(EncapResult& r, const std::vector<BbFrame>& frames, const std::vector<std::uint8_t>& d, bool useSyncd) {
    std::vector<std::uint8_t> carry; // a packet started in an earlier frame
    std::uint8_t prevCrc = 0;
    bool havePrev = false;
    auto emit = [&](const std::uint8_t* up) {
        const std::uint8_t expect = prevCrc;
        const bool ok = havePrev && up[0] == expect;
        r.ts.push_back(0x47);
        r.ts.insert(r.ts.end(), up + 1, up + 188);
        ++r.units;
        r.verified += ok;
        prevCrc = crc8DvbS2(up + 1, 187);
        havePrev = true;
    };
    for (const BbFrame& f : frames) {
        if (f.header.upl != 188 * 8) {
            carry.clear();
            havePrev = false;
            continue;
        }
        const std::uint8_t* field = d.data() + f.dataOffset;
        const std::size_t n = f.dataLength;
        std::size_t pos = 0;
        if (useSyncd) {
            const std::size_t syncd = f.header.syncd / 8;
            if (f.header.syncd == 0xFFFF || syncd > n) { // no packet starts here
                carry.insert(carry.end(), field, field + n);
                if (carry.size() > 188) carry.clear();
                continue;
            }
            if (!carry.empty() && carry.size() + syncd == 188) {
                carry.insert(carry.end(), field, field + syncd);
                emit(carry.data());
            } else if (!(carry.empty() && syncd == 0)) { // not where the previous frame left off: chain broken
                r.skipped += syncd;
                havePrev = false;
            }
            carry.clear();
            pos = syncd;
        } else {
            if (!carry.empty()) {
                const std::size_t need = 188 - carry.size();
                if (need <= n) {
                    carry.insert(carry.end(), field, field + need);
                    emit(carry.data());
                    pos = need;
                }
                carry.clear();
            }
        }
        for (; pos + 188 <= n; pos += 188) emit(field + pos);
        carry.assign(field + pos, field + n);
    }
}

/// GSE packets of each data field, fragment reassembly, then IP / TS-Concat from the PDUs.
void decodeGse(EncapResult& r, const std::vector<BbFrame>& frames, const std::vector<std::uint8_t>& d, bool len2, bool split, bool ipv6) {
    struct Fragment { std::uint16_t totalLength = 0; std::vector<std::uint8_t> head, body; };
    std::map<unsigned, Fragment> cache;
    std::vector<std::uint8_t> pduStream; // all PDUs one after the other, searched for IP as in dontlookup
    static const std::size_t labelBytes[4] = {6, 3, 0, 0};
    auto addPdu = [&](std::uint16_t protocol, const std::uint8_t* p, std::size_t n) {
        r.pdus.emplace_back(p, p + n);
        if (protocol == 0x0002) { // TS-Concat: whole TS packets
            for (std::size_t i = 0; i + 188 <= n; i += 188) {
                if (p[i] == 0x47) r.ts.insert(r.ts.end(), p + i, p + i + 188);
            }
        } else if (protocol == 0x0001 && n > 14) { // bridged frame: MAC header, then the frame's payload
            pduStream.insert(pduStream.end(), p + 14, p + n);
        } else {
            pduStream.insert(pduStream.end(), p, p + n);
        }
    };
    for (const BbFrame& f : frames) {
        const std::uint8_t* field = d.data() + f.dataOffset;
        const std::size_t n = f.dataLength;
        std::size_t pos = 0;
        while (pos + 2 <= n) {
            const std::uint8_t b0 = field[pos];
            const unsigned s = b0 >> 7, e = (b0 >> 6) & 1, lt = (b0 >> 4) & 3;
            const unsigned len = (b0 & 15u) << 8 | field[pos + 1];
            if (s == 0 && e == 0 && lt == 0 && len == 0) { // padding: the rest of the data field
                ++r.gse.padding;
                ++r.units;
                break;
            }
            const long plen = len2 ? static_cast<long>(len) - 2 : static_cast<long>(len);
            const std::size_t label = labelBytes[lt];
            std::size_t need = 0;
            if (s && e) need = 2 + label;
            else if (s) need = 5 + label;
            else if (e) need = 5;
            else need = 1;
            if (plen < static_cast<long>(need) || pos + 2 + static_cast<std::size_t>(plen) > n) {
                ++pos; // not a GSE packet here: look one byte further
                ++r.skipped;
                continue;
            }
            const std::uint8_t* p = field + pos + 2;
            const auto size = static_cast<std::size_t>(plen);
            ++r.units;
            if (s && e) {
                ++r.gse.whole;
                const auto protocol = static_cast<std::uint16_t>(p[0] << 8 | p[1]);
                ++r.gse.protocols[protocol];
                ++r.gse.labelTypes[lt];
                addPdu(protocol, p + 2 + label, size - 2 - label);
            } else {
                const unsigned id = split ? p[0] >> 2 : p[0];
                if (s) {
                    ++r.gse.start;
                    const auto protocol = static_cast<std::uint16_t>(p[3] << 8 | p[4]);
                    ++r.gse.protocols[protocol];
                    ++r.gse.labelTypes[lt];
                    if (cache.count(id)) ++r.gse.collisions;
                    Fragment& fr = cache[id];
                    fr.totalLength = static_cast<std::uint16_t>(p[1] << 8 | p[2]);
                    fr.head.assign(p + 1, p + 5 + label); // total length, protocol, label (for the CRC)
                    fr.body.assign(p + 5 + label, p + size);
                } else {
                    auto it = cache.find(id);
                    if (!e) {
                        ++r.gse.middle;
                        if (it != cache.end()) it->second.body.insert(it->second.body.end(), p + 1, p + size);
                        else ++r.gse.orphans;
                    } else {
                        ++r.gse.end;
                        if (it == cache.end()) {
                            ++r.gse.orphans;
                        } else {
                            Fragment fr = std::move(it->second);
                            cache.erase(it);
                            fr.body.insert(fr.body.end(), p + 1, p + size - 4);
                            std::uint32_t crc = crc32Mpeg2(fr.head.data(), fr.head.size());
                            crc = crc32Mpeg2(fr.body.data(), fr.body.size(), crc);
                            const std::uint32_t got = static_cast<std::uint32_t>(p[size - 4]) << 24 | p[size - 3] << 16 | p[size - 2] << 8 | p[size - 1];
                            const bool crcOk = crc == got;
                            if (crcOk || fr.totalLength >= fr.body.size()) {
                                ++r.gse.reassembled;
                                r.gse.reassembledCrcOk += crcOk;
                                r.verified += crcOk;
                                const auto protocol = static_cast<std::uint16_t>(fr.head[2] << 8 | fr.head[3]);
                                addPdu(protocol, fr.body.data(), fr.body.size());
                            }
                        }
                    }
                }
            }
            pos += 2 + size;
        }
    }
    collectIp(r, pduStream.data(), pduStream.size(), ipv6);
    r.verified += r.ip.size();
}

} // namespace

EncapResult decodeEncapsulation(Encapsulation kind, const std::vector<BbFrame>& frames, const std::vector<std::uint8_t>& data, bool ipv6) {
    EncapResult r;
    r.kind = kind;
    switch (kind) {
    case Encapsulation::RawIp:
        collectIp(r, data.data(), data.size(), ipv6);
        r.units = r.verified = r.ip.size();
        break;
    case Encapsulation::ReversedIp: {
        std::vector<std::uint8_t> flipped;
        flipped.reserve(data.size());
        for (const BbFrame& f : frames) {
            std::vector<std::uint8_t> field(data.begin() + static_cast<std::ptrdiff_t>(f.dataOffset),
                                            data.begin() + static_cast<std::ptrdiff_t>(f.dataOffset + f.dataLength));
            for (std::size_t i = 0; i + 1 < field.size(); i += 2) std::swap(field[i], field[i + 1]);
            if (field.size() > 2) flipped.insert(flipped.end(), field.begin() + 2, field.end()); // as dontlookup
        }
        collectIp(r, flipped.data(), flipped.size(), ipv6);
        r.units = r.verified = r.ip.size();
        break;
    }
    case Encapsulation::Ts: findTs(r, data); break;
    case Encapsulation::TsCrcSyncd: findCrcTs(r, frames, data, true); break;
    case Encapsulation::TsCrcGeneric: findCrcTs(r, frames, data, false); break;
    case Encapsulation::GseStd: decodeGse(r, frames, data, false, false, ipv6); break;
    case Encapsulation::GseStdSplit: decodeGse(r, frames, data, false, true, ipv6); break;
    case Encapsulation::GseLen2: decodeGse(r, frames, data, true, false, ipv6); break;
    case Encapsulation::GseLen2Split: decodeGse(r, frames, data, true, true, ipv6); break;
    }
    collectTransfers(r);
    return r;
}

BbAnalysis analyzeBbFrames(const BitSource& src, BitPos begin, BitPos end, const BbOptions& o, JobControl& control) {
    BbAnalysis a;
    end = std::min(end, src.bitSize());
    const bool aligned = !o.anyBit;
    if (aligned) begin = (begin + 7) / 8 * 8;
    const std::uint8_t* raw = src.data();
    const std::uint8_t* map = src.byteMap();
    auto byteAt = [&](BitPos p) -> std::uint8_t {
        if (aligned) {
            const std::uint8_t b = raw[p >> 3];
            return map ? map[b] : b;
        }
        return static_cast<std::uint8_t>(readBits(src, p, 8));
    };
    const BitPos step = aligned ? 8 : 1;
    control.setTotal(end > begin ? end - begin : 0);
    BitPos lastReport = begin, prevEnd = begin;
    std::uint8_t hdr[10];
    std::vector<std::uint8_t> frame;
    for (BitPos pos = begin; pos + 80 <= end;) {
        if (pos - lastReport >= (BitPos{1} << 23)) {
            control.advance(pos - lastReport);
            lastReport = pos;
            if (control.cancelled()) {
                a.cancelled = true;
                return a;
            }
        }
        // Cheap checks first: DFL and UPL.
        const std::uint8_t b4 = byteAt(pos + 32), b5 = byteAt(pos + 40);
        const unsigned dfl = b4 << 8 | b5;
        if ((b5 & 7) || dfl == 0 || dfl > 58112) { pos += step; continue; }
        if (byteAt(pos + 24) & 7) { pos += step; continue; }
        for (int i = 0; i < 10; ++i) hdr[i] = byteAt(pos + 8u * static_cast<unsigned>(i));
        BbHeader h;
        const BitPos frameBits = 80 + BitPos{dfl};
        if (!h.parse(hdr) || pos + frameBits > end) { pos += step; continue; }
        // A frame.
        BbFrame f;
        f.pos = pos;
        f.header = h;
        frame.resize(10 + dfl / 8);
        std::memcpy(frame.data(), hdr, 10);
        for (unsigned i = 0; i < dfl / 8; ++i) frame[10 + i] = byteAt(pos + 80 + 8u * i);
        // Some captures end the frame with a CRC-32 (initial value 0) inside DFL.
        f.dataLength = dfl / 8;
        if (frame.size() > 14) {
            const std::size_t n = frame.size();
            const std::uint32_t want = static_cast<std::uint32_t>(frame[n - 4]) << 24 | frame[n - 3] << 16 | frame[n - 2] << 8 | frame[n - 1];
            if (crc32Mpeg2(frame.data(), n - 4, 0) == want) {
                f.trailingCrc = true;
                f.dataLength -= 4;
                ++a.trailingCrcFrames;
            }
        }
        a.highEfficiencyFrames += h.highEfficiency;
        f.dataOffset = a.data.size();
        a.data.insert(a.data.end(), frame.begin() + 10, frame.begin() + 10 + f.dataLength);
        // The gap since the previous frame.
        if (pos > prevEnd) {
            bool zero = true;
            for (BitPos g = prevEnd; g + 8 <= pos && zero; g += 8) zero = byteAt(g) == 0;
            if (zero) ++a.zeroGaps;
            else a.skippedBytes += (pos - prevEnd) / 8;
        }
        a.frames.push_back(f);
        pos += frameBits;
        prevEnd = pos;
        if (a.frames.size() >= o.maxFrames) {
            a.truncated = true;
            break;
        }
    }
    control.advance(end > lastReport ? end - lastReport : 0);
    a.searchedBytes = (end - begin) / 8;
    if (!o.decode) return a;
    std::vector<Encapsulation> kinds = o.encapsulations;
    if (kinds.empty()) {
        for (int i = 0; i < kEncapsulations; ++i) kinds.push_back(static_cast<Encapsulation>(i));
    }
    std::uint64_t bestScore = 0;
    for (Encapsulation k : kinds) {
        if (control.cancelled()) {
            a.cancelled = true;
            return a;
        }
        a.results.push_back(decodeEncapsulation(k, a.frames, a.data, o.ipv6));
        const std::uint64_t s = a.results.back().score();
        if (s > bestScore) {
            bestScore = s;
            a.best = static_cast<int>(a.results.size()) - 1;
        }
    }
    return a;
}

std::uint64_t writeFrameRows(const BitSource& src, const std::vector<BbFrame>& frames, bool withHeader, BitWriter& out) {
    // The whole frame on the line: header + DFL bits (a trailing CRC-32 inside DFL stays with the frame).
    auto bitsOf = [&](const BbFrame& f) { return std::uint64_t{f.header.dfl} + (withHeader ? 80 : 0); };
    std::uint64_t width = 0;
    for (const BbFrame& f : frames) width = std::max(width, bitsOf(f));
    for (const BbFrame& f : frames) {
        const BitPos start = f.pos + (withHeader ? 0 : 80);
        const std::uint64_t n = bitsOf(f);
        for (std::uint64_t done = 0; done < n;) {
            const auto k = static_cast<unsigned>(std::min<std::uint64_t>(64, n - done));
            out.writeBits(readBits(src, start + done, k), k);
            done += k;
        }
        for (std::uint64_t z = n; z < width;) {
            const auto k = static_cast<unsigned>(std::min<std::uint64_t>(64, width - z));
            out.writeBits(0, k);
            z += k;
        }
    }
    return width;
}

} // namespace bd
