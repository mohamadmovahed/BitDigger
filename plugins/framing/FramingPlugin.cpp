// SPDX-License-Identifier: GPL-3.0-or-later
// Framing tools: sync word search and alignment, frame period finder (autocorrelation), HDLC bit-stuffing decoder.
// Built as a plugin (bitdigger_framing) and loaded from the plugins folder.
#include "core/Search.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <bit>
#include <cmath>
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

std::string offsetText(BitPos pos) {
    std::ostringstream s;
    s << "bit " << pos << " (byte 0x" << std::hex << std::uppercase << (pos >> 3);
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
        rep << ".\nFirst at " << offsetText(hits.front().pos) << ".\n";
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

class HdlcTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"framing.hdlc", "HDLC / Bit-Stuffing Decode", "Framing",
                "Finds HDLC flags (0111 1110), removes stuffed zero bits and checks the frame check sequence. "
                "Frames open one per row, padded with zeros. Apply NRZ-I decoding (Differential tool) first if needed."};
    }
    std::vector<ParamDef> params() const override {
        return {
            choice("fcs", "Frame check sequence", {"Auto (CRC-16 or CRC-32)", "CRC-16 (X.25 / PPP)", "CRC-32", "None"}),
            choice("keep", "Output", {"Frames with a correct FCS", "All frames"}),
            boolean("strip", "Remove the FCS from the output", true),
            choice("order", "Bit order of octets", {"LSB first (standard HDLC)", "MSB first"}),
            integer("min", "Minimum frame length (bytes)", 4, 1, 65535, "Including the FCS."),
            integer("max_len", "Maximum frame length (bytes)", 4096, 2, 1'000'000),
            integer("max", "Maximum frames", 1'000'000, 1, 100'000'000),
        };
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const auto fcsMode = v.integer("fcs");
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

        auto finishFrame = [&](BitPos pos) {
            if (inFrame && !bits.empty()) {
                if (bits.size() % 8 != 0) {
                    ++unaligned;
                } else if (bits.size() / 8 >= minBytes) {
                    ++total;
                    Frame f{frameStart, {}, -1};
                    f.bytes.resize(bits.size() / 8);
                    for (std::size_t i = 0; i < bits.size(); ++i) {
                        const unsigned k = lsbFirst ? i % 8 : 7 - i % 8;
                        f.bytes[i / 8] = static_cast<std::uint8_t>(f.bytes[i / 8] | (bits[i] << k));
                    }
                    if (fcsMode != 3) {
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
                }
            }
            bits.clear();
            inFrame = true;
            frameStart = pos;
        };

        BitReader reader(in.source, in.begin, in.end);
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
        }
        out.rowBits = rowBytes * 8;
        out.outputName = "HDLC frames";

        std::ostringstream r;
        r << "Flags: " << flags << ". Frames: " << total;
        if (fcsMode != 3) {
            r << " (" << total - bad << " with a correct FCS, " << bad << " wrong)";
        }
        r << ".\nAborted: " << aborts << ", not a whole number of bytes: " << unaligned << ", too long: " << tooLong
          << ".\nOutput: " << frames.size() << " frame" << (frames.size() == 1 ? "" : "s") << ", rows of " << rowBytes
          << " bytes.\n\n";
        for (std::size_t i = 0; i < frames.size() && i < 20; ++i) {
            const Frame& f = frames[i];
            r << '#' << i + 1 << "  " << offsetText(f.pos) << "  " << f.bytes.size() << " B  "
              << (f.fcs == 16 ? "CRC-16 ok" : f.fcs == 32 ? "CRC-32 ok" : f.fcs == 0 ? "FCS wrong" : "") << "  ";
            for (std::size_t k = 0; k < f.bytes.size() && k < 12; ++k) {
                r << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << int(f.bytes[k]) << ' ';
            }
            r << std::dec << std::setfill(' ') << (f.bytes.size() > 12 ? "...\n" : "\n");
        }
        out.report = r.str();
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
}
