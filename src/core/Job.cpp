// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Job.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <thread>

namespace bd {

JobResult runChunked(std::uint64_t begin, std::uint64_t end, std::uint64_t chunkSize, const ChunkWork& work,
                     ResultStore& store, std::uint64_t maxHits, JobControl& control, unsigned threads) {
    JobResult result;
    if (maxHits == 0) {
        maxHits = ~std::uint64_t{0}; // no limit
    }
    control.setTotal(end > begin ? end - begin : 0);
    if (end <= begin) {
        return result;
    }
    chunkSize = std::max<std::uint64_t>(chunkSize, 1);
    const std::uint64_t chunks = (end - begin + chunkSize - 1) / chunkSize;
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    threads = static_cast<unsigned>(std::min<std::uint64_t>(threads, chunks));

    std::atomic<std::uint64_t> next{0};
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::map<std::uint64_t, std::vector<Hit>> pending; // finished chunks waiting for their turn
    std::uint64_t nextCommit = 0;
    std::uint64_t committed = 0;
    std::string error;

    auto worker = [&] {
        std::vector<Hit> hits;
        while (!stop.load(std::memory_order_relaxed) && !control.cancelled()) {
            const std::uint64_t index = next.fetch_add(1);
            if (index >= chunks) {
                break;
            }
            const std::uint64_t a = begin + index * chunkSize;
            const std::uint64_t b = std::min(end, a + chunkSize);
            hits.clear();
            try {
                work(a, b, hits);
            } catch (const std::exception& e) {
                std::lock_guard lock(mutex);
                error = e.what();
                stop = true;
                break;
            }
            control.advance(b - a);

            std::lock_guard lock(mutex);
            pending.emplace(index, std::move(hits));
            hits = {};
            // Commit every chunk that is next in order.
            for (auto it = pending.find(nextCommit); it != pending.end() && !stop; it = pending.find(nextCommit)) {
                std::vector<Hit>& v = it->second;
                const std::uint64_t room = maxHits - committed;
                const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(v.size(), room));
                try {
                    store.append(v.data(), n);
                } catch (const std::exception& e) {
                    error = e.what();
                    stop = true;
                }
                committed += n;
                if (n < v.size() || committed >= maxHits) {
                    result.limitReached = committed >= maxHits;
                    stop = true;
                }
                pending.erase(it);
                ++nextCommit;
            }
        }
    };

    std::vector<std::thread> pool;
    for (unsigned i = 1; i < threads; ++i) {
        pool.emplace_back(worker);
    }
    worker();
    for (std::thread& t : pool) {
        t.join();
    }
    result.cancelled = control.cancelled();
    result.error = error;
    return result;
}

} // namespace bd
