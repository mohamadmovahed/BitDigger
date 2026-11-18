// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <cstdio>
#include <mutex>
#include <vector>

namespace bd {

/// One search result: a bit range plus a little metadata. 16 bytes, so 100 million hits fit in 1.6 GB of disk.
struct Hit {
    BitPos pos = 0;
    std::uint32_t bits = 0;  ///< length in bits
    std::uint16_t count = 0; ///< characters / digits (strings) or bit errors (pattern)
    std::uint8_t kind = 0;   ///< HitKind
    std::uint8_t flags = 0;  ///< HitFlags
};
static_assert(sizeof(Hit) == 16);

enum HitKind : std::uint8_t { HitAscii = 1, HitBcd = 2, HitPattern = 3 };
enum HitFlags : std::uint8_t { HitInverted = 1 };

/// Append-only list of hits. The newest hits stay in memory; older ones spill to an anonymous temporary file,
/// so result sets can be far larger than RAM. Safe to read from one thread while another appends.
class ResultStore {
public:
    explicit ResultStore(std::size_t memoryHits = 1u << 20);
    ~ResultStore();
    ResultStore(const ResultStore&) = delete;
    ResultStore& operator=(const ResultStore&) = delete;

    void append(const Hit* hits, std::size_t n);
    std::uint64_t size() const;
    Hit at(std::uint64_t index) const;
    /// Longest hit so far (bits), to find hits that start before a range but reach into it.
    std::uint32_t maxBits() const;
    /// First index whose pos >= `pos`. Requires hits appended in position order.
    std::uint64_t lowerBound(BitPos pos) const;

private:
    Hit atLocked(std::uint64_t index) const;
    void spillLocked();

    mutable std::mutex m_mutex;
    std::size_t m_memoryHits;
    std::vector<Hit> m_memory;     ///< hits [m_fileCount, size)
    std::FILE* m_file = nullptr;   ///< hits [0, m_fileCount)
    std::uint64_t m_fileCount = 0;
    std::uint32_t m_maxBits = 0;
    mutable std::vector<Hit> m_page;
    mutable std::uint64_t m_pageStart = ~std::uint64_t{0};
};

} // namespace bd
