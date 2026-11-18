// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ResultStore.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace bd {

/// Shared between a running job and the UI: progress, cancellation.
class JobControl {
public:
    void cancel() { m_cancel.store(true, std::memory_order_relaxed); }
    bool cancelled() const { return m_cancel.load(std::memory_order_relaxed); }

    void setTotal(std::uint64_t total) { m_total.store(total, std::memory_order_relaxed); }
    void advance(std::uint64_t amount) { m_done.fetch_add(amount, std::memory_order_relaxed); }
    std::uint64_t total() const { return m_total.load(std::memory_order_relaxed); }
    std::uint64_t done() const { return m_done.load(std::memory_order_relaxed); }
    double fraction() const {
        const std::uint64_t t = total();
        return t ? static_cast<double>(done()) / static_cast<double>(t) : 0.0;
    }

private:
    std::atomic<bool> m_cancel{false};
    std::atomic<std::uint64_t> m_total{0};
    std::atomic<std::uint64_t> m_done{0};
};

struct JobResult {
    bool cancelled = false;
    bool limitReached = false; ///< stopped early at the maximum number of results
    std::string error;
};

/// Work for one chunk [begin, end) of start positions. Hits must be appended in position order.
/// The work may read data beyond `end` (to finish a run or a pattern that starts inside the chunk).
using ChunkWork = std::function<void(std::uint64_t begin, std::uint64_t end, std::vector<Hit>& out)>;

/// Splits [begin, end) into chunks run on all cores and appends the hits to `store` in chunk order, so the
/// store stays sorted by position. Stops after `maxHits` hits or when cancelled. Progress is counted in
/// positions (setTotal is called with end - begin).
JobResult runChunked(std::uint64_t begin, std::uint64_t end, std::uint64_t chunkSize, const ChunkWork& work,
                     ResultStore& store, std::uint64_t maxHits, JobControl& control, unsigned threads = 0);

} // namespace bd
