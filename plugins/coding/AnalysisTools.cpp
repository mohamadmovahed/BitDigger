// SPDX-License-Identifier: GPL-3.0-or-later
// Bit-pattern histogram with randomness statistics.
#include "plugin_api/BitDiggerPlugin.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

using namespace bd;

namespace {

ParamDef choice(std::string id, std::string label, std::vector<std::string> choices, std::int64_t def = 0) {
    ParamDef p;
    p.id = std::move(id);
    p.label = std::move(label);
    p.type = ParamDef::Type::Choice;
    p.choices = std::move(choices);
    p.defaultValue = def;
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

std::string binary(std::uint32_t v, unsigned n) {
    std::string s;
    for (int k = static_cast<int>(n) - 1; k >= 0; --k) s += ((v >> k) & 1) ? '1' : '0';
    return s;
}

/// Upper tail probability of the chi-square distribution (Wilson-Hilferty approximation).
double chiSquareP(double x, double k) {
    if (k <= 0) return 1.0;
    const double z = (std::cbrt(x / k) - (1 - 2 / (9 * k))) / std::sqrt(2 / (9 * k));
    return 0.5 * std::erfc(z / std::sqrt(2.0));
}

class HistogramTool final : public ITool {
public:
    ToolInfo info() const override {
        return {"analysis.histogram", "Bit-Pattern Histogram", "Analysis",
                "Counts every n-bit value (n = 1 to 16), shows the most and least frequent ones, the entropy, a "
                "chi-square test against uniform random data and a runs test. Random or encrypted data gives a flat "
                "histogram; structure shows as strong peaks."};
    }
    std::vector<ParamDef> params() const override {
        return {
            integer("n", "Bits per value", 8, 1, 16),
            choice("step", "Values", {"Non-overlapping (every n bits)", "Sliding (at every bit)"}),
            choice("rows", "Rows", {"Ignore rows", "Restart at each row (no values across rows)"}),
            integer("show", "Values to list", 24, 1, 1000),
        };
    }
    void run(const ToolInput& in, const ParamValues& v, ToolOutput& out, JobControl& control) const override {
        const auto n = static_cast<unsigned>(v.integer("n", 8));
        const bool sliding = v.integer("step") == 1;
        const bool perRow = v.integer("rows") == 1;
        const auto show = static_cast<std::size_t>(v.integer("show", 24));
        const std::uint32_t mask = (1u << n) - 1;
        std::vector<std::uint64_t> hist(std::size_t{1} << n, 0);
        std::uint64_t ones = 0, bits = 0, runs = 0;
        int prevBit = -1;
        auto scan = [&](BitPos from, BitPos to) {
            BitReader r(in.source, from, to);
            std::uint32_t window = 0;
            unsigned filled = 0;
            while (!r.atEnd()) {
                const bool b = r.readBit();
                ones += b;
                ++bits;
                if (static_cast<int>(b) != prevBit) ++runs;
                prevBit = b;
                window = ((window << 1) | (b ? 1u : 0u)) & mask;
                ++filled;
                if (filled >= n && (sliding || filled % n == 0)) ++hist[window];
                if ((bits & ((1u << 22) - 1)) == 0) {
                    control.advance(1u << 22);
                    if (control.cancelled()) return false;
                }
            }
            return true;
        };
        if (perRow) {
            const RowGeometry& g = in.frames;
            std::uint64_t row = g.rowOf(in.begin);
            if (g.rowStart(row) < in.begin) ++row;
            for (; g.rowStart(row) < in.end; ++row) {
                prevBit = -1;
                if (!scan(g.rowStart(row), std::min(in.end, g.rowStart(row) + g.rowBits))) return;
            }
        } else if (!scan(in.begin, in.end)) {
            return;
        }
        std::uint64_t total = 0;
        for (auto c : hist) total += c;
        std::ostringstream r;
        if (total == 0) {
            out.report = "Not enough data for one value.";
            return;
        }
        const double k = double(hist.size());
        const double expected = double(total) / k;
        double chi = 0, entropy = 0;
        std::uint64_t seen = 0;
        for (auto c : hist) {
            const double d = double(c) - expected;
            chi += d * d / expected;
            if (c) {
                ++seen;
                const double p = double(c) / double(total);
                entropy -= p * std::log2(p);
            }
        }
        const double pChi = chiSquareP(chi, k - 1);
        r << std::fixed;
        r << total << " values of " << n << " bit" << (n == 1 ? "" : "s") << (sliding ? " (sliding)" : "") << ", "
          << seen << " of " << hist.size() << " possible values occur.\n";
        r << "Entropy: " << std::setprecision(3) << entropy << " of " << n << " bits per value ("
          << std::setprecision(1) << 100.0 * entropy / n << " %).\n";
        r << "Ones: " << std::setprecision(2) << 100.0 * double(ones) / double(bits) << " %.\n";
        r << "Chi-square vs uniform: " << std::setprecision(1) << chi << " with " << hist.size() - 1
          << " degrees of freedom, p = " << std::setprecision(4) << pChi
          << (pChi < 0.001 ? "  -> not random" : pChi > 0.01 ? "  -> consistent with random" : "  -> borderline") << ".\n";
        if (expected < 5) r << "(Fewer than 5 expected per value: use fewer bits per value for a reliable test.)\n";
        if (bits > 1) { // Wald-Wolfowitz runs test on the bit stream
            const double p1 = double(ones) / double(bits), nb = double(bits);
            const double mean = 2 * nb * p1 * (1 - p1) + 1;
            const double var = 2 * nb * p1 * (1 - p1) * (2 * nb * p1 * (1 - p1) - 1) / (nb - 1);
            if (var > 0) {
                const double z = (double(runs) - mean) / std::sqrt(var);
                r << "Runs of equal bits: " << runs << " (expected " << std::setprecision(0) << mean << ", z = "
                  << std::setprecision(2) << z << (std::abs(z) > 3.3 ? ", not random" : "") << ").\n";
            }
        }
        std::vector<std::uint32_t> order(hist.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return hist[a] > hist[b]; });
        auto line = [&](std::uint32_t val) {
            const double pct = 100.0 * double(hist[val]) / double(total);
            const int bar = static_cast<int>(std::lround(pct / (100.0 / std::max(1.0, k)) * 4));
            r << "  " << binary(val, n) << "  0x" << std::hex << std::uppercase << std::setw(static_cast<int>((n + 3) / 4))
              << std::setfill('0') << val << std::dec << std::setfill(' ') << std::setw(12) << hist[val] << std::setw(8)
              << std::setprecision(2) << pct << " %  " << std::string(static_cast<std::size_t>(std::clamp(bar, 0, 40)), '#') << '\n';
        };
        r << "\nMost frequent (# = 1/4 of the uniform share):\n";
        for (std::size_t i = 0; i < order.size() && i < show; ++i) line(order[i]);
        if (order.size() > show) {
            r << "\nLeast frequent:\n";
            const std::size_t from = std::max(show, order.size() - std::min<std::size_t>(5, order.size() - show));
            for (std::size_t i = from; i < order.size(); ++i) line(order[i]);
        }
        out.report = r.str();
    }
};

} // namespace

void registerAnalysisTools(ToolSink& sink) {
    sink.add(std::make_unique<HistogramTool>());
}
