// SPDX-License-Identifier: GPL-3.0-or-later
// Channel coding tools: LFSR descrambler/scrambler, scrambler polynomial finder, convolutional encoder and
// Viterbi decoder. Built as a plugin (bitdigger_coding) and loaded from the plugins folder.
#include "coding/Convolutional.h"
#include "coding/Gf2.h"
#include "coding/Lfsr.h"
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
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
                text("polynomial", "Polynomial (custom)", "x^7 + x^4 + 1", "e.g. x^7 + x^4 + 1 or 1 + x^14 + x^15"),
                text("seed", "Seed (custom)", "1111111",
                     "Initial register, one bit per stage, most recent first (binary or 0x hex). Empty = all zeros."),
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

/// "0-3, 8, 10-12" from sorted numbers
std::string ranges(const std::vector<std::uint64_t>& v) {
    std::ostringstream s;
    for (std::size_t i = 0; i < v.size();) {
        std::size_t j = i;
        while (j + 1 < v.size() && v[j + 1] == v[j] + 1) {
            ++j;
        }
        s << (i ? ", " : "") << v[i];
        if (j > i) {
            s << "-" << v[j];
        }
        i = j + 1;
    }
    return v.empty() ? std::string("none") : s.str();
}

class RankTool : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.rank", "Rank Analysis (Gaussian Elimination)", "Analysis",
                "Treats every row (frame) as a row of a binary matrix and runs Gaussian elimination over GF(2), "
                "keeping the column order: rows may be swapped, columns never. Columns without a pivot are XOR "
                "combinations of earlier columns, which reveals parity bits, checksums, constant and copied fields. "
                "Select a Columns block to analyze only those bits."};
    }
    std::vector<ParamDef> params() const override {
        return {integer("first", "First column (bit in the row)", 0, 0, 1 << 20,
                        "Ignored when a Columns block is selected"),
                integer("count", "Number of columns (0 = to the end of the row)", 0, 0, 65536,
                        "Ignored when a Columns block is selected"),
                integer("maxRows", "Use at most this many rows", 100000, 1, 100000000),
                boolean("affine", "Include a constant 1 column (finds odd parity, inverted copies)", true),
                boolean("output", "Open the reduced matrix as a new document", false,
                        "Reduced row echelon form: one row per pivot, showing which columns each pivot covers"),
                integer("maxLines", "List at most this many dependent columns", 500, 10, 100000)};
    }
    std::string validate(const ParamValues& p, const ToolInput& in) const override {
        const std::uint64_t first = in.columnBits ? in.columnFirst : static_cast<std::uint64_t>(p.integer("first"));
        if (first >= in.frames.rowBits) {
            return "The first column is beyond the row width (" + std::to_string(in.frames.rowBits) + " bits).";
        }
        return {};
    }

    void run(const ToolInput& in, const ParamValues& p, ToolOutput& out, JobControl& control) const override {
        const RowGeometry& g = in.frames;
        std::uint64_t first = static_cast<std::uint64_t>(p.integer("first"));
        std::uint64_t count = static_cast<std::uint64_t>(p.integer("count"));
        if (in.columnBits) {
            first = in.columnFirst;
            count = in.columnBits;
        }
        if (count == 0 || first + count > g.rowBits) {
            count = g.rowBits - first;
        }
        const bool affine = p.flag("affine");
        const std::size_t offset = affine ? 1 : 0; // matrix column of data bit 0
        const std::size_t columns = static_cast<std::size_t>(count) + offset;
        Gf2Elimination elim(columns);

        std::uint64_t frame = g.rowOf(in.begin);
        if (g.rowStart(frame) < in.begin) {
            ++frame;
        }
        const auto maxRows = static_cast<std::uint64_t>(p.integer("maxRows"));
        control.setTotal(std::min<std::uint64_t>(maxRows, g.rowCount() > frame ? g.rowCount() - frame : 0));
        std::vector<std::uint64_t> row(elim.words());
        std::uint64_t rows = 0;
        std::uint64_t fullAfter = 0;
        for (; rows < maxRows && g.rowStart(frame) + first + count <= in.end; ++frame) {
            std::fill(row.begin(), row.end(), 0);
            if (affine) {
                row[0] = 1;
            }
            // Copy the bits, first bit -> lowest matrix column.
            const BitPos start = g.rowStart(frame) + first;
            for (std::uint64_t c = 0; c < count; c += 64) {
                const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, count - c));
                std::uint64_t v = reverse64(readBits(in.source, start + c, n) << (64 - n)); // bit 0 = first
                const std::size_t at = static_cast<std::size_t>(c) + offset;
                row[at / 64] |= v << (at % 64);
                if (at % 64 && at / 64 + 1 < row.size()) {
                    row[at / 64 + 1] |= v >> (64 - at % 64);
                }
            }
            elim.addRow(row.data());
            ++rows;
            if ((rows & 0x3FF) == 0) {
                control.advance(0x400);
                if (control.cancelled()) {
                    return;
                }
            }
            if (elim.fullRank()) {
                fullAfter = rows;
                break; // more rows cannot change anything
            }
        }
        control.advance(rows & 0x3FF);
        elim.reduce();

        auto name = [&](std::size_t matrixColumn) -> std::string {
            if (affine && matrixColumn == 0) {
                return "1";
            }
            return "bit " + std::to_string(first + matrixColumn - offset);
        };
        const std::size_t rank = elim.rank();
        const std::size_t dataRank = rank - (affine && elim.isPivot(0) ? 1 : 0);
        std::vector<std::uint64_t> independent, dependent;
        for (std::size_t c = offset; c < columns; ++c) {
            (elim.isPivot(c) ? independent : dependent).push_back(first + c - offset);
        }

        std::ostringstream r;
        r << "Matrix: " << rows << " rows x " << count << " columns (bits " << first << "-" << first + count - 1
          << " of each row" << (affine ? ", plus a constant 1 column" : "") << ").\n";
        if (rows == 0) {
            out.report = r.str() + "No complete rows in the input.";
            return;
        }
        r << "Rank of the data columns: " << dataRank << " of " << count << ".  Rank deficiency: " << dependent.size()
          << " columns are XOR combinations of earlier columns.\n";
        if (fullAfter) {
            r << "Full rank after " << fullAfter << " rows: every column is independent.\n";
        }
        if (rows < 2 * columns && !fullAfter) {
            r << "\nNote: only " << rows << " rows for " << columns << " columns. With fewer rows than about twice the "
              << "columns, some relations below may hold only by chance; use more rows.\n";
        }
        r << "\nIndependent columns: " << ranges(independent) << "\n";
        if (!dependent.empty()) {
            r << "\nDependent columns (each equals the XOR of the listed columns in every row):\n";
            std::size_t lines = 0;
            const auto maxLines = static_cast<std::size_t>(p.integer("maxLines"));
            std::size_t constants = 0;
            for (std::uint64_t bitIndex : dependent) {
                const std::size_t c = static_cast<std::size_t>(bitIndex - first) + offset;
                const auto rel = elim.relation(c);
                const bool constant = rel.empty() || (rel.size() == 1 && affine && rel[0] == 0);
                constants += constant;
                if (lines++ >= maxLines) {
                    continue;
                }
                r << "  bit " << bitIndex << " = ";
                if (rel.empty()) {
                    r << "0   (always 0)";
                } else {
                    for (std::size_t i = 0; i < rel.size(); ++i) {
                        r << (i ? " xor " : "") << name(rel[i]);
                    }
                    if (constant) {
                        r << "   (always 1)";
                    }
                }
                r << "\n";
            }
            if (lines > maxLines) {
                r << "  ... and " << lines - maxLines << " more\n";
            }
            r << "\n" << constants << " of the dependent columns are constant.\n";
        }
        out.report = r.str();

        if (p.flag("output")) {
            // Reduced row echelon form of the data columns, one row per pivot (left to right).
            for (std::size_t pc : elim.pivotColumns()) {
                const std::uint64_t* prow = elim.pivotRow(pc);
                for (std::size_t c = offset; c < columns; ++c) {
                    out.bits.writeBit((prow[c / 64] >> (c % 64)) & 1u);
                }
            }
            out.rowBits = count;
            out.outputName = "Reduced matrix";
        }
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
    sink.add(std::make_unique<FindPolynomialTool>());
    sink.add(std::make_unique<ConvEncodeTool>());
    sink.add(std::make_unique<ViterbiTool>());
    sink.add(std::make_unique<RankTool>());
    registerEccTools(sink);
    registerAnalysisTools(sink);
}
