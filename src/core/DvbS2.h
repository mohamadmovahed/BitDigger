// SPDX-License-Identifier: GPL-3.0-or-later
// DVB-S2 / S2X baseband frames (ETSI EN 302 307-1) and the IP encapsulations found inside them: the formats
// handled by the "Don't Look Up" parsers (github.com/ucsdsysnet/dontlookup, MIT licence), written anew in C++:
// IP straight in the data field, byte-pair-reversed IP, MPEG-TS (with the sync byte, or with the CRC-8 that
// replaces it, aligned by SYNCD or from the data field start), and GSE in four variants (standard or "length - 2"
// GSE length, 8-bit or 6-bit fragment ID + 2-bit counter) with fragment reassembly, ULE bridged frames and
// TS-Concat. IP packets carried over UDP in 516 / 1028-byte "00 03 + sequence" blocks (TFTP-like) are collected.
#pragma once

#include "core/BitSource.h"
#include "core/BitWriter.h"
#include "core/Job.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bd {

/// CRC-8 of DVB-S2 (polynomial 0xD5), as in the BBHEADER and the mode adaptation of TS packets.
std::uint8_t crc8DvbS2(const std::uint8_t* data, std::size_t size, std::uint8_t crc = 0);
/// CRC-32 / MPEG-2 (polynomial 0x04C11DB7, no reflection).
std::uint32_t crc32Mpeg2(const std::uint8_t* data, std::size_t size, std::uint32_t crc = 0xFFFFFFFF);

/// The 10-byte BBHEADER.
struct BbHeader {
    std::uint8_t matype1 = 0, matype2 = 0;
    std::uint16_t upl = 0;   ///< user packet length, bits
    std::uint16_t dfl = 0;   ///< data field length, bits
    std::uint8_t sync = 0;
    std::uint16_t syncd = 0; ///< distance to the first user packet in the data field, bits
    std::uint8_t crc = 0;
    bool highEfficiency = false; ///< CRC-8 XOR 1 (high efficiency mode)

    /// Reads and checks a header: CRC-8 (normal or high efficiency mode), UPL and DFL multiples of 8,
    /// 0 < DFL <= 58112, not all zero.
    bool parse(const std::uint8_t* bytes);

    unsigned tsGs() const { return matype1 >> 6; } ///< 0 generic packetized, 1 generic continuous, 2 GSE-Lite, 3 TS
    bool singleStream() const { return (matype1 & 0x20) != 0; }
    bool ccm() const { return (matype1 & 0x10) != 0; }
    bool issyi() const { return (matype1 & 0x08) != 0; }
    bool npd() const { return (matype1 & 0x04) != 0; }
    unsigned rollOff() const { return matype1 & 3; } ///< 0 = 0.35, 1 = 0.25, 2 = 0.20, 3 = reserved / S2X
    unsigned isi() const { return matype2; }
    static const char* tsGsName(unsigned v);
    static const char* rollOffName(unsigned v);
};

struct BbFrame {
    BitPos pos = 0;              ///< bit position of the header in the data
    BbHeader header;
    std::uint64_t dataOffset = 0; ///< position of the data field in BbAnalysis::data
    std::uint32_t dataLength = 0; ///< bytes (DFL / 8, less a trailing CRC-32 when present)
    bool trailingCrc = false;     ///< the frame ends in a CRC-32 (seen in some captures)
};

enum class Encapsulation : std::uint8_t {
    RawIp,        ///< IP packets straight in the data fields
    ReversedIp,   ///< bytes swapped in pairs, then IP
    Ts,           ///< 188-byte TS packets with the 0x47 sync byte
    TsCrcSyncd,   ///< TS packets with the CRC-8 of the previous packet in place of the sync byte, from SYNCD
    TsCrcGeneric, ///< the same, packets from the start of each data field
    GseStd,       ///< GSE, standard length, 8-bit fragment ID
    GseStdSplit,  ///< GSE, standard length, 6-bit fragment ID + 2-bit counter
    GseLen2,      ///< GSE, payload = GSE length - 2, 8-bit fragment ID
    GseLen2Split  ///< GSE, payload = GSE length - 2, 6-bit fragment ID + 2-bit counter
};
constexpr int kEncapsulations = 9;
const char* encapsulationName(Encapsulation e);
const char* encapsulationId(Encapsulation e); ///< short, e.g. "gse-len2-split"
inline bool isGse(Encapsulation e) { return e >= Encapsulation::GseStd; }
inline bool isTs(Encapsulation e) { return e >= Encapsulation::Ts && e <= Encapsulation::TsCrcGeneric; }

struct GseStats {
    std::uint64_t whole = 0, start = 0, middle = 0, end = 0, padding = 0;
    std::uint64_t reassembled = 0, reassembledCrcOk = 0, collisions = 0, orphans = 0;
    std::map<std::uint16_t, std::uint64_t> protocols; ///< protocol type of whole / first fragments
    std::map<unsigned, std::uint64_t> labelTypes;     ///< LT of whole / first fragments
};

/// A run of TFTP-like data blocks over UDP: "00 03", 16-bit block number, 512 or 1024 bytes.
struct BlockTransfer {
    std::string flow;          ///< "src:port > dst:port"
    unsigned blockSize = 0;
    std::uint64_t blocks = 0;  ///< distinct block numbers
    std::uint64_t duplicates = 0;
    std::vector<std::uint8_t> data; ///< the blocks in block-number order
};

struct EncapResult {
    Encapsulation kind = Encapsulation::RawIp;
    std::uint64_t units = 0;      ///< packets found (IP packets, TS packets or GSE packets)
    std::uint64_t verified = 0;   ///< of them with a correct checksum / CRC
    std::uint64_t ipBytes = 0;    ///< bytes in valid IP packets
    std::uint64_t transportOk = 0, transportBad = 0; ///< IP packets with a correct / wrong TCP, UDP or ICMP checksum
    std::uint64_t weightedIpBytes = 0; ///< IP bytes, counted fully with a correct transport checksum, half when unknown
    std::uint64_t skipped = 0;    ///< bytes of data fields that could not be parsed
    std::vector<std::vector<std::uint8_t>> ip; ///< IP packets (IPv4 / IPv6), in order
    std::vector<std::uint8_t> ts;              ///< TS packets, 188 bytes each, sync byte 0x47
    std::uint64_t tsPackets() const { return ts.size() / 188; }
    std::vector<std::vector<std::uint8_t>> pdus; ///< GSE: reassembled and whole PDUs
    GseStats gse;
    std::map<std::uint8_t, std::uint64_t> ipProtocols; ///< IPv4 protocol / IPv6 next header
    std::vector<BlockTransfer> transfers;
    /// How much of the data this encapsulation explains (bytes), used to find the best one.
    std::uint64_t score() const;
};

struct BbOptions {
    bool anyBit = false;           ///< look for headers at every bit, not only at bytes
    bool ipv6 = true;              ///< also look for IPv6 packets (checked by their TCP / UDP / ICMPv6 checksum)
    std::uint64_t maxFrames = 2'000'000;
    std::vector<Encapsulation> encapsulations; ///< empty = all
    bool decode = true; ///< false: only find the frames (no encapsulation is tried)
};

struct BbAnalysis {
    std::vector<BbFrame> frames;
    std::vector<std::uint8_t> data; ///< every data field, one after the other
    std::uint64_t searchedBytes = 0;
    std::uint64_t skippedBytes = 0; ///< bytes between frames (zero padding not counted)
    std::uint64_t zeroGaps = 0;     ///< gaps between frames that were only zeros
    std::uint64_t trailingCrcFrames = 0, highEfficiencyFrames = 0;
    bool truncated = false; ///< stopped at maxFrames
    bool cancelled = false;
    std::vector<EncapResult> results;
    int best = -1; ///< index in results, -1 when nothing was found
};

/// Finds BBFrames in [begin, end) and decodes their data fields with each encapsulation.
BbAnalysis analyzeBbFrames(const BitSource& src, BitPos begin, BitPos end, const BbOptions& options, JobControl& control);

/// Decodes concatenated data fields with one encapsulation (`frames` give the field boundaries and headers).
EncapResult decodeEncapsulation(Encapsulation kind, const std::vector<BbFrame>& frames, const std::vector<std::uint8_t>& data,
                                bool ipv6);

/// The frames one per row: each frame's bits (10-byte BBHEADER + data field, or the data field only) padded with
/// zeros to the longest. Returns the row width in bits (0 when there are no frames).
std::uint64_t writeFrameRows(const BitSource& src, const std::vector<BbFrame>& frames, bool withHeader, BitWriter& out);

/// Valid IPv4 packets (header checksum) and, with `ipv6`, IPv6 packets (transport checksum) in a byte stream:
/// (offset, length) pairs.
std::vector<std::pair<std::size_t, std::size_t>> findIpPackets(const std::uint8_t* data, std::size_t size, bool ipv6);

/// A PCAP file of packets: link type 101 = raw IP (default), 1 = Ethernet.
std::vector<std::uint8_t> pcapFile(const std::vector<std::vector<std::uint8_t>>& packets, std::uint32_t linkType = 101);

} // namespace bd
