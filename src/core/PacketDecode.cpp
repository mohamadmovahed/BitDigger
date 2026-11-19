// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PacketDecode.h"

#include <algorithm>
#include <cstdio>

namespace bd {

namespace {

unsigned be16(const std::uint8_t* p) { return (unsigned(p[0]) << 8) | p[1]; }
std::uint32_t be32(const std::uint8_t* p) { return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3]; }

std::string hexv(std::uint64_t v, int digits) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%0*llX", digits, static_cast<unsigned long long>(v));
    return buf;
}
std::string mac(const std::uint8_t* p) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02x:%02x:%02x:%02x:%02x:%02x", p[0], p[1], p[2], p[3], p[4], p[5]);
    return buf;
}
std::string ip4(const std::uint8_t* p) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
    return buf;
}
std::string ip6(const std::uint8_t* p) {
    // RFC 5952 style: longest run of zero groups as "::".
    unsigned g[8];
    for (int i = 0; i < 8; ++i) g[i] = be16(p + 2 * i);
    int bestStart = -1, bestLen = 0;
    for (int i = 0; i < 8;) {
        if (g[i] != 0) { ++i; continue; }
        int j = i;
        while (j < 8 && g[j] == 0) ++j;
        if (j - i > bestLen && j - i > 1) { bestStart = i; bestLen = j - i; }
        i = j;
    }
    std::string s;
    for (int i = 0; i < 8; ++i) {
        if (i == bestStart) {
            s += "::";
            i += bestLen - 1;
            continue;
        }
        if (!s.empty() && s.back() != ':') s += ':';
        char buf[8];
        std::snprintf(buf, sizeof buf, "%x", g[i]);
        s += buf;
    }
    return s;
}
std::string etherTypeName(unsigned t) {
    switch (t) {
    case 0x0800: return "IPv4";
    case 0x86DD: return "IPv6";
    case 0x0806: return "ARP";
    case 0x8100: return "VLAN";
    case 0x88A8: return "QinQ";
    case 0x8847: return "MPLS";
    case 0x88CC: return "LLDP";
    default: return t <= 1500 ? "length (IEEE 802.3)" : "";
    }
}
std::string protoName(unsigned p) {
    switch (p) {
    case 1: return "ICMP";
    case 2: return "IGMP";
    case 6: return "TCP";
    case 17: return "UDP";
    case 41: return "IPv6";
    case 47: return "GRE";
    case 50: return "ESP";
    case 51: return "AH";
    case 58: return "ICMPv6";
    case 89: return "OSPF";
    case 132: return "SCTP";
    default: return "";
    }
}
std::string named(unsigned v, const std::string& name) {
    return name.empty() ? std::to_string(v) : std::to_string(v) + " (" + name + ")";
}

struct Out {
    std::vector<PacketField>& f;
    std::uint64_t base = 0; ///< byte offset of the current layer
    void layer(const std::string& name, std::size_t bytes, const std::string& summary = {}) {
        f.push_back({0, name, summary, base * 8, bytes * 8, false});
    }
    void field(const std::string& name, const std::string& value, std::uint64_t byteOff, std::uint64_t bits,
               std::uint64_t bitInByte = 0, bool problem = false) {
        f.push_back({1, name, value, (base + byteOff) * 8 + bitInByte, bits, problem});
    }
};

std::uint32_t fold(std::uint32_t s) {
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return s;
}

void decodeTransport(Out& o, unsigned proto, const std::uint8_t* p, std::size_t avail, std::size_t declared, int checksumOk);

void decodeIPv4(Out& o, const std::uint8_t* p, std::size_t size) {
    const unsigned ihl = (p[0] & 15u) * 4;
    if (size < 20 || ihl < 20 || size < ihl) return;
    const unsigned total = be16(p + 2);
    const bool hdrOk = fold(onesComplementSum(p, ihl)) == 0xFFFF;
    o.layer("IPv4", std::min<std::size_t>(size, total), ip4(p + 12) + " -> " + ip4(p + 16) + ", " + named(p[9], protoName(p[9])));
    o.field("Version", std::to_string(p[0] >> 4), 0, 4);
    o.field("Header length", std::to_string(ihl) + " bytes", 0, 4, 4);
    o.field("DSCP / ECN", hexv(p[1], 2), 1, 8);
    o.field("Total length", std::to_string(total), 2, 16, 0, total > size);
    o.field("Identification", hexv(be16(p + 4), 4), 4, 16);
    const unsigned flags = p[6] >> 5;
    o.field("Flags", std::string(flags & 2 ? "DF " : "") + (flags & 1 ? "MF" : "") + (flags & 4 ? " reserved!" : ""), 6, 3);
    o.field("Fragment offset", std::to_string((be16(p + 6) & 0x1FFF) * 8), 6, 13, 3);
    o.field("TTL", std::to_string(p[8]), 8, 8);
    o.field("Protocol", named(p[9], protoName(p[9])), 9, 8);
    o.field("Header checksum", hexv(be16(p + 10), 4) + (hdrOk ? " (correct)" : " (wrong)"), 10, 16, 0, !hdrOk);
    o.field("Source", ip4(p + 12), 12, 32);
    o.field("Destination", ip4(p + 16), 16, 32);
    if (ihl > 20) o.field("Options", std::to_string(ihl - 20) + " bytes", 20, (ihl - 20) * 8);
    if ((be16(p + 6) & 0x1FFF) != 0) return; // not the first fragment
    const std::size_t end = std::min<std::size_t>(size, total);
    if (end <= ihl) return;
    const int ok = ipv4TransportChecksumOk(p, size);
    o.base += ihl;
    decodeTransport(o, p[9], p + ihl, end - ihl, total > ihl ? total - ihl : 0, ok);
}

void decodeIPv6(Out& o, const std::uint8_t* p, std::size_t size) {
    if (size < 40) return;
    const unsigned payload = be16(p + 4);
    o.layer("IPv6", std::min<std::size_t>(size, 40 + payload), ip6(p + 8) + " -> " + ip6(p + 24) + ", " + named(p[6], protoName(p[6])));
    o.field("Version", std::to_string(p[0] >> 4), 0, 4);
    o.field("Traffic class", hexv(((p[0] & 15u) << 4) | (p[1] >> 4), 2), 0, 8, 4);
    o.field("Flow label", hexv(((p[1] & 15u) << 16) | be16(p + 2), 5), 1, 20, 4);
    o.field("Payload length", std::to_string(payload), 4, 16, 0, 40 + payload > size);
    o.field("Next header", named(p[6], protoName(p[6])), 6, 8);
    o.field("Hop limit", std::to_string(p[7]), 7, 8);
    o.field("Source", ip6(p + 8), 8, 128);
    o.field("Destination", ip6(p + 24), 24, 128);
    const int ok = ipv6TransportChecksumOk(p, size);
    o.base += 40;
    decodeTransport(o, p[6], p + 40, std::min<std::size_t>(size - 40, payload), payload, ok);
}

void decodeTransport(Out& o, unsigned proto, const std::uint8_t* p, std::size_t avail, std::size_t declared, int ok) {
    const std::string status = ok == 1 ? " (correct)" : ok == 0 ? " (wrong)" : "";
    if (proto == 17 && avail >= 8) {
        o.layer("UDP", avail, std::to_string(be16(p)) + " -> " + std::to_string(be16(p + 2)));
        o.field("Source port", std::to_string(be16(p)), 0, 16);
        o.field("Destination port", std::to_string(be16(p + 2)), 2, 16);
        o.field("Length", std::to_string(be16(p + 4)), 4, 16, 0, be16(p + 4) != declared);
        o.field("Checksum", hexv(be16(p + 6), 4) + (be16(p + 6) == 0 ? " (none)" : status), 6, 16, 0, ok == 0);
        if (avail > 8) o.field("Payload", std::to_string(avail - 8) + " bytes", 8, (avail - 8) * 8);
    } else if (proto == 6 && avail >= 20) {
        const unsigned off = (p[12] >> 4) * 4u;
        o.layer("TCP", avail, std::to_string(be16(p)) + " -> " + std::to_string(be16(p + 2)));
        o.field("Source port", std::to_string(be16(p)), 0, 16);
        o.field("Destination port", std::to_string(be16(p + 2)), 2, 16);
        o.field("Sequence number", std::to_string(be32(p + 4)), 4, 32);
        o.field("Acknowledgment", std::to_string(be32(p + 8)), 8, 32);
        o.field("Header length", std::to_string(off) + " bytes", 12, 4);
        std::string flags;
        const char* names[] = {"FIN", "SYN", "RST", "PSH", "ACK", "URG", "ECE", "CWR"};
        for (int i = 7; i >= 0; --i) if (p[13] & (1u << i)) flags += std::string(flags.empty() ? "" : " ") + names[i];
        o.field("Flags", flags.empty() ? "none" : flags, 13, 8);
        o.field("Window", std::to_string(be16(p + 14)), 14, 16);
        o.field("Checksum", hexv(be16(p + 16), 4) + status, 16, 16, 0, ok == 0);
        o.field("Urgent pointer", std::to_string(be16(p + 18)), 18, 16);
        if (off > 20 && off <= avail) o.field("Options", std::to_string(off - 20) + " bytes", 20, (off - 20) * 8);
        if (avail > off) o.field("Payload", std::to_string(avail - off) + " bytes", off, (avail - off) * 8);
    } else if ((proto == 1 || proto == 58) && avail >= 4) {
        o.layer(proto == 1 ? "ICMP" : "ICMPv6", avail, "type " + std::to_string(p[0]) + ", code " + std::to_string(p[1]));
        o.field("Type", std::to_string(p[0]), 0, 8);
        o.field("Code", std::to_string(p[1]), 1, 8);
        o.field("Checksum", hexv(be16(p + 2), 4) + status, 2, 16, 0, ok == 0);
        if (avail > 4) o.field("Rest", std::to_string(avail - 4) + " bytes", 4, (avail - 4) * 8);
    }
}

bool decodeEthernet(Out& o, const std::uint8_t* p, std::size_t size) {
    if (size < 14) return false;
    std::size_t off = 12;
    unsigned type = be16(p + 12);
    o.layer("Ethernet", size, mac(p + 6) + " -> " + mac(p));
    o.field("Destination", mac(p), 0, 48);
    o.field("Source", mac(p + 6), 6, 48);
    while ((type == 0x8100 || type == 0x88A8) && size >= off + 6) {
        o.field("VLAN tag", "ID " + std::to_string(be16(p + off + 2) & 0xFFF) + ", priority " + std::to_string(p[off + 2] >> 5), off, 32);
        off += 4;
        type = be16(p + off);
    }
    o.field("EtherType", hexv(type, 4) + (etherTypeName(type).empty() ? "" : " (" + etherTypeName(type) + ")"), off, 16);
    off += 2;
    o.base += off;
    if (type == 0x0800) decodeIPv4(o, p + off, size - off);
    else if (type == 0x86DD) decodeIPv6(o, p + off, size - off);
    else if (type == 0x0806 && size >= off + 28) {
        const std::uint8_t* a = p + off;
        o.layer("ARP", 28, be16(a + 6) == 1 ? "request" : "reply");
        o.field("Operation", be16(a + 6) == 1 ? "request" : be16(a + 6) == 2 ? "reply" : std::to_string(be16(a + 6)), 6, 16);
        o.field("Sender MAC", mac(a + 8), 8, 48);
        o.field("Sender IP", ip4(a + 14), 14, 32);
        o.field("Target MAC", mac(a + 18), 18, 48);
        o.field("Target IP", ip4(a + 24), 24, 32);
    }
    return true;
}

} // namespace

std::uint32_t onesComplementSum(const std::uint8_t* b, std::size_t size, std::uint32_t sum) {
    std::size_t i = 0;
    for (; i + 1 < size; i += 2) sum += (std::uint32_t(b[i]) << 8) | b[i + 1];
    if (i < size) sum += std::uint32_t(b[i]) << 8;
    return fold(sum);
}

int ipv4TransportChecksumOk(const std::uint8_t* p, std::size_t size) {
    if (size < 20) return -1;
    const unsigned ihl = (p[0] & 15u) * 4, total = be16(p + 2), proto = p[9];
    if (total > size || total < ihl || (be16(p + 6) & 0x3FFF) != 0) return -1; // truncated or fragmented
    const std::size_t len = total - ihl;
    const std::uint8_t* t = p + ihl;
    if (proto == 1) return len >= 4 ? fold(onesComplementSum(t, len)) == 0xFFFF : -1;
    if (proto != 6 && proto != 17) return -1;
    if (proto == 17 && (len < 8 || be16(t + 6) == 0)) return -1;
    if (proto == 6 && len < 20) return -1;
    std::uint32_t sum = onesComplementSum(p + 12, 8); // addresses
    sum += proto + static_cast<std::uint32_t>(len);
    return fold(onesComplementSum(t, len, sum)) == 0xFFFF ? 1 : 0;
}

int ipv6TransportChecksumOk(const std::uint8_t* p, std::size_t size) {
    if (size < 40) return -1;
    const std::size_t len = be16(p + 4);
    const unsigned next = p[6];
    if (40 + len > size || (next != 6 && next != 17 && next != 58)) return -1;
    const std::uint8_t* t = p + 40;
    if (next == 17 && len < 8) return -1;
    if (next == 6 && len < 20) return -1;
    if (next == 58 && len < 4) return -1;
    std::uint32_t sum = onesComplementSum(p + 8, 32);
    sum += static_cast<std::uint32_t>(len >> 16) + static_cast<std::uint32_t>(len & 0xFFFF) + next;
    return fold(onesComplementSum(t, len, sum)) == 0xFFFF ? 1 : 0;
}

std::vector<PacketField> decodePacket(const std::uint8_t* bytes, std::size_t size, PacketStart start) {
    std::vector<PacketField> fields;
    Out o{fields};
    if (size < 14) return fields;
    if (start == PacketStart::Auto) {
        const unsigned v = bytes[0] >> 4;
        if (v == 4 && size >= 20 && (bytes[0] & 15) >= 5 && fold(onesComplementSum(bytes, (bytes[0] & 15u) * 4)) == 0xFFFF) {
            start = PacketStart::IPv4;
        } else if (v == 6 && size >= 40 && be16(bytes + 4) + 40u <= size + 4096) {
            start = PacketStart::IPv6;
        } else {
            const unsigned t = be16(bytes + 12);
            if (etherTypeName(t).empty() || t <= 1500) return fields;
            start = PacketStart::Ethernet;
        }
    }
    switch (start) {
    case PacketStart::IPv4: decodeIPv4(o, bytes, size); break;
    case PacketStart::IPv6: decodeIPv6(o, bytes, size); break;
    default: decodeEthernet(o, bytes, size); break;
    }
    return fields;
}

} // namespace bd
