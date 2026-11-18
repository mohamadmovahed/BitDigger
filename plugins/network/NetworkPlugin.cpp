// SPDX-License-Identifier: GPL-3.0-or-later
// Network tools: find IPv4 packets (valid header + header checksum) and write them to a new document or a
// PCAP file. Built as a plugin (bitdigger_network) and loaded from the plugins folder.
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <array>
#include <cstdio>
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
#if defined(_WIN32)
        std::FILE* f = nullptr;
        {
            // Convert the UTF-8 path for _wfopen.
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
            f = _wfopen(wide.c_str(), L"wb");
        }
#else
        std::FILE* f = std::fopen(path.c_str(), "wb");
#endif
        if (!f) {
            out.report = "Cannot write " + path + ".";
            return;
        }
        // Global header (little endian, microsecond timestamps, LINKTYPE_RAW = 101).
        put32(f, 0xA1B2C3D4);
        put16(f, 2);
        put16(f, 4);
        put32(f, 0);
        put32(f, 0);
        put32(f, 65535);
        put32(f, 101);
        std::uint64_t written = 0;
        for (std::size_t i = 0; i < packets.size(); ++i) {
            if (control.cancelled()) {
                break;
            }
            const std::vector<std::uint8_t> data = packetBytes(bytes, packets[i]);
            const std::uint64_t ms = i;
            put32(f, static_cast<std::uint32_t>(ms / 1000));
            put32(f, static_cast<std::uint32_t>((ms % 1000) * 1000));
            put32(f, static_cast<std::uint32_t>(data.size()));
            put32(f, static_cast<std::uint32_t>(data.size()));
            std::fwrite(data.data(), 1, data.size(), f);
            ++written;
        }
        const bool ok = std::ferror(f) == 0;
        std::fclose(f);
        if (!ok) {
            out.report = "Error while writing " + path + ".";
            return;
        }
        out.report = "Wrote " + std::to_string(written) + " packet" + (written == 1 ? "" : "s") + " to " + path +
                     ".\n\n" + summary(bytes, packets, s);
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<Ipv4SearchTool>());
    sink.add(std::make_unique<Ipv4PcapTool>());
}
