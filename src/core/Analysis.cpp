// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Analysis.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bd {

std::vector<float> blockEntropy(const BitSource& src, BitPos begin, BitPos end, std::size_t blocks,
                                std::size_t sampleBytes, JobControl& control) {
    end = std::min(end, src.bitSize());
    std::vector<float> out;
    if (end <= begin || blocks == 0) {
        return out;
    }
    const std::uint64_t totalBytes = (end - begin) / 8;
    blocks = static_cast<std::size_t>(std::min<std::uint64_t>(blocks, std::max<std::uint64_t>(1, totalBytes)));
    out.assign(blocks, 0.f);
    control.setTotal(blocks);
    std::uint32_t hist[256];
    for (std::size_t b = 0; b < blocks; ++b) {
        if (control.cancelled()) {
            break;
        }
        const std::uint64_t first = totalBytes * b / blocks, last = totalBytes * (b + 1) / blocks;
        const std::uint64_t n = std::min<std::uint64_t>(last - first, sampleBytes);
        std::fill(std::begin(hist), std::end(hist), 0u);
        for (std::uint64_t i = 0; i < n; ++i) {
            ++hist[readBits(src, begin + (first + i) * 8, 8)];
        }
        double h = 0;
        for (std::uint32_t c : hist) {
            if (c) {
                const double p = double(c) / double(n);
                h -= p * std::log2(p);
            }
        }
        out[b] = static_cast<float>(h);
        control.advance(1);
    }
    return out;
}

JobResult diffSources(const BitSource& a, const BitSource& b, BitPos offsetB, ResultStore& store,
                      std::uint64_t maxHits, JobControl& control) {
    const BitPos sizeB = b.bitSize() > offsetB ? b.bitSize() - offsetB : 0;
    const BitPos common = std::min(a.bitSize(), sizeB);
    const ChunkWork work = [&](std::uint64_t begin, std::uint64_t end, std::vector<Hit>& out) {
        BitPos runStart = 0;
        bool inRun = false;
        auto close = [&](BitPos stop) {
            for (BitPos s = runStart; s < stop;) { // split very long runs
                const std::uint64_t len = std::min<std::uint64_t>(stop - s, std::uint64_t{1} << 31);
                out.push_back({s, static_cast<std::uint32_t>(len), 0, HitDiff, 0});
                s += len;
            }
            inRun = false;
        };
        for (BitPos p = begin; p < end;) {
            const auto n = static_cast<unsigned>(std::min<std::uint64_t>(64, end - p));
            std::uint64_t x = (readBits(a, p, n) ^ readBits(b, p + offsetB, n)) << (64 - n); // MSB = bit p
            unsigned i = 0;
            while (i < n) {
                if (inRun) {
                    const std::uint64_t same = ~x << i; // first equal bit ends the run
                    const unsigned k = same ? static_cast<unsigned>(std::countl_zero(same)) : 64;
                    if (i + k >= n) { i = n; break; }
                    close(p + i + k);
                    i += k;
                } else {
                    const std::uint64_t rest = x << i;
                    if (rest == 0) { i = n; break; }
                    const unsigned k = static_cast<unsigned>(std::countl_zero(rest));
                    runStart = p + i + k;
                    inRun = true;
                    i += k;
                }
            }
            p += n;
        }
        if (inRun) close(end);
    };
    JobResult r = runChunked(0, common, std::uint64_t{1} << 26, work, store, maxHits, control);
    if (!r.cancelled && !r.limitReached && a.bitSize() > common) {
        for (BitPos s = common; s < a.bitSize();) {
            const std::uint64_t len = std::min<std::uint64_t>(a.bitSize() - s, std::uint64_t{1} << 31);
            const Hit h{s, static_cast<std::uint32_t>(len), 0, HitDiff, HitOnlyHere};
            store.append(&h, 1);
            s += len;
        }
    }
    return r;
}

} // namespace bd
