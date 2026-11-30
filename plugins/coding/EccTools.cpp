// SPDX-License-Identifier: GPL-3.0-or-later
// Error control tools: CRC check, CRC finder, Reed-Solomon and binary block code (BCH / Hamming / Golay)
// encoders and decoders.
#include "coding/Bch.h"
#include "coding/Crc.h"
#include "coding/ReedSolomon.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <iomanip>
#include <map>
#include <sstream>

using namespace bd;
using namespace bd::coding;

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
ParamDef field(std::string id, std::string label, std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Field;
    p.tooltip = std::move(tip);
    return p;
}

bool parseHex(const std::string& textIn, std::uint64_t& v) {
    std::string t;
    for (char c : textIn) {
        if (c != ' ' && c != '_') t += c;
    }
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) t = t.substr(2);
    if (t.empty() || t.size() > 16 || t.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
    v = std::stoull(t, nullptr, 16);
    return true;
}

std::string hex(std::uint64_t v, unsigned bits) {
    std::ostringstream s;
    s << "0x" << std::hex << std::uppercase << std::setw(static_cast<int>((bits + 3) / 4)) << std::setfill('0') << v;
    return s.str();
}

/// First complete row at or after `begin`.
std::uint64_t firstRow(const ToolInput& in) {
    const RowGeometry& g = in.frames;
    std::uint64_t r = g.rowOf(in.begin);
    if (g.rowStart(r) < in.begin) ++r;
    return r;
}

std::string fieldCheck(const ParamValues& v, const ToolInput& in, const char* id, const char* what) {
    const auto i = static_cast<std::size_t>(v.integer(id, -1));
    if (in.fields.empty()) return "Define the data and CRC fields first (drag across the ruler).";
    if (i >= in.fields.size()) return std::string("Choose the ") + what + " field.";
    if (in.fields[i].offset + in.fields[i].length > in.frames.rowBits) {
        return std::string("The ") + what + " field does not fit in the current row width.";
    }
    return {};
}

std::vector<std::uint8_t> readField(const ToolInput& in, std::uint64_t row, const FieldRef& f) {
    std::vector<std::uint8_t> bits(f.length);
    const BitPos start = in.frames.rowStart(row) + f.offset;
    BitReader r(in.source, start, start + f.length);
    for (auto& b : bits) b = r.readBit();
    return bits;
}
std::uint64_t fieldValue(const std::vector<std::uint8_t>& bits) {
    std::uint64_t v = 0;
    for (auto b : bits) v = (v << 1) | b;
    return v;
}

/// Each packet (row up to its packet length) split into data and its last `width` bits (the CRC).
struct PacketSample {
    std::uint64_t row = 0;
    std::vector<std::uint8_t> data;
    std::uint64_t crc = 0;
};
std::vector<PacketSample> packetSamples(const ToolInput& in, unsigned width, std::size_t maxRows) {
    std::vector<PacketSample> out;
    const RowGeometry& g = in.frames;
    for (std::uint64_t row = firstRow(in); g.rowStart(row) < in.end && g.bitsInRow(row) > 0 && out.size() < maxRows; ++row) {
        const std::uint64_t len = std::min<std::uint64_t>(in.rowLength(row), in.end - g.rowStart(row));
        if (len <= width) continue;
        PacketSample s;
        s.row = row;
        s.data.resize(len - width);
        BitReader r(in.source, g.rowStart(row), g.rowStart(row) + len);
        for (auto& b : s.data) b = r.readBit();
        for (unsigned k = 0; k < width; ++k) s.crc = (s.crc << 1) | (r.readBit() ? 1u : 0u);
        out.push_back(std::move(s));
    }
    return out;
}

// ---- CRC check -----------------------------------------------------------------------------------------

std::vector<std::string> crcPresetNames() {
    std::vector<std::string> n;
    for (const auto& p : crcPresets()) n.push_back(p.name);
    n.push_back("Custom");
    return n;
}

class CrcCheckTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"ecc.crc_check", "CRC Check", "Error Control",
                "Checks the CRC of every row: the CRC of the data field is compared with the CRC field. Define both "
                "fields on the ruler first. Use CRC Finder when the CRC type is unknown."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("where", "Where the CRC is",
                   {"Data and CRC fields (below)", "The last bits of each packet (rows that are packets of different lengths)"}, 0,
                   "Packets: the CRC covers each packet up to its last bits, which hold the CRC (uses the packet lengths "
                   "from tools such as IP search, HDLC or BBFrame Extract; without them, each whole row)."),
            field("data", "Data field"),
            field("crc", "CRC field", "Its length is the CRC width."),
            integer("width", "CRC width for packets with a Custom CRC (bits)", 16, 1, 64),
            choice("preset", "CRC", crcPresetNames(), 4),
            text("poly", "Custom polynomial (hex)", "0x1021", "Without the top bit, e.g. 0x1021 for x^16+x^12+x^5+1"),
            text("init", "Custom initial value (hex)", "0xFFFF"),
            text("xorout", "Custom final XOR (hex)", "0x0000"),
            boolean("refin", "Custom: reflected input (bytes LSB first)", false),
            boolean("refout", "Custom: reflected output", false),
            choice("order", "CRC field stored", {"As is (MSB first)", "Bytes swapped (little endian)", "Bits reversed",
                                                 "Bits reversed in each byte"}),
            choice("output", "Output", {"Report only", "Rows with a correct CRC", "Rows with a wrong CRC"}),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput& in) const override {
        const bool packets = v.integer("where") == 1;
        if (!packets) {
            if (auto e = fieldCheck(v, in, "data", "data"); !e.empty()) return e;
            if (auto e = fieldCheck(v, in, "crc", "CRC"); !e.empty()) return e;
        }
        const std::uint64_t crcBitsWanted = packets ? static_cast<std::uint64_t>(v.integer("width", 16))
                                                    : in.fields[static_cast<std::size_t>(v.integer("crc"))].length;
        if (crcBitsWanted > 64) return "The CRC field may be at most 64 bits.";
        const auto preset = static_cast<std::size_t>(v.integer("preset"));
        if (preset < crcPresets().size()) {
            if (!packets && crcPresets()[preset].width != crcBitsWanted) {
                const auto& crcField = in.fields[static_cast<std::size_t>(v.integer("crc"))];
                return "The CRC field has " + std::to_string(crcField.length) + " bits but " + crcPresets()[preset].name +
                       " has " + std::to_string(crcPresets()[preset].width) + ".";
            }
        } else {
            std::uint64_t x;
            if (!parseHex(v.text("poly"), x) || !parseHex(v.text("init"), x) || !parseHex(v.text("xorout"), x)) {
                return "Enter the custom polynomial, initial value and final XOR in hex.";
            }
        }
        return {};
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool packets = v.integer("where") == 1;
        const auto preset = static_cast<std::size_t>(v.integer("preset"));
        CrcParams p;
        if (preset < crcPresets().size()) {
            p = crcPresets()[preset];
        } else {
            p.name = "Custom CRC";
            p.width = packets ? static_cast<unsigned>(v.integer("width", 16))
                              : static_cast<unsigned>(in.fields.at(static_cast<std::size_t>(v.integer("crc"))).length);
            parseHex(v.text("poly"), p.poly);
            parseHex(v.text("init"), p.init);
            parseHex(v.text("xorout"), p.xorOut);
            p.refIn = v.flag("refin");
            p.refOut = v.flag("refout");
        }
        const auto order = static_cast<CrcFieldOrder>(v.integer("order"));
        const auto output = v.integer("output");
        const RowGeometry& g = in.frames;
        std::uint64_t good = 0, bad = 0;
        std::vector<std::uint64_t> badRows;
        if (packets) { // the CRC is the last bits of each packet
            const auto samples = packetSamples(in, p.width, ~std::size_t{0});
            for (const PacketSample& smp : samples) {
                const bool ok = crcBits(p, smp.data.data(), smp.data.size()) == applyFieldOrder(smp.crc, p.width, order);
                ok ? ++good : ++bad;
                if (!ok && badRows.size() < 20) badRows.push_back(smp.row);
                if ((output == 1 && ok) || (output == 2 && !ok)) {
                    BitReader r(in.source, g.rowStart(smp.row), g.rowStart(smp.row) + g.rowBits);
                    while (!r.atEnd()) out.bits.writeBit(r.readBit());
                    out.rowLengths.push_back(smp.data.size() + p.width); // the rows stay packets
                }
                if (control.cancelled()) return;
            }
        }
        for (std::uint64_t row = firstRow(in); !packets && g.rowStart(row) + g.rowBits <= in.end; ++row) {
            const FieldRef& df = in.fields.at(static_cast<std::size_t>(v.integer("data")));
            const FieldRef& cf = in.fields.at(static_cast<std::size_t>(v.integer("crc")));
            if ((row & 4095) == 0) {
                control.advance(4096 * g.rowBits);
                if (control.cancelled()) return;
            }
            const auto data = readField(in, row, df);
            const std::uint64_t stored = applyFieldOrder(fieldValue(readField(in, row, cf)), p.width, order);
            const bool ok = crcBits(p, data.data(), data.size()) == stored;
            ok ? ++good : ++bad;
            if (!ok && badRows.size() < 20) badRows.push_back(row);
            if ((output == 1 && ok) || (output == 2 && !ok)) {
                BitReader r(in.source, g.rowStart(row), g.rowStart(row) + g.rowBits);
                while (!r.atEnd()) out.bits.writeBit(r.readBit());
            }
        }
        if (output != 0) {
            out.rowBits = g.rowBits;
            out.outputName = output == 1 ? "Rows with a correct CRC" : "Rows with a wrong CRC";
        }
        std::ostringstream r;
        const std::uint64_t total = good + bad;
        r << p.name << " (poly " << hex(p.poly, p.width) << ", init " << hex(p.init, p.width) << ", refin "
          << (p.refIn ? "yes" : "no") << ", refout " << (p.refOut ? "yes" : "no") << ", xorout " << hex(p.xorOut, p.width)
          << ")\n\n" << (packets ? (in.rowLengths ? "Packets checked (CRC = the last bits of each packet): "
                                                 : "Rows checked (no packet lengths: the CRC is the last bits of each row): ")
                                     : "Rows checked: ")
          << total << "\nCorrect CRC: " << good;
        if (total) r << " (" << std::fixed << std::setprecision(1) << 100.0 * double(good) / double(total) << " %)";
        r << "\nWrong CRC: " << bad << '\n';
        if (!badRows.empty()) {
            r << "\nFirst rows with a wrong CRC:";
            for (auto row : badRows) r << ' ' << row + in.indexBase;
            r << '\n';
        }
        out.report = r.str();
    }
};

class CrcFindTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"ecc.crc_find", "CRC Finder", "Error Control",
                "Finds the CRC parameters (polynomial, reflection, initial value, final XOR and how the CRC is stored) "
                "from rows whose CRC is known to be correct. All polynomials are tried for CRCs up to 16 bits; wider "
                "CRCs are tried with the polynomials of known standards."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("where", "Where the CRC is",
                       {"Data and CRC fields (below)", "The last bits of each packet (rows that are packets of different lengths)"}, 0,
                       "Packets: each packet's last bits hold the CRC of the rest of it (uses the packet lengths)."),
                field("data", "Data field"), field("crc", "CRC field", "Its length is the CRC width."),
                integer("width", "CRC width for packets (bits)", 16, 1, 64),
                integer("rows", "Rows to use", 64, 4, 100000)};
    }
    std::string validate(const ParamValues& v, const ToolInput& in) const override {
        if (v.integer("where") == 1) return {};
        if (auto e = fieldCheck(v, in, "data", "data"); !e.empty()) return e;
        if (auto e = fieldCheck(v, in, "crc", "CRC"); !e.empty()) return e;
        if (in.fields[static_cast<std::size_t>(v.integer("crc"))].length > 64) return "The CRC field may be at most 64 bits.";
        return {};
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const bool packets = v.integer("where") == 1;
        const auto maxRows = static_cast<std::size_t>(v.integer("rows", 64));
        std::vector<CrcSample> samples;
        std::vector<PacketSample> allPackets;
        unsigned width = 0;
        std::uint64_t dataBits = 0;
        const RowGeometry& g = in.frames;
        if (packets) {
            // findCrc compares packets of one length: use the most common length, then check all packets.
            width = static_cast<unsigned>(v.integer("width", 16));
            allPackets = packetSamples(in, width, std::max<std::size_t>(maxRows, 4096));
            std::map<std::size_t, std::size_t> byLength;
            for (const PacketSample& smp : allPackets) ++byLength[smp.data.size()];
            std::size_t best = 0, bestCount = 0;
            for (const auto& [len, n] : byLength) {
                if (n > bestCount) best = len, bestCount = n;
            }
            for (const PacketSample& smp : allPackets) {
                if (smp.data.size() == best && samples.size() < maxRows) samples.push_back({smp.data, smp.crc});
            }
            dataBits = best;
        } else {
            const FieldRef& df = in.fields.at(static_cast<std::size_t>(v.integer("data")));
            const FieldRef& cf = in.fields.at(static_cast<std::size_t>(v.integer("crc")));
            width = static_cast<unsigned>(cf.length);
            dataBits = df.length;
            for (std::uint64_t row = firstRow(in); g.rowStart(row) + g.rowBits <= in.end && samples.size() < maxRows; ++row) {
                samples.push_back({readField(in, row, df), fieldValue(readField(in, row, cf))});
            }
        }
        if (samples.size() < 2) {
            out.report = packets ? "Need at least two packets of the same length." : "Need at least two complete rows.";
            return;
        }
        control.setTotal(100);
        std::uint64_t lastPct = 0;
        const auto found = findCrc(samples, width, [&](std::uint64_t done, std::uint64_t total) {
            const std::uint64_t pct = done * 100 / std::max<std::uint64_t>(1, total);
            control.advance(pct - lastPct);
            lastPct = pct;
            return !control.cancelled();
        });
        if (control.cancelled()) return;
        std::ostringstream r;
        if (packets) {
            r << samples.size() << " packets of " << dataBits / 8 << (dataBits % 8 ? "+" : "") << " data bytes (the most common "
              << "length) searched, " << width << "-bit CRC; the results are checked on all " << allPackets.size() << " packets.\n\n";
        } else {
            r << samples.size() << " rows, " << dataBits << " data bits, " << width << "-bit CRC.\n\n";
        }
        std::vector<const CrcCandidate*> full;
        std::map<const CrcCandidate*, std::uint64_t> allMatches; // packets: matches over every length
        for (const auto& c : found) {
            if (c.matches != samples.size()) continue;
            if (packets) {
                // Packets of other lengths tell apart initial values that equal-length packets cannot.
                std::uint64_t m = 0;
                for (const PacketSample& smp : allPackets) {
                    m += crcBits(c.params, smp.data.data(), smp.data.size()) == applyFieldOrder(smp.crc, width, c.order);
                }
                allMatches[&c] = m;
                if (m != allPackets.size()) continue;
            }
            full.push_back(&c);
        }
        if (full.empty()) {
            r << "No CRC matches every row.";
            if (!found.empty()) r << " The best candidate matches " << found.front().matches << " rows.";
            if (width > 16) r << "\nOnly known polynomials are tried for CRCs wider than 16 bits.";
            r << (packets ? "\nCheck the CRC width and that the packets end with the CRC (packet lengths)."
                          : "\nCheck that the fields cover exactly the protected data and the CRC, and that the rows are aligned.");
            out.report = r.str();
            return;
        }
        r << "Matches for every row:\n";
        for (std::size_t i = 0; i < full.size() && i < 12; ++i) {
            const CrcCandidate& c = *full[i];
            r << "\n" << (c.preset.empty() ? "Custom" : c.preset) << "\n  poly " << hex(c.params.poly, width) << ", init "
              << hex(c.params.init, width) << ", refin " << (c.params.refIn ? "yes" : "no") << ", refout "
              << (c.params.refOut ? "yes" : "no") << ", xorout " << hex(c.params.xorOut, width) << "\n  CRC field "
              << crcFieldOrderName(c.order) << '\n';
        }
        if (full.size() > 12) r << "\n... " << full.size() - 12 << " more\n";
        if (!packets) r << "\nFor a fixed data length, other initial values with a matching final XOR give the same CRCs.";
        out.report = r.str();
    }
};

// ---- Reed-Solomon -------------------------------------------------------------------------------------

std::vector<std::string> rsNames() {
    std::vector<std::string> n;
    for (const auto& p : rsPresets()) n.push_back(p.name);
    n.push_back("Custom");
    return n;
}

class RsTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"ecc.rs", "Reed-Solomon Decode / Encode", "Error Control",
                "Corrects symbol errors in Reed-Solomon codeblocks (or encodes data). Codeblocks follow each other in "
                "the input, or each row starts one (e.g. after Sync Word Align). With interleaving depth I, a "
                "codeblock holds I codewords whose symbols alternate."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("preset", "Code", rsNames()),
            choice("mode", "Mode", {"Decode (correct errors)", "Encode (add parity)"}),
            integer("depth", "Interleaving depth I", 1, 1, 255),
            choice("layout", "Codeblocks", {"Continuous", "Each row starts a codeblock"}),
            choice("output", "Output", {"Data only", "Corrected codeblocks"}),
            integer("m", "Custom symbol size (bits)", 8, 3, 12),
            text("fieldpoly", "Custom field polynomial (hex)", "0x11D", "Including the top bit, e.g. 0x11D for x^8+x^4+x^3+x^2+1"),
            integer("fcr", "Custom first root (fcr)", 0, 0, 4094),
            integer("prim", "Custom root step (prim)", 1, 1, 4094),
            integer("parity", "Custom parity symbols (2t)", 16, 2, 4094),
            integer("n", "Custom codeword length n", 255, 3, 4095, "Less than 2^m - 1 for a shortened code."),
            boolean("dual", "Custom: CCSDS dual basis", false),
        };
    }
    static bool build(const ParamValues& v, RsParams& p, std::string& error) {
        const auto preset = static_cast<std::size_t>(v.integer("preset"));
        if (preset < rsPresets().size()) {
            p = rsPresets()[preset];
        } else {
            std::uint64_t fp = 0;
            if (!parseHex(v.text("fieldpoly"), fp)) {
                error = "Enter the field polynomial in hex.";
                return false;
            }
            p.name = "Custom";
            p.symbolBits = static_cast<unsigned>(v.integer("m", 8));
            p.fieldPoly = static_cast<unsigned>(fp);
            p.firstRoot = static_cast<unsigned>(v.integer("fcr"));
            p.primElement = static_cast<unsigned>(v.integer("prim", 1));
            p.parity = static_cast<unsigned>(v.integer("parity", 16));
            p.length = static_cast<unsigned>(v.integer("n", 255));
            p.dualBasis = v.flag("dual");
        }
        try {
            ReedSolomon rs(p);
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
        return true;
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        RsParams p;
        std::string e;
        build(v, p, e);
        return e;
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        RsParams p;
        std::string err;
        if (!build(v, p, err)) {
            out.report = err;
            return;
        }
        const ReedSolomon rs(p);
        const bool encode = v.integer("mode") == 1;
        const bool dataOnly = v.integer("output") == 0;
        const auto depth = static_cast<unsigned>(v.integer("depth", 1));
        const bool perRow = v.integer("layout") == 1;
        const unsigned m = p.symbolBits, n = p.length, k = rs.dataSymbols();
        const std::uint64_t inSymbols = std::uint64_t{encode ? k : n} * depth;
        const std::uint64_t blockBits = inSymbols * m;
        const RowGeometry& g = in.frames;
        if (perRow && g.rowBits < blockBits) {
            out.report = "Rows of " + std::to_string(g.rowBits) + " bits are shorter than a codeblock (" +
                         std::to_string(blockBits) + " bits).";
            return;
        }
        std::uint64_t blocks = 0, failed = 0, corrected = 0, cleanBlocks = 0;
        std::map<int, std::uint64_t> histogram;
        std::vector<std::uint16_t> sym(inSymbols);
        std::vector<std::vector<std::uint16_t>> words(depth);
        std::uint64_t row = firstRow(in);
        BitPos pos = in.begin;
        while (true) {
            if (perRow) {
                if (g.rowStart(row) + blockBits > in.end) break;
                pos = g.rowStart(row++);
            } else if (pos + blockBits > in.end) {
                break;
            }
            BitReader r(in.source, pos, pos + blockBits);
            for (auto& s : sym) {
                unsigned x = 0;
                for (unsigned b = 0; b < m; ++b) x = (x << 1) | (r.readBit() ? 1u : 0u);
                s = static_cast<std::uint16_t>(x);
            }
            if (!perRow) pos += blockBits;
            ++blocks;
            bool blockOk = true, blockClean = true;
            for (unsigned i = 0; i < depth; ++i) {
                auto& w = words[i];
                w.assign(encode ? k : n, 0);
                for (unsigned j = 0; j < w.size(); ++j) w[j] = sym[std::uint64_t{j} * depth + i];
                if (encode) {
                    w = rs.encode(w);
                } else {
                    const int c = rs.decode(w);
                    ++histogram[c];
                    if (c < 0) {
                        blockOk = false;
                    } else {
                        corrected += static_cast<unsigned>(c);
                        blockClean &= c == 0;
                    }
                }
            }
            failed += !blockOk;
            cleanBlocks += blockOk && blockClean;
            const unsigned outLen = dataOnly ? k : n;
            for (unsigned j = 0; j < outLen; ++j) {
                for (unsigned i = 0; i < depth; ++i) out.bits.writeBits(words[i][j], m);
            }
            if ((blocks & 255) == 0) {
                control.advance(256 * blockBits);
                if (control.cancelled()) return;
            }
        }
        out.rowBits = std::uint64_t{dataOnly ? k : n} * depth * m;
        out.outputName = encode ? "RS encoded" : "RS decoded";
        std::ostringstream rep;
        rep << p.name << ": n = " << n << ", k = " << k << ", t = " << p.parity / 2 << ", " << m << "-bit symbols";
        if (depth > 1) rep << ", interleaving depth " << depth;
        rep << ".\nCodeblocks: " << blocks << " (" << blockBits << " bits each).\n";
        if (!encode) {
            rep << "Without errors: " << cleanBlocks << "\nCorrected: " << blocks - cleanBlocks - failed << " ("
                << corrected << " symbols)\nUncorrectable: " << failed << "\n\nSymbol errors per codeword:\n";
            for (const auto& [c, count] : histogram) {
                rep << "  " << (c < 0 ? std::string("uncorrectable") : std::to_string(c)) << ": " << count << '\n';
            }
            if (blocks && failed == blocks) {
                rep << "\nNo codeblock decoded: check the alignment, code and dual basis setting.";
            }
        }
        out.report = rep.str();
    }
};

// ---- BCH / Hamming / Golay ----------------------------------------------------------------------------

std::vector<std::string> blockNames() {
    std::vector<std::string> n;
    for (const auto& p : blockCodePresets()) n.push_back(p.name);
    n.push_back("Custom generator");
    return n;
}

class BlockTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"ecc.block", "BCH / Hamming / Golay Decode / Encode", "Error Control",
                "Binary cyclic block codes in systematic form (message bits, then parity bits): corrects up to t bit "
                "errors per codeword with a syndrome table, or encodes. Extended codes add an overall parity bit "
                "that detects t + 1 errors."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("preset", "Code", blockNames()),
            choice("mode", "Mode", {"Decode (correct errors)", "Encode (add parity)"}),
            choice("layout", "Codewords", {"Continuous", "Each row starts a codeword"}),
            choice("output", "Output", {"Data bits only", "Corrected codewords"}),
            text("gen", "Custom generator polynomial", "0xC75", "Hex (0xC75) or x^11 + x^10 + x^6 + x^5 + x^4 + x^2 + 1"),
            integer("n", "Custom codeword length n", 23, 2, 4095),
            integer("t", "Custom errors to correct (t)", 3, 0, 8),
            boolean("extended", "Custom: overall parity bit (extended code)", false),
        };
    }
    static bool build(const ParamValues& v, BlockCodeParams& p, std::string& error) {
        const auto preset = static_cast<std::size_t>(v.integer("preset"));
        const auto presets = blockCodePresets();
        if (preset < presets.size()) {
            p = presets[preset];
        } else {
            p.name = "Custom";
            p.gen = parseGenerator(v.text("gen"));
            if (p.gen.empty()) {
                error = "Enter the generator polynomial in hex or as x^a + x^b + ... + 1.";
                return false;
            }
            p.n = static_cast<unsigned>(v.integer("n", 23));
            p.t = static_cast<unsigned>(v.integer("t", 1));
            p.extended = v.flag("extended");
        }
        try {
            BlockCode c(p);
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
        return true;
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        BlockCodeParams p;
        std::string e;
        build(v, p, e);
        return e;
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        BlockCodeParams p;
        std::string err;
        if (!build(v, p, err)) {
            out.report = err;
            return;
        }
        const BlockCode code(p);
        const bool encode = v.integer("mode") == 1;
        const bool dataOnly = v.integer("output") == 0;
        const bool perRow = v.integer("layout") == 1;
        const unsigned inBits = encode ? code.dataBits() : code.codeBits();
        const RowGeometry& g = in.frames;
        if (perRow && g.rowBits < inBits) {
            out.report = "Rows are shorter than a codeword.";
            return;
        }
        std::uint64_t words = 0, failed = 0, fixedBits = 0;
        std::map<int, std::uint64_t> histogram;
        std::vector<std::uint8_t> w(inBits);
        std::uint64_t row = firstRow(in);
        BitPos pos = in.begin;
        while (true) {
            if (perRow) {
                if (g.rowStart(row) + inBits > in.end) break;
                pos = g.rowStart(row++);
            } else if (pos + inBits > in.end) {
                break;
            }
            BitReader r(in.source, pos, pos + inBits);
            w.resize(inBits);
            for (auto& b : w) b = r.readBit();
            if (!perRow) pos += inBits;
            ++words;
            if (encode) {
                w = code.encode(w);
            } else {
                const int c = code.decode(w);
                ++histogram[c];
                if (c < 0) ++failed;
                else fixedBits += static_cast<unsigned>(c);
            }
            const unsigned outBits = dataOnly ? code.dataBits() : code.codeBits();
            for (unsigned i = 0; i < outBits; ++i) out.bits.writeBit(w[i] != 0);
            if ((words & 4095) == 0) {
                control.advance(4096 * inBits);
                if (control.cancelled()) return;
            }
        }
        out.rowBits = dataOnly ? code.dataBits() : code.codeBits();
        out.outputName = encode ? "Encoded" : "Decoded";
        std::ostringstream rep;
        rep << p.name << ": " << code.codeBits() << " code bits, " << code.dataBits() << " data bits, corrects " << p.t
            << " bit error" << (p.t == 1 ? "" : "s") << ".\nCodewords: " << words << '\n';
        if (!encode) {
            rep << "Corrected bits: " << fixedBits << "\nUncorrectable: " << failed << "\n\nBit errors per codeword:\n";
            for (const auto& [c, count] : histogram) {
                rep << "  " << (c < 0 ? std::string("uncorrectable") : std::to_string(c)) << ": " << count << '\n';
            }
        }
        out.report = rep.str();
    }
};

} // namespace

void registerEccTools(ToolSink& sink) {
    sink.add(std::make_unique<CrcCheckTool>());
    sink.add(std::make_unique<CrcFindTool>());
    sink.add(std::make_unique<RsTool>());
    sink.add(std::make_unique<BlockTool>());
}
