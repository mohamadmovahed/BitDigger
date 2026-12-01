// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FrameFinder.h"

#include "core/Autocorrelation.h"
#include "core/ColumnStats.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bd {

namespace {
struct Peak {
    std::uint64_t lag;
    double value;
};
} // namespace

std::vector<FrameCandidate> findFrameStructure(const BitSource& src, const FrameFinderOptions& o, JobControl& control) {
    std::vector<FrameCandidate> out;
    const BitPos end = std::min(o.end, src.bitSize());
    if (end <= o.begin) return out;
    const std::uint64_t n = std::min(end - o.begin, o.sampleBits);
    if (n < 256) return out;
    const std::uint64_t maxLag = std::min<std::uint64_t>(o.maxPeriod ? o.maxPeriod : std::min<std::uint64_t>(65536, n / 3), n / 3);
    if (maxLag <= o.minPeriod) return out;

    // 1. Periods: autocorrelation peaks, each reduced to the shortest strong lag it is a multiple of.
    const PackedBits bits = packBits(src, {DiffRun{o.begin, n}}, n);
    const std::vector<double> r = autocorrelation(bits, maxLag, control, 0, true);
    if (control.cancelled() || r.size() < 3) return out;
    const double noise = 1.0 / std::sqrt(double(n));
    // A true period also correlates at its multiples; noise does not. Score each local peak by the mean
    // correlation at its first (up to) 8 multiples, in units of that mean's noise (noise / sqrt(K)).
    struct Scored {
        std::uint64_t lag;
        double z;
    };
    std::vector<Scored> scored;
    for (std::size_t k = std::max<std::size_t>(2, o.minPeriod); k + 1 < r.size(); ++k) {
        if (!(r[k] > r[k - 1] && r[k] >= r[k + 1] && r[k] > 3 * noise)) continue;
        double sum = 0;
        std::size_t count = 0;
        for (std::size_t m = k; m < r.size() && count < 8; m += k, ++count) sum += r[m];
        const double z = (sum / double(count)) / (noise / std::sqrt(double(count)));
        scored.push_back({k, z});
    }
    // Significant against the number of lags tried (the largest of L noise values is about sqrt(2 ln L) sigma).
    const double threshold = std::max(5.0, std::sqrt(2.0 * std::log(double(r.size()))) + 1.0);
    std::erase_if(scored, [&](const Scored& x) { return x.z < threshold; });
    std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.z > b.z; });
    if (scored.size() > 40) scored.resize(40);
    std::vector<Peak> periods;
    for (const Scored& p : scored) {
        Scored best = p;
        for (const Scored& q : scored)
            if (q.lag < best.lag && q.z >= 0.75 * p.z && p.lag % q.lag == 0) best = q;
        const bool known = std::any_of(periods.begin(), periods.end(), [&](const Peak& x) {
            return best.lag % x.lag == 0 || x.lag % best.lag == 0;
        });
        if (!known) periods.push_back({best.lag, r[best.lag]});
        if (periods.size() >= o.maxCandidates) break;
    }

    // 2. For each period: the bits that never change in the frames give the sync word and the frame start.
    for (const Peak& p : periods) {
        FrameCandidate c;
        c.period = p.lag;
        c.correlation = p.value;
        c.noise = noise;
        const std::uint64_t rows = n / p.lag;
        if (rows >= 4) {
            JobControl inner;
            const RowGeometry g{o.begin + n, p.lag, o.begin};
            const ColumnStats stats = computeColumnStats(src, g, 0, std::min<std::uint64_t>(rows, 4000), inner);
            auto segments = columnSegments(stats);
            // The longest constant run; one that wraps from the end of the row to its start counts as one.
            std::uint64_t bestOffset = 0, bestLength = 0;
            std::string bestValue;
            for (std::size_t i = 0; i < segments.size(); ++i) {
                if (segments[i].kind != ColumnKind::Constant) continue;
                std::uint64_t length = segments[i].length;
                std::string value = segments[i].value;
                if (i + 1 == segments.size() && segments.size() > 1 && segments.front().kind == ColumnKind::Constant &&
                    segments.front().offset == 0 && segments[i].offset + segments[i].length == p.lag) {
                    length += segments.front().length;
                    value += segments.front().value;
                }
                if (length > bestLength) {
                    bestLength = length;
                    bestOffset = segments[i].offset;
                    bestValue = value;
                }
            }
            if (bestLength >= 4) {
                c.constantBits = bestLength;
                c.sync = bestValue.substr(0, std::min<std::size_t>(64, bestValue.size()));
                c.shift = (o.begin + bestOffset) % p.lag;
                // 3. Check: how many frames start with the sync word (an eighth of its bits may be wrong).
                const std::size_t len = c.sync.size();
                const unsigned maxErrors = static_cast<unsigned>(len / 8);
                std::uint64_t frames = 0, hits = 0;
                BitPos first = c.shift;
                while (first < o.begin) first += p.lag;
                for (BitPos pos = first; pos + len <= o.begin + n && frames < 20000; pos += p.lag, ++frames) {
                    unsigned errors = 0;
                    for (std::size_t b = 0; b < len && errors <= maxErrors; b += 64) {
                        const unsigned take = static_cast<unsigned>(std::min<std::size_t>(64, len - b));
                        std::uint64_t want = 0;
                        for (unsigned k = 0; k < take; ++k) want = (want << 1) | (c.sync[b + k] == '1');
                        errors += static_cast<unsigned>(std::popcount(readBits(src, pos + b, take) ^ want));
                    }
                    if (errors <= maxErrors) ++hits;
                }
                c.syncHits = frames ? double(hits) / double(frames) : 0;
            }
        }
        const double strength = std::min(1.0, c.correlation / (20 * noise));
        c.confidence = c.sync.empty() ? 0.3 * strength
                                      : std::min(1.0, 0.25 * strength + 0.75 * c.syncHits * std::min(1.0, double(c.constantBits) / 12.0));
        out.push_back(c);
    }
    std::stable_sort(out.begin(), out.end(), [](const FrameCandidate& a, const FrameCandidate& b) { return a.confidence > b.confidence; });
    return out;
}

} // namespace bd
