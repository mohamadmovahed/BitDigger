// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Autocorrelation.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <thread>

namespace bd {

PackedBits packBits(const BitSource& src, const std::vector<DiffRun>& ranges, std::uint64_t maxBits) {
    PackedBits out;
    std::uint64_t total = 0;
    for (const DiffRun& r : ranges) total += r.length;
    total = std::min(total, maxBits);
    out.words.assign((total + 63) / 64 + 1, 0); // one spare word: shifted reads never go past the end
    for (const DiffRun& r : ranges) {
        for (std::uint64_t done = 0; done < r.length && out.size < total;) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>({64 - (out.size & 63), r.length - done, total - out.size}));
            const std::uint64_t v = readBits(src, r.start + done, n);
            out.words[out.size >> 6] |= v << (64 - (out.size & 63) - n);
            out.size += n;
            done += n;
        }
    }
    return out;
}

namespace {
/// Number of positions i in [0, n - k) where bit i differs from bit i + k.
std::uint64_t differences(const PackedBits& b, std::uint64_t k) {
    const std::uint64_t count = b.size - k; // pairs
    const std::uint64_t q = k >> 6;
    const unsigned r = static_cast<unsigned>(k & 63);
    const std::uint64_t* w = b.words.data();
    const std::uint64_t full = count >> 6;
    std::uint64_t diff = 0;
    auto shifted = [&](std::uint64_t j) { return r ? (w[j + q] << r) | (w[j + q + 1] >> (64 - r)) : w[j + q]; };
    for (std::uint64_t j = 0; j < full; ++j) diff += static_cast<std::uint64_t>(std::popcount(w[j] ^ shifted(j)));
    if (const unsigned tail = static_cast<unsigned>(count & 63)) {
        const std::uint64_t mask = ~std::uint64_t{0} << (64 - tail);
        diff += static_cast<std::uint64_t>(std::popcount((w[full] ^ shifted(full)) & mask));
    }
    return diff;
}
} // namespace

std::vector<double> autocorrelation(const PackedBits& bits, std::uint64_t maxLag, JobControl& control, unsigned threads, bool removeMean) {
    if (bits.size < 2) return {};
    // Ones before each word, for the sums of x over [0, N - k) and [k, N) when removing the mean.
    std::vector<std::uint64_t> before;
    auto ones = [&](std::uint64_t end) { // ones in [0, end)
        const std::uint64_t w = end >> 6;
        const unsigned rest = static_cast<unsigned>(end & 63);
        return before[w] + (rest ? static_cast<std::uint64_t>(std::popcount(bits.words[w] & (~std::uint64_t{0} << (64 - rest)))) : 0);
    };
    double mean = 0;
    if (removeMean) {
        before.assign(bits.words.size() + 1, 0);
        for (std::size_t i = 0; i < bits.words.size(); ++i) before[i + 1] = before[i] + static_cast<std::uint64_t>(std::popcount(bits.words[i]));
        mean = 2.0 * static_cast<double>(ones(bits.size)) / static_cast<double>(bits.size) - 1.0;
        if (1.0 - mean * mean < 1e-12) removeMean = false; // constant data: nothing to centre
    }
    maxLag = std::min(maxLag, bits.size - 1);
    std::vector<double> r(maxLag + 1, 0.0);
    r[0] = 1.0;
    control.setTotal(maxLag);
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    threads = static_cast<unsigned>(std::min<std::uint64_t>(threads, std::max<std::uint64_t>(1, maxLag / 16)));
    std::atomic<std::uint64_t> next{1};
    auto work = [&] {
        constexpr std::uint64_t kChunk = 16;
        for (;;) {
            const std::uint64_t from = next.fetch_add(kChunk);
            if (from > maxLag || control.cancelled()) return;
            const std::uint64_t to = std::min(maxLag, from + kChunk - 1);
            for (std::uint64_t k = from; k <= to; ++k) {
                const std::uint64_t n = bits.size - k;
                // agreements - disagreements = n - 2 * disagreements
                const double sum = static_cast<double>(n) - 2.0 * static_cast<double>(differences(bits, k));
                if (!removeMean) {
                    r[k] = sum / static_cast<double>(n);
                } else {
                    // sum (x_i - m)(x_{i+k} - m) = sum x_i x_{i+k} - m (S1 + S2) + n m^2
                    const double s1 = 2.0 * static_cast<double>(ones(n)) - static_cast<double>(n);
                    const double s2 = 2.0 * static_cast<double>(ones(bits.size) - ones(k)) - static_cast<double>(n);
                    r[k] = (sum - mean * (s1 + s2) + static_cast<double>(n) * mean * mean) / (static_cast<double>(n) * (1.0 - mean * mean));
                }
            }
            control.advance(to - from + 1);
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    return r;
}

} // namespace bd
