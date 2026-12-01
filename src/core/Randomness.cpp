// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Randomness.h"

#include "core/BitSource.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace bd {
namespace nist {

namespace {
double normalCdf(double x) {
    return 0.5 * std::erfc(-x / std::sqrt(2.0));
}

/// Lower series for P(a, x).
double gammaSeries(double a, double x) {
    double sum = 1.0 / a, term = sum;
    for (int n = 1; n < 1000; ++n) {
        term *= x / (a + n);
        sum += term;
        if (std::fabs(term) < std::fabs(sum) * 1e-15) break;
    }
    return sum * std::exp(-x + a * std::log(x) - std::lgamma(a));
}

/// Continued fraction for Q(a, x) (modified Lentz).
double gammaFraction(double a, double x) {
    const double tiny = 1e-300;
    double b = x + 1 - a, c = 1 / tiny, d = 1 / b, h = d;
    for (int i = 1; i < 1000; ++i) {
        const double an = -i * (i - a);
        b += 2;
        d = an * d + b;
        if (std::fabs(d) < tiny) d = tiny;
        c = b + an / c;
        if (std::fabs(c) < tiny) c = tiny;
        d = 1 / d;
        const double delta = d * c;
        h *= delta;
        if (std::fabs(delta - 1) < 1e-15) break;
    }
    return std::exp(-x + a * std::log(x) - std::lgamma(a)) * h;
}

/// Overlapping m-bit pattern counts with wrap-around (serial and approximate entropy tests).
std::vector<std::uint64_t> patternCounts(const std::vector<std::uint8_t>& bits, unsigned m) {
    std::vector<std::uint64_t> counts(std::size_t{1} << m, 0);
    if (m == 0) {
        counts[0] = bits.size();
        return counts;
    }
    const std::size_t n = bits.size();
    const std::uint32_t mask = (1u << m) - 1;
    std::uint32_t v = 0;
    for (unsigned i = 0; i + 1 < m; ++i) v = (v << 1) | bits[i % n];
    for (std::size_t i = 0; i < n; ++i) {
        v = ((v << 1) | bits[(i + m - 1) % n]) & mask;
        ++counts[v];
    }
    return counts;
}

double psiSquared(const std::vector<std::uint8_t>& bits, unsigned m) {
    if (m == 0) return 0;
    const auto counts = patternCounts(bits, m);
    double sum = 0;
    for (std::uint64_t c : counts) sum += double(c) * double(c);
    const double n = double(bits.size());
    return sum * double(std::uint64_t{1} << m) / n - n;
}
} // namespace

double igamc(double a, double x) {
    if (x <= 0 || a <= 0) return 1.0;
    if (x < a + 1) return 1.0 - gammaSeries(a, x);
    return gammaFraction(a, x);
}

double monobit(const std::vector<std::uint8_t>& bits) {
    long long s = 0;
    for (std::uint8_t b : bits) s += b ? 1 : -1;
    const double obs = std::fabs(double(s)) / std::sqrt(double(bits.size()));
    return std::erfc(obs / std::sqrt(2.0));
}

double blockFrequency(const std::vector<std::uint8_t>& bits, std::size_t m) {
    const std::size_t blocks = bits.size() / m;
    double chi = 0;
    for (std::size_t b = 0; b < blocks; ++b) {
        std::size_t ones = 0;
        for (std::size_t i = 0; i < m; ++i) ones += bits[b * m + i];
        const double pi = double(ones) / double(m) - 0.5;
        chi += pi * pi;
    }
    chi *= 4.0 * double(m);
    return igamc(double(blocks) / 2, chi / 2);
}

double runs(const std::vector<std::uint8_t>& bits) {
    const double n = double(bits.size());
    const double pi = double(std::accumulate(bits.begin(), bits.end(), std::uint64_t{0})) / n;
    if (std::fabs(pi - 0.5) >= 2 / std::sqrt(n)) return 0; // too biased for the test
    std::uint64_t v = 1;
    for (std::size_t i = 1; i < bits.size(); ++i) v += bits[i] != bits[i - 1];
    return std::erfc(std::fabs(double(v) - 2 * n * pi * (1 - pi)) / (2 * std::sqrt(2 * n) * pi * (1 - pi)));
}

double longestRunOfOnes(const std::vector<std::uint8_t>& bits) {
    const std::size_t n = bits.size();
    std::size_t m, k, lo;
    std::vector<double> pi;
    if (n < 6272) {
        m = 8, k = 3, lo = 1;
        pi = {0.2148, 0.3672, 0.2305, 0.1875};
    } else if (n < 750000) {
        m = 128, k = 5, lo = 4;
        pi = {0.1174, 0.2430, 0.2493, 0.1752, 0.1027, 0.1124};
    } else {
        m = 10000, k = 6, lo = 10;
        pi = {0.0882, 0.2092, 0.2483, 0.1933, 0.1208, 0.0675, 0.0727};
    }
    const std::size_t blocks = n / m;
    std::vector<double> v(k + 1, 0);
    for (std::size_t b = 0; b < blocks; ++b) {
        std::size_t longest = 0, run = 0;
        for (std::size_t i = 0; i < m; ++i) {
            run = bits[b * m + i] ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        const std::size_t cls = longest <= lo ? 0 : std::min(longest - lo, k);
        ++v[cls];
    }
    double chi = 0;
    for (std::size_t i = 0; i <= k; ++i) chi += (v[i] - double(blocks) * pi[i]) * (v[i] - double(blocks) * pi[i]) / (double(blocks) * pi[i]);
    return igamc(double(k) / 2, chi / 2);
}

std::pair<double, double> serial(const std::vector<std::uint8_t>& bits, unsigned m) {
    const double p0 = psiSquared(bits, m), p1 = psiSquared(bits, m - 1), p2 = m >= 2 ? psiSquared(bits, m - 2) : 0;
    const double d1 = p0 - p1, d2 = p0 - 2 * p1 + p2;
    return {igamc(std::pow(2.0, m - 2.0), d1 / 2), igamc(std::pow(2.0, m - 3.0), d2 / 2)};
}

double approximateEntropy(const std::vector<std::uint8_t>& bits, unsigned m) {
    const double n = double(bits.size());
    auto phi = [&](unsigned mm) {
        if (mm == 0) return 0.0;
        double sum = 0;
        for (std::uint64_t c : patternCounts(bits, mm))
            if (c) sum += double(c) / n * std::log(double(c) / n);
        return sum;
    };
    const double apEn = phi(m) - phi(m + 1);
    const double chi = 2 * n * (std::log(2.0) - apEn);
    return igamc(std::pow(2.0, m - 1.0), chi / 2);
}

double cumulativeSums(const std::vector<std::uint8_t>& bits, bool forward) {
    const std::size_t n = bits.size();
    long long s = 0, z = 0;
    for (std::size_t i = 0; i < n; ++i) {
        s += bits[forward ? i : n - 1 - i] ? 1 : -1;
        z = std::max(z, std::llabs(s));
    }
    const double nn = double(n), zz = double(z), sq = std::sqrt(nn);
    double sum1 = 0, sum2 = 0;
    // Summation limits truncated toward zero, as in the NIST reference implementation.
    for (long long k = static_cast<long long>((-nn / zz + 1) / 4); k <= static_cast<long long>((nn / zz - 1) / 4); ++k)
        sum1 += normalCdf((4.0 * k + 1) * zz / sq) - normalCdf((4.0 * k - 1) * zz / sq);
    for (long long k = static_cast<long long>((-nn / zz - 3) / 4); k <= static_cast<long long>((nn / zz - 1) / 4); ++k)
        sum2 += normalCdf((4.0 * k + 3) * zz / sq) - normalCdf((4.0 * k + 1) * zz / sq);
    return std::clamp(1.0 - sum1 + sum2, 0.0, 1.0);
}

std::size_t linearComplexityOf(const std::uint8_t* s, std::size_t n) {
    std::vector<std::uint8_t> c(n + 1, 0), b(n + 1, 0), t;
    c[0] = b[0] = 1;
    std::size_t l = 0;
    long long m = -1;
    for (std::size_t i = 0; i < n; ++i) {
        std::uint8_t d = s[i];
        for (std::size_t j = 1; j <= l; ++j) d ^= c[j] & s[i - j];
        if (d) {
            t = c;
            const std::size_t shift = static_cast<std::size_t>(static_cast<long long>(i) - m);
            for (std::size_t j = 0; j + shift <= n; ++j) c[j + shift] ^= b[j];
            if (l <= i / 2) {
                l = i + 1 - l;
                m = static_cast<long long>(i);
                b = t;
            }
        }
    }
    return l;
}

double linearComplexity(const std::vector<std::uint8_t>& bits, std::size_t m) {
    static const double pi[] = {0.010417, 0.03125, 0.125, 0.5, 0.25, 0.0625, 0.020833};
    const std::size_t blocks = bits.size() / m;
    const double mm = double(m);
    const double mu = mm / 2 + (9 + (m % 2 ? 1.0 : -1.0)) / 36 - (mm / 3 + 2.0 / 9) / std::pow(2.0, mm);
    double v[7] = {};
    for (std::size_t b = 0; b < blocks; ++b) {
        const double l = double(linearComplexityOf(bits.data() + b * m, m));
        const double t = (m % 2 ? -1.0 : 1.0) * (l - mu) + 2.0 / 9;
        const int cls = t <= -2.5 ? 0 : t <= -1.5 ? 1 : t <= -0.5 ? 2 : t <= 0.5 ? 3 : t <= 1.5 ? 4 : t <= 2.5 ? 5 : 6;
        ++v[cls];
    }
    double chi = 0;
    for (int i = 0; i < 7; ++i) chi += (v[i] - double(blocks) * pi[i]) * (v[i] - double(blocks) * pi[i]) / (double(blocks) * pi[i]);
    return igamc(3, chi / 2);
}

} // namespace nist

bool RandomnessTest::passed() const {
    return std::all_of(pValues.begin(), pValues.end(), [](double p) { return p >= 0.01; });
}

int RandomnessReport::failed() const {
    int f = 0;
    for (const RandomnessTest& t : tests)
        if (!t.pValues.empty() && !t.passed()) ++f;
    return f;
}

std::string RandomnessReport::verdict() const {
    double lowest = 1;
    int run = 0;
    for (const RandomnessTest& t : tests) {
        if (t.pValues.empty()) continue;
        ++run;
        for (double p : t.pValues) lowest = std::min(lowest, p);
    }
    if (run == 0) return "too few bits to test";
    const int f = failed();
    if (f == 0) return "consistent with random bits (encrypted, well compressed, or random)";
    if (f == 1 && lowest >= 1e-4) return "probably random (one marginal failure is expected now and then)";
    if (lowest < 1e-10 || f >= 3) return "not random: clearly structured, biased or patterned";
    return "doubtful: some tests fail";
}

RandomnessReport randomnessTests(const BitSource& src, BitPos begin, std::uint64_t count, JobControl& control, std::uint64_t maxBits) {
    RandomnessReport rep;
    const std::uint64_t n = std::min({count, maxBits, src.bitSize() > begin ? src.bitSize() - begin : 0});
    rep.bits = n;
    std::vector<std::uint8_t> bits(n);
    for (std::uint64_t i = 0; i < n; i += 64) {
        const unsigned take = static_cast<unsigned>(std::min<std::uint64_t>(64, n - i));
        const std::uint64_t w = readBits(src, begin + i, take);
        for (unsigned k = 0; k < take; ++k) bits[i + k] = static_cast<std::uint8_t>((w >> (take - 1 - k)) & 1u);
    }
    control.setTotal(9);
    auto add = [&](std::string name, std::vector<double> p, std::string note = {}) {
        rep.tests.push_back({std::move(name), std::move(p), std::move(note)});
        control.advance(1);
        return !control.cancelled();
    };
    const auto log2n = n ? static_cast<unsigned>(std::floor(std::log2(double(n)))) : 0;
    const std::vector<double> none;
    if (!add("Frequency (monobit)", n >= 100 ? std::vector<double>{nist::monobit(bits)} : none, "share of ones")) return rep;
    if (!add("Block frequency (128-bit blocks)", n >= 128 * 20 ? std::vector<double>{nist::blockFrequency(bits, 128)} : none, "share of ones per block")) return rep;
    if (!add("Runs", n >= 100 ? std::vector<double>{nist::runs(bits)} : none, "runs of equal bits")) return rep;
    if (!add("Longest run of ones", n >= 128 ? std::vector<double>{nist::longestRunOfOnes(bits)} : none, "per block")) return rep;
    {
        const unsigned m = log2n > 6 ? std::min(16u, log2n - 5) : 0;
        std::vector<double> p;
        if (m >= 3) {
            const auto [a, b] = nist::serial(bits, m);
            p = {a, b};
        }
        if (!add("Serial (" + std::to_string(m) + "-bit patterns)", p, "frequency of all overlapping patterns")) return rep;
    }
    {
        const unsigned m = log2n > 7 ? std::min(10u, log2n - 6) : 0;
        if (!add("Approximate entropy (" + std::to_string(m) + " bits)", m >= 2 ? std::vector<double>{nist::approximateEntropy(bits, m)} : none,
                 "patterns of m and m+1 bits"))
            return rep;
    }
    if (!add("Cumulative sums (forward)", n >= 100 ? std::vector<double>{nist::cumulativeSums(bits, true)} : none, "random walk excursion")) return rep;
    if (!add("Cumulative sums (backward)", n >= 100 ? std::vector<double>{nist::cumulativeSums(bits, false)} : none, "random walk excursion")) return rep;
    {
        // 500-bit blocks; at most 2000 of them (the test is slow), and at least 200 for a fair result.
        std::vector<std::uint8_t> head(bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(std::min<std::uint64_t>(n, 500 * 2000)));
        add("Linear complexity (500-bit blocks)", head.size() >= 500 * 200 ? std::vector<double>{nist::linearComplexity(head, 500)} : none,
            "an LFSR (scrambler, PRBS) has low complexity");
    }
    return rep;
}

} // namespace bd
