// SPDX-License-Identifier: GPL-3.0-or-later
// Decoders for bit-level formats: Gray code, 8b/10b, 64b/66b (line codes); CAN frames, ASN.1 BER, AIS and
// Mode S / ADS-B (protocols). Built as a plugin (bitdigger_decoders) and loaded from the plugins folder.
#include "coding/Crc.h"
#include "coding/Lfsr.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>

using namespace bd;

namespace {

// ---- parameters and small helpers ---------------------------------------------------------------------

ParamDef choice(std::string id, std::string label, std::vector<std::string> choices, std::int64_t def = 0, std::string tip = {}) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Choice;
    p.choices = std::move(choices);
    p.defaultValue = def;
    p.tooltip = std::move(tip);
    return p;
}
ParamDef integer(std::string id, std::string label, std::int64_t def, std::int64_t min, std::int64_t max, std::string tip = {}) {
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

/// The input as 0/1 values (at most `maxBits`).
std::vector<std::uint8_t> inputBits(const ToolInput& in, std::uint64_t maxBits = std::uint64_t{1} << 28) {
    const std::uint64_t n = std::min<std::uint64_t>(in.end - in.begin, maxBits);
    std::vector<std::uint8_t> v(n);
    for (std::uint64_t i = 0; i < n; i += 64) {
        const unsigned take = static_cast<unsigned>(std::min<std::uint64_t>(64, n - i));
        const std::uint64_t w = readBits(in.source, in.begin + i, take);
        for (unsigned k = 0; k < take; ++k) v[i + k] = static_cast<std::uint8_t>((w >> (take - 1 - k)) & 1u);
    }
    return v;
}

/// `len` bits from `pos`, most significant first.
std::uint64_t field(const std::vector<std::uint8_t>& b, std::size_t pos, unsigned len) {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < len; ++i) v = (v << 1) | (pos + i < b.size() ? b[pos + i] : 0);
    return v;
}
long long signedField(const std::vector<std::uint8_t>& b, std::size_t pos, unsigned len) {
    const std::uint64_t v = field(b, pos, len);
    return (v >> (len - 1)) & 1 ? static_cast<long long>(v) - (1LL << len) : static_cast<long long>(v);
}

std::string hexBytes(const std::vector<std::uint8_t>& bytes, std::size_t max = 64) {
    std::ostringstream s;
    for (std::size_t i = 0; i < std::min(bytes.size(), max); ++i)
        s << (i ? " " : "") << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << int(bytes[i]);
    if (bytes.size() > max) s << " ...";
    return s.str();
}

std::string fixed(double v, int digits) {
    std::ostringstream s;
    s << std::fixed << std::setprecision(digits) << v;
    return s.str();
}

// ---- Gray code ---------------------------------------------------------------------------------------

class GrayTool : public ITool {
public:
    ToolInfo info() const override {
        return {"line.gray", "Gray Code", "Line Codes",
                "Converts words between reflected binary Gray code and plain binary (e.g. rotary encoders, "
                "constellation labels). Bits after the last whole word are copied."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("mode", "Mode", {"Gray to binary (decode)", "Binary to Gray (encode)"}),
                integer("word", "Word size (bits)", 8, 1, 64)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const unsigned w = static_cast<unsigned>(p.integer("word", 8));
        const bool decode = p.integer("mode") == 0;
        BitPos pos = in.begin;
        control.setTotal(in.end - in.begin);
        while (pos + w <= in.end) {
            std::uint64_t v = readBits(in.source, pos, w);
            if (decode) {
                for (unsigned s = 1; s < w; s <<= 1) v ^= v >> s;
            } else {
                v ^= v >> 1;
            }
            out.bits.writeBits(v, w);
            pos += w;
            control.advance(w);
            if (control.cancelled()) return;
        }
        for (; pos < in.end; ++pos) out.bits.writeBit(readBit(in.source, pos));
        out.outputName = decode ? "Gray decoded" : "Gray encoded";
    }
};

// ---- 8b/10b ------------------------------------------------------------------------------------------

/// The IEEE 802.3 clause 36 / Fibre Channel code. Codes are written abcdei fghj, `a` transmitted first.
struct Code8b10b {
    // 5b/6b, RD- and RD+ (abcdei as a 6-bit number, a = most significant).
    static constexpr const char* k6[32][2] = {
        {"100111", "011000"}, {"011101", "100010"}, {"101101", "010010"}, {"110001", "110001"}, {"110101", "001010"},
        {"101001", "101001"}, {"011001", "011001"}, {"111000", "000111"}, {"111001", "000110"}, {"100101", "100101"},
        {"010101", "010101"}, {"110100", "110100"}, {"001101", "001101"}, {"101100", "101100"}, {"011100", "011100"},
        {"010111", "101000"}, {"011011", "100100"}, {"100011", "100011"}, {"010011", "010011"}, {"110010", "110010"},
        {"001011", "001011"}, {"101010", "101010"}, {"011010", "011010"}, {"111010", "000101"}, {"110011", "001100"},
        {"100110", "100110"}, {"010110", "010110"}, {"110110", "001001"}, {"001110", "001110"}, {"101110", "010001"},
        {"011110", "100001"}, {"101011", "010100"}};
    static constexpr const char* k28[2] = {"001111", "110000"};
    // 3b/4b for data (index 8 = A7) and control characters.
    static constexpr const char* d4[9][2] = {{"1011", "0100"}, {"1001", "1001"}, {"0101", "0101"}, {"1100", "0011"}, {"1101", "0010"},
                                             {"1010", "1010"}, {"0110", "0110"}, {"1110", "0001"}, {"0111", "1000"}};
    static constexpr const char* kk4[8][2] = {{"1011", "0100"}, {"0110", "1001"}, {"1010", "0101"}, {"1100", "0011"},
                                              {"1101", "0010"}, {"0101", "1010"}, {"1001", "0110"}, {"0111", "1000"}};

    static int disparity(const char* s) {
        int d = 0;
        for (; *s; ++s) d += *s == '1' ? 1 : -1;
        return d;
    }
    static bool validK(int x, int y) { return x == 28 || (y == 7 && (x == 23 || x == 27 || x == 29 || x == 30)); }

    /// Encodes a byte (or a K character) with running disparity rd (-1 / +1): 10 '0'/'1' chars; rd updated.
    static std::string encode(std::uint8_t value, bool k, int& rd) {
        const int x = value & 31, y = value >> 5;
        const int side = rd < 0 ? 0 : 1;
        const char* six = k && x == 28 ? k28[side] : k6[x][side];
        if (disparity(six) != 0) rd = -rd;
        const int side4 = rd < 0 ? 0 : 1;
        const char* four;
        if (k) {
            four = kk4[y][side4];
        } else if (y == 7 && ((rd < 0 && (x == 17 || x == 18 || x == 20)) || (rd > 0 && (x == 11 || x == 13 || x == 14)))) {
            four = d4[8][side4];
        } else {
            four = d4[y][side4];
        }
        if (disparity(four) != 0) rd = -rd;
        return std::string(six) + four;
    }

    struct Entry {
        std::uint8_t value;
        bool k;
        bool rdMinus, rdPlus; ///< valid when the running disparity before it is - / +
    };
    /// Every valid code, by its 10 bits (abcdeifghj, a = most significant).
    static const std::map<unsigned, Entry>& table() {
        static const std::map<unsigned, Entry> t = [] {
            std::map<unsigned, Entry> m;
            for (int k = 0; k < 2; ++k)
                for (int v = 0; v < 256; ++v) {
                    if (k && !validK(v & 31, v >> 5)) continue;
                    for (int start : {-1, 1}) {
                        int rd = start;
                        const std::string code = encode(static_cast<std::uint8_t>(v), k != 0, rd);
                        unsigned bits = 0;
                        for (char c : code) bits = (bits << 1) | (c == '1');
                        Entry& e = m.try_emplace(bits, Entry{static_cast<std::uint8_t>(v), k != 0, false, false}).first->second;
                        (start < 0 ? e.rdMinus : e.rdPlus) = true;
                    }
                }
            return m;
        }();
        return t;
    }
};

class EightBTenBTool : public ITool {
public:
    ToolInfo info() const override {
        return {"line.8b10b", "8b/10b Decode / Encode", "Line Codes",
                "The 8b/10b line code (Gigabit Ethernet, Fibre Channel, PCIe 1-2, SATA, USB 3.0, JESD204B, DisplayPort): "
                "decodes 10-bit symbols to bytes, aligned on the K28.5 comma, with control characters, code violations "
                "and running-disparity errors in the report; or encodes bytes. Symbols are abcdei fghj, a first."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("mode", "Mode", {"Decode", "Encode"}),
                choice("align", "Symbol alignment (decode)", {"Find the comma (K28.1 / .5 / .7)", "From the first bit"}),
                boolean("comma", "Encode: start with K28.5", true, "A comma first lets a decoder find the symbol boundaries")};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto bits = inputBits(in);
        std::ostringstream r;
        if (p.integer("mode") == 1) {
            int rd = -1;
            std::uint64_t n = 0;
            auto write = [&](const std::string& code) {
                for (char c : code) out.bits.writeBit(c == '1');
            };
            if (p.flag("comma")) write(Code8b10b::encode(0xBC, true, rd));
            for (std::size_t i = 0; i + 8 <= bits.size(); i += 8, ++n) write(Code8b10b::encode(static_cast<std::uint8_t>(field(bits, i, 8)), false, rd));
            r << "Encoded " << n << " bytes as 8b/10b symbols" << (p.flag("comma") ? ", after a K28.5 comma" : "") << ".";
            out.report = r.str();
            out.outputName = "8b10b encoded";
            return;
        }
        std::size_t start = 0;
        if (p.integer("align") == 0) {
            // The comma 0011111 / 1100000 occupies bits a..f of K28.1, K28.5 and K28.7.
            bool found = false;
            for (std::size_t i = 0; i + 7 <= bits.size() && i < 200000; ++i) {
                const std::uint64_t v = field(bits, i, 7);
                if (v == 0b0011111 || v == 0b1100000) {
                    start = i % 10;
                    found = true;
                    r << "Comma found at bit " << (in.begin + i + in.indexBase) << ": symbols start " << start << " bits after the input start.\n";
                    break;
                }
            }
            if (!found) r << "No comma found: decoding from the first bit.\n";
        }
        const auto& table = Code8b10b::table();
        int rd = 0; // unknown until the first unbalanced symbol
        std::uint64_t symbols = 0, invalid = 0, disparityErrors = 0;
        std::map<std::string, std::uint64_t> controls;
        std::vector<std::string> firstErrors;
        control.setTotal(bits.size());
        for (std::size_t i = start; i + 10 <= bits.size(); i += 10, ++symbols) {
            const unsigned code = static_cast<unsigned>(field(bits, i, 10));
            const auto it = table.find(code);
            int ones = 0;
            for (int b = 0; b < 10; ++b) ones += (code >> b) & 1;
            if (it == table.end()) {
                ++invalid;
                if (firstErrors.size() < 5) firstErrors.push_back("invalid symbol at bit " + std::to_string(in.begin + i + in.indexBase));
                out.bits.writeBits(0, 8);
                if (ones != 5) rd = ones > 5 ? 1 : -1;
                continue;
            }
            const auto& e = it->second;
            if ((rd < 0 && !e.rdMinus) || (rd > 0 && !e.rdPlus)) {
                ++disparityErrors;
                if (firstErrors.size() < 5) firstErrors.push_back("disparity error at bit " + std::to_string(in.begin + i + in.indexBase));
            }
            if (ones != 5) rd = ones > 5 ? 1 : -1; // a balanced symbol keeps the running disparity
            out.bits.writeBits(e.value, 8);
            if (e.k) ++controls["K" + std::to_string(e.value & 31) + "." + std::to_string(e.value >> 5)];
            if (symbols % 65536 == 0) {
                control.advance(10 * 65536);
                if (control.cancelled()) return;
            }
        }
        r << "Decoded " << symbols << " symbols: " << (symbols - invalid) << " valid, " << invalid << " invalid, " << disparityErrors
          << " running-disparity errors.\n";
        if (!controls.empty()) {
            r << "Control characters:";
            for (const auto& [name, count] : controls) r << ' ' << name << " x" << count;
            r << " (K28.5 = comma / idle; control characters are output as their byte values)\n";
        }
        for (const auto& e : firstErrors) r << "  " << e << '\n';
        if (symbols && invalid * 10 > symbols) r << "Many invalid symbols: this is probably not 8b/10b, or the bit order / alignment is wrong.\n";
        out.report = r.str();
        out.outputName = "8b10b decoded";
    }
};

// ---- 64b/66b -----------------------------------------------------------------------------------------

const char* blockTypeName(unsigned t) {
    switch (t) {
    case 0x1E: return "C (idle / control)";
    case 0x2D: return "C+O";
    case 0x33: return "C+S";
    case 0x66: return "O+S";
    case 0x55: return "O+O";
    case 0x78: return "S (start)";
    case 0x4B: return "O (ordered set)";
    case 0x87: return "T0 (terminate)";
    case 0x99: return "T1";
    case 0xAA: return "T2";
    case 0xB4: return "T3";
    case 0xCC: return "T4";
    case 0xD2: return "T5";
    case 0xE1: return "T6";
    case 0xFF: return "T7";
    default: return "unknown";
    }
}

class SixtyFourBTool : public ITool {
public:
    ToolInfo info() const override {
        return {"line.64b66b", "64b/66b Decode", "Line Codes",
                "The 64b/66b line code (10/25/40/100G Ethernet, Fibre Channel 10G+, InfiniBand FDR): finds the block "
                "alignment from the 2-bit sync headers (01 = data, 10 = control), removes the self-synchronizing "
                "x^58 + x^39 + 1 scrambling and outputs the 64-bit payloads, one block per row. Payload bits stay in "
                "transmission order (each byte least significant bit first)."};
    }
    std::vector<ParamDef> params() const override {
        return {boolean("descramble", "Descramble (x^58 + x^39 + 1)", true),
                boolean("headers", "Keep the 2-bit sync headers", false, "Output 66-bit rows instead of 64-bit ones")};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto bits = inputBits(in);
        std::ostringstream r;
        if (bits.size() < 66 * 8) {
            out.report = "Too few bits for 64b/66b blocks.";
            return;
        }
        // Alignment: the offset where most headers are 01 or 10.
        std::size_t best = 0;
        double bestShare = 0;
        for (std::size_t off = 0; off < 66; ++off) {
            std::size_t good = 0, total = 0;
            for (std::size_t i = off; i + 66 <= bits.size() && total < 2000; i += 66, ++total) good += bits[i] != bits[i + 1];
            const double share = total ? double(good) / double(total) : 0;
            if (share > bestShare) {
                bestShare = share;
                best = off;
            }
        }
        r << "Block alignment: offset " << best << " (" << fixed(bestShare * 100, 1) << " % valid sync headers";
        r << (bestShare < 0.9 ? "; that is low: this may not be 64b/66b" : "") << ").\n";
        const bool descramble = p.flag("descramble"), headers = p.flag("headers");
        std::optional<coding::Scrambler> scrambler;
        if (descramble)
            scrambler.emplace(*coding::parsePolynomial("x^58 + x^39 + 1"), coding::Scrambler::Type::Multiplicative, true,
                              std::vector<std::uint8_t>(58, 0));
        std::uint64_t data = 0, ctrl = 0, invalid = 0;
        std::map<unsigned, std::uint64_t> types;
        control.setTotal(bits.size());
        for (std::size_t i = best; i + 66 <= bits.size(); i += 66) {
            const unsigned header = static_cast<unsigned>(field(bits, i, 2));
            if (header == 1) ++data;
            else if (header == 2) ++ctrl;
            else ++invalid;
            if (headers) out.bits.writeBits(header, 2);
            unsigned type = 0;
            for (unsigned k = 0; k < 64; ++k) {
                bool b = bits[i + 2 + k] != 0;
                if (scrambler) b = scrambler->process(b);
                if (k < 8) type |= unsigned(b) << k; // the block type byte, least significant bit first
                out.bits.writeBit(b);
            }
            if (header == 2) ++types[type];
            if (control.cancelled()) return;
        }
        out.rowBits = headers ? 66 : 64;
        r << data << " data blocks, " << ctrl << " control blocks, " << invalid << " invalid headers.\n";
        if (descramble) r << "The first block is not descrambled correctly (the scrambler needs 58 bits to synchronize).\n";
        if (!types.empty()) {
            std::vector<std::pair<unsigned, std::uint64_t>> sorted(types.begin(), types.end());
            std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });
            r << "Control block types:";
            for (std::size_t k = 0; k < std::min<std::size_t>(8, sorted.size()); ++k) {
                char hex[8];
                std::snprintf(hex, sizeof hex, "0x%02X", sorted[k].first);
                r << ' ' << hex << ' ' << blockTypeName(sorted[k].first) << " x" << sorted[k].second << ';';
            }
            r << '\n';
        }
        out.report = r.str();
        out.outputName = "64b66b payload";
    }
};

// ---- CAN ---------------------------------------------------------------------------------------------

const coding::CrcParams& can15() {
    static const coding::CrcParams p{"CAN-15", 15, 0x4599, 0, false, false, 0, 0};
    return p;
}

class CanTool : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.can", "CAN Frames", "Protocols",
                "Decodes classic CAN 2.0A / 2.0B frames from the bus bits, one sample per bit (0 = dominant): frame "
                "start after idle, bit destuffing, identifier, DLC, data and the CRC-15 check. Outputs one frame per "
                "row: 32-bit identifier (bit 31 = extended, bit 30 = remote), 8-bit DLC, then the data bytes."};
    }
    std::vector<ParamDef> params() const override {
        return {boolean("inverted", "The bits are inverted (1 = dominant)", false),
                integer("list", "Frames to list in the report", 40, 0, 10000)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        auto bits = inputBits(in);
        if (p.flag("inverted"))
            for (auto& b : bits) b ^= 1;
        std::ostringstream r;
        std::uint64_t frames = 0, crcErrors = 0, stuffErrors = 0;
        const std::uint64_t list = static_cast<std::uint64_t>(p.integer("list", 40));
        std::size_t ones = 11; // the bus counts as idle at the start
        std::size_t i = 0;
        control.setTotal(bits.size());
        while (i < bits.size()) {
            if (bits[i]) {
                ++ones;
                ++i;
                continue;
            }
            if (ones < 7) { // a 0 that is not a frame start (not enough idle bits before it)
                ones = 0;
                ++i;
                continue;
            }
            // Frame start: destuff until the CRC delimiter.
            const std::size_t sof = i;
            std::vector<std::uint8_t> f; // destuffed bits from SOF
            int run = 0;
            int last = -1;
            bool stuffError = false;
            std::size_t pos = i;
            auto next = [&]() -> int {
                while (pos < bits.size()) {
                    const int b = bits[pos++];
                    if (run == 5) { // a stuff bit: must differ
                        if (b == last) {
                            stuffError = true;
                            return -1;
                        }
                        run = 1;
                        last = b;
                        continue;
                    }
                    run = b == last ? run + 1 : 1;
                    last = b;
                    return b;
                }
                return -1;
            };
            auto take = [&](unsigned n) {
                for (unsigned k = 0; k < n; ++k) {
                    const int b = next();
                    if (b < 0) return false;
                    f.push_back(static_cast<std::uint8_t>(b));
                }
                return true;
            };
            bool ok = take(1 + 11 + 1 + 1); // SOF, ID, RTR/SRR, IDE
            bool extended = false, remote = false;
            std::uint32_t id = 0;
            if (ok) {
                id = static_cast<std::uint32_t>(field(f, 1, 11));
                extended = f[13] != 0;
                if (extended) {
                    ok = take(18 + 1 + 2); // ID extension, RTR, r1, r0
                    if (ok) {
                        id = (id << 18) | static_cast<std::uint32_t>(field(f, 14, 18));
                        remote = f[32] != 0;
                    }
                } else {
                    remote = f[12] != 0;
                    ok = take(1); // r0
                }
            }
            std::uint64_t dlc = 0;
            std::vector<std::uint8_t> data;
            if (ok && (ok = take(4))) {
                dlc = field(f, f.size() - 4, 4);
                const unsigned bytes = remote ? 0 : static_cast<unsigned>(std::min<std::uint64_t>(dlc, 8));
                const std::size_t dataStart = f.size();
                if ((ok = take(8 * bytes)))
                    for (unsigned b = 0; b < bytes; ++b) data.push_back(static_cast<std::uint8_t>(field(f, dataStart + 8 * b, 8)));
            }
            bool crcOk = false;
            if (ok) {
                const std::size_t crcStart = f.size();
                if ((ok = take(15))) crcOk = coding::crcBits(can15(), f.data(), crcStart) == field(f, crcStart, 15);
            }
            if (!ok) {
                if (stuffError) ++stuffErrors;
                ones = 0;
                i = sof + 1;
                continue;
            }
            ++frames;
            if (!crcOk) ++crcErrors;
            const std::uint32_t word = id | (extended ? 0x80000000u : 0) | (remote ? 0x40000000u : 0);
            out.bits.writeBits(word, 32);
            out.bits.writeBits(dlc, 8);
            for (std::uint8_t b : data) out.bits.writeBits(b, 8);
            const std::uint64_t used = 40 + 8 * data.size();
            out.rowLengths.push_back(used);
            for (std::uint64_t k = used; k < 32 + 8 + 64; ++k) out.bits.writeBit(false);
            if (frames <= list) {
                char idText[16];
                std::snprintf(idText, sizeof idText, extended ? "%08X" : "%03X", id);
                r << "bit " << (in.begin + sof + in.indexBase) << ": ID 0x" << idText << (extended ? " (29-bit)" : "") << (remote ? " remote" : "")
                  << ", DLC " << dlc << (data.empty() ? "" : ", data " + hexBytes(data)) << (crcOk ? ", CRC ok" : ", CRC ERROR") << '\n';
            }
            ones = 0;
            i = pos + 1 + 1 + 1; // CRC delimiter, ACK slot, ACK delimiter
            if (control.cancelled()) return;
        }
        out.rowBits = 32 + 8 + 64;
        std::ostringstream head;
        head << frames << " CAN frames, " << crcErrors << " with a CRC error, " << stuffErrors << " stuffing errors.\n";
        out.report = head.str() + r.str();
        out.outputName = "CAN frames";
    }
};

// ---- ASN.1 BER ---------------------------------------------------------------------------------------

class BerTool : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.ber", "ASN.1 BER / DER Decode", "Protocols",
                "Shows ASN.1 data encoded with the Basic or Distinguished Encoding Rules (certificates, SNMP, LDAP, "
                "Kerberos, telecom signalling such as MAP / TCAP / S1AP NAS containers) as a tree of tags, lengths and "
                "values. Starts at the first byte of the input."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("lines", "Lines at most", 400, 10, 100000), integer("depth", "Depth at most", 30, 1, 200)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl&) const override {
        std::vector<std::uint8_t> bytes;
        for (BitPos pos = in.begin; pos + 8 <= in.end && bytes.size() < (64u << 20); pos += 8)
            bytes.push_back(static_cast<std::uint8_t>(readBits(in.source, pos, 8)));
        m_lines = 0;
        m_maxLines = static_cast<std::size_t>(p.integer("lines", 400));
        m_maxDepth = static_cast<int>(p.integer("depth", 30));
        m_base = in.begin / 8;
        m_out.str({});
        std::size_t pos = 0, items = 0;
        while (pos < bytes.size() && m_lines < m_maxLines) {
            const std::size_t used = parse(bytes, pos, bytes.size(), 0);
            if (used == 0) {
                if (items == 0) m_out << "No BER element at the start (byte " << (m_base + pos + in.indexBase) << ").\n";
                else m_out << "Byte " << (m_base + pos + in.indexBase) << ": no further BER element (" << (bytes.size() - pos) << " bytes left).\n";
                break;
            }
            pos += used;
            ++items;
            if (pos < bytes.size() && std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(pos), bytes.end(), [](std::uint8_t b) { return b == 0; })) break;
        }
        if (m_lines >= m_maxLines) m_out << "... (stopped at " << m_maxLines << " lines)\n";
        out.report = std::to_string(items) + " top-level BER element(s):\n" + m_out.str();
    }

private:
    /// Parses one element at `pos` (before `end`); returns its size, or 0 when it is not valid BER.
    std::size_t parse(const std::vector<std::uint8_t>& b, std::size_t pos, std::size_t end, int depth) const {
        const std::size_t start = pos;
        if (pos >= end) return 0;
        const std::uint8_t first = b[pos++];
        const int cls = first >> 6;
        const bool constructed = first & 0x20;
        std::uint64_t tag = first & 0x1F;
        if (tag == 0x1F) {
            tag = 0;
            for (int k = 0;; ++k) {
                if (pos >= end || k > 8) return 0;
                tag = (tag << 7) | (b[pos] & 0x7F);
                if (!(b[pos++] & 0x80)) break;
            }
        }
        if (pos >= end) return 0;
        std::uint64_t len = b[pos++];
        bool indefinite = false;
        if (len == 0x80) {
            if (!constructed) return 0;
            indefinite = true;
            len = 0;
        } else if (len & 0x80) {
            const unsigned n = len & 0x7F;
            if (n > 8 || pos + n > end) return 0;
            len = 0;
            for (unsigned k = 0; k < n; ++k) len = (len << 8) | b[pos++];
        }
        if (!indefinite && pos + len > end) return 0;
        static const char* classes[] = {"UNIVERSAL", "APPLICATION", "", "PRIVATE"};
        std::ostringstream line;
        line << std::string(static_cast<std::size_t>(depth) * 2, ' ') << "byte " << (m_base + start) << ": ";
        if (cls == 2) line << '[' << tag << ']';
        else if (cls == 0) line << universalName(tag);
        else line << '[' << classes[cls] << ' ' << tag << ']';
        if (indefinite) line << " (indefinite length)";
        else line << ", " << len << " bytes";
        if (!constructed) line << valueText(b, pos, static_cast<std::size_t>(len), cls == 0 ? tag : 9999);
        emit(line.str());
        if (constructed) {
            std::size_t p = pos;
            const std::size_t stop = indefinite ? end : pos + len;
            while (p < stop) {
                if (indefinite && p + 1 < end && b[p] == 0 && b[p + 1] == 0) {
                    p += 2;
                    return p - start;
                }
                if (depth + 1 >= m_maxDepth) {
                    emit(std::string(static_cast<std::size_t>(depth + 1) * 2, ' ') + "...");
                    break;
                }
                const std::size_t used = parse(b, p, stop, depth + 1);
                if (used == 0) {
                    emit(std::string(static_cast<std::size_t>(depth + 1) * 2, ' ') + "(the contents are not BER: " +
                         std::to_string(stop - p) + " bytes)");
                    break;
                }
                p += used;
            }
            if (indefinite) return 0; // no end-of-contents marker
            return pos + len - start;
        }
        return pos + len - start;
    }

    static std::string universalName(std::uint64_t tag) {
        static const std::map<std::uint64_t, const char*> names{
            {1, "BOOLEAN"}, {2, "INTEGER"}, {3, "BIT STRING"}, {4, "OCTET STRING"}, {5, "NULL"}, {6, "OBJECT IDENTIFIER"},
            {10, "ENUMERATED"}, {12, "UTF8String"}, {16, "SEQUENCE"}, {17, "SET"}, {19, "PrintableString"}, {20, "T61String"},
            {22, "IA5String"}, {23, "UTCTime"}, {24, "GeneralizedTime"}, {26, "VisibleString"}, {30, "BMPString"}};
        const auto it = names.find(tag);
        return it != names.end() ? it->second : "[UNIVERSAL " + std::to_string(tag) + "]";
    }

    static std::string valueText(const std::vector<std::uint8_t>& b, std::size_t pos, std::size_t len, std::uint64_t tag) {
        std::ostringstream s;
        if ((tag == 2 || tag == 10) && len >= 1 && len <= 8) {
            long long v = static_cast<std::int8_t>(b[pos]);
            for (std::size_t k = 1; k < len; ++k) v = v * 256 + b[pos + k];
            s << " = " << v;
        } else if (tag == 1 && len == 1) {
            s << " = " << (b[pos] ? "TRUE" : "FALSE");
        } else if (tag == 6 && len >= 1) {
            s << " = " << b[pos] / 40 << '.' << b[pos] % 40;
            std::uint64_t v = 0;
            for (std::size_t k = 1; k < len; ++k) {
                v = (v << 7) | (b[pos + k] & 0x7F);
                if (!(b[pos + k] & 0x80)) {
                    s << '.' << v;
                    v = 0;
                }
            }
        } else if (tag == 12 || tag == 19 || tag == 20 || tag == 22 || tag == 23 || tag == 24 || tag == 26) {
            s << " = \"" << std::string(b.begin() + static_cast<std::ptrdiff_t>(pos), b.begin() + static_cast<std::ptrdiff_t>(pos + std::min<std::size_t>(len, 120)))
              << (len > 120 ? "..." : "") << '"';
        } else if (len > 0) {
            std::vector<std::uint8_t> v(b.begin() + static_cast<std::ptrdiff_t>(pos), b.begin() + static_cast<std::ptrdiff_t>(pos + len));
            s << " = " << hexBytes(v, 24);
            const bool printable = std::all_of(v.begin(), v.end(), [](std::uint8_t c) { return c >= 32 && c < 127; });
            if (printable && len >= 3) s << " \"" << std::string(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(len, 60))) << '"';
        }
        return s.str();
    }

    void emit(const std::string& line) const {
        if (m_lines++ < m_maxLines) m_out << line << '\n';
    }

    mutable std::ostringstream m_out;
    mutable std::size_t m_lines = 0;
    mutable std::size_t m_maxLines = 400;
    mutable int m_maxDepth = 30;
    mutable std::uint64_t m_base = 0;
};

// ---- AIS ---------------------------------------------------------------------------------------------

std::string sixBitText(const std::vector<std::uint8_t>& b, std::size_t pos, unsigned chars) {
    static const char table[] = "@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_ !\"#$%&'()*+,-./0123456789:;<=>?";
    std::string s;
    for (unsigned i = 0; i < chars; ++i) s += table[field(b, pos + 6 * i, 6)];
    while (!s.empty() && (s.back() == '@' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string aisMessage(const std::vector<std::uint8_t>& m) {
    std::ostringstream s;
    if (m.size() < 38) return "too short";
    const unsigned type = static_cast<unsigned>(field(m, 0, 6));
    s << "type " << type << ", MMSI " << field(m, 8, 30);
    auto position = [&](std::size_t lonPos, std::size_t latPos) {
        const double lon = double(signedField(m, lonPos, 28)) / 600000.0, lat = double(signedField(m, latPos, 27)) / 600000.0;
        if (std::fabs(lon) > 180 || std::fabs(lat) > 90) s << ", position not available";
        else s << ", lat " << fixed(lat, 5) << ", lon " << fixed(lon, 5);
    };
    if ((type >= 1 && type <= 3) && m.size() >= 168) {
        static const char* status[] = {"under way using engine", "at anchor", "not under command", "restricted manoeuvrability",
                                       "constrained by draught", "moored", "aground", "engaged in fishing", "under way sailing"};
        const unsigned st = static_cast<unsigned>(field(m, 38, 4));
        s << " (position report): " << (st < 9 ? status[st] : "status " + std::to_string(st));
        const unsigned sog = static_cast<unsigned>(field(m, 50, 10));
        if (sog != 1023) s << ", " << fixed(sog / 10.0, 1) << " kn";
        position(61, 89);
        const unsigned cog = static_cast<unsigned>(field(m, 116, 12)), heading = static_cast<unsigned>(field(m, 128, 9));
        if (cog != 3600) s << ", course " << fixed(cog / 10.0, 1);
        if (heading != 511) s << ", heading " << heading;
    } else if (type == 4 && m.size() >= 168) {
        s << " (base station): " << field(m, 38, 14) << '-' << std::setw(2) << std::setfill('0') << field(m, 52, 4) << '-' << std::setw(2)
          << field(m, 56, 5) << ' ' << std::setw(2) << field(m, 61, 5) << ':' << std::setw(2) << field(m, 66, 6) << ':' << std::setw(2)
          << field(m, 72, 6) << " UTC" << std::setfill(' ');
        position(79, 107);
    } else if (type == 5 && m.size() >= 420) {
        s << " (static and voyage): IMO " << field(m, 40, 30) << ", call sign \"" << sixBitText(m, 70, 7) << "\", name \""
          << sixBitText(m, 112, 20) << "\", ship type " << field(m, 232, 8) << ", destination \"" << sixBitText(m, 302, 20) << '"';
    } else if (type == 18 && m.size() >= 168) {
        s << " (class B position)";
        const unsigned sog = static_cast<unsigned>(field(m, 46, 10));
        if (sog != 1023) s << ": " << fixed(sog / 10.0, 1) << " kn";
        position(57, 85);
    } else if (type == 24 && m.size() >= 160) {
        const unsigned part = static_cast<unsigned>(field(m, 38, 2));
        if (part == 0) s << " (static, part A): name \"" << sixBitText(m, 40, 20) << '"';
        else s << " (static, part B): ship type " << field(m, 40, 8) << ", call sign \"" << sixBitText(m, 90, 7) << '"';
    }
    return s.str();
}

class AisTool : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.ais", "AIS Decode", "Protocols",
                "Decodes AIS ship messages (position reports 1-3 and 18, base station 4, static and voyage data 5 and "
                "24): from NMEA !AIVDM / !AIVDO sentences in the data (multi-part sentences joined), or from the bits "
                "of each row when the rows are AIS payloads (e.g. after HDLC / NRZ-I decoding). Outputs the message bits "
                "one per row."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("source", "Input", {"NMEA sentences (!AIVDM text)", "Message bits, one per row (packets)"}),
                boolean("reverse", "Rows: reverse the bits of each byte", false,
                        "Over the air AIS sends each byte least significant bit first; HDLC output usually needs this"),
                integer("list", "Messages to list in the report", 50, 0, 100000)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl&) const override {
        std::vector<std::vector<std::uint8_t>> messages;
        std::vector<BitPos> where;
        std::uint64_t badChecksums = 0;
        if (p.integer("source") == 0) {
            std::string text;
            for (BitPos pos = in.begin; pos + 8 <= in.end && text.size() < (64u << 20); pos += 8) text += static_cast<char>(readBits(in.source, pos, 8));
            std::map<std::string, std::string> partial; // sequence id -> payload so far
            std::size_t at = 0;
            while ((at = text.find('!', at)) != std::string::npos) {
                const std::size_t endLine = text.find_first_of("\r\n", at);
                const std::string line = text.substr(at, endLine == std::string::npos ? std::string::npos : endLine - at);
                const std::size_t start = at;
                at = endLine == std::string::npos ? text.size() : endLine;
                if (line.size() < 15 || (line.compare(1, 5, "AIVDM") != 0 && line.compare(1, 5, "AIVDO") != 0)) continue;
                const std::size_t star = line.find('*');
                if (star != std::string::npos && star + 3 <= line.size()) {
                    unsigned sum = 0;
                    for (std::size_t k = 1; k < star; ++k) sum ^= static_cast<unsigned char>(line[k]);
                    if (std::strtoul(line.substr(star + 1, 2).c_str(), nullptr, 16) != sum) {
                        ++badChecksums;
                        continue;
                    }
                }
                std::vector<std::string> f;
                std::string cur;
                for (char c : line.substr(0, star)) {
                    if (c == ',') {
                        f.push_back(cur);
                        cur.clear();
                    } else {
                        cur += c;
                    }
                }
                f.push_back(cur);
                if (f.size() < 7) continue;
                const int count = std::atoi(f[1].c_str()), number = std::atoi(f[2].c_str());
                const std::string key = f[3] + "/" + f[4];
                std::string payload = (number > 1 ? partial[key] : std::string()) + f[5];
                if (number < count) {
                    partial[key] = payload;
                    continue;
                }
                partial.erase(key);
                const int fill = std::atoi(f[6].c_str());
                std::vector<std::uint8_t> bits;
                for (char c : payload) {
                    int v = c - 48;
                    if (v > 40) v -= 8;
                    for (int k = 5; k >= 0; --k) bits.push_back(static_cast<std::uint8_t>((v >> k) & 1));
                }
                if (fill > 0 && static_cast<std::size_t>(fill) <= bits.size()) bits.resize(bits.size() - static_cast<std::size_t>(fill));
                messages.push_back(std::move(bits));
                where.push_back(in.begin + 8 * start);
            }
        } else {
            const RowGeometry& g = in.frames;
            for (std::uint64_t row = g.rowOf(in.begin); row < g.rowCount() && g.rowStart(row) < in.end; ++row) {
                std::uint64_t n = g.bitsInRow(row);
                if (in.rowLengths && row < in.rowLengths->size()) n = std::min(n, (*in.rowLengths)[row]);
                std::vector<std::uint8_t> bits;
                for (std::uint64_t k = 0; k < n; ++k) bits.push_back(readBit(in.source, g.rowStart(row) + k) ? 1 : 0);
                if (p.flag("reverse"))
                    for (std::size_t k = 0; k + 8 <= bits.size(); k += 8) std::reverse(bits.begin() + static_cast<std::ptrdiff_t>(k), bits.begin() + static_cast<std::ptrdiff_t>(k + 8));
                messages.push_back(std::move(bits));
                where.push_back(g.rowStart(row));
            }
        }
        std::ostringstream r;
        r << messages.size() << " AIS messages";
        if (badChecksums) r << " (" << badChecksums << " sentences with a wrong checksum skipped)";
        r << ".\n";
        std::map<unsigned, std::uint64_t> types;
        std::size_t width = 0;
        for (const auto& m : messages) width = std::max(width, m.size());
        const auto list = static_cast<std::size_t>(p.integer("list", 50));
        for (std::size_t i = 0; i < messages.size(); ++i) {
            const auto& m = messages[i];
            ++types[static_cast<unsigned>(field(m, 0, 6))];
            if (i < list) r << "bit " << (where[i] + in.indexBase) << ": " << aisMessage(m) << '\n';
            for (std::uint8_t b : m) out.bits.writeBit(b != 0);
            for (std::size_t k = m.size(); k < width; ++k) out.bits.writeBit(false);
            out.rowLengths.push_back(m.size());
        }
        if (messages.size() > list) r << "... " << (messages.size() - list) << " more\n";
        if (!types.empty()) {
            r << "Message types:";
            for (const auto& [t, c] : types) r << ' ' << t << " x" << c;
            r << '\n';
        }
        out.rowBits = width;
        out.report = r.str();
        out.outputName = "AIS messages";
    }
};

// ---- Mode S / ADS-B ----------------------------------------------------------------------------------

const coding::CrcParams& modeSCrc() {
    static const coding::CrcParams p{"Mode S", 24, 0xFFF409, 0, false, false, 0, 0};
    return p;
}

int cprNL(double lat) {
    if (lat == 0) return 59;
    if (std::fabs(lat) == 87) return 2;
    if (std::fabs(lat) > 87) return 1;
    const double pi = 3.14159265358979323846;
    const double a = 1 - std::cos(pi / (2 * 15)), c = std::cos(pi / 180 * std::fabs(lat));
    return static_cast<int>(std::floor(2 * pi / std::acos(1 - a / (c * c))));
}

double mod(double a, double b) {
    return a - b * std::floor(a / b);
}

class ModeSTool : public ITool {
public:
    ToolInfo info() const override {
        return {"protocols.modes", "Mode S / ADS-B Decode", "Protocols",
                "Finds Mode S extended squitters (DF17 / DF18, 112 bits) and all-call replies (DF11, 56 bits) at any "
                "bit position by their CRC-24 parity, and decodes ADS-B: aircraft address, call sign, altitude, "
                "position (CPR, from an even and an odd frame) and velocity. Input: the demodulated bits (one bit per "
                "1 us pulse pair). Outputs each message in a row."};
    }
    std::vector<ParamDef> params() const override {
        return {boolean("short", "Also find DF11 all-call replies (56 bits)", true),
                integer("list", "Messages to list in the report", 60, 0, 100000)};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const auto bits = inputBits(in);
        struct Cpr {
            double lat = 0, lon = 0;
            bool valid = false;
        };
        std::map<std::uint32_t, Cpr> even, odd;
        std::ostringstream r;
        std::uint64_t found = 0;
        const auto list = static_cast<std::uint64_t>(p.integer("list", 60));
        std::map<std::uint32_t, std::uint64_t> aircraft;
        control.setTotal(bits.size());
        for (std::size_t i = 0; i + 56 <= bits.size(); ++i) {
            const unsigned df = static_cast<unsigned>(field(bits, i, 5));
            std::size_t len = 0;
            if ((df == 17 || df == 18) && i + 112 <= bits.size() && coding::crcBits(modeSCrc(), bits.data() + i, 112) == 0) len = 112;
            else if (df == 11 && p.flag("short") && coding::crcBits(modeSCrc(), bits.data() + i, 56) == 0) len = 56;
            if (!len) continue;
            const std::vector<std::uint8_t> m(bits.begin() + static_cast<std::ptrdiff_t>(i), bits.begin() + static_cast<std::ptrdiff_t>(i + len));
            const std::uint32_t icao = static_cast<std::uint32_t>(field(m, 8, 24));
            ++aircraft[icao];
            std::ostringstream line;
            char hex[8];
            std::snprintf(hex, sizeof hex, "%06X", icao);
            line << "bit " << (in.begin + i + in.indexBase) << ": DF" << df << ", aircraft " << hex;
            if (len == 112) line << describe(m, icao, even, odd);
            if (++found <= list) r << line.str() << '\n';
            for (std::uint8_t b : m) out.bits.writeBit(b != 0);
            for (std::size_t k = len; k < 112; ++k) out.bits.writeBit(false);
            out.rowLengths.push_back(len);
            i += len - 1;
            if (control.cancelled()) return;
        }
        out.rowBits = 112;
        std::ostringstream head;
        head << found << " Mode S messages from " << aircraft.size() << " aircraft.\n";
        if (found > list) r << "... " << (found - list) << " more\n";
        out.report = head.str() + r.str();
        out.outputName = "Mode S messages";
    }

private:
    template <typename Map>
    static std::string describe(const std::vector<std::uint8_t>& m, std::uint32_t icao, Map& even, Map& odd) {
        std::ostringstream s;
        const unsigned tc = static_cast<unsigned>(field(m, 32, 5));
        s << ", TC " << tc;
        if (tc >= 1 && tc <= 4) {
            static const char table[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";
            std::string cs;
            for (int k = 0; k < 8; ++k) cs += table[field(m, 40 + 6 * static_cast<std::size_t>(k), 6)];
            while (!cs.empty() && (cs.back() == ' ' || cs.back() == '#')) cs.pop_back();
            s << ": call sign " << cs;
        } else if ((tc >= 9 && tc <= 18) || (tc >= 20 && tc <= 22)) {
            const unsigned alt = static_cast<unsigned>(field(m, 40, 12));
            if (tc <= 18 && (alt & 0x10)) {
                const unsigned n = ((alt & 0xFE0) >> 1) | (alt & 0xF);
                s << ": altitude " << (int(n) * 25 - 1000) << " ft";
            } else if (tc >= 20) {
                s << ": GNSS height " << alt << " m";
            } else {
                s << ": altitude (100 ft Gillham code)";
            }
            const bool isOdd = field(m, 53, 1) != 0;
            const double lat = double(field(m, 54, 17)) / 131072.0, lon = double(field(m, 71, 17)) / 131072.0;
            auto& mine = isOdd ? odd[icao] : even[icao];
            mine.lat = lat;
            mine.lon = lon;
            mine.valid = true;
            const auto& e = even[icao];
            const auto& o = odd[icao];
            s << (isOdd ? ", odd CPR frame" : ", even CPR frame");
            if (e.valid && o.valid) {
                const double j = std::floor(59 * e.lat - 60 * o.lat + 0.5);
                double latE = 360.0 / 60 * (mod(j, 60) + e.lat), latO = 360.0 / 59 * (mod(j, 59) + o.lat);
                if (latE >= 270) latE -= 360;
                if (latO >= 270) latO -= 360;
                if (cprNL(latE) == cprNL(latO)) {
                    double latitude, longitude;
                    if (!isOdd) {
                        const int ni = std::max(cprNL(latE), 1);
                        const double mm = std::floor(e.lon * (cprNL(latE) - 1) - o.lon * cprNL(latE) + 0.5);
                        latitude = latE;
                        longitude = 360.0 / ni * (mod(mm, ni) + e.lon);
                    } else {
                        const int ni = std::max(cprNL(latO) - 1, 1);
                        const double mm = std::floor(e.lon * (cprNL(latO) - 1) - o.lon * cprNL(latO) + 0.5);
                        latitude = latO;
                        longitude = 360.0 / ni * (mod(mm, ni) + o.lon);
                    }
                    if (longitude >= 180) longitude -= 360;
                    s << ", position lat " << fixed(latitude, 5) << ", lon " << fixed(longitude, 5);
                }
            }
        } else if (tc == 19) {
            const unsigned sub = static_cast<unsigned>(field(m, 37, 3));
            if (sub == 1 || sub == 2) {
                const int dew = static_cast<int>(field(m, 45, 1)), dns = static_cast<int>(field(m, 56, 1));
                const int vew = static_cast<int>(field(m, 46, 10)) - 1, vns = static_cast<int>(field(m, 57, 10)) - 1;
                const double vx = dew ? -vew : vew, vy = dns ? -vns : vns;
                const double speed = std::sqrt(vx * vx + vy * vy) * (sub == 2 ? 4 : 1);
                double heading = std::atan2(vx, vy) * 180 / 3.14159265358979323846;
                if (heading < 0) heading += 360;
                s << ": ground speed " << fixed(speed, 1) << " kt, track " << fixed(heading, 1);
            } else {
                s << ": airspeed (subtype " << sub << ")";
            }
            const int vr = static_cast<int>(field(m, 69, 9));
            if (vr) s << ", vertical rate " << (field(m, 68, 1) ? -1 : 1) * (vr - 1) * 64 << " ft/min";
        }
        return s.str();
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<GrayTool>());
    sink.add(std::make_unique<EightBTenBTool>());
    sink.add(std::make_unique<SixtyFourBTool>());
    sink.add(std::make_unique<CanTool>());
    sink.add(std::make_unique<BerTool>());
    sink.add(std::make_unique<AisTool>());
    sink.add(std::make_unique<ModeSTool>());
}
