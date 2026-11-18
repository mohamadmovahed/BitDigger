// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ResultStore.h"

#include <algorithm>
#include <stdexcept>

namespace bd {

namespace {
constexpr std::uint64_t kPageHits = 4096;

int seek64(std::FILE* f, std::uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(f, static_cast<long long>(offset), SEEK_SET);
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET);
#endif
}
} // namespace

ResultStore::ResultStore(std::size_t memoryHits) : m_memoryHits(std::max<std::size_t>(memoryHits, 16)) {}

ResultStore::~ResultStore() {
    if (m_file) {
        std::fclose(m_file);
    }
}

void ResultStore::append(const Hit* hits, std::size_t n) {
    std::lock_guard lock(m_mutex);
    for (std::size_t i = 0; i < n; ++i) {
        m_maxBits = std::max(m_maxBits, hits[i].bits);
        m_memory.push_back(hits[i]);
        if (m_memory.size() >= m_memoryHits) {
            spillLocked();
        }
    }
}

void ResultStore::spillLocked() {
    if (!m_file) {
        m_file = std::tmpfile(); // deleted automatically when closed
        if (!m_file) {
            m_memoryHits *= 2; // cannot spill: keep growing in memory
            return;
        }
    }
    seek64(m_file, m_fileCount * sizeof(Hit));
    const std::size_t written = std::fwrite(m_memory.data(), sizeof(Hit), m_memory.size(), m_file);
    if (written != m_memory.size()) {
        throw std::runtime_error("Cannot write search results to the temporary file (disk full?)");
    }
    m_fileCount += written;
    m_memory.clear();
}

std::uint64_t ResultStore::size() const {
    std::lock_guard lock(m_mutex);
    return m_fileCount + m_memory.size();
}

std::uint32_t ResultStore::maxBits() const {
    std::lock_guard lock(m_mutex);
    return m_maxBits;
}

Hit ResultStore::at(std::uint64_t index) const {
    std::lock_guard lock(m_mutex);
    return atLocked(index);
}

Hit ResultStore::atLocked(std::uint64_t index) const {
    if (index >= m_fileCount) {
        return m_memory.at(static_cast<std::size_t>(index - m_fileCount));
    }
    const std::uint64_t page = index / kPageHits * kPageHits;
    if (page != m_pageStart) {
        const std::uint64_t n = std::min(kPageHits, m_fileCount - page);
        m_page.resize(static_cast<std::size_t>(n));
        std::fflush(m_file);
        seek64(m_file, page * sizeof(Hit));
        if (std::fread(m_page.data(), sizeof(Hit), m_page.size(), m_file) != m_page.size()) {
            throw std::runtime_error("Cannot read search results from the temporary file");
        }
        m_pageStart = page;
    }
    return m_page[static_cast<std::size_t>(index - page)];
}

std::uint64_t ResultStore::lowerBound(BitPos pos) const {
    std::lock_guard lock(m_mutex);
    std::uint64_t lo = 0;
    std::uint64_t hi = m_fileCount + m_memory.size();
    while (lo < hi) {
        const std::uint64_t mid = lo + (hi - lo) / 2;
        if (atLocked(mid).pos < pos) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

} // namespace bd
