// SPDX-License-Identifier: GPL-3.0-or-later
// Network tools: find IPv4 packets (valid header + header checksum) and write them to a new document or a
// PCAP file. Built as a plugin (bitdigger_network) and loaded from the plugins folder.
#include "core/PacketDecode.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <iomanip>
#include <map>
#include <sstream>

using namespace bd;

namespace {

ParamDef choice(std::string id, std::string label, std::vector<std::string> choices, std::int64_t def = 0,
                std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Choice;
    p.choices = std::move(choices);
    p.defaultValue = def;
    p.tooltip = std::move(tip);
    return p;
}
ParamDef integer(std::string id, std::string label, std::int64_t def, std::int64_t min, std::int64_t max,
                 std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.defaultValue = def;
    p.min = min;
    p.max = max;
    p.tooltip = std::move(tip);
    return p;
}
ParamDef boolean(std::string id, std::string label, bool def, std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Boolean;
    p.defaultValue = def;
    p.tooltip = std::move(tip);
    return p;
}

// ---- IPv4 search --------------------------------------------------------------------------------------

/// Reads bytes at any bit position, with the source's byte map applied.
class ByteAccess {
public:
    explicit ByteAccess(const BitSource& src) : m_data(src.data()), m_map(src.byteMap()), m_bits(src.bitSize()) {}

    std::uint8_t at(BitPos pos) const {
        const std::uint64_t i = pos >> 3;
        const unsigned shift = pos & 7;
        const unsigned hi = raw(i);
        if (shift == 0) {
            return static_cast<std::uint8_t>(hi);
        }
        const unsigned lo = (pos + 8 <= m_bits) ? raw(i + 1) : 0u;
        return static_cast<std::uint8_t>((hi << shift) | (lo >> (8 - shift)));
    }

private:
    unsigned raw(std::uint64_t i) const { return m_map ? m_map[m_data[i]] : m_data[i]; }

    const std::uint8_t* m_data;
    const std::uint8_t* m_map;
    std::uint64_t m_bits;
};

struct Packet {
    BitPos pos = 0;
    std::uint32_t length = 0; ///< bytes (IPv4 total length)
};

struct SearchSettings {
    bool anyBit = false;
    bool skipFound = true;
    std::uint32_t minLength = 20;
    std::uint64_t maxPackets = 100000;
};

std::vector<ParamDef> searchParams() {
    return {
        choice("align", "Packet start", {"Byte aligned", "Any bit"}, 0,
               "Byte aligned checks every byte of the file; Any bit also finds packets in bit streams that are "
               "not byte aligned (8x slower)."),
        boolean("skip", "Skip over found packets", true,
                "Continue searching after the end of each packet instead of inside it."),
        integer("min_len", "Minimum packet length (bytes)", 20, 20, 65535,
                "Ignore packets whose IPv4 total length is shorter."),
        integer("max", "Maximum packets", 100000, 1, 10'000'000),
    };
}

SearchSettings readSettings(const ParamValues& v) {
    SearchSettings s;
    s.anyBit = v.integer("align") == 1;
    s.skipFound = v.flag("skip");
    s.minLength = static_cast<std::uint32_t>(std::clamp<std::int64_t>(v.integer("min_len", 20), 20, 65535));
    s.maxPackets = static_cast<std::uint64_t>(std::max<std::int64_t>(1, v.integer("max", 100000)));
    return s;
}

/// Checks for a valid IPv4 header at `pos`; returns the packet's total length in bytes or 0.
std::uint32_t checkHeader(const ByteAccess& bytes, BitPos pos, BitPos end, std::uint32_t minLength) {
    const std::uint8_t b0 = bytes.at(pos);
    if ((b0 >> 4) != 4 || (b0 & 0x0F) < 5) {
        return 0;
    }
    const unsigned headerBytes = (b0 & 0x0Fu) * 4;
    if (pos + headerBytes * 8ull > end) {
        return 0;
    }
    std::array<std::uint8_t, 60> h{};
    h[0] = b0;
    for (unsigned i = 1; i < headerBytes; ++i) {
        h[i] = bytes.at(pos + i * 8ull);
    }
    const std::uint32_t total = (std::uint32_t{h[2]} << 8) | h[3];
    if (total < headerBytes || total < minLength || pos + total * 8ull > end) {
        return 0;
    }
    if ((h[6] & 0x80) != 0 || h[8] == 0) { // reserved flag must be 0, TTL > 0
        return 0;
    }
    std::uint32_t sum = 0;
    for (unsigned i = 0; i < headerBytes; i += 2) {
        sum += (std::uint32_t{h[i]} << 8) | h[i + 1];
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return sum == 0xFFFF ? total : 0;
}

/// Finds IPv4 packets in [in.begin, in.end). Returns false when cancelled.
bool findPackets(const ToolInput& in, const SearchSettings& s, std::vector<Packet>& out, JobControl& control) {
    const ByteAccess bytes(in.source);
    const BitPos end = std::min(in.end, in.source.bitSize());
    const unsigned step = s.anyBit ? 1 : 8;
    BitPos pos = s.anyBit ? in.begin : (in.begin + 7) / 8 * 8;
    BitPos reported = in.begin;
    while (pos + 160 <= end && out.size() < s.maxPackets) {
        if (pos - reported >= (1u << 23)) {
            control.advance(pos - reported);
            reported = pos;
            if (control.cancelled()) {
                return false;
            }
        }
        const std::uint32_t length = checkHeader(bytes, pos, end, s.minLength);
        if (length != 0) {
            out.push_back({pos, length});
            if (s.skipFound) {
                pos += length * 8ull;
                continue;
            }
        }
        pos += step;
    }
    control.advance(end > reported ? end - reported : 0);
    return true;
}

std::vector<std::uint8_t> packetBytes(const ByteAccess& bytes, const Packet& p) {
    std::vector<std::uint8_t> data(p.length);
    for (std::uint32_t i = 0; i < p.length; ++i) {
        data[i] = bytes.at(p.pos + i * 8ull);
    }
    return data;
}

std::string ipText(const std::uint8_t* a) {
    std::ostringstream s;
    s << int(a[0]) << '.' << int(a[1]) << '.' << int(a[2]) << '.' << int(a[3]);
    return s.str();
}

std::string protocolName(unsigned p) {
    switch (p) {
    case 1: return "ICMP";
    case 2: return "IGMP";
    case 6: return "TCP";
    case 17: return "UDP";
    case 41: return "IPv6";
    case 47: return "GRE";
    case 50: return "ESP";
    case 51: return "AH";
    case 89: return "OSPF";
    case 58: return "ICMPv6";
    case 132: return "SCTP";
    default: return "proto " + std::to_string(p);
    }
}

std::string offsetText(BitPos pos) {
    std::ostringstream s;
    s << "0x" << std::hex << std::uppercase << (pos >> 3);
    if (pos & 7) {
        s << std::dec << " +" << (pos & 7) << " bit";
    }
    return s.str();
}

std::string summary(const ByteAccess& bytes, const std::vector<Packet>& packets, const SearchSettings& s) {
    std::ostringstream r;
    if (packets.empty()) {
        r << "No IPv4 packets with a valid header checksum found.";
        return r.str();
    }
    std::uint64_t total = 0;
    std::uint32_t minLen = 0xFFFFFFFF, maxLen = 0;
    std::map<unsigned, std::uint64_t> protocols;
    for (const Packet& p : packets) {
        total += p.length;
        minLen = std::min(minLen, p.length);
        maxLen = std::max(maxLen, p.length);
        ++protocols[bytes.at(p.pos + 9 * 8)];
    }
    r << "Found " << packets.size() << " IPv4 packet" << (packets.size() == 1 ? "" : "s");
    if (packets.size() >= s.maxPackets) {
        r << " (stopped at the maximum)";
    }
    r << ".\nLength: " << minLen << " - " << maxLen << " bytes, average "
      << std::fixed << std::setprecision(1) << double(total) / double(packets.size()) << ".\nProtocols:";
    for (const auto& [proto, count] : protocols) {
        r << ' ' << protocolName(proto) << " " << count << ';';
    }
    r << "\n\n";
    const std::size_t shown = std::min<std::size_t>(packets.size(), 20);
    for (std::size_t i = 0; i < shown; ++i) {
        const Packet& p = packets[i];
        std::uint8_t h[20];
        for (unsigned k = 0; k < 20; ++k) {
            h[k] = bytes.at(p.pos + k * 8ull);
        }
        r << '#' << i + 1 << "  " << offsetText(p.pos) << "  " << p.length << " B  " << protocolName(h[9]) << "  "
          << ipText(h + 12) << " -> " << ipText(h + 16) << '\n';
    }
    if (shown < packets.size()) {
        r << "... " << packets.size() - shown << " more\n";
    }
    return r.str();
}

class Ipv4SearchTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"network.ipv4_search", "IPv4 Packet Search", "Network",
                "Finds IPv4 packets (version 4, valid lengths and a correct header checksum) and copies them to a new "
                "tab, one packet per row, padded with zero bytes to the length of the longest packet."};
    }
    std::vector<ParamDef> params() const override { return searchParams(); }

    void run(const ToolInput& in, const ParamValues& values, ToolOutput& out, JobControl& control) const override {
        const SearchSettings s = readSettings(values);
        std::vector<Packet> packets;
        if (!findPackets(in, s, packets, control)) {
            return;
        }
        const ByteAccess bytes(in.source);
        out.report = summary(bytes, packets, s);
        if (packets.empty()) {
            return;
        }
        std::uint32_t maxLen = 0;
        for (const Packet& p : packets) {
            maxLen = std::max(maxLen, p.length);
        }
        for (const Packet& p : packets) {
            if (control.cancelled()) {
                return;
            }
            out.rowLengths.push_back(std::uint64_t{p.length} * 8);
            std::uint32_t i = 0;
            for (; i < p.length; ++i) {
                out.bits.writeBits(bytes.at(p.pos + i * 8ull), 8);
            }
            for (; i < maxLen; ++i) {
                out.bits.writeBits(0, 8);
            }
        }
        out.rowBits = std::uint64_t{maxLen} * 8;
        out.outputName = "IPv4 packets";
    }
};

// ---- PCAP writer --------------------------------------------------------------------------------------

void put32(std::FILE* f, std::uint32_t v) {
    const std::uint8_t b[4] = {std::uint8_t(v), std::uint8_t(v >> 8), std::uint8_t(v >> 16), std::uint8_t(v >> 24)};
    std::fwrite(b, 1, 4, f);
}
void put16(std::FILE* f, std::uint16_t v) {
    const std::uint8_t b[2] = {std::uint8_t(v), std::uint8_t(v >> 8)};
    std::fwrite(b, 1, 2, f);
}

/// Opens a file for writing; `path` is UTF-8.
std::FILE* openForWriting(const std::string& path) {
#if defined(_WIN32)
    std::wstring wide;
    for (std::size_t i = 0; i < path.size();) {
        unsigned c = static_cast<unsigned char>(path[i]);
        unsigned extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        unsigned cp = extra == 0 ? c : (c & (0x3F >> extra));
        for (unsigned k = 1; k <= extra && i + k < path.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(path[i + k]) & 0x3F);
        }
        i += extra + 1;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            wide.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            wide.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            wide.push_back(static_cast<wchar_t>(cp));
        }
    }
    return _wfopen(wide.c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

/// Writes a PCAP file (little endian, microsecond timestamps 1 ms apart). Returns an error message or "".
std::string writePcap(const std::string& path, std::uint32_t linkType, std::size_t count,
                      const std::function<std::vector<std::uint8_t>(std::size_t)>& packet, JobControl& control,
                      std::uint64_t& written) {
    written = 0;
    std::FILE* f = openForWriting(path);
    if (!f) {
        return "Cannot write " + path + ".";
    }
    put32(f, 0xA1B2C3D4);
    put16(f, 2);
    put16(f, 4);
    put32(f, 0);
    put32(f, 0);
    put32(f, 65535);
    put32(f, linkType);
    for (std::size_t i = 0; i < count && !control.cancelled(); ++i) {
        const std::vector<std::uint8_t> data = packet(i);
        put32(f, static_cast<std::uint32_t>(i / 1000));
        put32(f, static_cast<std::uint32_t>((i % 1000) * 1000));
        put32(f, static_cast<std::uint32_t>(data.size()));
        put32(f, static_cast<std::uint32_t>(data.size()));
        std::fwrite(data.data(), 1, data.size(), f);
        ++written;
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    return ok ? std::string() : "Error while writing " + path + ".";
}

class Ipv4PcapTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"network.ipv4_pcap", "Write IPv4 Packets to PCAP", "Network",
                "Finds IPv4 packets with a correct header checksum and saves them as a PCAP file (raw IPv4 link "
                "type) that Wireshark and tcpdump can open. Packets get timestamps 1 ms apart, in the order found."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef file;
        file.id = "file";
        file.label = "PCAP file";
        file.type = ParamDef::Type::SaveFile;
        file.choices = {"PCAP files (*.pcap);;All files (*)"};
        file.defaultText = "packets.pcap";
        std::vector<ParamDef> p{file};
        for (ParamDef& d : searchParams()) {
            p.push_back(std::move(d));
        }
        return p;
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        return v.text("file").empty() ? "Choose the PCAP file to write." : std::string();
    }

    void run(const ToolInput& in, const ParamValues& values, ToolOutput& out, JobControl& control) const override {
        const SearchSettings s = readSettings(values);
        std::vector<Packet> packets;
        if (!findPackets(in, s, packets, control)) {
            return;
        }
        const ByteAccess bytes(in.source);
        const std::string path = values.text("file");
        std::uint64_t written = 0;
        const std::string error = writePcap(path, 101, packets.size(),
                                            [&](std::size_t i) { return packetBytes(bytes, packets[i]); }, control, written);
        if (!error.empty()) {
            out.report = error;
            return;
        }
        out.report = "Wrote " + std::to_string(written) + " packet" + (written == 1 ? "" : "s") + " to " + path +
                     ".\n\n" + summary(bytes, packets, s);
    }
};

// ---- Ethernet and IPv6 ----------------------------------------------------------------------------------

std::uint32_t crc32le(const std::vector<std::uint8_t>& d, std::size_t n) {
    std::uint32_t c = 0xFFFFFFFF;
    for (std::size_t i = 0; i < n; ++i) {
        c ^= d[i];
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}

ParamDef pcapParam() {
    ParamDef file;
    file.id = "pcap";
    file.label = "Also save to PCAP (optional)";
    file.type = ParamDef::Type::SaveFile;
    file.choices = {"PCAP files (*.pcap);;All files (*)"};
    file.tooltip = "Leave empty to only open the frames in a new tab.";
    return file;
}

/// Writes rows padded to the longest packet and, when a path is given, a PCAP file. Returns the report suffix.
std::string emitPackets(const std::vector<std::vector<std::uint8_t>>& pk, ToolOutput& out, const std::string& name,
                        const std::string& pcapPath, std::uint32_t linkType, JobControl& control) {
    std::size_t maxLen = 0;
    for (const auto& p : pk) maxLen = std::max(maxLen, p.size());
    for (const auto& p : pk) {
        for (std::size_t i = 0; i < maxLen; ++i) out.bits.writeBits(i < p.size() ? p[i] : 0, 8);
        out.rowLengths.push_back(std::uint64_t{p.size()} * 8);
    }
    out.rowBits = maxLen * 8;
    out.outputName = name;
    if (pcapPath.empty() || pk.empty()) return {};
    std::uint64_t written = 0;
    const std::string err = writePcap(pcapPath, linkType, pk.size(), [&](std::size_t i) { return pk[i]; }, control, written);
    return err.empty() ? "\nSaved " + std::to_string(written) + " packets to " + pcapPath + ".\n" : "\n" + err + "\n";
}

class EthernetTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"network.ethernet", "Ethernet Frame Search", "Network",
                "Finds Ethernet frames at byte boundaries by their frame check sequence (CRC-32), or without an FCS by a "
                "valid IPv4 / IPv6 / ARP header after the EtherType. VLAN tags are understood. The frames open one per "
                "row, zero-padded; optionally also saved as PCAP."};
    }
    std::vector<ParamDef> params() const override {
        return {
            boolean("fcs", "Frames end with an FCS (CRC-32)", true,
                    "Off: frames are found by their IPv4 / IPv6 / ARP header and the IP length."),
            boolean("strip", "Remove the FCS from the output", true),
            integer("max_len", "Maximum frame length (bytes)", 1522, 64, 16384, "1522 with a VLAN tag; up to 9022 for jumbo frames."),
            integer("max", "Maximum frames", 100000, 1, 10'000'000),
            pcapParam(),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool fcs = v.flag("fcs");
        const bool strip = v.flag("strip");
        const auto maxLen = static_cast<std::size_t>(v.integer("max_len", 1522));
        const auto maxFrames = static_cast<std::size_t>(v.integer("max", 100000));
        const ByteAccess bytes(in.source);
        const BitPos end = std::min(in.end, in.source.bitSize());
        BitPos pos = (in.begin + 7) / 8 * 8;
        std::vector<std::vector<std::uint8_t>> frames;
        std::vector<BitPos> where;
        std::map<std::string, std::uint64_t> types;
        std::vector<std::uint8_t> buf;
        BitPos reported = pos;
        while (pos + 64 * 8 <= end && frames.size() < maxFrames) {
            if (pos - reported >= (1u << 23)) {
                control.advance(pos - reported);
                reported = pos;
                if (control.cancelled()) return;
            }
            const std::size_t avail = static_cast<std::size_t>(std::min<std::uint64_t>((end - pos) / 8, maxLen));
            auto at = [&](std::size_t i) { return bytes.at(pos + i * 8ull); };
            std::size_t off = 12;
            unsigned type = (unsigned(at(12)) << 8) | at(13);
            while ((type == 0x8100 || type == 0x88A8) && off + 6 < avail) {
                off += 4;
                type = (unsigned(at(off)) << 8) | at(off + 1);
            }
            const std::size_t l3 = off + 2;
            std::size_t len = 0; // frame length without FCS, before padding
            std::string typeName;
            if (type == 0x0800 && l3 + 20 <= avail && (at(l3) >> 4) == 4) {
                len = l3 + ((std::size_t(at(l3 + 2)) << 8) | at(l3 + 3));
                typeName = "IPv4";
            } else if (type == 0x86DD && l3 + 40 <= avail && (at(l3) >> 4) == 6) {
                len = l3 + 40 + ((std::size_t(at(l3 + 4)) << 8) | at(l3 + 5));
                typeName = "IPv6";
            } else if (type == 0x0806) {
                len = l3 + 28;
                typeName = "ARP";
            } else if (fcs && (type == 0x88CC || type == 0x8847 || type <= 1500)) {
                len = type <= 1500 ? l3 + type : 0; // LLDP / MPLS: length unknown, scan below
                typeName = type <= 1500 ? "802.3 / LLC" : type == 0x88CC ? "LLDP" : "MPLS";
            }
            bool found = false;
            std::size_t frameLen = 0;
            if (!typeName.empty()) {
                // Read only what this candidate needs: its padded length + FCS, or everything when unknown.
                const std::size_t need = len >= 14 ? std::min(avail, std::max<std::size_t>(len, 60) + 4) : avail;
                buf.resize(need);
                for (std::size_t i = 0; i < need; ++i) buf[i] = at(i);
                auto tryLen = [&](std::size_t n) { // n = bytes before the FCS (padded to 60)
                    if (n + 4 > buf.size()) return false;
                    const std::uint32_t c = crc32le(buf, n);
                    return buf[n] == (c & 0xFF) && buf[n + 1] == ((c >> 8) & 0xFF) && buf[n + 2] == ((c >> 16) & 0xFF) &&
                           buf[n + 3] == (c >> 24);
                };
                if (len >= 14 && len <= maxLen) {
                    const std::size_t padded = std::max<std::size_t>(len, 60);
                    if (fcs) {
                        if (tryLen(padded)) { found = true; frameLen = padded + 4; }
                        else if (padded != len && tryLen(len)) { found = true; frameLen = len + 4; } // no padding
                    } else {
                        // No FCS: rely on the IP / ARP header.
                        if (typeName == "IPv4") {
                            found = len <= buf.size() && (buf[l3] & 15) >= 5 &&
                                    fold16(buf.data() + l3, (buf[l3] & 15u) * 4) == 0xFFFF;
                        } else if (typeName == "IPv6") {
                            found = len <= buf.size() && ipv6TransportChecksumOk(buf.data() + l3, len - l3) == 1;
                        } else if (typeName == "ARP") {
                            found = buf[l3] == 0 && buf[l3 + 1] == 1 && buf[l3 + 4] == 6 && buf[l3 + 5] == 4;
                        }
                        frameLen = std::min(buf.size(), padded);
                    }
                } else if (len == 0 && fcs) {
                    // Unknown length: try every length (CRC updated incrementally would be faster; frames are rare).
                    std::uint32_t c = 0xFFFFFFFF;
                    for (std::size_t n = 0; n + 4 <= buf.size(); ++n) {
                        if (n >= 60) {
                            const std::uint32_t f = ~c;
                            if (buf[n] == (f & 0xFF) && buf[n + 1] == ((f >> 8) & 0xFF) && buf[n + 2] == ((f >> 16) & 0xFF) &&
                                buf[n + 3] == (f >> 24)) {
                                found = true;
                                frameLen = n + 4;
                                break;
                            }
                        }
                        c ^= buf[n];
                        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
                    }
                }
            }
            if (found) {
                std::vector<std::uint8_t> f(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(frameLen));
                if (fcs && strip) f.resize(f.size() - 4);
                frames.push_back(std::move(f));
                where.push_back(pos);
                ++types[typeName];
                pos += frameLen * 8;
                continue;
            }
            pos += 8;
        }
        control.advance(end > reported ? end - reported : 0);
        std::ostringstream r;
        r << "Found " << frames.size() << " Ethernet frame" << (frames.size() == 1 ? "" : "s");
        if (fcs) r << " with a correct FCS";
        r << ".\n";
        for (const auto& [t, c] : types) r << "  " << t << ": " << c << '\n';
        r << '\n';
        for (std::size_t i = 0; i < frames.size() && i < 20; ++i) {
            const auto& f = frames[i];
            char macs[64];
            std::snprintf(macs, sizeof macs, "%02x:%02x:%02x:%02x:%02x:%02x -> %02x:%02x:%02x:%02x:%02x:%02x", f[6], f[7], f[8],
                          f[9], f[10], f[11], f[0], f[1], f[2], f[3], f[4], f[5]);
            r << '#' << i + 1 << "  " << offsetText(where[i]) << "  " << f.size() << " B  " << macs << '\n';
        }
        if (frames.empty()) {
            r << (fcs ? "Tip: turn off the FCS option if the frames were captured without their CRC.\n" : "");
        }
        r << emitPackets(frames, out, "Ethernet frames", v.text("pcap"), 1, control);
        out.report = r.str();
    }

private:
    static std::uint32_t fold16(const std::uint8_t* b, std::size_t n) {
        std::uint32_t s = 0;
        for (std::size_t i = 0; i + 1 < n; i += 2) s += (std::uint32_t(b[i]) << 8) | b[i + 1];
        while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
        return s;
    }
};

class Ipv6Tool final : public ITool {
public:
    ToolInfo info() const override {
        return {"network.ipv6", "IPv6 Packet Search", "Network",
                "Finds IPv6 packets. IPv6 has no header checksum, so a packet counts when its TCP, UDP or ICMPv6 "
                "checksum (over the IPv6 addresses and the payload) is correct. The packets open one per row, "
                "zero-padded; optionally also saved as PCAP."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("align", "Packet start", {"Byte aligned", "Any bit"}),
            boolean("checksum", "Require a correct TCP / UDP / ICMPv6 checksum", true,
                    "Off: any header with version 6, a known next header and a fitting length counts (many false finds "
                    "in random data)."),
            integer("max", "Maximum packets", 100000, 1, 10'000'000),
            pcapParam(),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool anyBit = v.integer("align") == 1;
        const bool needSum = v.flag("checksum");
        const auto maxPk = static_cast<std::size_t>(v.integer("max", 100000));
        const ByteAccess bytes(in.source);
        const BitPos end = std::min(in.end, in.source.bitSize());
        BitPos pos = anyBit ? in.begin : (in.begin + 7) / 8 * 8;
        const unsigned step = anyBit ? 1 : 8;
        std::vector<std::vector<std::uint8_t>> pk;
        std::vector<BitPos> where;
        std::map<unsigned, std::uint64_t> next;
        BitPos reported = pos;
        while (pos + 48 * 8 <= end && pk.size() < maxPk) {
            if (pos - reported >= (1u << 23)) {
                control.advance(pos - reported);
                reported = pos;
                if (control.cancelled()) return;
            }
            if ((bytes.at(pos) >> 4) != 6 || bytes.at(pos + 7 * 8) == 0) {
                pos += step;
                continue;
            }
            const std::size_t payload = (std::size_t(bytes.at(pos + 32)) << 8) | bytes.at(pos + 40);
            const unsigned nh = bytes.at(pos + 48);
            const bool known = nh == 6 || nh == 17 || nh == 58 || nh == 0 || nh == 43 || nh == 44 || nh == 50 || nh == 59 || nh == 60;
            if (!known || payload < 4 || pos + (40 + payload) * 8 > end) {
                pos += step;
                continue;
            }
            std::vector<std::uint8_t> p(40 + payload);
            for (std::size_t i = 0; i < p.size(); ++i) p[i] = bytes.at(pos + i * 8ull);
            const int sum = ipv6TransportChecksumOk(p.data(), p.size());
            if (needSum ? sum != 1 : sum == 0) {
                pos += step;
                continue;
            }
            ++next[nh];
            where.push_back(pos);
            pos += p.size() * 8;
            pk.push_back(std::move(p));
        }
        control.advance(end > reported ? end - reported : 0);
        std::ostringstream r;
        r << "Found " << pk.size() << " IPv6 packet" << (pk.size() == 1 ? "" : "s") << ".\n";
        for (const auto& [nh, c] : next) r << "  " << protocolName(nh == 58 ? 58 : nh) << ": " << c << '\n';
        r << '\n';
        for (std::size_t i = 0; i < pk.size() && i < 20; ++i) {
            const auto f = decodePacket(pk[i].data(), pk[i].size(), PacketStart::IPv6);
            r << '#' << i + 1 << "  " << offsetText(where[i]) << "  " << pk[i].size() << " B  "
              << (f.empty() ? std::string() : f.front().value) << '\n';
        }
        r << emitPackets(pk, out, "IPv6 packets", v.text("pcap"), 101, control);
        out.report = r.str();
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<Ipv4SearchTool>());
    sink.add(std::make_unique<Ipv4PcapTool>());
    sink.add(std::make_unique<EthernetTool>());
    sink.add(std::make_unique<Ipv6Tool>());
}
