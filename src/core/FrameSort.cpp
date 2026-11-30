// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FrameSort.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>

namespace bd {

FrameOrder::FrameOrder(std::uint64_t frames, std::uint64_t rows)
    : m_rows(rows), m_order(frames), m_inverse(frames) {}

namespace {

constexpr std::size_t kMaxKeys = 4;

/// Sort record: up to four normalized key words, then the frame number (makes the sort stable).
struct Record {
    std::array<std::uint64_t, kMaxKeys> key{};
    std::uint64_t frame = 0;

    bool operator<(const Record& o) const {
        if (key != o.key) {
            return key < o.key;
        }
        return frame < o.frame;
    }
};
static_assert(sizeof(Record) == 8 * (kMaxKeys + 1)); // written to run files as is

/// Sequential reader of one sorted run stored in a temporary file.
class RunReader {
public:
    RunReader(std::FILE* file, std::uint64_t count) : m_file(file), m_left(count) {
        std::rewind(m_file);
        fill();
    }
    ~RunReader() { std::fclose(m_file); }
    RunReader(const RunReader&) = delete;
    RunReader& operator=(const RunReader&) = delete;

    bool empty() const { return m_pos >= m_buffer.size(); }
    const Record& front() const { return m_buffer[m_pos]; }
    void pop() {
        if (++m_pos >= m_buffer.size()) {
            fill();
        }
    }

private:
    void fill() {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(m_left, 8192));
        m_buffer.resize(n);
        m_pos = 0;
        if (n && std::fread(m_buffer.data(), sizeof(Record), n, m_file) != n) {
            throw std::runtime_error("Cannot read sort data from a temporary file");
        }
        m_left -= n;
    }

    std::FILE* m_file;
    std::uint64_t m_left;
    std::vector<Record> m_buffer;
    std::size_t m_pos = 0;
};

} // namespace

JobResult sortFrames(const BitSource& src, const FrameSortOptions& options, std::shared_ptr<FrameOrder>& out,
                     JobControl& control) {
    JobResult result;
    const RowGeometry& g = options.geometry;
    const std::uint64_t frames = g.rowCount();
    if (options.keys.empty() || options.keys.size() > kMaxKeys) {
        result.error = "Choose one to four sort keys";
        return result;
    }
    control.setTotal(frames * 2);
    if (frames == 0) {
        out = std::make_shared<FrameOrder>(0, 0);
        return result;
    }

    const std::uint64_t runSize = std::max<std::uint64_t>(1024, options.memoryBudget / sizeof(Record));
    const std::uint64_t runs = (frames + runSize - 1) / runSize;
    const bool external = runs > 1;

    auto makeRecord = [&](std::uint64_t frame) {
        Record r;
        r.frame = frame;
        const BitPos start = g.rowStart(frame);
        for (std::size_t k = 0; k < options.keys.size(); ++k) {
            const SortKey& key = options.keys[k];
            std::uint64_t v = 0;
            if (key.values) {
                v = frame < key.values->size() ? (*key.values)[frame] : g.bitsInRow(frame);
            } else if (key.msbRight) {
                const auto n = static_cast<unsigned>(std::min<std::uint64_t>(key.bits, 64));
                const std::uint64_t raw = n ? readBits(src, start + key.offset + key.bits - n, n) : 0;
                for (unsigned i = 0; i < n; ++i) v |= ((raw >> i) & 1u) << (63 - i); // reversed, left-aligned
            } else {
                v = fieldSortKey(src, start + key.offset, key.bits, key.type);
            }
            r.key[k] = key.descending ? ~v : v;
        }
        return r;
    };

    // Phase 1: build sorted runs (in parallel).
    std::vector<Record> memoryRun; // the only run when everything fits in memory
    std::vector<std::FILE*> files(static_cast<std::size_t>(runs), nullptr);
    std::vector<std::uint64_t> counts(static_cast<std::size_t>(runs), 0);
    std::atomic<std::uint64_t> nextRun{0};
    std::mutex errorMutex;
    std::string error;
    const unsigned threads = static_cast<unsigned>(
        std::min<std::uint64_t>(std::max(1u, std::thread::hardware_concurrency()), external ? runs : 1));

    auto buildRuns = [&] {
        std::vector<Record> buffer;
        while (!control.cancelled()) {
            const std::uint64_t run = nextRun.fetch_add(1);
            if (run >= runs) {
                break;
            }
            const std::uint64_t first = run * runSize;
            const std::uint64_t last = std::min(frames, first + runSize);
            buffer.clear();
            buffer.reserve(static_cast<std::size_t>(last - first));
            for (std::uint64_t f = first; f < last; ++f) {
                buffer.push_back(makeRecord(f));
                if (((f - first) & 0xFFFF) == 0xFFFF) {
                    control.advance(0x10000);
                    if (control.cancelled()) {
                        return;
                    }
                }
            }
            control.advance((last - first) & 0xFFFF);
            std::sort(buffer.begin(), buffer.end());
            counts[static_cast<std::size_t>(run)] = buffer.size();
            if (!external) {
                memoryRun = std::move(buffer);
                return;
            }
            std::FILE* f = std::tmpfile();
            if (!f || std::fwrite(buffer.data(), sizeof(Record), buffer.size(), f) != buffer.size()) {
                if (f) {
                    std::fclose(f);
                }
                std::lock_guard lock(errorMutex);
                error = "Cannot write sort data to a temporary file (disk full?)";
                control.cancel();
                return;
            }
            files[static_cast<std::size_t>(run)] = f;
        }
    };
    {
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < threads; ++i) {
            pool.emplace_back(buildRuns);
        }
        buildRuns();
        for (std::thread& t : pool) {
            t.join();
        }
    }
    auto closeFiles = [&] {
        for (std::FILE*& f : files) {
            if (f) {
                std::fclose(f);
                f = nullptr;
            }
        }
    };
    if (control.cancelled()) {
        closeFiles();
        result.cancelled = error.empty();
        result.error = error;
        return result;
    }

    // Phase 2: merge the runs in key order, writing row -> frame and frame -> row.
    auto order = std::make_shared<FrameOrder>(frames, 0);
    std::uint64_t row = 0;
    std::uint64_t distinct = 0;
    std::array<std::uint64_t, kMaxKeys> lastKey{};
    std::uint64_t lastRow = 0;
    auto emit = [&](const Record& r) {
        if (distinct == 0 || r.key != lastKey) {
            ++distinct;
            lastKey = r.key;
            lastRow = row;
            order->m_order[row++] = r.frame;
        } else if (!options.uniqueKeys) {
            order->m_order[row++] = r.frame;
        }
        order->m_inverse[r.frame] = options.uniqueKeys ? lastRow : row - 1;
    };

    try {
        if (!external) {
            std::uint64_t n = 0;
            for (const Record& r : memoryRun) {
                emit(r);
                if ((++n & 0xFFFF) == 0) {
                    control.advance(0x10000);
                    if (control.cancelled()) {
                        result.cancelled = true;
                        return result;
                    }
                }
            }
            control.advance(n & 0xFFFF);
        } else {
            std::vector<std::unique_ptr<RunReader>> readers;
            for (std::size_t i = 0; i < files.size(); ++i) {
                readers.push_back(std::make_unique<RunReader>(files[i], counts[i]));
                files[i] = nullptr; // owned by the reader now
            }
            auto greater = [&](std::size_t a, std::size_t b) { return readers[b]->front() < readers[a]->front(); };
            std::priority_queue<std::size_t, std::vector<std::size_t>, decltype(greater)> heap(greater);
            for (std::size_t i = 0; i < readers.size(); ++i) {
                if (!readers[i]->empty()) {
                    heap.push(i);
                }
            }
            std::uint64_t n = 0;
            while (!heap.empty()) {
                const std::size_t i = heap.top();
                heap.pop();
                emit(readers[i]->front());
                readers[i]->pop();
                if (!readers[i]->empty()) {
                    heap.push(i);
                }
                if ((++n & 0xFFFF) == 0) {
                    control.advance(0x10000);
                    if (control.cancelled()) {
                        result.cancelled = true;
                        return result;
                    }
                }
            }
            control.advance(n & 0xFFFF);
        }
    } catch (const std::exception& e) {
        closeFiles();
        result.error = e.what();
        return result;
    }

    order->m_rows = row;
    order->m_distinct = distinct;
    out = std::move(order);
    return result;
}

} // namespace bd
