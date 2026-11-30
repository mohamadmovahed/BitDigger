// SPDX-License-Identifier: GPL-3.0-or-later
// Framing tools: sync word search and alignment, frame period finder (autocorrelation), HDLC bit-stuffing decoder.
// Built as a plugin (bitdigger_framing) and loaded from the plugins folder.
#include "core/Search.h"
#include "coding/Crc.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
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

std::string offsetText(BitPos pos, std::uint64_t base) {
    std::ostringstream s;
    s << "bit " << pos + base << " (byte 0x" << std::hex << std::uppercase << (pos >> 3);
    if (pos & 7) {
        s << std::dec << " +" << (pos & 7);
    }
    s << ')';
    return s.str();
}

/// Copies `bits` bits from `pos` to `out`, optionally inverted.
void copyBits(const BitSource& src, BitPos pos, std::uint64_t bits, bool invert, BitWriter& out) {
    while (bits > 0) {
        const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
        std::uint64_t v = readBits(src, pos, n);
        if (invert) {
            v = ~v & (n == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << n) - 1);
        }
        out.writeBits(v, n);
        pos += n;
        bits -= n;
    }
}

// ---- sync word --------------------------------------------------------------------------------------

class SyncTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"framing.sync", "Sync Word Search and Align", "Framing",
                "Finds a sync word (unique word) and cuts the data into frames that start at each one, one frame per "
                "row. Select the sync word in the data before opening this tool to use it as the pattern."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef pattern;
        pattern.id = "pattern";
        pattern.label = "Sync word";
        pattern.type = ParamDef::Type::Pattern;
        pattern.defaultText = "0x1ACF FC1D";
        pattern.tooltip = "Binary (0111 1110, x = don't care) or hex (0x1ACFFC1D, ? = don't-care nibble).";
        return {
            pattern,
            integer("errors", "Allowed bit errors", 0, 0, 64, "Accept sync words with up to this many wrong bits."),
            boolean("inverted", "Also find the inverted sync word (and invert those frames)", true,
                    "For BPSK phase ambiguity: frames that start with the inverted sync word are inverted."),
            choice("length_mode", "Frame length",
                   {"Most common sync spacing", "Fixed length", "Up to the next sync word"}, 0,
                   "Up to the next sync word: frames have different lengths and are padded with zeros at the end."),
            integer("length", "Length / maximum length (bits)", 8192, 1, 10'000'000,
                    "Frame length for Fixed length; the longest frame for Up to the next sync word."),
            boolean("keep_sync", "Keep the sync word in the frames", true),
            integer("max", "Maximum frames", 1'000'000, 1, 100'000'000),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> value, care;
        if (!parseToolPattern(v.text("pattern"), value, care)) {
            return "Enter the sync word in binary (0111 1110) or hex (0x7E), or select it in the data.";
        }
        if (value.size() > 1024) {
            return "The sync word may have at most 1024 bits.";
        }
        if (static_cast<std::size_t>(v.integer("errors")) * 2 >= value.size()) {
            return "Allow fewer bit errors than half the sync word length.";
        }
        return {};
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        PatternSearchOptions opt;
        parseToolPattern(v.text("pattern"), opt.pattern.value, opt.pattern.care);
        const std::uint64_t patBits = opt.pattern.size();
        opt.alignment = Alignment::AnyBit;
        opt.maxErrors = static_cast<unsigned>(v.integer("errors"));
        opt.alsoInverted = v.flag("inverted");
        opt.range = {in.begin, in.end};
        opt.maxHits = static_cast<std::uint64_t>(v.integer("max", 1'000'000)) * 4;
        ResultStore store;
        const JobResult r = searchPattern(in.source, opt, store, control);
        if (r.cancelled || control.cancelled()) {
            return;
        }
        // With bit errors allowed a sync word can match at neighbouring positions too: keep the first.
        std::vector<Hit> hits;
        const auto maxFrames = static_cast<std::uint64_t>(v.integer("max", 1'000'000));
        for (std::uint64_t i = 0; i < store.size() && hits.size() < maxFrames; ++i) {
            const Hit h = store.at(i);
            if (hits.empty() || h.pos >= hits.back().pos + patBits) {
                hits.push_back(h);
            } else if (h.count < hits.back().count && h.pos < hits.back().pos + patBits) {
                hits.back() = h; // a better match overlapping the previous one
            }
        }
        std::ostringstream rep;
        if (hits.empty()) {
            out.report = "The sync word was not found.";
            return;
        }
        std::map<std::uint64_t, std::uint64_t> spacing;
        for (std::size_t i = 1; i < hits.size(); ++i) {
            ++spacing[hits[i].pos - hits[i - 1].pos];
        }
        std::vector<std::pair<std::uint64_t, std::uint64_t>> bySize(spacing.begin(), spacing.end());
        std::sort(bySize.begin(), bySize.end(), [](auto a, auto b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });

        const auto mode = v.integer("length_mode");
        std::uint64_t length = static_cast<std::uint64_t>(v.integer("length", 8192));
        if (mode == 0) {
            length = bySize.empty() ? std::min<std::uint64_t>(length, in.end - hits.front().pos) : bySize.front().first;
        }
        const bool keep = v.flag("keep_sync");
        const std::uint64_t skip = keep ? 0 : patBits;
        // Frame lengths (bits from the sync word).
        std::vector<std::uint64_t> lengths(hits.size(), length);
        if (mode == 2) {
            for (std::size_t i = 0; i < hits.size(); ++i) {
                const BitPos next = i + 1 < hits.size() ? hits[i + 1].pos : in.end;
                lengths[i] = std::min<std::uint64_t>(next - hits[i].pos, length);
            }
        }
        std::uint64_t rowBits = 0;
        for (std::uint64_t l : lengths) {
            rowBits = std::max(rowBits, l > skip ? l - skip : 0);
        }
        std::uint64_t inverted = 0, withErrors = 0;
        for (std::size_t i = 0; i < hits.size() && rowBits > 0; ++i) {
            if (control.cancelled()) {
                return;
            }
            const bool inv = (hits[i].flags & HitInverted) != 0;
            inverted += inv;
            withErrors += hits[i].count > 0;
            const std::uint64_t bits = lengths[i] > skip ? lengths[i] - skip : 0;
            const std::uint64_t written = std::min<std::uint64_t>(bits, in.end - std::min(in.end, hits[i].pos + skip));
            copyBits(in.source, hits[i].pos + skip, written, inv, out.bits);
            for (std::uint64_t pad = written; pad < rowBits; pad += 64) { // zeros to the row width
                out.bits.writeBits(0, static_cast<unsigned>(std::min<std::uint64_t>(64, rowBits - pad)));
            }
        }
        out.rowBits = rowBits;
        out.outputName = "Frames";

        rep << "Found " << hits.size() << " sync word" << (hits.size() == 1 ? "" : "s");
        if (inverted) {
            rep << " (" << inverted << " inverted)";
        }
        if (withErrors) {
            rep << ", " << withErrors << " with bit errors";
        }
        rep << ".\nFirst at " << offsetText(hits.front().pos, in.indexBase) << ".\n";
        rep << (mode == 2 ? "Longest frame: " : "Frame length: ") << rowBits + skip << " bits";
        if (!keep) {
            rep << " (" << rowBits << " without the sync word)";
        }
        rep << ".\n\nSpacing between sync words:\n";
        std::uint64_t pairs = hits.size() - 1;
        for (std::size_t i = 0; i < bySize.size() && i < 8; ++i) {
            rep << "  " << bySize[i].first << " bits: " << bySize[i].second << "x (" << std::fixed << std::setprecision(1)
                << 100.0 * double(bySize[i].second) / double(pairs) << " %)\n";
        }
        if (bySize.size() > 8) {
            rep << "  ... " << bySize.size() - 8 << " other spacings\n";
        }
        out.report = rep.str();
    }
};

// ---- frame period -------------------------------------------------------------------------------------

class PeriodTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"framing.period", "Frame Period Finder", "Framing",
                "Autocorrelation over a sample of the data: bits that repeat at a fixed distance (sync words, "
                "constant headers, counters) show the frame length. Lists the best periods and can set the row width."};
    }
    std::vector<ParamDef> params() const override {
        return {
            integer("min", "Shortest period (bits)", 8, 2, 1'000'000),
            integer("max", "Longest period (bits)", 8192, 8, 1'000'000),
            integer("sample", "Sample size (kbit)", 4096, 16, 1'000'000, "Bits analysed from the start of the input."),
            boolean("set_rows", "Set the row width to the best period", true),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        return v.integer("min") >= v.integer("max") ? "The shortest period must be below the longest." : std::string();
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const auto minLag = static_cast<std::uint64_t>(v.integer("min", 8));
        auto maxLag = static_cast<std::uint64_t>(v.integer("max", 8192));
        const std::uint64_t available = in.end - in.begin;
        const std::uint64_t n = std::min<std::uint64_t>(available, static_cast<std::uint64_t>(v.integer("sample", 4096)) * 1024);
        if (n < 2 * minLag + 64) {
            out.report = "Not enough data: select more bits or use a shorter period range.";
            return;
        }
        maxLag = std::min<std::uint64_t>(maxLag, n / 2);
        // Pack the sample MSB-first into 64-bit words.
        std::vector<std::uint64_t> w((n + 63) / 64 + 1, 0);
        for (std::uint64_t i = 0; i < n; i += 64) {
            const auto c = static_cast<unsigned>(std::min<std::uint64_t>(64, n - i));
            w[i / 64] = readBits(in.source, in.begin + i, c) << (64 - c);
        }
        std::uint64_t ones = 0;
        for (std::uint64_t x : w) {
            ones += static_cast<std::uint64_t>(std::popcount(x));
        }
        const double p = double(ones) / double(n);
        const double expected = p * p + (1 - p) * (1 - p);
        auto wordAt = [&](std::uint64_t bit) { // 64 bits starting at `bit`
            const std::uint64_t i = bit / 64;
            const unsigned s = bit % 64;
            return s == 0 ? w[i] : (w[i] << s) | (w[i + 1] >> (64 - s));
        };
        control.setTotal(maxLag - minLag + 1);
        std::vector<double> score(maxLag + 2, 0.0);
        for (std::uint64_t lag = minLag; lag <= maxLag; ++lag) {
            if ((lag & 63) == 0) {
                control.advance(64);
                if (control.cancelled()) {
                    return;
                }
            }
            const std::uint64_t len = n - lag;
            const std::uint64_t full = len / 64;
            std::uint64_t diff = 0;
            for (std::uint64_t k = 0; k < full; ++k) {
                diff += static_cast<std::uint64_t>(std::popcount(w[k] ^ wordAt(k * 64 + lag)));
            }
            if (const unsigned rest = len % 64) {
                const std::uint64_t mask = ~std::uint64_t{0} << (64 - rest);
                diff += static_cast<std::uint64_t>(std::popcount((w[full] ^ wordAt(full * 64 + lag)) & mask));
            }
            const double agree = 1.0 - double(diff) / double(len);
            score[lag] = expected < 1.0 ? (agree - expected) / (1.0 - expected) : 0.0;
        }
        // Local maxima, best first.
        std::vector<std::uint64_t> peaks;
        for (std::uint64_t lag = minLag; lag <= maxLag; ++lag) {
            const bool left = lag == minLag || score[lag] > score[lag - 1];
            const bool right = lag == maxLag || score[lag] >= score[lag + 1];
            if (left && right && score[lag] > 0.02) {
                peaks.push_back(lag);
            }
        }
        std::sort(peaks.begin(), peaks.end(), [&](auto a, auto b) { return score[a] > score[b]; });
        std::ostringstream r;
        r << "Analysed " << n << " bits (ones: " << std::fixed << std::setprecision(1) << 100 * p << " %).\n";
        if (peaks.empty()) {
            r << "No repeating structure found between " << minLag << " and " << maxLag << " bits.";
            out.report = r.str();
            return;
        }
        // The fundamental period: multiples of the true period score about as high as the period itself, so
        // rank the strongest peaks by the average score at all their multiples (which also averages out noise)
        // and take the shortest one close to the best.
        if (peaks.size() > 50) {
            peaks.resize(50);
        }
        auto harmonicScore = [&](std::uint64_t lag) {
            double sum = 0;
            std::uint64_t count = 0;
            for (std::uint64_t m = lag; m <= maxLag; m += lag) {
                // Allow +-1 bit around each multiple (clock drift, rounding).
                double s = score[m];
                if (m > minLag) s = std::max(s, score[m - 1]);
                if (m < maxLag) s = std::max(s, score[m + 1]);
                sum += s;
                ++count;
            }
            return sum / double(count);
        };
        double bestHarmonic = 0;
        for (std::uint64_t lag : peaks) {
            bestHarmonic = std::max(bestHarmonic, harmonicScore(lag));
        }
        std::uint64_t period = peaks.front();
        for (std::uint64_t lag : peaks) {
            if (harmonicScore(lag) >= 0.9 * bestHarmonic) {
                period = std::min(period, lag);
            }
        }
        r << "Best frame period: " << period << " bits";
        if (period % 8 == 0) {
            r << " (" << period / 8 << " bytes)";
        }
        r << ".\n\nStrongest periods (score 0 = random, 1 = identical bits):\n";
        for (std::size_t i = 0; i < peaks.size() && i < 12; ++i) {
            const std::uint64_t lag = peaks[i];
            r << "  " << std::setw(7) << lag << " bits   " << std::setprecision(3) << score[lag];
            if (lag != period && lag % period == 0) {
                r << "   (" << lag / period << " x " << period << ")";
            }
            r << '\n';
        }
        out.report = r.str();
        if (v.flag("set_rows")) {
            out.rowBits = period;
        }
    }
};

// ---- HDLC -----------------------------------------------------------------------------------------------

std::uint16_t crc16x25(const std::vector<std::uint8_t>& d) {
    std::uint16_t crc = 0xFFFF;
    for (std::uint8_t b : d) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1) ? static_cast<std::uint16_t>((crc >> 1) ^ 0x8408) : static_cast<std::uint16_t>(crc >> 1);
        }
    }
    return crc;
}
std::uint32_t crc32(const std::vector<std::uint8_t>& d) {
    std::uint32_t crc = 0xFFFFFFFF;
    for (std::uint8_t b : d) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return crc;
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

std::vector<std::string> hdlcCrcNames() {
    std::vector<std::string> n;
    for (const auto& p : coding::crcPresets()) {
        if (p.width % 8 == 0) n.push_back(p.name);
    }
    n.push_back("Custom");
    return n;
}
std::vector<coding::CrcParams> hdlcCrcPresets() {
    std::vector<coding::CrcParams> v;
    for (const auto& p : coding::crcPresets()) {
        if (p.width % 8 == 0) v.push_back(p);
    }
    return v;
}
std::int64_t hdlcX25Index() {
    const auto v = hdlcCrcPresets();
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i].name.find("X-25") != std::string::npos) return static_cast<std::int64_t>(i);
    }
    return 0;
}
bool parseHexValue(const std::string& textIn, std::uint64_t& v) {
    std::string t;
    for (char c : textIn) {
        if (c != ' ' && c != '_') t += c;
    }
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) t = t.substr(2);
    if (t.empty() || t.size() > 16 || t.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
    v = std::stoull(t, nullptr, 16);
    return true;
}
/// The custom FCS settings; false with a message when they are not valid.
bool customFcs(const ParamValues& v, coding::CrcParams& p, std::string& error) {
    const auto presets = hdlcCrcPresets();
    const auto i = static_cast<std::size_t>(v.integer("fcs_crc", hdlcX25Index()));
    if (i < presets.size()) {
        p = presets[i];
        return true;
    }
    p.name = "Custom CRC";
    p.width = static_cast<unsigned>(v.integer("fcs_width", 16));
    if (p.width % 8 != 0 || p.width < 8 || p.width > 64) {
        error = "The custom FCS width must be 8, 16, 24, 32, ... 64 bits.";
        return false;
    }
    if (!parseHexValue(v.text("fcs_poly"), p.poly) || !parseHexValue(v.text("fcs_init"), p.init) ||
        !parseHexValue(v.text("fcs_xorout"), p.xorOut)) {
        error = "Enter the custom polynomial, initial value and final XOR in hex.";
        return false;
    }
    const std::uint64_t mask = p.width == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << p.width) - 1;
    p.poly &= mask;
    p.init &= mask;
    p.xorOut &= mask;
    p.refIn = v.flag("fcs_refin");
    p.refOut = v.flag("fcs_refout");
    return true;
}

class HdlcTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"framing.hdlc", "HDLC / PPP Decode", "Framing",
                "Finds HDLC flags (0x7E), undoes the transparency and checks the frame check sequence. Bit stuffing "
                "(synchronous HDLC): the zero bit after five ones is removed. Byte stuffing (asynchronous HDLC, PPP): "
                "0x7D escapes the next byte, which is XORed with 0x20; 0x7D 0x7E aborts the frame; bytes are read as "
                "shown from the start of the input (use LSB First in the toolbar for bit-reversed bytes). Frames open "
                "one per row, padded with zeros. Apply NRZ-I decoding (Differential tool) first if needed."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("stuffing", "Transparency",
                   {"Bit stuffing (synchronous HDLC)", "Byte stuffing (asynchronous HDLC / PPP: 0x7D escape, XOR 0x20)"}),
            choice("fcs", "Frame check sequence",
                   {"Auto (CRC-16 or CRC-32)", "CRC-16 (X.25 / PPP)", "CRC-32", "None", "Custom (settings below)"}),
            choice("fcs_crc", "Custom FCS: CRC", hdlcCrcNames(), hdlcX25Index(),
                   "A standard CRC, or Custom with the width, polynomial, initial value and final XOR below"),
            integer("fcs_width", "Custom FCS: width (bits)", 16, 8, 64, "A multiple of 8; only for a Custom CRC"),
            text("fcs_poly", "Custom FCS: polynomial (hex)", "0x1021", "Without the top bit, e.g. 0x1021 for x^16+x^12+x^5+1"),
            text("fcs_init", "Custom FCS: initial value (hex)", "0xFFFF"),
            text("fcs_xorout", "Custom FCS: final XOR (hex)", "0xFFFF"),
            boolean("fcs_refin", "Custom FCS: reflected input (bytes LSB first)", true),
            boolean("fcs_refout", "Custom FCS: reflected output", true),
            choice("fcs_order", "Custom FCS: stored in the frame",
                   {"Low byte first (HDLC / PPP)", "High byte first", "Bits reversed", "Bits reversed, low byte first"}),
            choice("keep", "Output", {"Frames with a correct FCS", "All frames"}),
            boolean("strip", "Remove the FCS from the output", true),
            choice("order", "Bit order of octets (bit stuffing)", {"LSB first (standard HDLC)", "MSB first"}),
            integer("min", "Minimum frame length (bytes)", 4, 1, 65535, "Including the FCS."),
            integer("max_len", "Maximum frame length (bytes)", 4096, 2, 1'000'000),
            integer("max", "Maximum frames", 1'000'000, 1, 100'000'000),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        if (v.integer("fcs") != 4) return {};
        coding::CrcParams p;
        std::string error;
        return customFcs(v, p, error) ? std::string() : error;
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const auto fcsMode = v.integer("fcs");
        coding::CrcParams custom;
        std::string customError;
        if (fcsMode == 4 && !customFcs(v, custom, customError)) {
            out.report = customError;
            return;
        }
        static const coding::CrcFieldOrder orders[] = {coding::CrcFieldOrder::ByteSwapped, coding::CrcFieldOrder::Normal,
                                                       coding::CrcFieldOrder::BitReversed, coding::CrcFieldOrder::BitReversedByteSwapped};
        const auto customOrder = orders[std::clamp<std::int64_t>(v.integer("fcs_order"), 0, 3)];
        const bool keepAll = v.integer("keep") == 1;
        const bool strip = v.flag("strip");
        const bool lsbFirst = v.integer("order") == 0;
        const auto minBytes = static_cast<std::uint64_t>(v.integer("min", 4));
        const auto maxBytes = static_cast<std::uint64_t>(v.integer("max_len", 4096));
        const auto maxFrames = static_cast<std::uint64_t>(v.integer("max", 1'000'000));

        struct Frame {
            BitPos pos;
            std::vector<std::uint8_t> bytes;
            int fcs; ///< 0 = bad, 16 / 32 = correct CRC, -1 = not checked
        };
        std::vector<Frame> frames;
        std::uint64_t flags = 0, aborts = 0, unaligned = 0, tooLong = 0, bad = 0, total = 0;
        std::vector<std::uint8_t> bits;
        bits.reserve(maxBytes * 8 + 16);
        bool inFrame = false;
        BitPos frameStart = 0;
        unsigned ones = 0;

        // A complete frame (between two flags, transparency undone): check its FCS and keep it.
        auto addFrame = [&](BitPos pos, std::vector<std::uint8_t> bytes) {
            if (bytes.size() < minBytes) return;
            ++total;
            Frame f{pos, std::move(bytes), -1};
            if (fcsMode == 4) { // custom: the last width / 8 bytes hold the CRC of the bytes before them
                f.fcs = 0;
                const std::size_t n = custom.width / 8;
                if (f.bytes.size() > n) {
                    std::uint64_t stored = 0;
                    for (std::size_t k = f.bytes.size() - n; k < f.bytes.size(); ++k) stored = (stored << 8) | f.bytes[k];
                    stored = coding::applyFieldOrder(stored, custom.width, customOrder);
                    if (coding::crcBytes(custom, f.bytes.data(), f.bytes.size() - n) == stored) f.fcs = static_cast<int>(custom.width);
                }
                bad += f.fcs == 0;
            } else if (fcsMode != 3) {
                f.fcs = 0;
                if ((fcsMode == 0 || fcsMode == 1) && f.bytes.size() >= 3 && crc16x25(f.bytes) == 0xF0B8) {
                    f.fcs = 16;
                } else if ((fcsMode == 0 || fcsMode == 2) && f.bytes.size() >= 5 && crc32(f.bytes) == 0xDEBB20E3u) {
                    f.fcs = 32;
                }
                bad += f.fcs == 0;
            }
            if (keepAll || f.fcs != 0) {
                frames.push_back(std::move(f));
            }
        };
        auto finishFrame = [&](BitPos pos) {
            if (inFrame && !bits.empty()) {
                if (bits.size() % 8 != 0) {
                    ++unaligned;
                } else {
                    std::vector<std::uint8_t> bytes(bits.size() / 8);
                    for (std::size_t i = 0; i < bits.size(); ++i) {
                        const unsigned k = lsbFirst ? i % 8 : 7 - i % 8;
                        bytes[i / 8] = static_cast<std::uint8_t>(bytes[i / 8] | (bits[i] << k));
                    }
                    addFrame(frameStart, std::move(bytes));
                }
            }
            bits.clear();
            inFrame = true;
            frameStart = pos;
        };

        const bool byteStuffing = v.integer("stuffing") == 1;
        std::uint64_t escapes = 0;
        if (byteStuffing) {
            // Asynchronous HDLC / PPP (RFC 1662): 0x7E flags, 0x7D + (byte XOR 0x20), 0x7D 0x7E = abort.
            std::vector<std::uint8_t> bytes;
            bool escaped = false;
            BitPos startPos = in.begin;
            const BitPos end = std::min(in.end, in.source.bitSize());
            std::uint64_t counter = 0;
            for (BitPos pos = in.begin; pos + 8 <= end && frames.size() < maxFrames; pos += 8) {
                if (++counter == (1u << 17)) {
                    control.advance(counter * 8);
                    counter = 0;
                    if (control.cancelled()) return;
                }
                const auto c = static_cast<std::uint8_t>(readBits(in.source, pos, 8));
                if (c == 0x7E) {
                    ++flags;
                    if (escaped) { // 0x7D 0x7E: abort
                        ++aborts;
                        bytes.clear();
                    } else if (inFrame && !bytes.empty()) {
                        addFrame(startPos, std::move(bytes));
                    }
                    bytes.clear();
                    escaped = false;
                    inFrame = true;
                    startPos = pos + 8;
                    continue;
                }
                if (!inFrame) continue;
                if (escaped) {
                    bytes.push_back(static_cast<std::uint8_t>(c ^ 0x20));
                    escaped = false;
                } else if (c == 0x7D) {
                    escaped = true;
                    ++escapes;
                    continue;
                } else {
                    bytes.push_back(c);
                }
                if (bytes.size() > maxBytes) {
                    ++tooLong;
                    inFrame = false; // wait for the next flag
                    bytes.clear();
                }
            }
            control.advance(counter * 8);
        }

        BitReader reader(in.source, byteStuffing ? in.end : in.begin, in.end);
        std::uint64_t counter = 0;
        while (!reader.atEnd() && frames.size() < maxFrames) {
            if (++counter == (1u << 20)) {
                control.advance(counter);
                counter = 0;
                if (control.cancelled()) {
                    return;
                }
            }
            const bool b = reader.readBit();
            if (b) {
                if (++ones >= 7) {
                    if (ones == 7 && inFrame) {
                        ++aborts;
                    }
                    inFrame = false;
                    bits.clear();
                    continue;
                }
                bits.push_back(1);
            } else {
                if (ones == 6) { // flag: drop its leading 0 and six 1s
                    ++flags;
                    bits.resize(bits.size() >= 7 ? bits.size() - 7 : 0);
                    finishFrame(reader.position());
                    ones = 0;
                    continue;
                }
                if (ones == 5) { // stuffed zero
                    ones = 0;
                    continue;
                }
                ones = 0;
                bits.push_back(0);
            }
            if (bits.size() > maxBytes * 8 + 8) {
                if (inFrame) {
                    ++tooLong;
                }
                inFrame = false;
                bits.clear();
            }
        }
        control.advance(counter);

        std::size_t rowBytes = 0;
        for (const Frame& f : frames) {
            const std::size_t cut = strip && f.fcs > 0 ? std::size_t(f.fcs / 8) : 0;
            rowBytes = std::max(rowBytes, f.bytes.size() - cut);
        }
        for (const Frame& f : frames) {
            const std::size_t cut = strip && f.fcs > 0 ? std::size_t(f.fcs / 8) : 0;
            for (std::size_t i = 0; i < rowBytes; ++i) {
                out.bits.writeBits(i < f.bytes.size() - cut ? f.bytes[i] : 0, 8);
            }
            out.rowLengths.push_back(std::uint64_t{f.bytes.size() - cut} * 8);
        }
        out.rowBits = rowBytes * 8;
        out.outputName = byteStuffing ? "HDLC / PPP frames (byte stuffing)" : "HDLC frames";

        std::ostringstream r;
        r << "Flags: " << flags << ". Frames: " << total;
        if (fcsMode != 3) {
            r << " (" << total - bad << " with a correct FCS, " << bad << " wrong)";
        }
        if (byteStuffing) r << ".\nEscaped bytes (0x7D): " << escapes;
        r << ".\nAborted: " << aborts << (byteStuffing ? "" : ", not a whole number of bytes: " + std::to_string(unaligned)) << ", too long: " << tooLong
          << ".\nOutput: " << frames.size() << " frame" << (frames.size() == 1 ? "" : "s") << ", rows of " << rowBytes
          << " bytes.\n\n";
        for (std::size_t i = 0; i < frames.size() && i < 20; ++i) {
            const Frame& f = frames[i];
            r << '#' << i + 1 << "  " << offsetText(f.pos, in.indexBase) << "  " << f.bytes.size() << " B  "
              << (f.fcs > 0 && fcsMode == 4 ? custom.name + " ok"
                  : f.fcs == 16                ? std::string("CRC-16 ok")
                  : f.fcs == 32                ? std::string("CRC-32 ok")
                  : f.fcs == 0                 ? std::string("FCS wrong")
                                               : std::string())
              << "  ";
            for (std::size_t k = 0; k < f.bytes.size() && k < 12; ++k) {
                r << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << int(f.bytes[k]) << ' ';
            }
            r << std::dec << std::setfill(' ') << (f.bytes.size() > 12 ? "...\n" : "\n");
        }
        out.report = r.str();
    }
};

// ---- clock recovery ------------------------------------------------------------------------------------

class ClockRecoveryTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"line.clock_recovery", "Clock Recovery (Oversampled Bits)", "Line Codes",
                "Turns oversampled data (several samples per symbol, e.g. from a logic analyzer or a demodulator) "
                "into symbols: estimates the samples per symbol from the run lengths, then follows the clock with a "
                "digital PLL locked to the edges and takes the majority of the samples around each symbol centre."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef rate;
        rate.id = "sps";
        rate.label = "Samples per symbol (empty = estimate)";
        rate.type = ParamDef::Type::Text;
        rate.tooltip = "e.g. 8 or 7.95; empty estimates it from the data.";
        return {rate, integer("gain", "Loop gain (%)", 10, 0, 100, "How strongly each edge corrects the timing; 0 = free running."),
                boolean("track", "Track the clock rate (frequency drift)", true)};
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        const std::string t = v.text("sps");
        if (t.empty()) return {};
        char* end = nullptr;
        const double d = std::strtod(t.c_str(), &end);
        return (end && *end == 0 && d >= 1.5 && d <= 100000) ? std::string() : "Samples per symbol: a number from 1.5 up.";
    }

    /// Estimates samples per symbol from run lengths: the most common run (single symbols are the most frequent
    /// runs in random data), refined over all runs.
    static double estimate(const ToolInput& in, std::uint64_t sample) {
        BitReader r(in.source, in.begin, in.begin + sample);
        std::vector<std::uint64_t> runs;
        if (r.atEnd()) return 0;
        bool prev = r.readBit();
        std::uint64_t len = 1;
        bool first = true;
        while (!r.atEnd()) {
            const bool b = r.readBit();
            if (b == prev) {
                ++len;
                continue;
            }
            if (!first) runs.push_back(len); // the first run may be cut
            first = false;
            prev = b;
            len = 1;
        }
        if (runs.size() < 8) return 0;
        std::map<std::uint64_t, std::uint64_t> hist;
        for (auto l : runs) ++hist[l];
        // Smooth over +-1 sample and take the peak.
        std::uint64_t best = 0;
        double bestCount = -1;
        for (const auto& [l, c] : hist) {
            const double s = double(c) + 0.5 * double(hist.count(l - 1) ? hist.at(l - 1) : 0) + 0.5 * double(hist.count(l + 1) ? hist.at(l + 1) : 0);
            if (s > bestCount) { bestCount = s; best = l; }
        }
        double t = double(best);
        for (int iter = 0; iter < 3; ++iter) {
            double total = 0, symbols = 0;
            for (auto l : runs) {
                const double k = std::round(double(l) / t);
                if (k >= 1 && k <= 16) { total += double(l); symbols += k; }
            }
            if (symbols > 0) t = total / symbols;
        }
        return t;
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        double period = v.text("sps").empty() ? 0.0 : std::strtod(v.text("sps").c_str(), nullptr);
        const bool estimated = period == 0;
        if (estimated) {
            period = estimate(in, std::min<std::uint64_t>(in.end - in.begin, 1u << 22));
            if (period < 1.5) {
                out.report = "Could not estimate the samples per symbol (too few edges). Enter it.";
                return;
            }
        }
        const double alpha = double(v.integer("gain", 10)) / 100.0;
        const double beta = v.flag("track") ? alpha * alpha / 4 : 0.0;
        const double nominal = period;
        BitReader r(in.source, in.begin, in.end);
        // Keep a window of recent samples for the majority decision.
        const auto half = static_cast<std::uint64_t>(std::max(0.0, std::floor(period / 4)));
        std::vector<std::uint8_t> ring(1u << 16);
        const std::uint64_t mask = ring.size() - 1;
        double next = period / 2; // first symbol centre (sample index relative to begin)
        std::uint64_t i = 0, edges = 0, symbols = 0;
        double errSum = 0;
        int prev = -1;
        std::uint64_t pending = 0;
        while (!r.atEnd()) {
            const bool b = r.readBit();
            ring[i & mask] = b;
            if (prev >= 0 && static_cast<int>(b) != prev) {
                // Edge between samples i-1 and i: symbol boundaries should be half a period from the centres.
                const double edge = double(i) - 0.5;
                double err = edge - (next - period / 2);
                err -= period * std::round(err / period);
                next += alpha * err;
                period = std::clamp(period + beta * err, nominal * 0.8, nominal * 1.2);
                ++edges;
                errSum += std::abs(err) / period;
            }
            prev = b;
            // Decide a symbol once the samples up to centre + half are in.
            while (double(i) >= next + double(half)) {
                const auto c = static_cast<std::int64_t>(std::llround(next));
                int ones = 0, n = 0;
                for (std::int64_t k = c - static_cast<std::int64_t>(half); k <= c + static_cast<std::int64_t>(half); ++k) {
                    if (k < 0 || static_cast<std::uint64_t>(k) > i || i - static_cast<std::uint64_t>(k) > mask) continue;
                    ones += ring[static_cast<std::uint64_t>(k) & mask];
                    ++n;
                }
                out.bits.writeBit(n > 0 && 2 * ones > n);
                ++symbols;
                next += period;
            }
            if (++pending == (1u << 20)) {
                control.advance(pending);
                pending = 0;
                if (control.cancelled()) return;
            }
            ++i;
        }
        control.advance(pending);
        std::ostringstream rep;
        rep << std::fixed << std::setprecision(3) << (estimated ? "Estimated " : "Given ") << nominal
            << " samples per symbol; at the end " << period << ".\nSymbols: " << symbols << ", edges: " << edges;
        if (edges) rep << ", mean timing error " << std::setprecision(1) << 100.0 * errSum / double(edges) << " % of a symbol";
        rep << ".\n";
        out.outputName = "Recovered symbols";
        out.report = rep.str();
    }
};

// ---- phase ambiguity -------------------------------------------------------------------------------------

class PhaseResolveTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"line.phase_resolve", "Resolve BPSK / QPSK Phase Ambiguity", "Line Codes",
                "A demodulator can lock in any of the constellation's symmetric positions: BPSK data may be inverted, "
                "QPSK data rotated by 90 / 180 / 270 degrees and I / Q swapped. Tries every variant (and, for QPSK, "
                "both bit-pair alignments) and keeps the one where the sync word appears most."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef pattern;
        pattern.id = "sync";
        pattern.label = "Sync word";
        pattern.type = ParamDef::Type::Pattern;
        pattern.defaultText = "0x1ACF FC1D";
        return {pattern, choice("mod", "Modulation", {"BPSK (2 variants)", "QPSK, Gray coded (8 variants)"}, 1),
                integer("sample", "Bits to test (kbit)", 1024, 8, 1'000'000)};
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> a, c;
        return parseToolPattern(v.text("sync"), a, c) && a.size() <= 64 ? std::string()
                                                                         : "Enter the sync word (up to 64 bits).";
    }

    /// Variant k of a QPSK symbol (2 bits, I first): rotation by (k % 4) * 90 degrees, then I/Q swap if k >= 4.
    static unsigned qpsk(unsigned sym, unsigned k) {
        static const unsigned toPos[4] = {0, 1, 3, 2}; // Gray: 00, 01, 11, 10 around the circle
        static const unsigned fromPos[4] = {0, 1, 3, 2};
        unsigned s = fromPos[(toPos[sym & 3] + k) % 4];
        if (k >= 4) s = ((s & 1) << 1) | (s >> 1);
        return s;
    }

    static void transform(const std::vector<std::uint8_t>& in, bool bpsk, unsigned k, unsigned offset,
                          std::vector<std::uint8_t>& out) {
        out.assign(in.size(), 0);
        if (bpsk) {
            for (std::size_t i = 0; i < in.size(); ++i) out[i] = in[i] ^ (k & 1);
            return;
        }
        for (std::size_t i = 0; i < offset && i < in.size(); ++i) out[i] = in[i];
        for (std::size_t i = offset; i + 1 < in.size(); i += 2) {
            const unsigned s = qpsk((unsigned(in[i]) << 1) | in[i + 1], k);
            out[i] = static_cast<std::uint8_t>(s >> 1);
            out[i + 1] = static_cast<std::uint8_t>(s & 1);
        }
        if ((in.size() - offset) % 2) out.back() = in.back();
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> sv, sc;
        parseToolPattern(v.text("sync"), sv, sc);
        const bool bpsk = v.integer("mod") == 0;
        const std::uint64_t sample = std::min<std::uint64_t>(in.end - in.begin, static_cast<std::uint64_t>(v.integer("sample", 1024)) * 1024);
        auto read = [&](std::uint64_t n) {
            std::vector<std::uint8_t> d(static_cast<std::size_t>(n));
            BitReader r(in.source, in.begin, in.begin + n);
            for (auto& b : d) b = r.readBit();
            return d;
        };
        auto count = [&](const std::vector<std::uint8_t>& bits, std::uint64_t* first) {
            const std::size_t n = sv.size();
            std::uint64_t want = 0, msk = 0, w = 0, c = 0;
            for (std::size_t i = 0; i < n; ++i) { want = (want << 1) | (sv[i] & sc[i]); msk = (msk << 1) | sc[i]; }
            const std::uint64_t full = n == 64 ? ~0ull : (1ull << n) - 1;
            for (std::size_t i = 0; i < bits.size(); ++i) {
                w = ((w << 1) | bits[i]) & full;
                if (i + 1 >= n && (w & msk) == want) {
                    if (c == 0 && first) *first = i + 1 - n;
                    ++c;
                }
            }
            return c;
        };
        const auto data = read(sample);
        static const char* names[8] = {"as received", "rotated 90 degrees", "rotated 180 degrees", "rotated 270 degrees",
                                       "I/Q swapped", "I/Q swapped, rotated 90 degrees", "I/Q swapped, rotated 180 degrees",
                                       "I/Q swapped, rotated 270 degrees"};
        struct R { unsigned k, offset; std::uint64_t count, first; };
        std::vector<R> res;
        std::vector<std::uint8_t> buf;
        for (unsigned offset = 0; offset < (bpsk ? 1u : 2u); ++offset) {
            for (unsigned k = 0; k < (bpsk ? 2u : 8u); ++k) {
                if (control.cancelled()) return;
                transform(data, bpsk, k, offset, buf);
                std::uint64_t first = 0;
                const std::uint64_t c = count(buf, &first);
                res.push_back({k, offset, c, first});
            }
        }
        std::stable_sort(res.begin(), res.end(), [](const R& a, const R& b) { return a.count > b.count; });
        std::ostringstream rep;
        rep << "Sync word occurrences in " << sample << " bits:\n";
        for (const R& x : res) {
            rep << "  " << (bpsk ? (x.k ? "inverted" : "as received") : names[x.k]);
            if (!bpsk) rep << ", symbol pairs from bit " << x.offset;
            rep << ": " << x.count;
            if (x.count) rep << " (first at bit " << x.first << ')';
            rep << '\n';
        }
        const R& best = res.front();
        if (best.count == 0) {
            rep << "\nThe sync word was not found in any variant. Check the sync word, the bit rate and differential "
                   "coding (try the Differential / NRZ-I tool first).";
            out.report = rep.str();
            return;
        }
        const auto all = read(in.end - in.begin);
        transform(all, bpsk, best.k, best.offset, buf);
        for (auto b : buf) out.bits.writeBit(b != 0);
        out.outputName = "Phase corrected";
        rep << "\nOutput: the whole input " << (bpsk ? (best.k ? "inverted" : "as received") : names[best.k]) << ".";
        out.report = rep.str();
    }
};

} // namespace

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<SyncTool>());
    sink.add(std::make_unique<PeriodTool>());
    sink.add(std::make_unique<HdlcTool>());
    sink.add(std::make_unique<ClockRecoveryTool>());
    sink.add(std::make_unique<PhaseResolveTool>());
}
