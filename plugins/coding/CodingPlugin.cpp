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
#include <map>
#include <random>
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
                "at every row), finds the seed or phase of additive scramblers, and can search unknown sparse polynomials. "
                "Ranks the results by how often the sync word appears in the output, or else by how much structure it has "
                "(lowest 8-bit entropy, also after differential decoding). Opens the best result."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef pattern;
        pattern.id = "sync";
        pattern.label = "Sync word to look for (optional)";
        pattern.type = ParamDef::Type::Pattern;
        pattern.tooltip = "Up to 64 bits. Empty: rank by structure (entropy).";
        return {pattern,
                text("extra", "More polynomials to try (optional)", "",
                     "Comma separated, e.g. x^17 + x^14 + 1, 20 3 0 (tap exponents). Tried in all modes."),
                integer("sample", "Bits to test per candidate (kbit)", 512, 16, 100000),
                boolean("rows", "Also try additive scramblers restarted at every row", true,
                        "Uses the tab's column width as the frame length and its shift as the frame start."),
                integer("skip", "Unscrambled bits at the start of each row", 0, 0, 65536,
                        "For formats whose sync word is sent in the clear and the scrambler restarts after it, "
                        "e.g. 32 for the CCSDS sync marker."),
                boolean("seeds", "Search the seed / phase of additive scramblers", true,
                        "Assumes some stretch of the data before scrambling was constant (zeros, ones, 0101...): "
                        "each such stretch gives the generator's phase, and the phase found most often wins."),
                integer("exhaustive", "Also try every seed up to degree", 12, 0, 18,
                        "Additive scramblers of this degree or less are tried with all 2^n - 1 seeds (also when no "
                        "stretch of the data was constant). 0 = off. Each degree more doubles the time."),
                choice("search", "Search unknown polynomials", {"Off", "Trinomials x^n + x^k + 1", "Trinomials and pentanomials"}, 0,
                       "Tests every sparse polynomial up to the degree below, without knowing the seed: a "
                       "self-synchronizing descrambler with the right polynomial cancels an additive scrambler at any "
                       "phase, and undoes a self-synchronizing one."),
                integer("degree", "Search up to degree", 24, 2, 64, "Pentanomials: up to degree 24 at most."),
                boolean("diff", "Also check the differentially decoded output", true,
                        "Data that was differentially encoded (or a repeated pattern with as many ones as zeros) shows its "
                        "structure only after differential decoding (a change = 1). The better of the two counts, and the "
                        "output is decoded too when that is better.")};
    }
    std::string validate(const ParamValues& v, const ToolInput& in) const override {
        std::vector<std::uint8_t> a, c;
        if (!v.text("sync").empty() && (!parseToolPattern(v.text("sync"), a, c) || a.size() > 64)) {
            return "The sync word must be up to 64 bits in binary or hex.";
        }
        if (v.integer("skip", 0) > 0 && in.frames.rowBits > 0 && static_cast<std::uint64_t>(v.integer("skip", 0)) >= in.frames.rowBits)
            return "The unscrambled bits must be fewer than the row width.";
        if (v.integer("search", 0) == 2 && v.integer("degree", 24) > 24) return "Pentanomials: search up to degree 24 at most.";
        return {};
    }

    struct Structure {
        double entropy = 8, diffEntropy = 8;
        std::uint64_t syncs = 0, diffSyncs = 0;
    };

    struct Candidate {
        std::string name;
        Polynomial poly;
        Scrambler::Type type;
        std::uint64_t seed = 0; ///< additive: the register at the start (mode 1) or at every restart (mode 2)
        int mode = 0;           ///< 0 = self-synchronizing, 1 = additive from the start, 2 = additive per row
        std::string how;        ///< how the seed was found
        Structure st;
        double score = 0;
        bool diff = false; ///< the differentially decoded output is the better one
    };
    static Candidate make(std::string name, Polynomial p, Scrambler::Type type, std::uint64_t seed, int mode, std::string how) {
        Candidate c;
        c.name = std::move(name);
        c.poly = std::move(p);
        c.type = type;
        c.seed = seed;
        c.mode = mode;
        c.how = std::move(how);
        return c;
    }

    struct Setup {
        std::vector<std::uint8_t> syncValue, syncCare;
        bool haveSync = false, useDiff = true;
        std::uint64_t rowBits = 0, shift = 0, skip = 0;
    };

    static std::vector<std::uint8_t> differential(const std::vector<std::uint8_t>& bits) {
        std::vector<std::uint8_t> d(bits.size());
        for (std::size_t i = 0; i < bits.size(); ++i) d[i] = static_cast<std::uint8_t>(bits[i] ^ (i ? bits[i - 1] : 0));
        return d;
    }

    static Structure measure(const std::vector<std::uint8_t>& bits, const Setup& s) {
        Structure st;
        st.entropy = minByteEntropy(bits);
        if (s.haveSync) st.syncs = countPattern(bits, s.syncValue, s.syncCare);
        if (s.useDiff) {
            const auto d = differential(bits);
            st.diffEntropy = minByteEntropy(d);
            if (s.haveSync) st.diffSyncs = countPattern(d, s.syncValue, s.syncCare);
        }
        return st;
    }

    /// Sync hits (else 8 - entropy), taking the differentially decoded output when it is better.
    static double scoreOf(const Structure& st, const Setup& s, bool* diff) {
        bool d = false;
        if (s.useDiff) d = s.haveSync ? st.diffSyncs > st.syncs : st.diffEntropy < st.entropy - 0.05;
        if (diff) *diff = d;
        const double e = d ? st.diffEntropy : st.entropy;
        return s.haveSync ? double(d ? st.diffSyncs : st.syncs) - e * 1e-3 : 8.0 - e;
    }

    /// Descrambles bits [from, from + count) with c; rows (mode 2) restart after `skip` clear bits.
    static void apply(const Candidate& c, const ToolInput& in, BitPos from, std::uint64_t count, const Setup& s,
                      const std::function<void(bool)>& sink) {
        Scrambler sc(c.poly, c.type, true, c.type == Scrambler::Type::Additive ? seedFromRegister(c.seed, c.poly.degree())
                                                                                : std::vector<std::uint8_t>(c.poly.degree(), 0));
        BitReader r(in.source, from, from + count);
        while (!r.atEnd()) {
            const BitPos pos = r.position();
            const bool bit = r.readBit();
            if (c.mode == 2 && s.rowBits && pos >= s.shift) {
                const std::uint64_t rel = (pos - s.shift) % s.rowBits;
                if (rel < s.skip) {
                    sink(bit); // sent in the clear
                    continue;
                }
                if (rel == s.skip) sc.reset();
            }
            sink(sc.process(bit));
        }
    }

    static std::vector<std::uint8_t> descramble(const Candidate& c, const ToolInput& in, std::uint64_t count, const Setup& s) {
        std::vector<std::uint8_t> out;
        out.reserve(count);
        apply(c, in, in.begin, count, s, [&](bool b) { out.push_back(b); });
        return out;
    }

    /// Seeds of an additive scrambler with polynomial p, voted for by windows of the input where the data before
    /// scrambling may have been constant. Mode 1: the register at the start of the input; mode 2: at every restart.
    static std::vector<std::pair<std::uint64_t, int>> voteSeeds(const std::vector<std::uint8_t>& y, const Polynomial& p, int mode,
                                                                 std::uint64_t firstRow, const Setup& s, JobControl& control) {
        const unsigned L = p.degree();
        std::map<std::uint64_t, int> votes;
        std::vector<std::vector<std::uint8_t>> hyps;
        for (int h = 0; h < 4; ++h) {
            std::vector<std::uint8_t> v(L);
            for (unsigned i = 0; i < L; ++i) v[i] = static_cast<std::uint8_t>(h == 0 ? 0 : h == 1 ? 1 : ((i + static_cast<unsigned>(h)) & 1));
            hyps.push_back(std::move(v));
        }
        std::vector<std::uint8_t> w(L);
        // back = the map from the register after the window back to the start (offset + L steps).
        auto vote = [&](std::uint64_t at, const RegisterMap& back, const std::vector<std::uint8_t>& h) {
            for (unsigned i = 0; i < L; ++i) w[i] = y[at + i] ^ h[i];
            const std::uint64_t seed = back(windowRegister(p, w.data()));
            if (seed) ++votes[seed];
        };
        constexpr std::uint64_t kStride = 61; // coprime with byte and word sizes: every alignment gets windows
        const RegisterMap stride = backStepMap(p, kStride);
        if (mode == 1) {
            const std::uint64_t limit = std::min<std::uint64_t>(y.size(), 32768);
            RegisterMap back = backStepMap(p, L);
            for (std::uint64_t at = 0; at + L <= limit && !control.cancelled(); at += kStride) {
                for (const auto& h : hyps) vote(at, back, h);
                back = compose(back, stride); // the next window is kStride bits further from the start
            }
        } else if (s.rowBits > s.skip + L) {
            std::vector<std::uint8_t> syncHyp;
            if (s.haveSync && s.skip == 0 && s.syncValue.size() >= L && std::all_of(s.syncCare.begin(), s.syncCare.begin() + L, [](auto c) { return c != 0; }))
                syncHyp.assign(s.syncValue.begin(), s.syncValue.begin() + L);
            std::vector<RegisterMap> backs{backStepMap(p, L)}; // by window offset inside the row
            for (std::uint64_t j = kStride; backs.size() < 16 && j + L <= s.rowBits - s.skip; j += kStride) backs.push_back(compose(backs.back(), stride));
            for (int r = 0; r < 64 && !control.cancelled(); ++r) {
                const std::uint64_t restart = firstRow + static_cast<std::uint64_t>(r) * s.rowBits + s.skip;
                for (std::size_t n = 0; n < backs.size() && restart + n * kStride + L <= y.size(); ++n) {
                    for (const auto& h : hyps) vote(restart + n * kStride, backs[n], h);
                    if (n == 0 && !syncHyp.empty()) vote(restart, backs[0], syncHyp);
                }
            }
        }
        std::vector<std::pair<std::uint64_t, int>> out(votes.begin(), votes.end());
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second || (a.second == b.second && a.first < b.first); });
        // Chance gives a seed one vote; a phase that several windows agree on is real.
        while (!out.empty() && out.back().second < 2) out.pop_back();
        if (out.size() > 6) out.resize(6);
        return out;
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        Setup s;
        s.haveSync = !v.text("sync").empty() && parseToolPattern(v.text("sync"), s.syncValue, s.syncCare);
        s.useDiff = (v.integer("diff", 1) != 0);
        s.rowBits = in.frames.rowBits;
        s.shift = in.frames.shift;
        s.skip = static_cast<std::uint64_t>(v.integer("skip", 0));
        const bool rows = (v.integer("rows", 1) != 0) && s.rowBits > 0;
        const bool seeds = (v.integer("seeds", 1) != 0);
        const unsigned exhaustive = static_cast<unsigned>(v.integer("exhaustive", 12));
        const std::uint64_t sample = std::min<std::uint64_t>(in.end - in.begin, static_cast<std::uint64_t>(v.integer("sample", 512)) * 1024);
        const auto raw = readBitsVec(in, in.begin, sample);
        // The first row start inside the input.
        std::uint64_t firstRow = 0;
        if (s.rowBits) {
            const BitPos abs = in.begin <= s.shift ? s.shift : s.shift + (in.begin - s.shift + s.rowBits - 1) / s.rowBits * s.rowBits;
            firstRow = abs - in.begin;
        }

        std::vector<Candidate> cands;
        std::set<std::string> seen;
        auto add = [&](Candidate c) {
            const std::string key = std::to_string(c.mode) + formatPolynomial(c.poly) + "/" + std::to_string(c.seed);
            if (seen.insert(key).second) cands.push_back(std::move(c));
        };
        // Additive polynomials whose seeds are searched.
        std::vector<std::pair<std::string, Polynomial>> additive;
        auto addPoly = [&](const std::string& name, const Polynomial& p, Scrambler::Type type, std::uint64_t presetSeed, const std::string& how) {
            if (type == Scrambler::Type::Multiplicative) {
                add(make(name, p, type, 0, 0, how));
                return;
            }
            add(make(name, p, type, presetSeed, 1, how));
            if (rows) add(make(name, p, type, presetSeed, 2, how));
            additive.emplace_back(name, p);
        };
        auto allOnes = [](const Polynomial& p) { return p.degree() >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << p.degree()) - 1; };
        for (std::size_t i = 1; i < scramblerPresets().size(); ++i) {
            const auto& pr = scramblerPresets()[i];
            const auto poly = parsePolynomial(pr.polynomial);
            if (!poly) continue;
            std::uint64_t seed = 0;
            if (pr.type == Scrambler::Type::Additive) {
                const auto sv = *parseSeed(pr.seed, poly->degree());
                for (std::size_t k = 0; k < sv.size() && k < 64; ++k)
                    if (sv[k]) seed |= std::uint64_t{1} << k;
            }
            addPoly(pr.name, *poly, pr.type, seed, "preset seed");
            // Any polynomial can be either kind: also try the other one.
            if (pr.type == Scrambler::Type::Additive) addPoly(formatPolynomial(*poly) + ", self-synchronizing", *poly, Scrambler::Type::Multiplicative, 0, {});
            else addPoly(formatPolynomial(*poly) + ", additive", *poly, Scrambler::Type::Additive, allOnes(*poly), "all-ones seed");
        }
        std::stringstream extra(v.text("extra"));
        for (std::string item; std::getline(extra, item, ',');) {
            if (const auto poly = parsePolynomial(item)) {
                addPoly(formatPolynomial(*poly) + ", additive", *poly, Scrambler::Type::Additive, allOnes(*poly), "all-ones seed");
                addPoly(formatPolynomial(*poly) + ", self-synchronizing", *poly, Scrambler::Type::Multiplicative, 0, {});
            }
        }

        const Structure rawSt = measure(raw, s);
        bool rawDiff = false;
        const double rawScore = scoreOf(rawSt, s, &rawDiff);
        std::ostringstream r;
        r << std::fixed << std::setprecision(3);

        // Unknown polynomials: a self-synchronizing descrambler with the right polynomial cancels an additive scrambler
        // at any phase (the output is the data filtered by the polynomial) and undoes a self-synchronizing one.
        const auto searchKind = v.integer("search", 0);
        if (searchKind > 0) {
            const unsigned maxDeg = static_cast<unsigned>(v.integer("degree", 24));
            std::vector<Polynomial> polys;
            for (unsigned n = 2; n <= maxDeg; ++n) {
                for (unsigned k = 1; k < n; ++k) polys.push_back(Polynomial{{k, n}});
                if (searchKind == 2)
                    for (unsigned a = 1; a < n; ++a)
                        for (unsigned b = a + 1; b < n; ++b)
                            for (unsigned c = b + 1; c < n; ++c) polys.push_back(Polynomial{{a, b, c, n}});
            }
            const std::uint64_t testBits = std::min<std::uint64_t>(raw.size(), 65536);
            const std::vector<std::uint8_t> test(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(testBits));
            struct Found {
                Polynomial p;
                Structure st;
                double score;
            };
            std::vector<Found> found;
            control.setTotal(polys.size());
            std::vector<std::uint8_t> f(testBits);
            for (const Polynomial& p : polys) {
                if (control.cancelled()) return;
                Scrambler sc(p, Scrambler::Type::Multiplicative, true, std::vector<std::uint8_t>(p.degree(), 0));
                for (std::size_t i = 0; i < test.size(); ++i) f[i] = sc.process(test[i]);
                // The first L bits are the filter filling up.
                const std::vector<std::uint8_t> settled(f.begin() + std::min<std::ptrdiff_t>(p.degree(), static_cast<std::ptrdiff_t>(f.size())), f.end());
                Found x{p, measure(settled, s), 0};
                x.score = scoreOf(x.st, s, nullptr);
                found.push_back(std::move(x));
                control.advance(1);
            }
            // Lower degree first among near equals (a polynomial's square and multiples cancel the scrambler too).
            std::stable_sort(found.begin(), found.end(), [&](const Found& a, const Found& b) {
                const double tol = s.haveSync ? 0.5 : 0.02;
                if (std::fabs(a.score - b.score) > tol) return a.score > b.score;
                return a.p.degree() < b.p.degree();
            });
            r << "Polynomial search: " << polys.size() << (searchKind == 2 ? " trinomials and pentanomials" : " trinomials")
              << " up to degree " << maxDeg << ", tested without a seed on " << testBits << " bits.\n";
            int taken = 0;
            for (const Found& x : found) {
                if (taken >= 4) break;
                const bool better = s.haveSync ? std::max(x.st.syncs, x.st.diffSyncs) > std::max(rawSt.syncs, rawSt.diffSyncs)
                                               : 8.0 - x.score < std::min(rawSt.entropy, s.useDiff ? rawSt.diffEntropy : 8.0) - 0.05;
                if (!better) break;
                r << "  " << formatPolynomial(x.p) << ": entropy " << x.st.entropy;
                if (s.useDiff) r << " (differential " << x.st.diffEntropy << ")";
                if (s.haveSync) r << ", sync word " << std::max(x.st.syncs, x.st.diffSyncs) << "x";
                r << '\n';
                addPoly(formatPolynomial(x.p) + " (found by the search), self-synchronizing", x.p, Scrambler::Type::Multiplicative, 0, {});
                addPoly(formatPolynomial(x.p) + " (found by the search), additive", x.p, Scrambler::Type::Additive, allOnes(x.p), "all-ones seed");
                ++taken;
            }
            if (taken == 0) r << "  No polynomial makes the data more structured.\n";
            r << '\n';
        }

        // Seeds and phases of the additive scramblers.
        if (seeds || exhaustive > 0) {
            control.setTotal(additive.size());
            std::set<std::string> done;
            for (const auto& [name, p] : additive) {
                if (control.cancelled()) return;
                control.advance(1);
                if (!done.insert(formatPolynomial(p)).second) continue;
                const std::string base = formatPolynomial(p) + ", additive";
                for (int mode = 1; mode <= (rows ? 2 : 1); ++mode) {
                    if (seeds)
                        for (const auto& [seed, n] : voteSeeds(raw, p, mode, firstRow, s, control))
                            add(make(base, p, Scrambler::Type::Additive, seed, mode, "seed from " + std::to_string(n) + " constant stretches"));
                    if (p.degree() <= exhaustive && p.degree() <= 18) {
                        // Every seed, scored on a short stretch; the best few go on.
                        const std::uint64_t quick = std::min<std::uint64_t>(sample, mode == 2 ? std::max<std::uint64_t>(4096, 4 * s.rowBits) : 4096);
                        std::vector<std::pair<double, std::uint64_t>> best;
                        Candidate c = make(base, p, Scrambler::Type::Additive, 0, mode, {});
                        const std::uint64_t count = (std::uint64_t{1} << p.degree()) - 1;
                        for (std::uint64_t seed = 1; seed <= count; ++seed) {
                            if ((seed & 1023) == 0 && control.cancelled()) return;
                            c.seed = seed;
                            const double sc = scoreOf(measure(descramble(c, in, quick, s), s), s, nullptr);
                            best.emplace_back(sc, seed);
                            if (best.size() > 64) {
                                std::partial_sort(best.begin(), best.begin() + 4, best.end(), std::greater<>());
                                best.resize(4);
                            }
                        }
                        std::partial_sort(best.begin(), best.begin() + std::min<std::ptrdiff_t>(4, static_cast<std::ptrdiff_t>(best.size())), best.end(), std::greater<>());
                        for (std::size_t i = 0; i < best.size() && i < 4; ++i)
                            add(make(base, p, Scrambler::Type::Additive, best[i].second, mode, "best of all " + std::to_string(count) + " seeds"));
                    }
                }
            }
        }

        const std::size_t tested = cands.size();
        // A first pass on a short stretch; only the best go on to the whole sample.
        constexpr std::size_t kFinalists = 24;
        const std::uint64_t quick = std::min<std::uint64_t>(sample, std::max<std::uint64_t>(16384, 8 * s.rowBits));
        if (cands.size() > kFinalists && quick < sample) {
            control.setTotal(cands.size());
            for (Candidate& c : cands) {
                if (control.cancelled()) return;
                c.score = scoreOf(measure(descramble(c, in, quick, s), s), s, nullptr);
                control.advance(1);
            }
            std::stable_sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
            cands.resize(kFinalists);
        }
        control.setTotal(cands.size());
        for (Candidate& c : cands) {
            if (control.cancelled()) return;
            c.st = measure(descramble(c, in, sample, s), s);
            c.score = scoreOf(c.st, s, &c.diff);
            control.advance(1);
        }
        std::stable_sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
            if (a.score != b.score) return a.score > b.score;
            return a.poly.degree() < b.poly.degree();
        });

        static const char* modes[] = {"self-synchronizing", "additive, from the start", "additive, restarted every row"};
        r << "Tested " << tested << " candidates";
        if (tested > cands.size()) r << " (the best " << cands.size() << " of them on " << sample << " bits)";
        else r << " on " << sample << " bits";
        r << ". Without descrambling: entropy " << rawSt.entropy;
        if (s.useDiff) r << " (differential " << rawSt.diffEntropy << ")";
        r << " bits/byte";
        if (s.haveSync) r << ", sync word " << rawSt.syncs << "x";
        r << ".\n\n";
        auto seedText = [](const Candidate& c) {
            std::string t;
            for (auto b : seedFromRegister(c.seed, c.poly.degree())) t += static_cast<char>('0' + b);
            return t;
        };
        for (std::size_t i = 0; i < cands.size() && i < 12; ++i) {
            const Candidate& c = cands[i];
            r << std::setw(2) << i + 1 << ". " << c.name << "\n     " << modes[c.mode];
            if (c.mode == 2 && s.skip) r << " after " << s.skip << " clear bits";
            if (c.type == Scrambler::Type::Additive) r << ", seed " << seedText(c) << " (" << c.how << ")";
            r << ": entropy " << c.st.entropy;
            if (s.useDiff) r << ", differential " << c.st.diffEntropy;
            if (s.haveSync) r << ", sync word " << c.st.syncs << "x" << (s.useDiff ? " (" + std::to_string(c.st.diffSyncs) + "x differential)" : "");
            if (c.diff) r << "  [differential is better]";
            r << '\n';
        }
        if (cands.empty()) {
            out.report = r.str();
            return;
        }
        const Candidate& best = cands.front();
        const bool better = s.haveSync ? std::max(best.st.syncs, best.st.diffSyncs) > std::max(rawSt.syncs, rawSt.diffSyncs)
                                       : best.score > rawScore + 0.05;
        if (!better) {
            r << "\nNo candidate is clearly better than the data as it is: the scrambler may be unknown (try the polynomial "
                 "search, or Find Scrambler Polynomial on a stretch of idle data), or the data is not scrambled.";
            if (rawDiff) r << " Note: the data is more structured after differential decoding alone.";
            out.report = r.str();
            return;
        }
        r << "\nOutput: the whole input descrambled with #1" << (best.diff ? ", then differentially decoded (a change = 1)." : ".");
        r << "\nTo do the same with Descrambler / Scrambler: Custom, " << formatPolynomial(best.poly) << ", "
          << (best.type == Scrambler::Type::Additive ? "Additive, seed " + seedText(best) : std::string("Multiplicative"));
        if (best.mode == 1) r << " (the seed holds at the first bit of the input).";
        else if (best.mode == 2) r << " (restarted at every row" << (s.skip ? " after " + std::to_string(s.skip) + " clear bits" : std::string()) << ").";
        else r << ".";
        bool prev = false;
        apply(best, in, in.begin, in.end - in.begin, s, [&](bool b) {
            if (best.diff) {
                out.bits.writeBit(b != prev);
                prev = b;
            } else {
                out.bits.writeBit(b);
            }
        });
        out.outputName = best.diff ? "Descrambled, differential" : "Descrambled";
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

// ---- convolutional code search ------------------------------------------------------------------------

/// Decodes sym[skip, skip + count) and counts the received bits that disagree with the re-encoded result.
struct TrialResult {
    std::uint64_t errors = 0, compared = 0;
    double rate() const { return compared ? double(errors) / double(compared) : 1.0; }
};

TrialResult viterbiTrial(const ConvCode& code, const std::vector<std::uint8_t>& sym, std::size_t skip, std::size_t count, bool soft,
                         std::vector<std::uint8_t>* decoded) {
    ViterbiDecoder::Options o;
    o.soft = soft;
    o.startInZero = false;
    ViterbiDecoder dec(code, o);
    ConvEncoder enc(code);
    TrialResult t;
    std::vector<std::uint8_t> bits, coded;
    const std::size_t end = std::min(sym.size(), skip + count);
    std::size_t received = skip;
    auto check = [&](std::size_t from) {
        for (std::size_t i = from; i < bits.size(); ++i) {
            coded.clear();
            enc.encode(bits[i] != 0, coded);
            for (auto c : coded) {
                if (received < end) {
                    const std::uint8_t hard = soft ? (sym[received] >= 128 ? 1 : 0) : sym[received];
                    t.errors += c != hard;
                    ++t.compared;
                }
                ++received;
            }
            if (decoded) decoded->push_back(bits[i]);
        }
    };
    for (std::size_t i = skip; i < end; ++i) {
        const std::size_t before = bits.size();
        dec.push(sym[i], bits);
        if (bits.size() != before) {
            check(before);
            bits.clear();
        }
    }
    dec.finish(bits, false);
    check(0);
    return t;
}

class ConvCodeSearchTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"coding.conv_search", "Convolutional Code Search", "Channel Coding",
                "Finds how a convolutional code was sent: the output order of the generators, the puncturing pattern "
                "and its phase, where the coded bits start, and the BPSK / QPSK phase ambiguity of the demodulator "
                "(inversion, 4 rotations, I/Q swap and the bit-pair alignment). Each combination is Viterbi decoded on "
                "a short stretch and ranked by how many received bits disagree with the re-encoded result, compared "
                "with what random data gives for that code. Opens the best decode."};
    }
    std::vector<ParamDef> params() const override {
        ParamDef sync;
        sync.id = "sync";
        sync.label = "Sync word in the decoded data (optional)";
        sync.type = ParamDef::Type::Pattern;
        sync.tooltip = "Chooses between variants that decode equally well (a 180 degree rotation of the K=7 code gives the "
                       "inverted data with no errors).";
        return {text("generators", "Generators, octal", "171, 133", "The mother code, most significant bit = current input"),
                boolean("order", "Also try the outputs in the other order", true, "e.g. 133, 171 as well as 171, 133"),
                boolean("invert", "Also try with one output inverted", false, "As CCSDS does with G2"),
                choice("puncture", "Puncturing",
                       {"None (the mother code's rate)", "None and the DVB-S rates 2/3, 3/4, 5/6, 7/8", "Listed below",
                        "Every pattern up to the period below"},
                       1),
                text("patterns", "Puncturing patterns (listed)", "10, 11; 101, 110",
                     "Patterns separated by ';', one row per generator, 1 = sent (e.g. 101, 110 for rate 3/4)"),
                integer("period", "Every pattern up to period", 4, 2, 8),
                choice("mod", "Demodulator ambiguity", {"None (already resolved)", "BPSK: as received or inverted",
                                                        "QPSK, Gray: 4 rotations x I/Q swap, both bit-pair alignments"},
                       2),
                choice("input", "Input format", {"Hard bits (1 bit per coded bit)", "Soft, 8-bit unsigned (0 = surely 0, 255 = surely 1)",
                                                 "Soft, 8-bit signed (-127 = surely 0, +127 = surely 1)"}),
                integer("trial", "Coded bits per trial", 4000, 500, 200000, "More bits separate close candidates better but take longer"),
                sync};
    }

    struct Code {
        ConvCode code;
        std::string label; ///< generators, inversion
        std::string pattern; ///< puncturing as text ("none" or rows)
    };

    std::vector<std::string> patternTexts(const ParamValues& v, unsigned n) const {
        std::vector<std::string> out{""};
        const auto kind = v.integer("puncture", 1);
        if (kind == 1 && n == 2)
            for (const char* p : {"10,11", "101,110", "10101,11010", "1000101,1111010"}) out.push_back(p);
        if (kind == 2) {
            std::stringstream ss(v.text("patterns"));
            for (std::string item; std::getline(ss, item, ';');)
                if (item.find_first_not_of(" \t") != std::string::npos) out.push_back(item);
        }
        if (kind == 3) {
            // Every pattern of each period (each column sends something; not everything is sent), one per rotation,
            // without patterns that repeat a shorter one.
            const unsigned maxP = static_cast<unsigned>(v.integer("period", 4));
            const unsigned colValues = (1u << n) - 1;
            for (unsigned p = 2; p <= maxP; ++p) {
                std::vector<unsigned> cols(p, 1);
                std::set<std::vector<unsigned>> seen;
                while (true) {
                    unsigned sent = 0;
                    for (unsigned c : cols) sent += static_cast<unsigned>(std::popcount(c));
                    bool primitive = true;
                    for (unsigned d = 1; d < p && primitive; ++d)
                        if (p % d == 0) {
                            bool repeats = true;
                            for (unsigned i = d; i < p && repeats; ++i) repeats = cols[i] == cols[i - d];
                            primitive = !repeats;
                        }
                    if (sent < n * p && sent > p && primitive) {
                        std::vector<unsigned> canon = cols;
                        for (unsigned r = 1; r < p; ++r) {
                            std::vector<unsigned> rot(cols.begin() + r, cols.end());
                            rot.insert(rot.end(), cols.begin(), cols.begin() + r);
                            canon = std::min(canon, rot);
                        }
                        if (seen.insert(canon).second) {
                            std::string t;
                            for (unsigned g = 0; g < n; ++g) {
                                if (g) t += ",";
                                for (unsigned c : canon) t += ((c >> (n - 1 - g)) & 1) ? '1' : '0';
                            }
                            out.push_back(t);
                        }
                    }
                    unsigned i = 0;
                    while (i < p && cols[i] == colValues) cols[i++] = 1;
                    if (i == p) break;
                    ++cols[i];
                }
            }
        }
        return out;
    }

    std::vector<Code> codes(const ParamValues& v, std::string* error) const {
        std::vector<Code> out;
        auto base = parseCode(v.text("generators"), "", "", error);
        if (!base) return out;
        std::vector<std::vector<std::uint32_t>> orders{base->generators};
        if (v.integer("order", 1) && base->n() > 1) {
            auto rev = base->generators;
            std::reverse(rev.begin(), rev.end());
            if (rev != base->generators) orders.push_back(rev);
        }
        std::vector<std::string> inversions{""};
        if (v.integer("invert", 0))
            for (unsigned g = 0; g < base->n(); ++g) {
                std::string m(base->n(), '0');
                m[g] = '1';
                inversions.push_back(m);
            }
        auto octal = [](std::uint32_t g) {
            std::ostringstream s;
            s << std::oct << g;
            return s.str();
        };
        for (const std::string& pat : patternTexts(v, base->n())) {
            for (const auto& gens : orders) {
                std::string gtext;
                for (std::size_t i = 0; i < gens.size(); ++i) gtext += (i ? ", " : "") + octal(gens[i]);
                for (const std::string& inv : inversions) {
                    std::string err;
                    auto c = parseCode(gtext, pat, inv, &err);
                    if (!c) {
                        if (error && error->empty() && !pat.empty()) *error = "Puncturing \"" + pat + "\": " + err;
                        continue;
                    }
                    Code code{*c, gtext + (inv.empty() ? "" : " (output " + std::to_string(inv.find('1') + 1) + " inverted)"),
                              pat.empty() ? "none" : pat};
                    out.push_back(std::move(code));
                }
            }
        }
        return out;
    }

    static unsigned variants(std::int64_t mod) { return mod == 0 ? 1 : mod == 1 ? 2 : 8; }

    std::uint64_t combinations(const ParamValues& v, const std::vector<Code>& cs) const {
        const auto mod = v.integer("mod", 2);
        std::uint64_t n = 0;
        for (const Code& c : cs) n += std::uint64_t{c.code.symbolsPerPeriod()} * variants(mod) * (mod == 2 ? 2 : 1);
        return n;
    }

    std::string validate(const ParamValues& v, const ToolInput&) const override {
        std::vector<std::uint8_t> a, c;
        if (!v.text("sync").empty() && (!parseToolPattern(v.text("sync"), a, c) || a.size() > 64))
            return "The sync word must be up to 64 bits in binary or hex.";
        std::string error;
        const auto cs = codes(v, &error);
        if (cs.empty()) return error.empty() ? "No code to try." : error;
        if (!error.empty()) return error;
        const std::uint64_t n = combinations(v, cs);
        if (n * static_cast<std::uint64_t>(v.integer("trial", 4000)) > 400'000'000ull)
            return "Too many combinations (" + std::to_string(n) + "): lower the period, the trial length or the options.";
        return {};
    }

    /// Variant k of the received stream: BPSK inverts; QPSK (pairs from `align`) rotates by k % 4 steps of 90
    /// degrees (Gray mapping) and swaps I and Q for k >= 4.
    static std::vector<std::uint8_t> transform(const std::vector<std::uint8_t>& in, std::int64_t mod, unsigned k, unsigned align, bool soft) {
        auto inv = [soft](std::uint8_t s) { return static_cast<std::uint8_t>(soft ? 255 - s : s ^ 1); };
        std::vector<std::uint8_t> out = in;
        if (mod == 1) {
            if (k == 1)
                for (auto& s : out) s = inv(s);
            return out;
        }
        if (mod != 2 || k == 0) return out;
        for (std::size_t i = align; i + 1 < in.size(); i += 2) {
            std::uint8_t b0 = in[i], b1 = in[i + 1], o0 = b0, o1 = b1;
            switch (k % 4) {
            case 1: o0 = b1, o1 = inv(b0); break;
            case 2: o0 = inv(b0), o1 = inv(b1); break;
            case 3: o0 = inv(b1), o1 = b0; break;
            default: break;
            }
            if (k >= 4) std::swap(o0, o1);
            out[i] = o0;
            out[i + 1] = o1;
        }
        return out;
    }

    static std::string variantName(std::int64_t mod, unsigned k) {
        if (mod == 0) return "as received";
        if (mod == 1) return k ? "inverted" : "as received";
        static const char* rot[] = {"not rotated", "rotated 90 degrees", "rotated 180 degrees", "rotated 270 degrees"};
        return std::string(rot[k % 4]) + (k >= 4 ? ", I/Q swapped" : "");
    }

    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        std::string error;
        const auto cs = codes(v, &error);
        const auto mod = v.integer("mod", 2);
        const auto inputKind = v.integer("input", 0);
        const bool soft = inputKind != 0;
        const unsigned symBits = soft ? 8 : 1;
        std::vector<std::uint8_t> sv, sc;
        const bool haveSync = !v.text("sync").empty() && parseToolPattern(v.text("sync"), sv, sc);

        // All received symbols (coded bits, hard or soft).
        const std::uint64_t symbols = (in.end - in.begin) / symBits;
        std::vector<std::uint8_t> sym(static_cast<std::size_t>(symbols));
        for (std::uint64_t i = 0; i < symbols; ++i) {
            const BitPos pos = in.begin + i * symBits;
            if (!soft) sym[i] = readBit(in.source, pos) ? 1 : 0;
            else {
                const auto b = static_cast<std::uint8_t>(readBits(in.source, pos, 8));
                sym[i] = inputKind == 2 ? static_cast<std::uint8_t>(std::clamp(static_cast<int>(static_cast<std::int8_t>(b)) + 128, 0, 255)) : b;
            }
        }
        const std::size_t trial = static_cast<std::size_t>(std::min<std::uint64_t>(symbols, static_cast<std::uint64_t>(v.integer("trial", 4000))));
        if (trial < 100) {
            out.report = "Select more data: at least 100 coded bits.";
            return;
        }

        struct Result {
            std::size_t code;
            unsigned variant, align, offset;
            double rate, noise, score;
        };
        std::vector<Result> results;
        control.setTotal(combinations(v, cs));
        // What random data gives for each code: a wrong guess decodes about that badly.
        std::mt19937 rng(7);
        std::vector<std::uint8_t> noise(trial);
        for (auto& s : noise) s = soft ? static_cast<std::uint8_t>((rng() & 1) ? 255 : 0) : static_cast<std::uint8_t>(rng() & 1);
        const unsigned aligns = mod == 2 ? 2 : 1;
        for (std::size_t ci = 0; ci < cs.size(); ++ci) {
            const ConvCode& code = cs[ci].code;
            const double noiseRate = std::max(1e-3, viterbiTrial(code, noise, 0, trial, soft, nullptr).rate());
            for (unsigned k = 0; k < variants(mod); ++k)
                for (unsigned a = 0; a < aligns; ++a) {
                    // A short head is enough: each trial decodes `trial` coded bits after the start offset.
                    const std::size_t head = std::min<std::size_t>(sym.size(), trial + code.symbolsPerPeriod() + 2);
                    const std::vector<std::uint8_t> part(sym.begin(), sym.begin() + static_cast<std::ptrdiff_t>(head));
                    const auto t = transform(part, mod, k, a, soft);
                    for (unsigned off = 0; off < code.symbolsPerPeriod(); ++off) {
                        if (control.cancelled()) return;
                        const double rate = viterbiTrial(code, t, off, trial, soft, nullptr).rate();
                        results.push_back({ci, k, a, off, rate, noiseRate, rate / noiseRate});
                        control.advance(1);
                    }
                }
        }
        std::stable_sort(results.begin(), results.end(), [](const Result& x, const Result& y) { return x.score < y.score; });

        std::ostringstream r;
        r << std::fixed << std::setprecision(4);
        r << "Tested " << results.size() << " combinations (" << cs.size() << " codes x puncturing patterns";
        if (mod) r << ", " << variants(mod) << " demodulator variants" << (mod == 2 ? " x 2 bit-pair alignments" : "");
        r << ", every start in the puncturing period) on " << trial << " coded bits each.\n"
          << "Error rate = received bits that disagree with the re-encoded decode; random data gives the \"random\" rate.\n\n";
        auto describeResult = [&](const Result& x) {
            std::ostringstream s;
            s << std::fixed << std::setprecision(4) << cs[x.code].label << ", puncturing " << cs[x.code].pattern << ", "
              << variantName(mod, x.variant);
            if (mod == 2 && x.variant) s << " (pairs from bit " << x.align << ")";
            s << ", skipping " << x.offset << " coded bit" << (x.offset == 1 ? "" : "s");
            return s.str();
        };
        for (std::size_t i = 0; i < results.size() && i < 15; ++i) {
            const Result& x = results[i];
            r << std::setw(2) << i + 1 << ". " << describeResult(x) << "\n     error rate " << x.rate << " (random " << x.noise << ")\n";
        }
        if (results.empty() || results.front().score > 0.5) {
            r << "\nNo combination decodes clearly better than random data: the code, the bit order, the puncturing or the "
                 "symbol format may be different (or the data is not this code).";
            out.report = r.str();
            return;
        }
        // Variants that decode as well as the best (e.g. inverted data from a 180 degree rotation) cannot be told apart
        // by the error rate; a sync word in the decoded data can.
        std::vector<std::size_t> ties;
        const double best = results.front().score;
        for (std::size_t i = 0; i < results.size() && ties.size() < 16; ++i)
            if (results[i].score <= best + 0.05 && results[i].rate <= results.front().rate + 0.005) ties.push_back(i);
        std::size_t chosen = 0;
        if (ties.size() > 1) {
            r << '\n' << ties.size() << " combinations decode equally well";
            if (haveSync) {
                std::uint64_t bestHits = 0;
                r << "; sync word hits in their decoded data:\n";
                for (std::size_t i : ties) {
                    const Result& x = results[i];
                    std::vector<std::uint8_t> decoded;
                    const std::size_t n = std::min<std::size_t>(sym.size(), 200000);
                    const std::vector<std::uint8_t> part(sym.begin(), sym.begin() + static_cast<std::ptrdiff_t>(n));
                    viterbiTrial(cs[x.code].code, transform(part, mod, x.variant, x.align, soft), x.offset, n, soft, &decoded);
                    const std::uint64_t hits = countPattern(decoded, sv, sc);
                    r << "  #" << i + 1 << ": " << hits << '\n';
                    if (hits > bestHits) {
                        bestHits = hits;
                        chosen = i;
                    }
                }
                if (bestHits == 0) r << "The sync word is in none of them: kept #1.\n";
            } else {
                r << " (e.g. a 180 degree rotation gives the inverted data with no errors): kept #1. Give the sync word to "
                     "choose by it, or check the output for inversion.\n";
            }
        }
        const Result& x = results[chosen];
        r << "\nOutput: the whole input decoded with #" << chosen + 1 << ": " << describeResult(x) << ".\n"
          << "To do the same by hand: ";
        if (mod && x.variant) r << "Resolve BPSK / QPSK Phase Ambiguity (" << variantName(mod, x.variant) << "), then ";
        r << "Viterbi Decode with generators " << cs[x.code].label << ", puncturing " << cs[x.code].pattern << ", skipping "
          << x.offset << " coded bits.";
        std::vector<std::uint8_t> decoded;
        decoded.reserve(sym.size());
        const TrialResult all = viterbiTrial(cs[x.code].code, transform(sym, mod, x.variant, x.align, soft), x.offset, sym.size(), soft, &decoded);
        for (auto b : decoded) out.bits.writeBit(b != 0);
        r << "\nWhole input: " << decoded.size() << " bits decoded, error rate " << all.rate() << ".";
        out.report = r.str();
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
    sink.add(std::make_unique<ConvCodeSearchTool>());
    sink.add(std::make_unique<RankTool>());
    registerEccTools(sink);
    registerAnalysisTools(sink);
}
