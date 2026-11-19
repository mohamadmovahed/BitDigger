// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PacketDecode.h"

#include <catch2/catch_test_macros.hpp>

using namespace bd;

namespace {
const PacketField* find(const std::vector<PacketField>& f, const std::string& layer, const std::string& name) {
    bool in = false;
    for (const auto& x : f) {
        if (x.depth == 0) in = x.name == layer;
        else if (in && x.name == name) return &x;
    }
    return nullptr;
}
void put16(std::vector<std::uint8_t>& v, std::size_t at, unsigned x) {
    v[at] = std::uint8_t(x >> 8);
    v[at + 1] = std::uint8_t(x);
}
} // namespace

TEST_CASE("Packet decoder: Ethernet / IPv4 / UDP with checksums", "[packets]") {
    std::vector<std::uint8_t> p = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0x08, 0x00};
    const std::vector<std::uint8_t> ip = {0x45, 0, 0, 0, 0x12, 0x34, 0x40, 0, 64, 17, 0, 0, 192, 168, 0, 1, 10, 0, 0, 2};
    p.insert(p.end(), ip.begin(), ip.end());
    const std::vector<std::uint8_t> udp = {0x13, 0x88, 0x00, 0x35, 0, 0, 0, 0, 'h', 'e', 'l', 'l', 'o'};
    p.insert(p.end(), udp.begin(), udp.end());
    put16(p, 14 + 2, 20 + 13);
    put16(p, 14 + 10, ~onesComplementSum(p.data() + 14, 20) & 0xFFFF);
    put16(p, 34 + 4, 13);
    std::uint32_t s = onesComplementSum(p.data() + 14 + 12, 8) + 17 + 13;
    put16(p, 34 + 6, ~onesComplementSum(p.data() + 34, 13, s) & 0xFFFF);

    const auto f = decodePacket(p.data(), p.size());
    REQUIRE(!f.empty());
    CHECK(f[0].name == "Ethernet");
    CHECK(find(f, "Ethernet", "EtherType")->value == "0x0800 (IPv4)");
    CHECK(find(f, "IPv4", "Header checksum")->value.find("correct") != std::string::npos);
    CHECK(find(f, "IPv4", "Source")->value == "192.168.0.1");
    CHECK(find(f, "IPv4", "Source")->bitOffset == (14 + 12) * 8);
    CHECK(find(f, "UDP", "Destination port")->value == "53");
    CHECK(find(f, "UDP", "Checksum")->value.find("(correct)") != std::string::npos);
    CHECK(ipv4TransportChecksumOk(p.data() + 14, p.size() - 14) == 1);
    p.back() ^= 1;
    CHECK(ipv4TransportChecksumOk(p.data() + 14, p.size() - 14) == 0);
    CHECK(find(decodePacket(p.data(), p.size()), "UDP", "Checksum")->problem);
    // Starting at the IP header: detected as IPv4.
    CHECK(decodePacket(p.data() + 14, p.size() - 14)[0].name == "IPv4");
}

TEST_CASE("Packet decoder: IPv6 / ICMPv6 checksum and address format", "[packets]") {
    std::vector<std::uint8_t> p(40 + 8, 0);
    p[0] = 0x60;
    put16(p, 4, 8);
    p[6] = 58;
    p[7] = 64;
    p[8] = 0xfe; p[9] = 0x80; p[23] = 1;  // fe80::1
    p[24] = 0x20; p[25] = 0x01; p[26] = 0x0d; p[27] = 0xb8; p[39] = 2; // 2001:db8::2
    p[40] = 128; // echo request
    put16(p, 44, 0x1234);
    std::uint32_t s = onesComplementSum(p.data() + 8, 32) + 8 + 58;
    put16(p, 42, ~onesComplementSum(p.data() + 40, 8, s) & 0xFFFF);
    CHECK(ipv6TransportChecksumOk(p.data(), p.size()) == 1);
    const auto f = decodePacket(p.data(), p.size());
    REQUIRE(!f.empty());
    CHECK(f[0].name == "IPv6");
    CHECK(find(f, "IPv6", "Source")->value == "fe80::1");
    CHECK(find(f, "IPv6", "Destination")->value == "2001:db8::2");
    CHECK(find(f, "ICMPv6", "Checksum")->value.find("(correct)") != std::string::npos);
}
