// SPDX-License-Identifier: GPL-3.0-or-later
// Channel coding tools: LFSR descrambler/scrambler, scrambler polynomial finder, convolutional encoder and
// Viterbi decoder. Built as a plugin (bitdigger_coding) and loaded from the plugins folder.
#include "coding/Convolutional.h"
#include "coding/Gf2.h"
#include "coding/Lfsr.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <functional>
#include <set>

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

/// Reports progress every 1 Mbit; returns false when cancelled.
struct Progress {
    JobControl& control;
    std::uint64_t pending = 0;
    bool step(std::uint64_t n = 1) {
        pending += n;
        if (pending >= (1u << 20)) {
            control.advance(pending);
            pending = 0;
            return !control.cancelled();
        }
        return true;
    }
    ~Progress() { control.advance(pending); }
};

// ---- scrambler --------------------------------------------------------------------------------------

struct ScramblerPreset {
    const char* name;
    const char* polynomial;
    Scrambler::Type type;
    const char* seed;
};

const std::vector<ScramblerPreset>& scramblerPresets() {
    static const std::vector<ScramblerPreset> presets = {
        {"Custom (use the fields below)", "", Scrambler::Type::Additive, ""},
        {"IEEE 802.11 (WiFi): x^7 + x^4 + 1, additive", "x^7 + x^4 + 1", Scrambler::Type::Additive, "1011101"},
        {"DVB energy dispersal: 1 + x^14 + x^15, additive", "x^15 + x^14 + 1", Scrambler::Type::Additive, "100101010000000"},
        {"CCSDS: x^8 + x^7 + x^5 + x^3 + 1, additive", "x^8 + x^7 + x^5 + x^3 + 1", Scrambler::Type::Additive, "11111111"},
        {"SONET/SDH frame: x^7 + x^6 + 1, additive", "x^7 + x^6 + 1", Scrambler::Type::Additive, "1111111"},
        {"PRBS7 (ITU O.150): x^7 + x^6 + 1, additive", "x^7 + x^6 + 1", Scrambler::Type::Additive, "1111111"},
        {"PRBS9: x^9 + x^5 + 1, additive", "x^9 + x^5 + 1", Scrambler::Type::Additive, "111111111"},
        {"PRBS15: x^15 + x^14 + 1, additive", "x^15 + x^14 + 1", Scrambler::Type::Additive, "111111111111111"},
        {"PRBS23: x^23 + x^18 + 1, additive", "x^23 + x^18 + 1", Scrambler::Type::Additive, "11111111111111111111111"},
        {"PRBS31: x^31 + x^28 + 1, additive", "x^31 + x^28 + 1", Scrambler::Type::Additive, "1111111111111111111111111111111"},
        {"ITU-T V.34 / V.32 (calling): x^23 + x^18 + 1, self-synchronizing", "x^23 + x^18 + 1",
         Scrambler::Type::Multiplicative, ""},
        {"ITU-T V.34 / V.32 (answering): x^23 + x^5 + 1, self-synchronizing", "x^23 + x^5 + 1",
         Scrambler::Type::Multiplicative, ""},
        {"64b/66b (10GBASE-R): x^58 + x^39 + 1, self-synchronizing", "x^58 + x^39 + 1",
         Scrambler::Type::Multiplicative, ""},
        {"ITU-T V.29 / V.27: x^7 + x^6 + 1, self-synchronizing", "x^7 + x^6 + 1", Scrambler::Type::Multiplicative, ""},
    };
    return presets;
}

struct ScramblerSetup {
    Polynomial polynomial;
    Scrambler::Type type;
    std::vector<std::uint8_t> seed;
};

std::optional<ScramblerSetup> scramblerSetup(const ParamValues& p, std::string* error) {
    const auto& presets = scramblerPresets();
    const auto index = static_cast<std::size_t>(std::clamp<std::int64_t>(p.integer("preset"), 0, static_cast<std::int64_t>(presets.size()) - 1));
    std::string polyText = p.text("polynomial");
    std::string seedText = p.text("seed");
    auto type = p.integer("type") == 1 ? Scrambler::Type::Multiplicative : Scrambler::Type::Additive;
    if (index > 0) {
        polyText = presets[index].polynomial;
        seedText = presets[index].seed;
        type = presets[index].type;
    }
    auto poly = parsePolynomial(polyText, error);
    if (!poly) {
        return std::nullopt;
    }
    if (type == Scrambler::Type::Multiplicative) {
        // Self-synchronizing: the register fills from the data itself, so no initial value is needed.
        return ScramblerSetup{*poly, type, std::vector<std::uint8_t>(poly->degree(), 0)};
    }
    auto seed = parseSeed(seedText, poly->degree(), error);
    if (!seed) {
        return std::nullopt;
    }
    return ScramblerSetup{*poly, type, *seed};
}

class ScramblerTool : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.scrambler", "Descrambler / Scrambler", "Channel Coding",
                "Removes (or applies) LFSR scrambling. Additive scramblers XOR the data with a free-running "
                "sequence and need the right seed; self-synchronizing ones recover by themselves after as many "
                "bits as the polynomial degree. Choose a standard or enter a polynomial."};
    }
    std::vector<ParamDef> params() const override {
        std::vector<std::string> names;
        for (const auto& pr : scramblerPresets()) {
            names.emplace_back(pr.name);
        }
        return {choice("preset", "Standard", names, 0, "A standard sets the polynomial, type and seed"),
                choice("mode", "Mode", {"Descramble", "Scramble"}),
                choice("type", "Type (custom)", {"Additive (synchronous)", "Multiplicative (self-synchronizing)"}),
                text("polynomial", "Polynomial (custom)", "x^7 + x^4 + 1",
                     "x^15 + x^14 + 1, or just the tap exponents: 15 14 0"),
                text("seed", "Seed (custom, additive only)", "1111111",
                     "Initial register of an additive scrambler, one bit per stage, most recent first (binary or 0x "
                     "hex). Empty = all zeros. Not used by self-synchronizing (multiplicative) scramblers."),
                boolean("perFrame", "Restart at every row (frame)", false,
                        "Reload the seed at the start of each row, e.g. when every packet is scrambled separately")};
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        std::string error;
        return scramblerSetup(p, &error) ? std::string() : error;
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const ScramblerSetup setup = *scramblerSetup(p, nullptr);
        Scrambler s(setup.polynomial, setup.type, p.integer("mode") == 0, setup.seed);
        const bool perFrame = p.flag("perFrame");
        BitReader r(in.source, in.begin, in.end);
        Progress progress{control};
        std::uint64_t restarts = 0;
        while (!r.atEnd()) {
            const BitPos pos = r.position();
            if (perFrame && pos > in.begin && pos >= in.frames.shift && (pos - in.frames.shift) % in.frames.rowBits == 0) {
                s.reset();
                ++restarts;
            }
            out.bits.writeBit(s.process(r.readBit()));
            if (!progress.step()) {
                return;
            }
        }
        std::ostringstream report;
        report << (p.integer("mode") == 0 ? "Descrambled " : "Scrambled ") << out.bits.bitCount() << " bits with "
               << formatPolynomial(setup.polynomial) << " ("
               << (setup.type == Scrambler::Type::Additive ? "additive" : "self-synchronizing") << ")";
        if (perFrame) {
            report << ", restarted at " << restarts << " rows";
        }
        out.report = report.str() + ".";
        out.outputName = p.integer("mode") == 0 ? "Descrambled" : "Scrambled";
    }
};

// ---- polynomial finder ------------------------------------------------------------------------------

// ---- descrambler search ------------------------------------------------------------------------------

/// Structure score helpers shared by the search tools: lower entropy = more structure.
double minByteEntropy(const std::vector<std::uint8_t>& bits) {
    double best = 8.0;
    for (unsigned off = 0; off < 8; ++off) {
        std::uint32_t hist[256] = {};
        std::uint64_t n = 0;
        for (std::size_t i = off; i + 8 <= bits.size(); i += 8) {
            unsigned v = 0;
            for (unsigned k = 0; k < 8; ++k) v = (v << 1) | bits[i + k];
            ++hist[v];
            ++n;
        }
        if (n == 0) continue;
        double h = 0;
        for (auto c : hist) {
            if (c) {
                const double p = double(c) / double(n);
                h -= p * std::log2(p);
            }
        }
        best = std::min(best, h);
    }
    return best;
}

/// Occurrences of `value`/`care` (at most 64 bits) at every bit position.
std::uint64_t countPattern(const std::vector<std::uint8_t>& bits, const std::vector<std::uint8_t>& value,
                           const std::vector<std::uint8_t>& care) {
    const std::size_t n = value.size();
    if (n == 0 || n > 64 || bits.size() < n) return 0;
    std::uint64_t want = 0, mask = 0, window = 0;
    for (std::size_t i = 0; i < n; ++i) {
        want = (want << 1) | (value[i] & care[i]);
        mask = (mask << 1) | care[i];
    }
    const std::uint64_t full = n == 64 ? ~0ull : (1ull << n) - 1;
    std::uint64_t count = 0;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        window = ((window << 1) | bits[i]) & full;
        if (i + 1 >= n && (window & mask) == want) ++count;
    }
    return count;
}

std::vector<std::uint8_t> readBitsVec(const ToolInput& in, BitPos from, std::uint64_t count) {
    std::vector<std::uint8_t> v(static_cast<std::size_t>(count));
    BitReader r(in.source, from, from + count);
    for (auto& b : v) b = r.readBit();
    return v;
}

class DescramblerSearchTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.descrambler_search", "Descrambler Search", "Channel Coding",
                "Tries every known scrambler (self-synchronizing; additive from the start of the data; additive restarted "
                "at every row) and ranks them: by how often the sync word appears in the output, or else by how much "
                "structure the output has (lowest 8-bit entropy). Opens the best result."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef pattern;
        pattern.id = "sync";
        pattern.label = "Sync word to look for (optional)";
        pattern.type = ParamDef::Type::Pattern;
        pattern.tooltip = "Up to 64 bits. Empty: rank by structure (entropy).";
        return {pattern,
                text("extra", "More polynomials to try (optional)", "",
                     "Comma separated, e.g. x^17 + x^14 + 1, 20 3 0 (tap exponents). Tried in all modes with an all-ones seed."),
                integer("sample", "Bits to test per candidate (kbit)", 512, 16, 100000),
                boolean("rows", "Also try additive scramblers restarted at every row", true)};
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> a, c;
        if (!v.text("sync").empty() && (!parseToolPattern(v.text("sync"), a, c) || a.size() > 64)) {
            return "The sync word must be up to 64 bits in binary or hex.";
        }
        return {};
    }

    struct Candidate {
        std::string name;
        Polynomial poly;
        Scrambler::Type type;
        std::vector<std::uint8_t> seed;
        int mode; ///< 0 = self-synchronizing, 1 = additive from the start, 2 = additive per row
        double score = 0;
        std::uint64_t syncs = 0;
        double entropy = 8;
    };

    static void apply(const Candidate& c, const ToolInput& in, BitPos from, std::uint64_t count, std::uint64_t rowBits,
                      const std::function<void(bool)>& sink) {
        Scrambler s(c.poly, c.type, true, c.seed);
        BitReader r(in.source, from, from + count);
        const RowGeometry& g = in.frames;
        while (!r.atEnd()) {
            const BitPos pos = r.position();
            if (c.mode == 2 && rowBits && pos >= g.shift && (pos - g.shift) % rowBits == 0) s.reset();
            sink(s.process(r.readBit()));
        }
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> syncValue, syncCare;
        const bool haveSync = !v.text("sync").empty() && parseToolPattern(v.text("sync"), syncValue, syncCare);
        std::vector<Candidate> cands;
        std::set<std::string> seen;
        auto add = [&](const std::string& name, const Polynomial& p, Scrambler::Type type, std::vector<std::uint8_t> seed) {
            if (type == Scrambler::Type::Multiplicative) {
                const std::string key = "m" + formatPolynomial(p);
                if (seen.insert(key).second) cands.push_back({name, p, type, std::vector<std::uint8_t>(p.degree(), 0), 0});
                return;
            }
            if (seed.size() != p.degree()) seed.assign(p.degree(), 1);
            const std::string key = "a" + formatPolynomial(p) + std::string(seed.begin(), seed.end());
            if (!seen.insert(key).second) return;
            cands.push_back({name, p, type, seed, 1});
            if (v.flag("rows")) cands.push_back({name, p, type, seed, 2});
        };
        for (std::size_t i = 1; i < scramblerPresets().size(); ++i) {
            const auto& pr = scramblerPresets()[i];
            const auto poly = parsePolynomial(pr.polynomial);
            if (!poly) continue;
            std::vector<std::uint8_t> seed;
            if (pr.type == Scrambler::Type::Additive) seed = *parseSeed(pr.seed, poly->degree());
            add(pr.name, *poly, pr.type, seed);
            // Any polynomial can be either kind: also try the other one.
            if (pr.type == Scrambler::Type::Additive) {
                add(formatPolynomial(*poly) + ", self-synchronizing", *poly, Scrambler::Type::Multiplicative, {});
            } else {
                add(formatPolynomial(*poly) + ", additive", *poly, Scrambler::Type::Additive, {});
            }
        }
        std::stringstream extra(v.text("extra"));
        for (std::string item; std::getline(extra, item, ',');) {
            if (const auto poly = parsePolynomial(item)) {
                add(formatPolynomial(*poly) + ", additive", *poly, Scrambler::Type::Additive, {});
                add(formatPolynomial(*poly) + ", self-synchronizing", *poly, Scrambler::Type::Multiplicative, {});
            }
        }
        const std::uint64_t sample = std::min<std::uint64_t>(in.end - in.begin, static_cast<std::uint64_t>(v.integer("sample", 512)) * 1024);
        const std::uint64_t rowBits = in.frames.rowBits;
        control.setTotal(cands.size() + 1);
        // The undescrambled input as a baseline.
        const auto raw = readBitsVec(in, in.begin, sample);
        const double rawEntropy = minByteEntropy(raw);
        const std::uint64_t rawSyncs = haveSync ? countPattern(raw, syncValue, syncCare) : 0;
        std::vector<std::uint8_t> buf;
        buf.reserve(sample);
        for (Candidate& c : cands) {
            if (control.cancelled()) return;
            buf.clear();
            apply(c, in, in.begin, sample, rowBits, [&](bool b) { buf.push_back(b); });
            c.entropy = minByteEntropy(buf);
            c.syncs = haveSync ? countPattern(buf, syncValue, syncCare) : 0;
            c.score = haveSync ? double(c.syncs) - c.entropy * 1e-3 : 8.0 - c.entropy;
            control.advance(1);
        }
        std::stable_sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
        static const char* modes[] = {"self-synchronizing", "additive, from the start", "additive, restarted every row"};
        std::ostringstream r;
        r << std::fixed << "Tested " << cands.size() << " candidates on " << sample << " bits. Without descrambling: entropy "
          << std::setprecision(3) << rawEntropy << " bits/byte";
        if (haveSync) r << ", sync word " << rawSyncs << "x";
        r << ".\n\n";
        for (std::size_t i = 0; i < cands.size() && i < 12; ++i) {
            const Candidate& c = cands[i];
            r << std::setw(2) << i + 1 << ". " << c.name << "\n     " << modes[c.mode] << ": entropy " << std::setprecision(3)
              << c.entropy;
            if (haveSync) r << ", sync word " << c.syncs << "x";
            r << '\n';
        }
        const Candidate& best = cands.front();
        const bool better = haveSync ? best.syncs > rawSyncs : best.entropy < rawEntropy - 0.05;
        if (!better) {
            r << "\nNo candidate is clearly better than the data as it is: the scrambler may be unknown (try Find Scrambler "
                 "Polynomial on a stretch of idle data), additive with an unknown phase, or the data is not scrambled.";
            out.report = r.str();
            return;
        }
        r << "\nOutput: the whole input descrambled with #1.";
        apply(best, in, in.begin, in.end - in.begin, rowBits, [&](bool b) { out.bits.writeBit(b); });
        out.outputName = "Descrambled";
        out.report = r.str();
    }
};

// ---- interleaver finder --------------------------------------------------------------------------------

class InterleaverSearchTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.interleaver_search", "Interleaver Finder", "Channel Coding",
                "Tries block interleavers (rows x columns, written by rows and read by columns) and convolutional "
                "(Forney) interleavers (branches x delay, as in DVB) and ranks the deinterleaved results by how often "
                "the sync word appears, or else by structure (lowest entropy). Opens the best one."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef pattern;
        pattern.id = "sync";
        pattern.label = "Sync word to look for (optional)";
        pattern.type = ParamDef::Type::Pattern;
        pattern.tooltip = "Up to 64 bits, e.g. 0x47 for MPEG-TS. Empty: rank by structure (entropy).";
        return {
            pattern,
            choice("kind", "Interleaver", {"Block", "Convolutional (Forney)", "Both"}, 2),
            integer("unit", "Symbol size (bits)", 1, 1, 64, "1 for bit interleavers, 8 for byte interleavers (DVB)."),
            integer("min", "Smallest rows / branches", 2, 2, 4096),
            integer("max", "Largest rows / branches", 64, 2, 4096),
            integer("min2", "Smallest columns / delay", 1, 1, 4096),
            integer("max2", "Largest columns / delay", 64, 1, 4096),
            integer("sample", "Bits to test per candidate (kbit)", 256, 8, 100000),
        };
    }
    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> a, c;
        if (!v.text("sync").empty() && (!parseToolPattern(v.text("sync"), a, c) || a.size() > 64)) {
            return "The sync word must be up to 64 bits in binary or hex.";
        }
        if (v.integer("min") > v.integer("max") || v.integer("min2") > v.integer("max2")) return "Check the ranges.";
        const double combos = double(v.integer("max") - v.integer("min") + 1) * double(v.integer("max2") - v.integer("min2") + 1);
        if (combos > 200000) return "Too many combinations: narrow the ranges.";
        return {};
    }

    /// Deinterleaves `in` (symbols of `unit` bits). Block: rows x cols per block (whole blocks only).
    /// Convolutional: branch j delayed by (B - 1 - j) * M symbols-per-branch.
    static void deinterleave(const std::vector<std::uint8_t>& in, unsigned unit, bool block, std::uint64_t a,
                             std::uint64_t b, std::vector<std::uint8_t>& out) {
        const std::uint64_t symbols = in.size() / unit;
        out.clear();
        if (block) {
            const std::uint64_t size = a * b, blocks = symbols / size;
            out.resize(blocks * size * unit);
            for (std::uint64_t k = 0; k < blocks; ++k) {
                const std::uint64_t base = k * size;
                for (std::uint64_t r = 0; r < a; ++r) {
                    for (std::uint64_t c = 0; c < b; ++c) {
                        const std::uint64_t src = (base + c * a + r) * unit, dst = (base + r * b + c) * unit;
                        for (unsigned u = 0; u < unit; ++u) out[dst + u] = in[src + u];
                    }
                }
            }
        } else {
            out.assign(symbols * unit, 0);
            for (std::uint64_t n = 0; n < symbols; ++n) {
                const std::uint64_t j = n % a;
                const std::uint64_t delay = (a - 1 - j) * b * a;
                if (n < delay) continue;
                for (unsigned u = 0; u < unit; ++u) out[n * unit + u] = in[(n - delay) * unit + u];
            }
        }
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> sv, sc;
        const bool haveSync = !v.text("sync").empty() && parseToolPattern(v.text("sync"), sv, sc);
        const auto unit = static_cast<unsigned>(v.integer("unit", 1));
        const auto kind = v.integer("kind", 2);
        const auto a0 = static_cast<std::uint64_t>(v.integer("min", 2)), a1 = static_cast<std::uint64_t>(v.integer("max", 64));
        const auto b0 = static_cast<std::uint64_t>(v.integer("min2", 1)), b1 = static_cast<std::uint64_t>(v.integer("max2", 64));
        const std::uint64_t sample = std::min<std::uint64_t>(in.end - in.begin, static_cast<std::uint64_t>(v.integer("sample", 256)) * 1024);
        const auto data = readBitsVec(in, in.begin, sample);
        struct Result {
            bool block;
            std::uint64_t a, b;
            double entropy;
            std::uint64_t syncs;
            double score;
        };
        std::vector<Result> results;
        const double rawEntropy = minByteEntropy(data);
        const std::uint64_t rawSyncs = haveSync ? countPattern(data, sv, sc) : 0;
        std::vector<std::uint8_t> buf;
        control.setTotal((a1 - a0 + 1) * (b1 - b0 + 1) * (kind == 2 ? 2 : 1));
        for (int k = 0; k < 2; ++k) {
            const bool block = k == 0;
            if ((block && kind == 1) || (!block && kind == 0)) continue;
            for (std::uint64_t a = a0; a <= a1; ++a) {
                for (std::uint64_t b = b0; b <= b1; ++b) {
                    control.advance(1);
                    if (control.cancelled()) return;
                    if (block && a * b * unit * 2 > sample) continue; // need at least two blocks
                    if (!block && (a - 1) * b * a * unit * 2 > sample) continue;
                    deinterleave(data, unit, block, a, b, buf);
                    if (!block) buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>((a - 1) * b * a * unit));
                    Result r{block, a, b, minByteEntropy(buf), haveSync ? countPattern(buf, sv, sc) : 0, 0};
                    // Sync counts are compared per bit tested (candidates keep different amounts of data).
                    r.score = haveSync ? double(r.syncs) / std::max<double>(1, double(buf.size())) * 1e6 - r.entropy * 1e-3
                                       : 8.0 - r.entropy;
                    results.push_back(r);
                }
            }
        }
        if (results.empty()) {
            out.report = "Not enough data for these sizes: select more data or lower the ranges.";
            return;
        }
        std::stable_sort(results.begin(), results.end(), [](const Result& x, const Result& y) { return x.score > y.score; });
        std::ostringstream r;
        r << std::fixed << "Tested " << results.size() << " interleavers on " << sample << " bits (" << unit
          << "-bit symbols). Without deinterleaving: entropy " << std::setprecision(3) << rawEntropy;
        if (haveSync) r << ", sync word " << rawSyncs << "x";
        r << ".\n\n";
        for (std::size_t i = 0; i < results.size() && i < 12; ++i) {
            const Result& x = results[i];
            r << std::setw(2) << i + 1 << ". " << (x.block ? "block " : "convolutional ") << x.a
              << (x.block ? " rows x " : " branches x delay ") << x.b << (x.block ? " columns" : "") << ": entropy "
              << std::setprecision(3) << x.entropy;
            if (haveSync) r << ", sync word " << x.syncs << "x";
            r << '\n';
        }
        const Result& best = results.front();
        const bool better = haveSync ? best.syncs > rawSyncs : best.entropy < rawEntropy - 0.05;
        if (!better) {
            r << "\nNo interleaver is clearly better than the data as it is.";
            out.report = r.str();
            return;
        }
        // Output: the whole input deinterleaved with the best candidate.
        const auto all = readBitsVec(in, in.begin, in.end - in.begin);
        deinterleave(all, unit, best.block, best.a, best.b, buf);
        for (auto bit : buf) out.bits.writeBit(bit != 0);
        if (best.block) out.rowBits = best.a * best.b * unit;
        out.outputName = "Deinterleaved";
        r << "\nOutput: the whole input deinterleaved with #1"
          << (best.block ? "." : " (the first symbols are zeros until the delay lines fill).");
        out.report = r.str();
    }
};

class FindPolynomialTool : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.find_polynomial", "Find Scrambler Polynomial", "Channel Coding",
                "Finds the shortest LFSR that generates the input bits (Berlekamp-Massey). Select a scrambling "
                "sequence, for example scrambled idle/zero data or a PRBS test pattern, and run this to get the "
                "polynomial and the seed for the descrambler."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("bits", "Analyze the first N bits", 4096, 32, 200000,
                        "Needs at least twice the polynomial degree; more bits give more confidence")};
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        std::vector<std::uint8_t> seq;
        BitReader r(in.source, in.begin, in.end);
        const auto limit = static_cast<std::size_t>(p.integer("bits"));
        while (!r.atEnd() && seq.size() < limit) {
            seq.push_back(r.readBit());
        }
        control.advance(seq.size());
        const LfsrFit fit = berlekampMassey(seq);
        std::ostringstream report;
        const unsigned L = fit.complexity;
        if (seq.size() < 32) {
            out.report = "Select at least 32 bits.";
            return;
        }
        if (L == 0) {
            out.report = "The input is all zeros: no scrambling sequence to analyze.";
            return;
        }
        if (2 * static_cast<std::size_t>(L) + 16 > seq.size() || L > 64) {
            report << "No short LFSR found: the linear complexity is " << L << " for " << seq.size()
                   << " bits, which is what random-looking data gives.\n\n"
                   << "Select a stretch where the data before scrambling was constant (idle, padding, zeros), "
                   << "or analyze more bits.";
            out.report = report.str();
            return;
        }
        // Seed that reproduces the sequence from the first analyzed bit: run the recurrence backwards.
        // s_{k-L} = s_k xor sum_{i<L} c_i s_{k-i}, needs the x^L tap (always present for complexity L).
        std::vector<std::uint8_t> before(L); // s_{-1} .. s_{-L}
        auto at = [&](long long k) -> std::uint8_t {
            if (k >= 0) {
                return seq[static_cast<std::size_t>(k)];
            }
            return before[static_cast<std::size_t>(-k - 1)];
        };
        for (long long k = static_cast<long long>(L) - 1; k >= 0; --k) {
            // compute s_{k-L}
            std::uint8_t v = at(k);
            for (unsigned tap : fit.polynomial.taps) {
                if (tap < L) {
                    v ^= at(k - static_cast<long long>(tap));
                }
            }
            before[static_cast<std::size_t>(L - 1 - static_cast<unsigned>(k))] = v;
        }
        std::string seed;
        for (unsigned i = 0; i < L; ++i) {
            seed += static_cast<char>('0' + before[i]);
        }
        report << "Found an LFSR of degree " << L << " (checked on " << seq.size() << " bits):\n\n"
               << "    " << formatPolynomial(fit.polynomial) << "\n\n"
               << "To descramble from the first analyzed bit with Descrambler / Scrambler (Custom, Additive), use\n"
               << "    seed " << seed << "\n\n"
               << "If the data is self-synchronizing scrambled, use the same polynomial with the "
               << "Multiplicative type (no seed needed).";
        out.report = report.str();
    }
};

// ---- convolutional codes ----------------------------------------------------------------------------

struct CodePreset {
    const char* name;
    const char* generators;
    const char* puncture;
    const char* invert;
};

const std::vector<CodePreset>& codePresets() {
    static const std::vector<CodePreset> presets = {
        {"Custom (use the fields below)", "", "", ""},
        {"K=7 rate 1/2 (171, 133): NASA / CCSDS / DVB", "171,133", "", ""},
        {"K=7 rate 1/2 (133, 171): IEEE 802.11", "133,171", "", ""},
        {"K=7 rate 1/2 CCSDS with inverted G2 (171, 133)", "171,133", "", "01"},
        {"K=7 rate 2/3 punctured (DVB-S)", "171,133", "10,11", ""},
        {"K=7 rate 3/4 punctured (DVB-S)", "171,133", "101,110", ""},
        {"K=7 rate 5/6 punctured (DVB-S)", "171,133", "10101,11010", ""},
        {"K=7 rate 7/8 punctured (DVB-S)", "171,133", "1000101,1111010", ""},
        {"K=5 rate 1/2 (23, 33): GSM", "23,33", "", ""},
        {"K=9 rate 1/2 (561, 753): 3GPP", "561,753", "", ""},
        {"K=9 rate 1/3 (557, 663, 711): 3GPP", "557,663,711", "", ""},
        {"K=7 rate 1/3 (133, 171, 165): LTE (not tail-biting)", "133,171,165", "", ""},
    };
    return presets;
}

std::vector<ParamDef> codeParams() {
    std::vector<std::string> names;
    for (const auto& c : codePresets()) {
        names.emplace_back(c.name);
    }
    return {choice("preset", "Code", names, 1, "A standard code sets the generators, puncturing and inversion"),
            text("generators", "Generators, octal (custom)", "171, 133",
                 "One octal number per output, most significant bit = current input"),
            text("puncture", "Puncturing (custom)", "",
                 "One row of 1 (sent) and 0 (removed) per generator, e.g. 101, 110 for rate 3/4. Empty = none."),
            text("invert", "Inverted outputs (custom)", "", "One digit per generator, e.g. 01 inverts the second")};
}

std::optional<ConvCode> codeFrom(const ParamValues& p, std::string* error) {
    const auto& presets = codePresets();
    const auto index = static_cast<std::size_t>(std::clamp<std::int64_t>(p.integer("preset"), 0, static_cast<std::int64_t>(presets.size()) - 1));
    if (index > 0) {
        return parseCode(presets[index].generators, presets[index].puncture, presets[index].invert, error);
    }
    return parseCode(p.text("generators"), p.text("puncture"), p.text("invert"), error);
}

std::string describe(const ConvCode& c) {
    std::ostringstream s;
    s << "K=" << c.K << ", generators ";
    for (unsigned g = 0; g < c.n(); ++g) {
        s << (g ? "," : "") << std::oct << c.generators[g] << std::dec;
    }
    if (!c.puncture.empty()) {
        s << ", punctured rate " << c.period() << "/" << c.symbolsPerPeriod();
    } else {
        s << ", rate 1/" << c.n();
    }
    return s.str();
}

class ConvEncodeTool : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.conv_encode", "Convolutional Encode", "Channel Coding",
                "Encodes the input with a convolutional code (with optional puncturing). Useful to test the "
                "Viterbi decoder or to re-create a coded stream."};
    }
    std::vector<ParamDef> params() const override {
        auto p = codeParams();
        p.push_back(boolean("terminate", "Add tail bits (K-1 zeros)", false, "Flushes the encoder back to state 0"));
        return p;
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        std::string error;
        return codeFrom(p, &error) ? std::string() : error;
    }
    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const ConvCode code = *codeFrom(p, nullptr);
        ConvEncoder enc(code);
        BitReader r(in.source, in.begin, in.end);
        Progress progress{control};
        std::vector<std::uint8_t> sym;
        auto feed = [&](bool b) {
            sym.clear();
            enc.encode(b, sym);
            for (auto s : sym) {
                out.bits.writeBit(s != 0);
            }
        };
        while (!r.atEnd()) {
            feed(r.readBit());
            if (!progress.step()) {
                return;
            }
        }
        if (p.flag("terminate")) {
            for (unsigned i = 0; i + 1 < code.K; ++i) {
                feed(false);
            }
        }
        out.report = "Encoded " + std::to_string(in.end - in.begin) + " bits into " + std::to_string(out.bits.bitCount()) +
                     " coded bits (" + describe(code) + ").";
        out.outputName = "Encoded";
    }
};

class ViterbiTool : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.viterbi", "Viterbi Decode", "Channel Coding",
                "Decodes a convolutional code with the Viterbi algorithm. The report estimates how many coded bits "
                "were wrong; a low error rate means the code and alignment are right."};
    }
    std::vector<ParamDef> params() const override {
        auto p = codeParams();
        p.push_back(choice("input", "Input format", {"Hard bits (1 bit per coded bit)", "Soft, 8-bit unsigned (0 = surely 0, 255 = surely 1)",
                                              "Soft, 8-bit signed (-127 = surely 0, +127 = surely 1)"}));
        p.push_back(boolean("align", "Find the alignment automatically", true,
                            "Tries every starting position within one code period and keeps the one with the fewest errors"));
        p.push_back(integer("skip", "Skip coded bits at the start", 0, 0, 10000,
                            "Used when automatic alignment is off"));
        p.push_back(choice("start", "Encoder start", {"Started in state 0", "Unknown state"}));
        p.push_back(boolean("terminated", "Ends with tail bits (drop the last K-1 bits)", false));
        p.push_back(integer("traceback", "Traceback depth (0 = automatic)", 0, 0, 10000));
        return p;
    }
    std::string validate(const ParamValues& p, const ToolInput&) const override {
        std::string error;
        return codeFrom(p, &error) ? std::string() : error;
    }

    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const ConvCode code = *codeFrom(p, nullptr);
        const int inputKind = static_cast<int>(p.integer("input"));
        const unsigned symBits = inputKind == 0 ? 1 : 8;
        const std::uint64_t symbols = (in.end - in.begin) / symBits;
        auto symbolAt = [&](std::uint64_t i) -> std::uint8_t {
            const BitPos pos = in.begin + i * symBits;
            if (inputKind == 0) {
                return readBit(in.source, pos) ? 1 : 0;
            }
            const auto v = static_cast<std::uint8_t>(readBits(in.source, pos, 8));
            if (inputKind == 2) {
                return static_cast<std::uint8_t>(std::clamp(static_cast<int>(static_cast<std::int8_t>(v)) + 128, 0, 255));
            }
            return v;
        };
        auto hardOf = [&](std::uint8_t s) -> std::uint8_t { return inputKind == 0 ? s : (s >= 128 ? 1 : 0); };

        ViterbiDecoder::Options options;
        options.soft = inputKind != 0;
        options.startInZero = p.integer("start") == 0;
        options.traceback = static_cast<unsigned>(p.integer("traceback"));

        // Decodes symbols [skip, skip + count) and counts re-encoding mismatches.
        auto decode = [&](std::uint64_t skip, std::uint64_t count, std::vector<std::uint8_t>* keep, bool finishTerminated,
                          std::uint64_t& errors, std::uint64_t& compared) {
            ViterbiDecoder dec(code, options);
            ConvEncoder enc(code);
            std::vector<std::uint8_t> bits, coded;
            std::uint64_t received = skip; // next received symbol to compare with re-encoded output
            errors = compared = 0;
            auto check = [&](std::size_t from) {
                for (std::size_t i = from; i < bits.size(); ++i) {
                    coded.clear();
                    enc.encode(bits[i] != 0, coded);
                    for (auto c : coded) {
                        if (received < skip + count) {
                            errors += c != hardOf(symbolAt(received));
                            ++compared;
                        }
                        ++received;
                    }
                }
            };
            Progress progress{control};
            for (std::uint64_t i = skip; i < skip + count; ++i) {
                const std::size_t before = bits.size();
                dec.push(symbolAt(i), bits);
                if (bits.size() != before) {
                    check(before);
                    if (keep) {
                        for (std::size_t k = before; k < bits.size(); ++k) {
                            out.bits.writeBit(bits[k] != 0);
                        }
                    }
                    bits.clear();
                }
                if (keep && !progress.step(symBits)) {
                    return false;
                }
            }
            const std::size_t before = bits.size();
            dec.finish(bits, finishTerminated);
            check(before);
            if (keep) {
                for (std::size_t k = before; k < bits.size(); ++k) {
                    out.bits.writeBit(bits[k] != 0);
                }
            }
            return true;
        };

        std::ostringstream report;
        std::uint64_t skip = static_cast<std::uint64_t>(p.integer("skip"));
        if (p.flag("align")) {
            const std::uint64_t period = code.symbolsPerPeriod();
            const std::uint64_t trial = std::min<std::uint64_t>(symbols, 20000);
            double bestRate = 2;
            report << "Alignment trials (coded bits skipped: error rate):\n";
            for (std::uint64_t s = 0; s < period && s < symbols; ++s) {
                std::uint64_t errors = 0, compared = 0;
                decode(s, trial - std::min(trial, s), nullptr, false, errors, compared);
                const double rate = compared ? static_cast<double>(errors) / static_cast<double>(compared) : 1.0;
                report << "  " << s << ": " << std::fixed << std::setprecision(4) << rate << "\n";
                if (rate < bestRate) {
                    bestRate = rate;
                    skip = s;
                }
                if (control.cancelled()) {
                    return;
                }
            }
            report << "Using " << skip << ".\n\n";
        }
        if (skip >= symbols) {
            out.report = "Not enough input after skipping " + std::to_string(skip) + " coded bits.";
            return;
        }
        std::uint64_t errors = 0, compared = 0;
        std::vector<std::uint8_t> sink;
        if (!decode(skip, symbols - skip, &sink, p.flag("terminated"), errors, compared)) {
            return;
        }
        const double ber = compared ? static_cast<double>(errors) / static_cast<double>(compared) : 0.0;
        report << "Decoded " << out.bits.bitCount() << " bits (" << describe(code) << ").\n"
               << "Coded bits that disagree with the re-encoded result: " << errors << " of " << compared << " ("
               << std::scientific << std::setprecision(2) << ber << ").\n";
        if (ber > 0.15) {
            report << "\nThis is high: the code, the alignment, the bit order or an inversion is probably wrong.";
        } else if (errors == 0) {
            report << "\nNo errors: the input was received without corruption.";
        } else {
            report << "\nThe decoder corrected these errors (if they were not too dense).";
        }
        out.report = report.str();
        out.outputName = "Viterbi decoded";
    }
};

// ---- rank analysis ----------------------------------------------------------------------------------

std::uint64_t reverse64(std::uint64_t v) {
    v = ((v >> 1) & 0x5555555555555555ull) | ((v & 0x5555555555555555ull) << 1);
    v = ((v >> 2) & 0x3333333333333333ull) | ((v & 0x3333333333333333ull) << 2);
    v = ((v >> 4) & 0x0F0F0F0F0F0F0F0Full) | ((v & 0x0F0F0F0F0F0F0F0Full) << 4);
    v = ((v >> 8) & 0x00FF00FF00FF00FFull) | ((v & 0x00FF00FF00FF00FFull) << 8);
    v = ((v >> 16) & 0x0000FFFF0000FFFFull) | ((v & 0x0000FFFF0000FFFFull) << 16);
    return (v >> 32) | (v << 32);
}

class RankTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.rank", "Rank Analysis (Gaussian Elimination)", "Analysis",
                "Treats every row as a row of a binary matrix and eliminates over GF(2). Column elimination (default): "
                "from left to right, each column has the earlier independent columns XORed into it, so a column that "
                "is a combination of earlier columns (a parity or copied bit) becomes all zeros; the pivot rows are "
                "moved to the top, so independent column k has its 1 on row k and only zeros above it (lower "
                "triangular). Row elimination: the classic row echelon form (upper triangular) with row operations. "
                "Columns never move. Select a Columns block to use only those bits."};
    }
    std::vector<ParamDef> params() const override {
        return {choice("form", "Form",
                       {"Column elimination: dependent columns become zero, pivots on the diagonal, zeros above",
                        "Row elimination: row echelon form, zeros below the pivots"}),
                integer("first", "First column (bit in the row)", 1, 1, 1 << 20,
                        "Counts from 1. Ignored when a Columns block is selected"),
                integer("count", "Number of columns (0 = to the end of the row)", 0, 0, 65536,
                        "Ignored when a Columns block is selected"),
                integer("maxRows", "Use at most this many rows", 100000, 1, 100000000),
                choice("zeros", "Other rows", {"Show them after the pivot rows", "Leave them out"},
                       0, "Column elimination: the rows that hold no pivot. Row elimination: the rows that became zero.")};
    }
    std::string validate(const ParamValues& p, const ToolInput& in) const override {
        const std::uint64_t first = in.columnBits ? in.columnFirst : static_cast<std::uint64_t>(p.integer("first", 1)) - 1;
        if (first >= in.frames.rowBits) {
            return "The first column is beyond the row width (" + std::to_string(in.frames.rowBits) + " bits).";
        }
        return {};
    }

    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const RowGeometry& g = in.frames;
        std::uint64_t first = static_cast<std::uint64_t>(std::max<std::int64_t>(1, p.integer("first", 1))) - 1;
        std::uint64_t count = static_cast<std::uint64_t>(p.integer("count"));
        if (in.columnBits) {
            first = in.columnFirst;
            count = in.columnBits;
        }
        if (count == 0 || first + count > g.rowBits) {
            count = g.rowBits - first;
        }
        std::uint64_t frame = g.rowOf(in.begin);
        if (g.rowStart(frame) < in.begin) {
            ++frame;
        }
        const auto maxRows = static_cast<std::uint64_t>(p.integer("maxRows"));
        const std::string bitsText = ", bits " + std::to_string(first + in.indexBase) + "-" + std::to_string(first + count - 1 + in.indexBase);
        if (p.integer("form") == 0) {
            columnElimination(in, frame, first, count, maxRows, p.integer("zeros") == 0, bitsText, out, control);
        } else {
            rowElimination(in, frame, first, count, maxRows, p.integer("zeros") == 0, bitsText, out, control);
        }
    }

private:
    /// Column operations: column j ^= column p for every earlier independent column p with a 1 at p's pivot row.
    static void columnElimination(const ToolInput& in, std::uint64_t frame, std::uint64_t first, std::uint64_t count,
                                  std::uint64_t maxRows, bool otherRows, const std::string& bitsText, ToolOutput& out,
                                  JobControl& control) {
        const RowGeometry& g = in.frames;
        std::uint64_t rows = 0;
        while (rows < maxRows && g.rowStart(frame + rows) + first + count <= in.end) ++rows;
        if (rows == 0) {
            out.report = "No complete rows in the input.";
            return;
        }
        // The matrix by columns: column c is a bit set over the rows.
        const std::size_t words = static_cast<std::size_t>((rows + 63) / 64);
        std::vector<std::vector<std::uint64_t>> col(static_cast<std::size_t>(count), std::vector<std::uint64_t>(words, 0));
        control.setTotal(rows + count);
        for (std::uint64_t r = 0; r < rows; ++r) {
            const BitPos start = g.rowStart(frame + r) + first;
            for (std::uint64_t c = 0; c < count; c += 64) {
                const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, count - c));
                const std::uint64_t v = readBits(in.source, start + c, n);
                for (unsigned k = 0; k < n; ++k) {
                    if ((v >> (n - 1 - k)) & 1u) col[static_cast<std::size_t>(c + k)][r >> 6] |= std::uint64_t{1} << (r & 63);
                }
            }
            if ((r & 0xFFF) == 0xFFF) {
                control.advance(0x1000);
                if (control.cancelled()) return;
            }
        }
        control.advance(rows & 0xFFF);
        auto bit = [](const std::vector<std::uint64_t>& v, std::uint64_t r) { return (v[r >> 6] >> (r & 63)) & 1u; };
        std::vector<std::uint64_t> pivotRow;  // of each independent column, in column order
        std::vector<std::size_t> pivotCol;
        std::vector<bool> isPivotRow(rows, false);
        for (std::size_t j = 0; j < col.size(); ++j) {
            auto& cj = col[j];
            // Earlier pivot columns are already zero at the pivot rows before theirs, so one pass in order clears
            // every earlier pivot row of column j.
            for (std::size_t k = 0; k < pivotRow.size(); ++k) {
                if (bit(cj, pivotRow[k])) {
                    const auto& cp = col[pivotCol[k]];
                    for (std::size_t w = 0; w < words; ++w) cj[w] ^= cp[w];
                }
            }
            for (std::size_t w = 0; w < words; ++w) {
                if (cj[w]) {
                    const std::uint64_t r = w * 64 + static_cast<unsigned>(std::countr_zero(cj[w])); // first 1: not a pivot row yet
                    pivotRow.push_back(r);
                    pivotCol.push_back(j);
                    isPivotRow[r] = true;
                    break;
                }
            }
            control.advance(1);
            if (control.cancelled()) return;
        }
        // Pivot rows first (in column order), then the other rows in their order.
        auto writeRow = [&](std::uint64_t r) {
            for (std::size_t c = 0; c < col.size(); ++c) out.bits.writeBit(bit(col[c], r) != 0);
        };
        for (std::uint64_t r : pivotRow) writeRow(r);
        if (otherRows) {
            for (std::uint64_t r = 0; r < rows; ++r) {
                if (!isPivotRow[r]) writeRow(r);
            }
        }
        out.rowBits = count;
        out.outputName = "Column elimination, rank " + std::to_string(pivotRow.size()) + " of " + std::to_string(count) +
                         " columns (" + std::to_string(count - pivotRow.size()) + " zero)" + bitsText;
    }

    static void rowElimination(const ToolInput& in, std::uint64_t frame, std::uint64_t first, std::uint64_t count,
                               std::uint64_t maxRows, bool zeroRows, const std::string& bitsText, ToolOutput& out,
                               JobControl& control) {
        const RowGeometry& g = in.frames;
        const std::size_t columns = static_cast<std::size_t>(count);
        Gf2Elimination elim(columns);
        control.setTotal(std::min<std::uint64_t>(maxRows, g.rowCount() > frame ? g.rowCount() - frame : 0));
        std::vector<std::uint64_t> row(elim.words());
        std::uint64_t rows = 0;
        for (; rows < maxRows && g.rowStart(frame) + first + count <= in.end; ++frame) {
            ++rows;
            if ((rows & 0x3FF) == 0) {
                control.advance(0x400);
                if (control.cancelled()) {
                    return;
                }
            }
            if (elim.fullRank()) {
                continue; // every further row reduces to zero: just count it
            }
            std::fill(row.begin(), row.end(), 0);
            // Copy the bits, first bit -> lowest matrix column.
            const BitPos start = g.rowStart(frame) + first;
            for (std::uint64_t c = 0; c < count; c += 64) {
                const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, count - c));
                const std::uint64_t v = reverse64(readBits(in.source, start + c, n) << (64 - n)); // bit 0 = first
                row[c / 64] |= v;
            }
            elim.addRow(row.data());
        }
        control.advance(rows & 0x3FF);
        if (rows == 0) {
            out.report = "No complete rows in the input.";
            return;
        }
        // Upper triangular form: the echelon rows in pivot order, then the rows that became zero.
        const auto echelon = elim.echelonRows();
        for (const std::uint64_t* r : echelon) {
            for (std::size_t c = 0; c < columns; ++c) {
                out.bits.writeBit((r[c / 64] >> (c % 64)) & 1u);
            }
        }
        if (zeroRows) {
            for (std::uint64_t k = echelon.size(); k < rows; ++k) {
                for (std::size_t c = 0; c < columns; c += 64) {
                    out.bits.writeBits(0, static_cast<unsigned>(std::min<std::size_t>(64, columns - c)));
                }
            }
        }
        out.rowBits = count;
        out.outputName = "Upper triangular, rank " + std::to_string(elim.rank()) + " of " + std::to_string(count) + " columns" + bitsText;
    }
};
} // namespace

void registerEccTools(ToolSink& sink);      // EccTools.cpp
void registerAnalysisTools(ToolSink& sink); // AnalysisTools.cpp

BD_PLUGIN_EXPORT int bitdigger_plugin_api_version() {
    return kPluginApiVersion;
}

BD_PLUGIN_EXPORT void bitdigger_register_tools(ToolSink& sink) {
    sink.add(std::make_unique<ScramblerTool>());
    sink.add(std::make_unique<DescramblerSearchTool>());
    sink.add(std::make_unique<InterleaverSearchTool>());
    sink.add(std::make_unique<FindPolynomialTool>());
    sink.add(std::make_unique<ConvEncodeTool>());
    sink.add(std::make_unique<ViterbiTool>());
    sink.add(std::make_unique<RankTool>());
    registerEccTools(sink);
    registerAnalysisTools(sink);
}
