// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/TsAnalysis.h"

#include "core/DvbS2.h" // crc32Mpeg2

#include <algorithm>
#include <cstdio>
#include <set>
#include <sstream>

namespace bd {

namespace {

std::string hex(unsigned v, int digits) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%0*X", digits, v);
    return buf;
}

void appendUtf8(std::string& s, unsigned cp) {
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | cp >> 6);
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xE0 | cp >> 12);
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

unsigned bcd(std::uint8_t b) { return (b >> 4) * 10u + (b & 15u); }

/// MJD + BCD UTC time (5 bytes) as text.
std::string mjdTime(const std::uint8_t* p) {
    const unsigned mjd = static_cast<unsigned>(p[0] << 8 | p[1]);
    if (mjd == 0xFFFF) return "undefined";
    const int yp = static_cast<int>((mjd - 15078.2) / 365.25);
    const int mp = static_cast<int>((mjd - 14956.1 - static_cast<int>(yp * 365.25)) / 30.6001);
    const int day = static_cast<int>(mjd) - 14956 - static_cast<int>(yp * 365.25) - static_cast<int>(mp * 30.6001);
    const int k = (mp == 14 || mp == 15) ? 1 : 0;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02u:%02u:%02u UTC", 1900 + yp + k, mp - 1 - k * 12, day, bcd(p[2]), bcd(p[3]), bcd(p[4]));
    return buf;
}

std::string bcdDuration(const std::uint8_t* p) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%u:%02u:%02u", bcd(p[0]), bcd(p[1]), bcd(p[2]));
    return buf;
}

std::vector<TsDescriptor> descriptors(const std::uint8_t* p, std::size_t n) {
    std::vector<TsDescriptor> out;
    for (std::size_t i = 0; i + 2 <= n;) {
        const std::size_t len = p[i + 1];
        if (i + 2 + len > n) break;
        out.push_back({p[i], std::vector<std::uint8_t>(p + i + 2, p + i + 2 + len)});
        i += 2 + len;
    }
    return out;
}

const TsDescriptor* find(const std::vector<TsDescriptor>& ds, std::uint8_t tag) {
    for (const auto& d : ds) {
        if (d.tag == tag) return &d;
    }
    return nullptr;
}

std::string caSystem(unsigned id) {
    struct R { unsigned from, to; const char* name; };
    static const R names[] = {{0x0100, 0x01FF, "Mediaguard (Seca)"}, {0x0500, 0x05FF, "Viaccess"}, {0x0600, 0x06FF, "Irdeto"},
                              {0x0900, 0x09FF, "Videoguard (NDS)"},  {0x0B00, 0x0BFF, "Conax"},    {0x0D00, 0x0DFF, "Cryptoworks"},
                              {0x0E00, 0x0EFF, "PowerVu"},           {0x1700, 0x17FF, "BetaCrypt"}, {0x1800, 0x18FF, "Nagravision"},
                              {0x2600, 0x2600, "BISS"},              {0x4A60, 0x4A6F, "SkyCrypt"},  {0x4AE0, 0x4AE1, "DRE-Crypt"},
                              {0x5601, 0x5604, "Verimatrix"},        {0x4ADC, 0x4ADC, "SafeAccess"}};
    for (const R& r : names) {
        if (id >= r.from && id <= r.to) return r.name;
    }
    return "unknown";
}

std::string fourCc(const std::uint8_t* p) {
    std::string s;
    for (int i = 0; i < 4; ++i) s += (p[i] >= 32 && p[i] < 127) ? static_cast<char>(p[i]) : '.';
    return s;
}

} // namespace

std::string dvbText(const std::uint8_t* p, std::size_t n) {
    std::string s;
    if (n == 0) return s;
    std::size_t i = 0;
    enum { Latin, Utf8, Ucs2 } mode = Latin;
    if (p[0] < 0x20) {
        if (p[0] == 0x15) mode = Utf8, i = 1;
        else if (p[0] == 0x11) mode = Ucs2, i = 1;
        else if (p[0] == 0x10) i = 3;
        else if (p[0] == 0x1F) i = 2;
        else i = 1; // ISO 8859-5 .. 15: shown as Latin-1 (close for Western languages)
    }
    if (mode == Utf8) {
        for (; i < n; ++i) {
            if (p[i] >= 0x20 || p[i] == '\n') s += static_cast<char>(p[i]);
        }
        return s;
    }
    if (mode == Ucs2) {
        for (; i + 1 < n; i += 2) {
            const unsigned cp = static_cast<unsigned>(p[i] << 8 | p[i + 1]);
            if (cp == 0xE08A) s += '\n';
            else if (cp >= 0x20 && (cp < 0xE080 || cp > 0xE09F)) appendUtf8(s, cp);
        }
        return s;
    }
    for (; i < n; ++i) {
        const std::uint8_t c = p[i];
        if (c == 0x8A) s += '\n';
        else if (c >= 0x20 && c != 0x7F && (c < 0x80 || c >= 0xA0)) appendUtf8(s, c);
    }
    return s;
}

// ---- names ---------------------------------------------------------------------------------------------

std::string TsDescriptor::name() const {
    switch (tag) {
    case 0x02: return "Video stream";
    case 0x03: return "Audio stream";
    case 0x05: return "Registration";
    case 0x06: return "Data stream alignment";
    case 0x09: return "Conditional access";
    case 0x0A: return "ISO 639 language";
    case 0x0B: return "System clock";
    case 0x0E: return "Maximum bitrate";
    case 0x10: return "Smoothing buffer";
    case 0x11: return "STD";
    case 0x1C: return "MPEG-4 audio";
    case 0x28: return "AVC video";
    case 0x2A: return "AVC timing and HRD";
    case 0x38: return "HEVC video";
    case 0x40: return "Network name";
    case 0x41: return "Service list";
    case 0x43: return "Satellite delivery system";
    case 0x44: return "Cable delivery system";
    case 0x45: return "VBI data";
    case 0x48: return "Service";
    case 0x4A: return "Linkage";
    case 0x4D: return "Short event";
    case 0x4E: return "Extended event";
    case 0x50: return "Component";
    case 0x52: return "Stream identifier";
    case 0x53: return "CA identifier";
    case 0x54: return "Content";
    case 0x55: return "Parental rating";
    case 0x56: return "Teletext";
    case 0x58: return "Local time offset";
    case 0x59: return "Subtitling";
    case 0x5A: return "Terrestrial delivery system";
    case 0x5F: return "Private data specifier";
    case 0x62: return "Frequency list";
    case 0x66: return "Data broadcast ID";
    case 0x6A: return "AC-3";
    case 0x6F: return "Application signalling";
    case 0x73: return "Default authority";
    case 0x7A: return "Enhanced AC-3";
    case 0x7B: return "DTS";
    case 0x7C: return "AAC";
    case 0x7F: return "Extension";
    case 0x83: return "Logical channel number";
    default: return tag >= 0x80 ? "User defined " + hex(tag, 2) : "Descriptor " + hex(tag, 2);
    }
}

std::string TsDescriptor::summary() const {
    const std::uint8_t* p = data.data();
    const std::size_t n = data.size();
    std::ostringstream s;
    switch (tag) {
    case 0x05:
        if (n >= 4) s << "format \"" << fourCc(p) << '"';
        break;
    case 0x09:
        if (n >= 4) {
            const unsigned id = static_cast<unsigned>(p[0] << 8 | p[1]);
            s << hex(id, 4) << " " << caSystem(id) << ", ECM/EMM PID " << hex(static_cast<unsigned>((p[2] & 0x1F) << 8 | p[3]), 4);
        }
        break;
    case 0x0A:
        for (std::size_t i = 0; i + 4 <= n; i += 4) s << (i ? ", " : "") << std::string(reinterpret_cast<const char*>(p + i), 3);
        break;
    case 0x0E:
        if (n >= 3) s << (((p[0] & 0x3F) << 16 | p[1] << 8 | p[2]) * 400 / 1000) << " kbit/s";
        break;
    case 0x40: s << '"' << dvbText(p, n) << '"'; break;
    case 0x41:
        for (std::size_t i = 0; i + 3 <= n; i += 3) {
            s << (i ? ", " : "") << (p[i] << 8 | p[i + 1]) << " (" << TsProgram::serviceTypeName(p[i + 2]) << ")";
        }
        break;
    case 0x43:
        if (n >= 11) {
            const unsigned f = bcd(p[0]) * 1000000u + bcd(p[1]) * 10000u + bcd(p[2]) * 100u + bcd(p[3]); // 10 kHz
            const unsigned orbit = bcd(p[4]) * 100u + bcd(p[5]);
            static const char* pol[] = {"H", "V", "L", "R"};
            static const char* mod[] = {"auto", "QPSK", "8PSK", "16QAM"};
            static const char* ro[] = {"0.35", "0.25", "0.20", "?"};
            static const char* fec[] = {"?", "1/2", "2/3", "3/4", "5/6", "7/8", "8/9", "3/5", "4/5", "9/10", "?", "?", "?", "?", "?", "none"};
            const bool s2 = (p[6] >> 2) & 1;
            const unsigned sr = bcd(p[7]) * 100000u + bcd(p[8]) * 1000u + bcd(p[9]) * 10u + (p[10] >> 4);
            char buf[160];
            std::snprintf(buf, sizeof buf, "%u.%05u GHz %s, %u.%u°%s, %s %s%s%s, %u.%u kS/s, FEC %s", f / 100000, f % 100000,
                          pol[(p[6] >> 5) & 3], orbit / 10, orbit % 10, (p[6] & 0x80) ? "E" : "W", s2 ? "DVB-S2" : "DVB-S",
                          mod[p[6] & 3], s2 ? ", roll-off " : "", s2 ? ro[(p[6] >> 3) & 3] : "", sr / 10, sr % 10, fec[p[10] & 15]);
            s << buf;
        }
        break;
    case 0x44:
        if (n >= 11) {
            const unsigned f = bcd(p[0]) * 1000000u + bcd(p[1]) * 10000u + bcd(p[2]) * 100u + bcd(p[3]); // 100 Hz
            static const char* mod[] = {"?", "16-QAM", "32-QAM", "64-QAM", "128-QAM", "256-QAM"};
            const unsigned sr = bcd(p[7]) * 100000u + bcd(p[8]) * 1000u + bcd(p[9]) * 10u + (p[10] >> 4);
            s << f / 10000 << '.' << (f % 10000) / 10 << " MHz, " << (p[6] < 6 ? mod[p[6]] : "?") << ", " << sr / 10 << " kS/s";
        }
        break;
    case 0x48:
        if (n >= 2) {
            const std::size_t pl = p[1];
            if (2 + pl < n) {
                const std::size_t nl = p[2 + pl];
                s << TsProgram::serviceTypeName(p[0]) << ", \"" << dvbText(p + 3 + pl, std::min(nl, n - 3 - pl)) << "\", provider \""
                  << dvbText(p + 2, pl) << '"';
            }
        }
        break;
    case 0x4D:
        if (n >= 5) {
            const std::size_t nl = p[3];
            s << std::string(reinterpret_cast<const char*>(p), 3) << ": \"" << dvbText(p + 4, std::min(nl, n - 4)) << '"';
        }
        break;
    case 0x52:
        if (n >= 1) s << "component tag " << int(p[0]);
        break;
    case 0x56:
    case 0x59:
        for (std::size_t i = 0; i + (tag == 0x56 ? 5 : 8) <= n; i += tag == 0x56 ? 5 : 8) {
            s << (i ? ", " : "") << std::string(reinterpret_cast<const char*>(p + i), 3);
            if (tag == 0x56) s << " page " << ((p[i + 3] & 7) ? (p[i + 3] & 7) : 8) << std::hex << int(p[i + 4]) << std::dec;
        }
        break;
    case 0x5A:
        if (n >= 4) s << (static_cast<std::uint64_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]) / 100000 << " MHz";
        break;
    case 0x5F:
        if (n >= 4) s << hex(static_cast<unsigned>(p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]), 8);
        break;
    case 0x66:
        if (n >= 2) s << "data broadcast " << hex(static_cast<unsigned>(p[0] << 8 | p[1]), 4);
        break;
    case 0x83:
        for (std::size_t i = 0; i + 4 <= n; i += 4) s << (i ? ", " : "") << (p[i] << 8 | p[i + 1]) << " → " << ((p[i + 2] & 3) << 8 | p[i + 3]);
        break;
    default:
        for (std::size_t i = 0; i < n && i < 16; ++i) {
            char b[4];
            std::snprintf(b, sizeof b, "%02X ", p[i]);
            s << b;
        }
        if (n > 16) s << "…";
    }
    return s.str();
}

std::string TsProgram::serviceTypeName(std::uint8_t t) {
    switch (t) {
    case 0x01: return "TV";
    case 0x02: return "Radio";
    case 0x03: return "Teletext";
    case 0x04: return "NVOD reference";
    case 0x05: return "NVOD time-shifted";
    case 0x06: return "Mosaic";
    case 0x0A: return "Radio (advanced codec)";
    case 0x0C: return "Data broadcast";
    case 0x10: return "DVB MHP";
    case 0x11: return "MPEG-2 HD TV";
    case 0x16: return "SD TV (AVC)";
    case 0x19: return "HD TV (AVC)";
    case 0x1C: return "3D HD TV";
    case 0x1F: return "UHD TV (HEVC)";
    default: return "type " + hex(t, 2);
    }
}

std::string TsStream::kind() const {
    switch (type) {
    case 0x01: return "MPEG-1 video";
    case 0x02: return "MPEG-2 video";
    case 0x03: return "MPEG-1 audio";
    case 0x04: return "MPEG-2 audio";
    case 0x05: return "Private sections";
    case 0x06:
        if (find(descriptors, 0x6A)) return "AC-3 audio";
        if (find(descriptors, 0x7A)) return "E-AC-3 audio";
        if (find(descriptors, 0x7B)) return "DTS audio";
        if (find(descriptors, 0x7C)) return "AAC audio";
        if (find(descriptors, 0x56)) return "Teletext";
        if (find(descriptors, 0x59)) return "DVB subtitles";
        return "Private PES data";
    case 0x0B: return "DSM-CC data carousel";
    case 0x0C: return "DSM-CC stream descriptors";
    case 0x0D: return "DSM-CC sections";
    case 0x0F: return "AAC audio (ADTS)";
    case 0x10: return "MPEG-4 video";
    case 0x11: return "AAC audio (LATM)";
    case 0x15: return "Metadata";
    case 0x1B: return "H.264 / AVC video";
    case 0x24: return "H.265 / HEVC video";
    case 0x33: return "H.266 / VVC video";
    case 0x81: return "AC-3 audio (ATSC)";
    case 0x86: return "SCTE-35 cues";
    case 0x87: return "E-AC-3 audio (ATSC)";
    default: return "stream type " + hex(type, 2);
    }
}

std::string TsStream::language() const {
    if (const TsDescriptor* d = find(descriptors, 0x0A); d && d->data.size() >= 3) return std::string(d->data.begin(), d->data.begin() + 3);
    if (const TsDescriptor* d = find(descriptors, 0x59); d && d->data.size() >= 3) return std::string(d->data.begin(), d->data.begin() + 3);
    if (const TsDescriptor* d = find(descriptors, 0x56); d && d->data.size() >= 3) return std::string(d->data.begin(), d->data.begin() + 3);
    return {};
}

std::string TsAnalysis::tableName(std::uint8_t id) {
    switch (id) {
    case 0x00: return "PAT";
    case 0x01: return "CAT";
    case 0x02: return "PMT";
    case 0x40: return "NIT (actual)";
    case 0x41: return "NIT (other)";
    case 0x42: return "SDT (actual)";
    case 0x46: return "SDT (other)";
    case 0x4A: return "BAT";
    case 0x4E: return "EIT p/f (actual)";
    case 0x4F: return "EIT p/f (other)";
    case 0x70: return "TDT";
    case 0x73: return "TOT";
    case 0x74: return "AIT";
    default:
        if (id >= 0x50 && id <= 0x5F) return "EIT schedule (actual)";
        if (id >= 0x60 && id <= 0x6F) return "EIT schedule (other)";
        if (id == 0x80 || id == 0x81) return "ECM";
        if (id >= 0x82 && id <= 0x8F) return "EMM";
        return "table " + hex(id, 2);
    }
}

// ---- analysis ------------------------------------------------------------------------------------------

namespace {

class Analyzer {
public:
    explicit Analyzer(TsAnalysis& a) : m_a(a) {}

    void packet(const std::uint8_t* p, BitPos pos) {
        const unsigned pid = (p[1] & 0x1Fu) << 8 | p[2];
        TsPidStats& st = m_a.pids[static_cast<std::uint16_t>(pid)];
        if (st.packets == 0) {
            st.pid = static_cast<std::uint16_t>(pid);
            st.firstPacket = m_a.packets;
            st.firstPos = pos;
        }
        ++st.packets;
        const bool tei = p[1] & 0x80, pusi = p[1] & 0x40;
        st.tei += tei;
        const unsigned sc = p[3] >> 6, afc = (p[3] >> 4) & 3, cc = p[3] & 15;
        st.scrambled += sc != 0;
        std::size_t off = 4;
        bool discontinuity = false;
        if (afc & 2) {
            const unsigned al = p[4];
            if (al > 183) return;
            if (al > 0) {
                discontinuity = p[5] & 0x80;
                if ((p[5] & 0x10) && al >= 7) { // PCR
                    ++st.pcrs;
                    const std::uint64_t base = static_cast<std::uint64_t>(p[6]) << 25 | static_cast<std::uint64_t>(p[7]) << 17 | p[8] << 9 | p[9] << 1 | p[10] >> 7;
                    const std::uint64_t pcr = base * 300 + ((p[10] & 1u) << 8 | p[11]);
                    auto& [first, last] = m_pcr[pid];
                    if (first.second == 0 && first.first == 0) first = {m_a.packets, pcr};
                    last = {m_a.packets, pcr};
                }
            }
            off = 5 + al;
        }
        if (pid != 0x1FFF && (afc & 1)) {
            auto it = m_cc.find(pid);
            if (it != m_cc.end() && !discontinuity && cc != ((it->second + 1) & 15) && cc != it->second) ++st.ccErrors;
            m_cc[pid] = cc;
        }
        ++m_a.packets;
        if (!(afc & 1) || off >= 188 || tei || sc) return;
        const std::uint8_t* payload = p + off;
        const std::size_t size = 188 - off;
        if (pusi && size >= 4 && payload[0] == 0 && payload[1] == 0 && payload[2] == 1) {
            ++st.pesStarts;
            st.streamId = payload[3];
            return;
        }
        if (isPsiPid(pid)) section(pid, payload, size, pusi);
    }

    void finish() {
        // Bitrate from the PCR PID with the longest span.
        double best = 0;
        for (const auto& [pid, fl] : m_pcr) {
            const auto& [first, last] = fl;
            if (last.second > first.second && last.first > first.first) {
                const double seconds = static_cast<double>(last.second - first.second) / 27e6;
                if (seconds > best) {
                    best = seconds;
                    m_a.bitrate = static_cast<double>(last.first - first.first) * 188 * 8 / seconds;
                }
            }
        }
        // What each PID carries.
        auto use = [&](std::uint16_t pid, const std::string& u) {
            auto it = m_a.pids.find(pid);
            if (it != m_a.pids.end() && it->second.use.empty()) it->second.use = u;
        };
        use(0x0000, "PAT");
        use(0x0001, "CAT");
        use(m_a.nitPid, "NIT");
        use(0x0011, "SDT / BAT");
        use(0x0012, "EIT");
        use(0x0014, "TDT / TOT");
        use(0x1FFF, "Null packets");
        for (const auto& [num, prog] : m_a.programs) {
            const std::string name = prog.name.empty() ? "program " + std::to_string(num) : "\"" + prog.name + "\"";
            use(prog.pmtPid, "PMT of " + name);
            for (const TsStream& s : prog.streams) use(s.pid, s.kind() + " of " + name);
            if (prog.pcrPid != 0x1FFF) use(prog.pcrPid, "PCR of " + name);
        }
        for (const TsDescriptor& d : m_a.cat) {
            if (d.tag == 0x09 && d.data.size() >= 4) use(static_cast<std::uint16_t>((d.data[2] & 0x1F) << 8 | d.data[3]), "EMM");
        }
        for (const auto& [num, prog] : m_a.programs) {
            for (const TsStream& s : prog.streams) {
                for (const TsDescriptor& d : s.descriptors) {
                    if (d.tag == 0x09 && d.data.size() >= 4) use(static_cast<std::uint16_t>((d.data[2] & 0x1F) << 8 | d.data[3]), "ECM");
                }
            }
            for (const TsDescriptor& d : prog.descriptors) {
                if (d.tag == 0x09 && d.data.size() >= 4) use(static_cast<std::uint16_t>((d.data[2] & 0x1F) << 8 | d.data[3]), "ECM");
            }
        }
    }

private:
    bool isPsiPid(unsigned pid) const {
        if (pid <= 1 || pid == m_a.nitPid || pid == 0x11 || pid == 0x12 || pid == 0x14) return true;
        return m_pmtPids.count(pid) != 0;
    }

    void section(unsigned pid, const std::uint8_t* p, std::size_t n, bool pusi) {
        std::vector<std::uint8_t>& buf = m_sections[pid];
        if (pusi) {
            const std::size_t pointer = p[0];
            if (1 + pointer > n) return;
            if (!buf.empty()) { // the end of the previous section
                buf.insert(buf.end(), p + 1, p + 1 + pointer);
                drain(pid, buf);
            }
            buf.assign(p + 1 + pointer, p + n);
        } else {
            if (buf.empty()) return;
            buf.insert(buf.end(), p, p + n);
        }
        drain(pid, buf);
    }

    /// Takes the complete sections at the start of `buf`.
    void drain(unsigned pid, std::vector<std::uint8_t>& buf) {
        while (buf.size() >= 3) {
            if (buf[0] == 0xFF) { buf.clear(); return; } // stuffing
            const std::size_t len = 3 + ((buf[1] & 0x0Fu) << 8 | buf[2]);
            if (len > 4096) { buf.clear(); return; }
            if (buf.size() < len) return;
            handle(pid, buf.data(), len);
            buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(len));
        }
    }

    void handle(unsigned pid, const std::uint8_t* s, std::size_t len) {
        const std::uint8_t tid = s[0];
        TsTableCount& count = m_a.tables[tid];
        ++count.sections;
        const bool syntax = s[1] & 0x80;
        if (syntax && len >= 12) {
            if (crc32Mpeg2(s, len) != 0) { ++count.crcErrors; return; }
            count.version = (s[5] >> 1) & 0x1F;
        } else if (tid != 0x70 && tid != 0x73) {
            if (!syntax) return; // private sections without CRC: counted only
            return;
        }
        if (tid == 0x73 && len >= 12 && crc32Mpeg2(s, len) != 0) { ++count.crcErrors; return; }
        const std::uint8_t* body = s + 8;
        const std::size_t bodyLen = len >= 12 ? len - 12 : 0; // after the 8-byte header, before the CRC
        switch (tid) {
        case 0x00: pat(s, body, bodyLen); break;
        case 0x01:
            if (pid == 1) { m_a.haveCat = true; m_a.cat = descriptors(body, bodyLen); }
            break;
        case 0x02: pmt(s, body, bodyLen); break;
        case 0x40: nit(s, body, bodyLen); break;
        case 0x42: sdt(s, len); break;
        case 0x4E: eit(s, len); break;
        case 0x70:
            if (len >= 8) m_a.utcTime = mjdTime(s + 3);
            break;
        case 0x73:
            if (len >= 14) {
                m_a.utcTime = mjdTime(s + 3);
                const std::size_t dl = (s[8] & 0x0Fu) << 8 | s[9];
                m_a.totDescriptors = descriptors(s + 10, std::min(dl, len - 14));
            }
            break;
        default: break;
        }
    }

    void pat(const std::uint8_t* s, const std::uint8_t* b, std::size_t n) {
        m_a.havePat = true;
        m_a.tsid = static_cast<std::uint16_t>(s[3] << 8 | s[4]);
        m_a.patVersion = (s[5] >> 1) & 0x1F;
        for (std::size_t i = 0; i + 4 <= n; i += 4) {
            const auto num = static_cast<std::uint16_t>(b[i] << 8 | b[i + 1]);
            const auto pid = static_cast<std::uint16_t>((b[i + 2] & 0x1F) << 8 | b[i + 3]);
            if (num == 0) {
                m_a.nitPid = pid;
            } else {
                TsProgram& p = m_a.programs[num];
                p.number = num;
                p.pmtPid = pid;
                m_pmtPids.insert(pid);
            }
        }
    }

    void pmt(const std::uint8_t* s, const std::uint8_t* b, std::size_t n) {
        const auto num = static_cast<std::uint16_t>(s[3] << 8 | s[4]);
        if (n < 4) return;
        TsProgram& p = m_a.programs[num];
        p.number = num;
        p.havePmt = true;
        p.pmtVersion = (s[5] >> 1) & 0x1F;
        p.pcrPid = static_cast<std::uint16_t>((b[0] & 0x1F) << 8 | b[1]);
        const std::size_t il = (b[2] & 0x0Fu) << 8 | b[3];
        if (4 + il > n) return;
        p.descriptors = descriptors(b + 4, il);
        p.streams.clear();
        for (std::size_t i = 4 + il; i + 5 <= n;) {
            TsStream st;
            st.type = b[i];
            st.pid = static_cast<std::uint16_t>((b[i + 1] & 0x1F) << 8 | b[i + 2]);
            const std::size_t el = (b[i + 3] & 0x0Fu) << 8 | b[i + 4];
            if (i + 5 + el > n) break;
            st.descriptors = descriptors(b + i + 5, el);
            p.streams.push_back(std::move(st));
            i += 5 + el;
        }
    }

    void nit(const std::uint8_t* s, const std::uint8_t* b, std::size_t n) {
        if (n < 2) return;
        TsNetwork& net = m_a.network;
        const bool first = !m_a.haveNit || net.id != (s[3] << 8 | s[4]);
        m_a.haveNit = true;
        net.id = static_cast<std::uint16_t>(s[3] << 8 | s[4]);
        net.version = (s[5] >> 1) & 0x1F;
        const std::size_t dl = (b[0] & 0x0Fu) << 8 | b[1];
        if (2 + dl + 2 > n) return;
        if (first || s[6] == 0) {
            net.descriptors = descriptors(b + 2, dl);
            if (const TsDescriptor* d = find(net.descriptors, 0x40)) net.name = dvbText(d->data.data(), d->data.size());
        }
        const std::size_t ll = (b[2 + dl] & 0x0Fu) << 8 | b[3 + dl];
        const std::uint8_t* t = b + 4 + dl;
        const std::size_t tn = std::min(ll, n - 4 - dl);
        for (std::size_t i = 0; i + 6 <= tn;) {
            TsNetwork::Entry e;
            e.tsid = static_cast<std::uint16_t>(t[i] << 8 | t[i + 1]);
            e.onid = static_cast<std::uint16_t>(t[i + 2] << 8 | t[i + 3]);
            const std::size_t el = (t[i + 4] & 0x0Fu) << 8 | t[i + 5];
            if (i + 6 + el > tn) break;
            e.descriptors = descriptors(t + i + 6, el);
            auto same = std::find_if(net.transportStreams.begin(), net.transportStreams.end(),
                                     [&](const TsNetwork::Entry& x) { return x.tsid == e.tsid && x.onid == e.onid; });
            if (same == net.transportStreams.end()) net.transportStreams.push_back(std::move(e));
            else *same = std::move(e);
            i += 6 + el;
        }
    }

    void sdt(const std::uint8_t* s, std::size_t len) {
        if (len < 15) return;
        m_a.haveSdt = true;
        m_a.sdtOnid = static_cast<std::uint16_t>(s[8] << 8 | s[9]);
        for (std::size_t i = 11; i + 5 <= len - 4;) {
            const auto id = static_cast<std::uint16_t>(s[i] << 8 | s[i + 1]);
            const std::size_t dl = (s[i + 3] & 0x0Fu) << 8 | s[i + 4];
            if (i + 5 + dl > len - 4) break;
            TsProgram& p = m_a.programs[id];
            p.number = id;
            p.inSdt = true;
            p.eitSchedule = s[i + 2] & 2;
            p.eitPresentFollowing = s[i + 2] & 1;
            p.runningStatus = s[i + 3] >> 5;
            p.freeCaMode = (s[i + 3] >> 4) & 1;
            p.sdtDescriptors = descriptors(s + i + 5, dl);
            if (const TsDescriptor* d = find(p.sdtDescriptors, 0x48); d && d->data.size() >= 2) {
                const auto& v = d->data;
                const std::size_t pl = v[1];
                p.serviceType = v[0];
                if (2 + pl < v.size()) {
                    p.provider = dvbText(v.data() + 2, pl);
                    const std::size_t nl = v[2 + pl];
                    p.name = dvbText(v.data() + 3 + pl, std::min(nl, v.size() - 3 - pl));
                }
            }
            i += 5 + dl;
        }
    }

    void eit(const std::uint8_t* s, std::size_t len) {
        if (len < 18) return;
        const auto id = static_cast<std::uint16_t>(s[3] << 8 | s[4]);
        const bool present = s[6] == 0;
        for (std::size_t i = 14; i + 12 <= len - 4;) {
            const std::size_t dl = (s[i + 10] & 0x0Fu) << 8 | s[i + 11];
            if (i + 12 + dl > len - 4) break;
            const auto ds = descriptors(s + i + 12, dl);
            TsProgram& p = m_a.programs[id];
            p.number = id;
            std::string title;
            if (const TsDescriptor* d = find(ds, 0x4D); d && d->data.size() >= 4) title = dvbText(d->data.data() + 4, std::min<std::size_t>(d->data[3], d->data.size() - 4));
            const std::string when = mjdTime(s + i + 2) + ", " + bcdDuration(s + i + 7);
            (present ? p.presentEvent : p.followingEvent) = title;
            (present ? p.presentStart : p.followingStart) = when;
            i += 12 + dl;
        }
    }

    TsAnalysis& m_a;
    std::map<unsigned, std::vector<std::uint8_t>> m_sections;
    std::map<unsigned, unsigned> m_cc;
    std::map<unsigned, std::pair<std::pair<std::uint64_t, std::uint64_t>, std::pair<std::uint64_t, std::uint64_t>>> m_pcr;
    std::set<unsigned> m_pmtPids;
};

} // namespace

TsAnalysis analyzeTransportStream(const BitSource& src, BitPos begin, BitPos end, JobControl& control, std::uint64_t maxPackets) {
    TsAnalysis a;
    end = std::min(end, src.bitSize());
    const std::uint64_t first = (begin + 7) / 8, last = end / 8;
    auto byteAt = [&](std::uint64_t i) { return readByte(src, i); };
    control.setTotal(last > first ? last - first : 0);
    // Packet size and the first packet: five sync bytes in a row.
    static const unsigned sizes[] = {188, 192, 204};
    std::uint64_t start = last;
    for (std::uint64_t i = first; i < last && start == last && i < first + 1'000'000; ++i) {
        for (unsigned size : sizes) {
            const unsigned so = size == 192 ? 4 : 0;
            bool ok = i + so + 5ull * size <= last;
            for (unsigned k = 0; k < 5 && ok; ++k) ok = byteAt(i + so + k * size) == 0x47;
            if (ok) {
                a.packetSize = size;
                start = i;
                break;
            }
        }
    }
    if (a.packetSize == 0) return a;
    a.firstPos = start * 8;
    const unsigned size = a.packetSize, so = size == 192 ? 4 : 0;
    Analyzer analyzer(a);
    std::uint8_t pk[188];
    std::uint64_t reported = first;
    for (std::uint64_t i = start; i + size <= last;) {
        if (i - reported > (1u << 20)) {
            control.advance(i - reported);
            reported = i;
            if (control.cancelled()) { a.cancelled = true; return a; }
        }
        if (byteAt(i + so) != 0x47) { // lost: find the next sync
            ++a.syncLosses;
            std::uint64_t j = i + 1;
            while (j + so + 3ull * size <= last && !(byteAt(j + so) == 0x47 && byteAt(j + so + size) == 0x47 && byteAt(j + so + 2 * size) == 0x47)) ++j;
            if (j + so + 3ull * size > last) break;
            i = j;
            continue;
        }
        for (unsigned k = 0; k < 188; ++k) pk[k] = byteAt(i + so + k);
        analyzer.packet(pk, i * 8);
        i += size;
        if (a.packets >= maxPackets) { a.truncated = true; break; }
    }
    control.advance(last > reported ? last - reported : 0);
    analyzer.finish();
    return a;
}

} // namespace bd
