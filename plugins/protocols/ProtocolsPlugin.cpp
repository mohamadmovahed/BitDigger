// SPDX-License-Identifier: GPL-3.0-or-later
// Protocol tools: MPEG transport stream packets, CCSDS TM transfer frames and space packets, and a file
// carver. Built as a plugin (bitdigger_protocols) and loaded from the plugins folder.
#include "core/DvbS2.h"
#include "core/Search.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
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
ParamDef text(std::string id, std::string label, std::string def, std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Text;
    p.defaultText = std::move(def);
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

/// Bytes at any bit position, with the source's byte map applied; zeros past the end.
class Bytes {
public:
    explicit Bytes(const BitSource& src) : m_data(src.data()), m_map(src.byteMap()), m_bits(src.bitSize()) {}
    std::uint8_t at(BitPos pos) const {
        if (pos + 8 > m_bits) {
            return pos < m_bits ? static_cast<std::uint8_t>(readTail(pos)) : 0;
        }
        const std::uint64_t i = pos >> 3;
        const unsigned shift = pos & 7;
        const unsigned hi = raw(i);
        if (shift == 0) return static_cast<std::uint8_t>(hi);
        return static_cast<std::uint8_t>((hi << shift) | (raw(i + 1) >> (8 - shift)));
    }
    BitPos bits() const { return m_bits; }

private:
    unsigned raw(std::uint64_t i) const { return m_map ? m_map[m_data[i]] : m_data[i]; }
    unsigned readTail(BitPos pos) const {
        unsigned v = 0;
        for (unsigned k = 0; k < 8; ++k) {
            const BitPos p = pos + k;
            const unsigned bit = p < m_bits ? (raw(p >> 3) >> (7 - (p & 7))) & 1u : 0u;
            v = (v << 1) | bit;
        }
        return v;
    }
    const std::uint8_t* m_data;
    const std::uint8_t* m_map;
    BitPos m_bits;
};

std::string offsetText(BitPos pos) {
    std::ostringstream s;
    s << "0x" << std::hex << std::uppercase << (pos >> 3);
    if (pos & 7) s << std::dec << " +" << (pos & 7) << " bit";
    return s.str();
}

/// Reports progress every 8 Mbit; returns false when cancelled.
struct Progress {
    JobControl& control;
    BitPos last;
    bool at(BitPos pos) {
        if (pos - last >= (1u << 23)) {
            control.advance(pos - last);
            last = pos;
            return !control.cancelled();
        }
        return true;
    }
    void finish(BitPos end) { control.advance(end > last ? end - last : 0); }
};

void writeRow(BitWriter& out, const std::vector<std::uint8_t>& bytes, std::size_t rowBytes) {
    for (std::size_t i = 0; i < rowBytes; ++i) out.writeBits(i < bytes.size() ? bytes[i] : 0, 8);
}

// ---- MPEG transport stream -------------------------------------------------------------------------------

class MpegTsTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.mpegts", "MPEG-TS Packet Search", "Protocols",
                "Finds MPEG transport stream packets: a 0x47 sync byte repeating every packet. Locks after several "
                "packets in a row and follows the stream until the sync is lost. The packets open one per row; the "
                "report lists the PIDs, continuity counter errors and transport errors."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("size", "Packet format", {"188 bytes", "192 bytes (M2TS / Blu-ray: 4-byte time code first)",
                                             "204 bytes (with 16 Reed-Solomon bytes)"}),
            choice("align", "Packet start", {"Byte aligned", "Any bit"}),
            integer("lock", "Packets in a row to lock", 5, 2, 100),
            integer("max", "Maximum packets", 1'000'000, 1, 100'000'000),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        static const unsigned sizes[] = {188, 192, 204};
        const unsigned size = sizes[std::clamp<std::int64_t>(v.integer("size"), 0, 2)];
        const unsigned syncOff = size == 192 ? 4 : 0;
        const bool anyBit = v.integer("align") == 1;
        const auto lock = static_cast<unsigned>(v.integer("lock", 5));
        const auto maxPk = static_cast<std::uint64_t>(v.integer("max", 1'000'000));
        const Bytes bytes(in.source);
        const BitPos end = std::min(in.end, in.source.bitSize());
        const std::uint64_t pkBits = std::uint64_t{size} * 8;
        BitPos pos = anyBit ? in.begin : (in.begin + 7) / 8 * 8;
        Progress progress{control, pos};
        std::uint64_t packets = 0, tei = 0, ccErrors = 0, runs = 0;
        std::map<unsigned, std::uint64_t> pids;
        std::map<unsigned, int> lastCc;
        BitPos first = 0;
        auto syncAt = [&](BitPos p) { return p + pkBits <= end && bytes.at(p + syncOff * 8) == 0x47; };
        while (pos + pkBits <= end && packets < maxPk) {
            if (!progress.at(pos)) return;
            bool ok = true;
            for (unsigned k = 0; k < lock && ok; ++k) ok = syncAt(pos + k * pkBits);
            if (!ok) {
                pos += anyBit ? 1 : 8;
                continue;
            }
            ++runs;
            if (packets == 0) first = pos;
            lastCc.clear();
            while (syncAt(pos) && packets < maxPk) {
                const std::uint8_t b1 = bytes.at(pos + (syncOff + 1) * 8), b2 = bytes.at(pos + (syncOff + 2) * 8),
                                   b3 = bytes.at(pos + (syncOff + 3) * 8);
                const unsigned pid = ((b1 & 0x1Fu) << 8) | b2;
                tei += (b1 & 0x80) != 0;
                ++pids[pid];
                if ((b3 & 0x10) && pid != 0x1FFF) { // has payload: continuity counter increments
                    const int cc = b3 & 15;
                    const auto it = lastCc.find(pid);
                    if (it != lastCc.end() && cc != ((it->second + 1) & 15) && cc != it->second) ++ccErrors;
                    lastCc[pid] = cc;
                }
                for (unsigned i = 0; i < size; ++i) out.bits.writeBits(bytes.at(pos + i * 8ull), 8);
                ++packets;
                pos += pkBits;
                if (!progress.at(pos)) return;
            }
        }
        progress.finish(end);
        out.rowBits = pkBits;
        out.outputName = "MPEG-TS packets";
        std::ostringstream r;
        r << "Found " << packets << " packets of " << size << " bytes";
        if (packets) r << " in " << runs << " run" << (runs == 1 ? "" : "s") << ", first at " << offsetText(first);
        r << ".\nTransport errors (TEI): " << tei << "\nContinuity counter errors: " << ccErrors << "\n\nPIDs:\n";
        std::vector<std::pair<unsigned, std::uint64_t>> list(pids.begin(), pids.end());
        std::sort(list.begin(), list.end(), [](auto a, auto b) { return a.second > b.second; });
        for (std::size_t i = 0; i < list.size() && i < 20; ++i) {
            const unsigned pid = list[i].first;
            const char* name = pid == 0 ? " (PAT)" : pid == 1 ? " (CAT)" : pid == 0x10 ? " (NIT)" : pid == 0x11 ? " (SDT)"
                             : pid == 0x12 ? " (EIT)" : pid == 0x14 ? " (TDT)" : pid == 0x1FFF ? " (null)" : "";
            r << "  0x" << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << pid << std::dec
              << std::setfill(' ') << name << ": " << list[i].second << '\n';
        }
        if (list.size() > 20) r << "  ... " << list.size() - 20 << " more\n";
        out.report = r.str();
    }
};

// ---- CCSDS TM transfer frames --------------------------------------------------------------------------

/// CCSDS pseudo-randomizer sequence (h(x) = x^8 + x^7 + x^5 + x^3 + 1, all ones): FF 48 0E C0 9A ...
std::vector<std::uint8_t> ccsdsPn(std::size_t n) {
    std::vector<std::uint8_t> out(n);
    unsigned sr[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    for (std::size_t i = 0; i < n * 8; ++i) {
        const unsigned bit = sr[0];
        const unsigned fb = sr[0] ^ sr[3] ^ sr[5] ^ sr[7];
        for (int k = 0; k < 7; ++k) sr[k] = sr[k + 1];
        sr[7] = fb;
        out[i / 8] = static_cast<std::uint8_t>(out[i / 8] | (bit << (7 - i % 8)));
    }
    return out;
}

class CcsdsTmTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.ccsds_tm", "CCSDS TM Transfer Frames", "Protocols",
                "Finds CCSDS telemetry transfer frames after the attached sync marker (ASM), optionally removes the "
                "pseudo-randomization, and opens the frames one per row. The report decodes the primary headers: "
                "spacecraft and virtual channel IDs and frame counter gaps. Use Reed-Solomon Decode first or after as "
                "needed."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef asm_;
        asm_.id = "asm";
        asm_.label = "Sync marker (ASM)";
        asm_.type = ParamDef::Type::Pattern;
        asm_.defaultText = "0x1ACF FC1D";
        return {
            asm_,
            integer("errors", "Allowed bit errors in the ASM", 2, 0, 8),
            integer("length", "Frame length after the ASM (bytes, 0 = from the ASM spacing)", 0, 0, 65536,
                    "Typical: 1115 (5 x 223), 892 or 1279; 0 takes the most common distance between markers."),
            boolean("derandomize", "Remove the CCSDS pseudo-randomization", true),
            boolean("inverted", "Also find the inverted ASM (and invert those frames)", true),
            integer("max", "Maximum frames", 1'000'000, 1, 100'000'000),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> a, c;
        return parseToolPattern(v.text("asm"), a, c) ? std::string() : "Enter the sync marker in hex or binary.";
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        PatternSearchOptions opt;
        parseToolPattern(v.text("asm"), opt.pattern.value, opt.pattern.care);
        const std::uint64_t asmBits = opt.pattern.size();
        opt.maxErrors = static_cast<unsigned>(v.integer("errors"));
        opt.alsoInverted = v.flag("inverted");
        opt.range = {in.begin, in.end};
        opt.maxHits = static_cast<std::uint64_t>(v.integer("max", 1'000'000)) * 2;
        ResultStore store;
        searchPattern(in.source, opt, store, control);
        if (control.cancelled()) return;
        std::vector<Hit> hits;
        for (std::uint64_t i = 0; i < store.size(); ++i) {
            const Hit h = store.at(i);
            if (hits.empty() || h.pos >= hits.back().pos + asmBits) hits.push_back(h);
        }
        if (hits.empty()) {
            out.report = "The sync marker was not found.";
            return;
        }
        std::uint64_t lenBytes = static_cast<std::uint64_t>(v.integer("length"));
        if (lenBytes == 0) {
            std::map<std::uint64_t, std::uint64_t> spacing;
            for (std::size_t i = 1; i < hits.size(); ++i) ++spacing[hits[i].pos - hits[i - 1].pos];
            std::uint64_t best = 0, count = 0;
            for (const auto& [d, c] : spacing) {
                if (c > count) { best = d; count = c; }
            }
            if (best <= asmBits) {
                out.report = "Only one sync marker: enter the frame length.";
                return;
            }
            lenBytes = (best - asmBits) / 8;
        }
        const bool derand = v.flag("derandomize");
        const auto pn = ccsdsPn(lenBytes);
        const Bytes bytes(in.source);
        std::map<std::string, std::uint64_t> channels;
        std::map<unsigned, int> lastMc; // per spacecraft
        std::uint64_t frames = 0, gaps = 0, badVersion = 0, inverted = 0;
        std::vector<std::uint8_t> f(lenBytes);
        const auto maxFrames = static_cast<std::uint64_t>(v.integer("max", 1'000'000));
        for (const Hit& h : hits) {
            if (frames >= maxFrames) break;
            const BitPos start = h.pos + asmBits;
            if (start + lenBytes * 8 > in.end) break;
            const bool inv = (h.flags & HitInverted) != 0;
            inverted += inv;
            for (std::uint64_t i = 0; i < lenBytes; ++i) {
                std::uint8_t b = bytes.at(start + i * 8);
                if (inv) b = static_cast<std::uint8_t>(~b);
                if (derand) b ^= pn[i];
                f[i] = b;
            }
            writeRow(out.bits, f, lenBytes);
            ++frames;
            if (lenBytes >= 6) {
                const unsigned version = f[0] >> 6;
                const unsigned scid = ((f[0] & 0x3Fu) << 4) | (f[1] >> 4);
                const unsigned vcid = (f[1] >> 1) & 7u;
                const int mc = f[2];
                badVersion += version != 0;
                ++channels["SCID " + std::to_string(scid) + ", VC " + std::to_string(vcid)];
                const auto it = lastMc.find(scid);
                if (it != lastMc.end() && mc != ((it->second + 1) & 0xFF)) ++gaps;
                lastMc[scid] = mc;
            }
        }
        out.rowBits = lenBytes * 8;
        out.outputName = "TM frames";
        std::ostringstream r;
        r << "Found " << hits.size() << " sync markers";
        if (inverted) r << " (" << inverted << " inverted)";
        r << ". Frames: " << frames << " of " << lenBytes << " bytes" << (derand ? ", derandomized" : "") << ".\n"
          << "Frames with a version other than 0: " << badVersion << "\nMaster channel frame count gaps: " << gaps
          << "\n\nChannels:\n";
        std::vector<std::pair<std::string, std::uint64_t>> list(channels.begin(), channels.end());
        std::sort(list.begin(), list.end(), [](auto a, auto b) { return a.second > b.second; });
        for (std::size_t i = 0; i < list.size() && i < 12; ++i) r << "  " << list[i].first << ": " << list[i].second << '\n';
        if (badVersion > frames / 2) {
            r << "\nMost headers are not version 0: check the frame length, the randomization setting and whether the "
                 "frames still contain Reed-Solomon parity.";
        }
        out.report = r.str();
    }
};

// ---- CCSDS space packets -------------------------------------------------------------------------------

class SpacePacketTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.space_packets", "CCSDS Space Packet Search", "Protocols",
                "Finds chains of CCSDS space packets (version 0 primary headers, each packet followed by the next "
                "one). Use it on frame data fields or packet streams. The packets open one per row, zero-padded; the "
                "report lists APIDs and sequence count gaps."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("align", "Packet start", {"Byte aligned", "Any bit"}),
            integer("chain", "Packets in a row to accept", 3, 1, 100,
                    "A single header is easily found by chance; requiring a chain avoids that."),
            integer("max_len", "Maximum packet length (bytes)", 8192, 7, 65542),
            integer("apid", "Only this APID (-1 = all)", -1, -1, 2047),
            boolean("no_idle", "Leave out idle packets (APID 2047)", true),
            integer("max", "Maximum packets", 1'000'000, 1, 100'000'000),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool anyBit = v.integer("align") == 1;
        const auto chain = static_cast<unsigned>(v.integer("chain", 3));
        const auto maxLen = static_cast<std::uint64_t>(v.integer("max_len", 8192));
        const auto apidFilter = v.integer("apid", -1);
        const bool noIdle = v.flag("no_idle");
        const auto maxPk = static_cast<std::uint64_t>(v.integer("max", 1'000'000));
        const Bytes bytes(in.source);
        const BitPos end = std::min(in.end, in.source.bitSize());
        auto lengthAt = [&](BitPos p) -> std::uint64_t { // total bytes, 0 if not a plausible header
            if (p + 48 > end || (bytes.at(p) >> 5) != 0) return 0;
            const std::uint64_t total = 7 + ((std::uint64_t(bytes.at(p + 32)) << 8) | bytes.at(p + 40));
            return total <= maxLen && p + total * 8 <= end ? total : 0;
        };
        BitPos pos = anyBit ? in.begin : (in.begin + 7) / 8 * 8;
        Progress progress{control, pos};
        std::vector<std::pair<BitPos, std::uint64_t>> found;
        while (pos + 48 <= end && found.size() < maxPk) {
            if (!progress.at(pos)) return;
            BitPos p = pos;
            unsigned n = 0;
            while (n < chain) {
                const std::uint64_t len = lengthAt(p);
                if (len == 0) break;
                p += len * 8;
                ++n;
            }
            if (n < chain) {
                pos += anyBit ? 1 : 8;
                continue;
            }
            while (found.size() < maxPk) { // locked: follow the chain
                const std::uint64_t len = lengthAt(pos);
                if (len == 0) break;
                found.emplace_back(pos, len);
                pos += len * 8;
            }
        }
        progress.finish(end);
        std::map<unsigned, std::uint64_t> apids;
        std::map<unsigned, int> lastSeq;
        std::uint64_t gaps = 0, kept = 0, longest = 0;
        std::vector<std::vector<std::uint8_t>> pk;
        for (const auto& [p, len] : found) {
            const unsigned apid = ((bytes.at(p) & 7u) << 8) | bytes.at(p + 8);
            const int seq = static_cast<int>(((bytes.at(p + 16) & 0x3Fu) << 8) | bytes.at(p + 24));
            ++apids[apid];
            const auto it = lastSeq.find(apid);
            if (it != lastSeq.end() && seq != ((it->second + 1) & 0x3FFF)) ++gaps;
            lastSeq[apid] = seq;
            if ((apidFilter >= 0 && static_cast<std::int64_t>(apid) != apidFilter) || (noIdle && apid == 2047)) continue;
            std::vector<std::uint8_t> b(len);
            for (std::uint64_t i = 0; i < len; ++i) b[i] = bytes.at(p + i * 8);
            longest = std::max<std::uint64_t>(longest, len);
            pk.push_back(std::move(b));
            ++kept;
        }
        for (const auto& b : pk) {
            writeRow(out.bits, b, longest);
            out.rowLengths.push_back(std::uint64_t{b.size()} * 8);
        }
        out.rowBits = longest * 8;
        out.outputName = "Space packets";
        std::ostringstream r;
        r << "Found " << found.size() << " space packets";
        if (!found.empty()) r << ", first at " << offsetText(found.front().first);
        r << ".\nOutput: " << kept << " packets.\nSequence count gaps: " << gaps << "\n\nAPIDs:\n";
        std::vector<std::pair<unsigned, std::uint64_t>> list(apids.begin(), apids.end());
        std::sort(list.begin(), list.end(), [](auto a, auto b) { return a.second > b.second; });
        for (std::size_t i = 0; i < list.size() && i < 20; ++i) {
            r << "  " << list[i].first << (list[i].first == 2047 ? " (idle)" : "") << ": " << list[i].second << '\n';
        }
        out.report = r.str();
    }
};

// ---- file carver ---------------------------------------------------------------------------------------

struct Carved {
    BitPos pos;
    std::uint64_t size;
    std::string type;
    std::string ext;
};

class CarverTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.carve", "File Carver", "Protocols",
                "Finds embedded files by their signature and structure: PNG, JPEG, GIF, BMP, ZIP (and DOCX / JAR / APK), "
                "PDF, ELF, Windows PE (EXE / DLL), RIFF (WAV / AVI / WEBP), 7-Zip and SQLite. The size comes from the "
                "file's own structure. Opens the files' bits in a new tab and can save them into a folder."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("align", "File start", {"Byte aligned", "Any bit"}),
            integer("max_mb", "Maximum file size (MB)", 64, 1, 4096),
            choice("output", "Open in a new tab", {"Files back to back", "One file per row (zero-padded)", "Nothing (list only)"}, 0,
                   "Back to back: the report gives each file's offset in the new tab."),
            text("folder", "Save into folder (empty = list only)", "",
                 "Files are named <offset>.<type>, e.g. 0x1A2B00.png"),
            integer("max", "Maximum files", 10000, 1, 1'000'000),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool anyBit = v.integer("align") == 1;
        const std::uint64_t maxSize = static_cast<std::uint64_t>(v.integer("max_mb", 64)) << 20;
        const auto maxFiles = static_cast<std::size_t>(v.integer("max", 10000));
        const Bytes bytes(in.source);
        const BitPos end = std::min(in.end, in.source.bitSize());
        BitPos pos = anyBit ? in.begin : (in.begin + 7) / 8 * 8;
        Progress progress{control, pos};
        std::vector<Carved> files;
        while (pos + 64 <= end && files.size() < maxFiles) {
            if (!progress.at(pos)) return;
            Carved c{pos, 0, {}, {}};
            if (identify(bytes, pos, end, maxSize, c) && c.size > 0) {
                files.push_back(c);
                pos += c.size * 8;
                continue;
            }
            pos += anyBit ? 1 : 8;
        }
        progress.finish(end);
        std::ostringstream r;
        // Copy the files' bits into the output tab.
        const auto output = v.integer("output");
        std::vector<std::uint64_t> outOffsets;
        if (output != 2 && !files.empty()) {
            std::uint64_t longest = 0, total = 0;
            for (const auto& f : files) {
                longest = std::max(longest, f.size);
                total += f.size;
            }
            const std::uint64_t rowBytes = output == 1 ? longest : 0;
            std::uint64_t written = 0;
            for (const auto& f : files) {
                if (control.cancelled()) return;
                outOffsets.push_back(written);
                for (std::uint64_t i = 0; i < f.size; ++i) out.bits.writeBits(bytes.at(f.pos + i * 8), 8);
                if (output == 1) out.rowLengths.push_back(f.size * 8);
                written += f.size;
                for (std::uint64_t i = f.size; i < rowBytes; ++i) out.bits.writeBits(0, 8);
                written += rowBytes > f.size ? rowBytes - f.size : 0;
            }
            if (output == 1) out.rowBits = longest * 8;
            out.outputName = files.size() == 1 ? files.front().type : "Carved files";
            (void)total;
        }
        r << "Found " << files.size() << " file" << (files.size() == 1 ? "" : "s") << ".\n";
        std::map<std::string, std::uint64_t> types;
        for (const auto& f : files) ++types[f.type];
        for (const auto& [t, n] : types) r << "  " << t << ": " << n << '\n';
        r << '\n';
        for (std::size_t i = 0; i < files.size() && i < 40; ++i) {
            r << offsetText(files[i].pos) << "  " << files[i].type << "  " << files[i].size << " bytes";
            if (output == 0 && i < outOffsets.size()) r << "  (new tab: byte 0x" << std::hex << std::uppercase << outOffsets[i] << std::dec << ')';
            if (output == 1) r << "  (new tab: row " << i + in.indexBase << ')';
            r << '\n';
        }
        if (files.size() > 40) r << "... " << files.size() - 40 << " more\n";
        const std::string folder = v.text("folder");
        if (!folder.empty() && !files.empty()) {
            namespace fs = std::filesystem;
            std::error_code ec;
            const fs::path dir(std::u8string(folder.begin(), folder.end()));
            fs::create_directories(dir, ec);
            std::size_t saved = 0;
            for (const auto& f : files) {
                if (control.cancelled()) break;
                std::ostringstream name;
                name << "0x" << std::hex << std::uppercase << (f.pos >> 3);
                if (f.pos & 7) name << "_bit" << std::dec << (f.pos & 7);
                name << '.' << f.ext;
                const std::string n = name.str();
                const fs::path file = dir / fs::path(std::u8string(n.begin(), n.end()));
#if defined(_WIN32)
                std::FILE* fp = _wfopen(file.wstring().c_str(), L"wb");
#else
                std::FILE* fp = std::fopen(file.string().c_str(), "wb");
#endif
                if (!fp) continue;
                std::vector<std::uint8_t> buf;
                for (std::uint64_t off = 0; off < f.size; off += buf.size()) {
                    buf.resize(static_cast<std::size_t>(std::min<std::uint64_t>(1 << 20, f.size - off)));
                    for (std::size_t i = 0; i < buf.size(); ++i) buf[i] = bytes.at(f.pos + (off + i) * 8);
                    std::fwrite(buf.data(), 1, buf.size(), fp);
                }
                saved += std::ferror(fp) == 0;
                std::fclose(fp);
            }
            r << "\nSaved " << saved << " files into " << folder << ".\n";
        }
        out.report = r.str();
    }

private:
    static bool identify(const Bytes& b, BitPos pos, BitPos end, std::uint64_t maxSize, Carved& c) {
        const std::uint64_t avail = std::min<std::uint64_t>((end - pos) / 8, maxSize);
        auto at = [&](std::uint64_t i) -> unsigned { return i < avail ? b.at(pos + i * 8) : 0u; };
        auto le16 = [&](std::uint64_t i) { return at(i) | (at(i + 1) << 8); };
        auto le32 = [&](std::uint64_t i) { return std::uint64_t(le16(i)) | (std::uint64_t(le16(i + 2)) << 16); };
        auto be16 = [&](std::uint64_t i) { return (at(i) << 8) | at(i + 1); };
        auto be32 = [&](std::uint64_t i) { return (std::uint64_t(be16(i)) << 16) | be16(i + 2); };
        auto match = [&](std::uint64_t i, const char* s, std::size_t n) {
            for (std::size_t k = 0; k < n; ++k) {
                if (at(i + k) != static_cast<unsigned char>(s[k])) return false;
            }
            return true;
        };
        auto find = [&](std::uint64_t from, const char* s, std::size_t n) -> std::uint64_t {
            for (std::uint64_t i = from; i + n <= avail; ++i) {
                if (match(i, s, n)) return i;
            }
            return ~std::uint64_t{0};
        };
        const unsigned b0 = at(0);
        // Fast reject: the first byte of every supported signature.
        if (b0 != 0x89 && b0 != 0xFF && b0 != 'G' && b0 != 'B' && b0 != 'P' && b0 != '%' && b0 != 0x7F && b0 != 'M' &&
            b0 != 'R' && b0 != '7' && b0 != 'S') {
            return false;
        }
        if (match(0, "\x89PNG\r\n\x1a\n", 8)) {
            std::uint64_t i = 8;
            while (i + 12 <= avail) {
                const std::uint64_t len = be32(i);
                for (int k = 4; k < 8; ++k) {
                    const unsigned ch = at(i + static_cast<unsigned>(k));
                    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))) return false;
                }
                const bool iend = match(i + 4, "IEND", 4);
                i += 12 + len;
                if (iend) {
                    c = {pos, i, "PNG image", "png"};
                    return i <= avail;
                }
            }
            return false;
        }
        if (b0 == 0xFF && at(1) == 0xD8 && at(2) == 0xFF) {
            std::uint64_t i = 2;
            while (i + 4 <= avail) {
                if (at(i) != 0xFF) return false;
                const unsigned m = at(i + 1);
                if (m == 0xD9) { c = {pos, i + 2, "JPEG image", "jpg"}; return true; }
                if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
                const std::uint64_t len = be16(i + 2);
                if (len < 2) return false;
                i += 2 + len;
                if (m == 0xDA) { // start of scan: entropy-coded data until a marker other than RST / stuffed 00
                    while (i + 1 < avail) {
                        if (at(i) == 0xFF) {
                            const unsigned n = at(i + 1);
                            if (n == 0x00 || (n >= 0xD0 && n <= 0xD7)) { i += 2; continue; }
                            if (n == 0xFF) { ++i; continue; }
                            break;
                        }
                        ++i;
                    }
                }
            }
            return false;
        }
        if (match(0, "GIF87a", 6) || match(0, "GIF89a", 6)) {
            std::uint64_t i = 13;
            if (at(10) & 0x80) i += 3ull << ((at(10) & 7) + 1);
            auto skipBlocks = [&]() {
                while (i < avail) {
                    const unsigned n = at(i);
                    ++i;
                    if (n == 0) return true;
                    i += n;
                }
                return false;
            };
            while (i < avail) {
                const unsigned t = at(i);
                if (t == 0x3B) { c = {pos, i + 1, "GIF image", "gif"}; return true; }
                if (t == 0x21) { i += 2; if (!skipBlocks()) return false; }
                else if (t == 0x2C) {
                    const unsigned flags = at(i + 9);
                    i += 10;
                    if (flags & 0x80) i += 3ull << ((flags & 7) + 1);
                    ++i; // LZW minimum code size
                    if (!skipBlocks()) return false;
                } else return false;
            }
            return false;
        }
        if (b0 == 'B' && at(1) == 'M' && le32(6) == 0) {
            const std::uint64_t size = le32(2), dib = le32(14);
            if ((dib == 12 || dib == 40 || dib == 52 || dib == 56 || dib == 108 || dib == 124) && size > 26 &&
                size <= avail && le32(10) < size) {
                c = {pos, size, "BMP image", "bmp"};
                return true;
            }
            return false;
        }
        if (match(0, "PK\x03\x04", 4)) {
            const std::uint64_t eocd = find(30, "PK\x05\x06", 4);
            if (eocd == ~std::uint64_t{0}) return false;
            const std::uint64_t size = eocd + 22 + le16(eocd + 20);
            c = {pos, std::min(size, avail), "ZIP archive", "zip"};
            return true;
        }
        if (match(0, "%PDF-", 5)) {
            // Up to the last %%EOF before the next PDF header (incremental updates add more %%EOF markers).
            const std::uint64_t next = find(5, "%PDF-", 5);
            const std::uint64_t limit = next == ~std::uint64_t{0} ? avail : next;
            std::uint64_t last = ~std::uint64_t{0};
            for (std::uint64_t i = find(5, "%%EOF", 5); i != ~std::uint64_t{0} && i < limit; i = find(i + 5, "%%EOF", 5)) last = i;
            if (last == ~std::uint64_t{0}) return false;
            std::uint64_t e = last + 5;
            while (e < avail && (at(e) == '\r' || at(e) == '\n')) ++e;
            c = {pos, e, "PDF document", "pdf"};
            return true;
        }
        if (match(0, "\x7f" "ELF", 4) && (at(4) == 1 || at(4) == 2) && (at(5) == 1 || at(5) == 2)) {
            const bool is64 = at(4) == 2, little = at(5) == 1;
            auto rd = [&](std::uint64_t i, int n) {
                std::uint64_t v = 0;
                for (int k = 0; k < n; ++k) v |= std::uint64_t(at(i + static_cast<unsigned>(little ? k : n - 1 - k))) << (8 * k);
                return v;
            };
            const std::uint64_t shoff = is64 ? rd(0x28, 8) : rd(0x20, 4);
            const std::uint64_t shentsize = is64 ? rd(0x3A, 2) : rd(0x2E, 2);
            const std::uint64_t shnum = is64 ? rd(0x3C, 2) : rd(0x30, 2);
            const std::uint64_t phoff = is64 ? rd(0x20, 8) : rd(0x1C, 4);
            const std::uint64_t phentsize = is64 ? rd(0x36, 2) : rd(0x2A, 2);
            const std::uint64_t phnum = is64 ? rd(0x38, 2) : rd(0x2C, 2);
            std::uint64_t size = std::max(shoff + shentsize * shnum, phoff + phentsize * phnum);
            for (std::uint64_t i = 0; i < phnum && i < 256; ++i) { // segment file ranges
                const std::uint64_t ph = phoff + i * phentsize;
                const std::uint64_t off = is64 ? rd(ph + 8, 8) : rd(ph + 4, 4);
                const std::uint64_t filesz = is64 ? rd(ph + 32, 8) : rd(ph + 16, 4);
                size = std::max(size, off + filesz);
            }
            if (size < 52 || size > avail) return false;
            c = {pos, size, "ELF executable", "elf"};
            return true;
        }
        if (b0 == 'M' && at(1) == 'Z') {
            const std::uint64_t pe = le32(0x3C);
            if (pe < 0x40 || pe + 24 > avail || !match(pe, "PE\0\0", 4)) return false;
            const std::uint64_t sections = le16(pe + 6), optSize = le16(pe + 20);
            std::uint64_t size = pe + 24 + optSize + sections * 40;
            for (std::uint64_t s = 0; s < sections && s < 96; ++s) {
                const std::uint64_t h = pe + 24 + optSize + s * 40;
                size = std::max(size, le32(h + 20) + le32(h + 16));
            }
            if (size > avail) return false;
            const bool dll = (le16(pe + 22) & 0x2000) != 0;
            c = {pos, size, dll ? "Windows DLL" : "Windows executable", dll ? "dll" : "exe"};
            return true;
        }
        if (match(0, "RIFF", 4)) {
            const std::uint64_t size = le32(4) + 8;
            for (int k = 8; k < 12; ++k) {
                const unsigned ch = at(static_cast<unsigned>(k));
                if (ch < 0x20 || ch > 0x7E) return false;
            }
            if (size < 12 || size > avail) return false;
            const bool wav = match(8, "WAVE", 4), avi = match(8, "AVI ", 4), webp = match(8, "WEBP", 4);
            c = {pos, size, wav ? "WAV audio" : avi ? "AVI video" : webp ? "WEBP image" : "RIFF file",
                 wav ? "wav" : avi ? "avi" : webp ? "webp" : "riff"};
            return true;
        }
        if (match(0, "7z\xBC\xAF\x27\x1C", 6)) {
            const std::uint64_t off = le32(12) | (le32(16) << 32), len = le32(20) | (le32(24) << 32);
            const std::uint64_t size = 32 + off + len;
            if (size > avail || size < 32) return false;
            c = {pos, size, "7-Zip archive", "7z"};
            return true;
        }
        if (match(0, "SQLite format 3\0", 16)) {
            std::uint64_t page = be16(16);
            if (page == 1) page = 65536;
            const std::uint64_t size = page * be32(28);
            if (page < 512 || size == 0 || size > avail) return false;
            c = {pos, size, "SQLite database", "sqlite"};
            return true;
        }
        return false;
    }
};

// ---- DVB-S2 BBFrames ----------------------------------------------------------------------------------

class BbFrameTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"dvbs2.bbframes", "BBFrame Extract", "DVB-S2",
                "Finds the valid DVB-S2 / S2X baseband frames (BBHEADER with a correct CRC-8) and opens them one per row "
                "(header + data field, or the data field only), padded with zeros to the longest frame. It can also "
                "extract what the data fields carry with one encapsulation, or the one that explains the most data: IP, byte-swapped IP, MPEG-TS "
                "(sync byte or CRC-8 by SYNCD / from the field start) or GSE (standard or length - 2, 8-bit or 6+2-bit "
                "fragment ID). The formats follow the Don't Look Up parsers. For the full comparison use "
                "Tools > DVB-S2 > BBFrame Analysis."};
    }
    std::vector<ParamDef> params() const override {
        std::vector<std::string> encaps{"Best (the one that explains the most data)"};
        for (int i = 0; i < kEncapsulations; ++i) encaps.push_back(encapsulationName(static_cast<Encapsulation>(i)));
        ParamDef pcap;
        pcap.id = "pcap";
        pcap.label = "Also save IP packets to PCAP (optional)";
        pcap.type = ParamDef::Type::SaveFile;
        pcap.choices = {"PCAP files (*.pcap);;All files (*)"};
        return {choice("encap", "Encapsulation", encaps),
                choice("output", "Output",
                       {"IP packets (one per row)", "TS packets (188 bytes per row)", "GSE PDUs (one per row)",
                        "BBFrame data fields, one after the other", "BBFrames, one per row (BBHEADER + data field)",
                        "BBFrame data fields, one per row"},
                       4),
                boolean("anybit", "Look for frames at every bit", false),
                boolean("ipv6", "Also find IPv6 packets", true),
                pcap};
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        BbOptions o;
        o.anyBit = v.flag("anybit");
        o.ipv6 = v.flag("ipv6");
        const auto encap = v.integer("encap");
        if (encap > 0) o.encapsulations = {static_cast<Encapsulation>(encap - 1)};
        const auto output = v.integer("output", 4);
        if (output >= 4) { // the frames themselves, one per row: no encapsulation needed
            o.decode = false;
            const BbAnalysis a = analyzeBbFrames(in.source, in.begin, in.end, o, control);
            if (a.cancelled) return;
            const bool withHeader = output == 4;
            out.rowBits = writeFrameRows(in.source, a.frames, withHeader, out.bits);
            for (const BbFrame& f : a.frames) out.rowLengths.push_back(std::uint64_t{f.header.dfl} + (withHeader ? 80 : 0));
            out.outputName = withHeader ? "BBFrames" : "BBFrame data fields";
            std::ostringstream r;
            r << a.frames.size() << " valid BBFrames" << (a.truncated ? " (the first ones)" : "");
            if (!a.frames.empty()) {
                std::uint64_t lo = ~std::uint64_t{0}, hi = 0;
                std::map<std::string, std::uint64_t> kinds;
                for (const BbFrame& f : a.frames) {
                    lo = std::min<std::uint64_t>(lo, f.header.dfl / 8);
                    hi = std::max<std::uint64_t>(hi, f.header.dfl / 8);
                    std::string k = BbHeader::tsGsName(f.header.tsGs());
                    if (!f.header.singleStream()) k += ", ISI " + std::to_string(f.header.isi());
                    ++kinds[k];
                }
                r << ", one per row" << (withHeader ? " (10-byte BBHEADER + data field)" : " (data field)")
                  << ", rows of " << out.rowBits / 8 << " bytes; shorter frames are padded with zeros.\n"
                  << "Data field length: " << lo << (lo == hi ? "" : " to " + std::to_string(hi)) << " bytes.";
                if (a.trailingCrcFrames) r << " " << a.trailingCrcFrames << " end with a CRC-32.";
                if (a.highEfficiencyFrames) r << " " << a.highEfficiencyFrames << " in high efficiency mode.";
                r << "\n\n";
                for (const auto& [k, n] : kinds) r << "  " << k << ": " << n << " frames\n";
                r << "\nFirst frames:\n";
                for (std::size_t i = 0; i < a.frames.size() && i < 10; ++i) {
                    const BbFrame& f = a.frames[i];
                    r << "  #" << i + in.indexBase << "  " << offsetText(f.pos) << "  DFL " << f.header.dfl / 8
                      << " B, UPL " << f.header.upl / 8 << " B, SYNCD " << f.header.syncd / 8 << '\n';
                }
            } else {
                r << ". Nothing was found (no 10-byte BBHEADER with a correct CRC-8)."
                  << (o.anyBit ? "" : " Try \"Look for frames at every bit\" for data not aligned to bytes.");
            }
            out.report = r.str();
            return;
        }
        const BbAnalysis a = analyzeBbFrames(in.source, in.begin, in.end, o, control);
        if (a.cancelled) return;
        std::ostringstream r;
        r << a.frames.size() << " BBFrames, " << a.data.size() << " bytes of data fields";
        if (a.trailingCrcFrames) r << " (" << a.trailingCrcFrames << " with a CRC-32)";
        r << "\n\n";
        for (std::size_t i = 0; i < a.results.size(); ++i) {
            const EncapResult& e = a.results[i];
            r << (static_cast<int>(i) == a.best ? "* " : "  ") << std::left << std::setw(20) << encapsulationId(e.kind) << std::right
              << " IP " << std::setw(8) << e.ip.size() << "   TS " << std::setw(8) << e.tsPackets();
            if (isGse(e.kind)) r << "   GSE " << e.units << " (reassembled " << e.gse.reassembled << ", CRC ok " << e.gse.reassembledCrcOk << ")";
            r << '\n';
        }
        if (a.best < 0) {
            out.report = r.str() + "\nNothing was found.";
            if (v.integer("output") != 3) return;
        }
        const EncapResult* e = a.best >= 0 ? &a.results[static_cast<std::size_t>(a.best)] : nullptr;
        auto rows = [&](const std::vector<std::vector<std::uint8_t>>& pk) {
            std::size_t w = 0;
            for (const auto& p : pk) w = std::max(w, p.size());
            for (const auto& p : pk) {
                writeRow(out.bits, p, w);
                out.rowLengths.push_back(std::uint64_t{p.size()} * 8);
            }
            out.rowBits = w * 8;
        };
        switch (v.integer("output")) {
        case 0: if (e) rows(e->ip); out.outputName = "IP packets"; break;
        case 1:
            if (e) for (std::uint8_t b : e->ts) out.bits.writeBits(b, 8);
            out.rowBits = 188 * 8;
            out.outputName = "TS packets";
            break;
        case 2: if (e) rows(e->pdus); out.outputName = "GSE PDUs"; break;
        default:
            for (std::uint8_t b : a.data) out.bits.writeBits(b, 8);
            out.outputName = "BBFrame data fields";
        }
        if (e && !v.text("pcap").empty()) {
            const auto pcap = pcapFile(e->ip);
            if (std::FILE* f = std::fopen(v.text("pcap").c_str(), "wb")) {
                std::fwrite(pcap.data(), 1, pcap.size(), f);
                std::fclose(f);
                r << "\nWrote " << e->ip.size() << " IP packets to " << v.text("pcap") << '\n';
            } else {
                r << "\nCould not write " << v.text("pcap") << '\n';
            }
        }
        if (e) r << "\nUsing: " << encapsulationName(e->kind) << '\n';
        out.report = r.str();
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<MpegTsTool>());
    sink.add(std::make_unique<CcsdsTmTool>());
    sink.add(std::make_unique<SpacePacketTool>());
    sink.add(std::make_unique<CarverTool>());
    sink.add(std::make_unique<BbFrameTool>());
}
