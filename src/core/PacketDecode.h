// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bd {

/// One decoded header field. `depth` 0 = a layer (e.g. "IPv4"), 1 = a field of it.
struct PacketField {
    int depth = 0;
    std::string name;
    std::string value;
    std::uint64_t bitOffset = 0; ///< from the start of the decoded bytes
    std::uint64_t bitLength = 0;
    bool problem = false;        ///< e.g. a wrong checksum
};

enum class PacketStart { Auto, Ethernet, IPv4, IPv6 };

/// Decodes Ethernet (with VLAN tags), ARP, IPv4, IPv6, TCP, UDP, ICMP and ICMPv6 headers from `bytes`,
/// checking the IPv4 header checksum and the TCP / UDP / ICMP checksums when the whole packet is present.
/// Auto: IPv4 when the bytes start with a valid IPv4 header, IPv6 for version 6, else Ethernet when the
/// EtherType is known; empty when nothing fits.
std::vector<PacketField> decodePacket(const std::uint8_t* bytes, std::size_t size, PacketStart start = PacketStart::Auto);

/// The Internet checksum (one's complement sum of 16-bit words) of `size` bytes, folded, not inverted.
std::uint32_t onesComplementSum(const std::uint8_t* bytes, std::size_t size, std::uint32_t sum = 0);

/// TCP / UDP / ICMPv6 checksum check for an IPv6 packet (40-byte header, no extension headers).
/// Returns 1 = correct, 0 = wrong, -1 = cannot check (other next header, truncated, UDP checksum 0).
int ipv6TransportChecksumOk(const std::uint8_t* packet, std::size_t size);
/// Same for IPv4 (TCP, UDP, ICMP).
int ipv4TransportChecksumOk(const std::uint8_t* packet, std::size_t size);

} // namespace bd
