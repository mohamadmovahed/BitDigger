// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace bd {

/// A fixed-size array of 64-bit values. Small arrays live in memory; large ones in a memory-mapped temporary
/// file that is deleted when the array is destroyed, so they can exceed RAM.
class TempArray {
public:
    explicit TempArray(std::uint64_t count, std::uint64_t memoryLimitBytes = 256u << 20);
    ~TempArray();
    TempArray(const TempArray&) = delete;
    TempArray& operator=(const TempArray&) = delete;

    std::uint64_t size() const { return m_count; }
    std::uint64_t* data() { return m_data; }
    const std::uint64_t* data() const { return m_data; }
    std::uint64_t& operator[](std::uint64_t i) { return m_data[i]; }
    std::uint64_t operator[](std::uint64_t i) const { return m_data[i]; }
    bool onDisk() const { return m_mapped; }

private:
    std::uint64_t m_count = 0;
    std::uint64_t* m_data = nullptr;
    std::vector<std::uint64_t> m_memory;
    bool m_mapped = false;
#ifdef _WIN32
    void* m_file = nullptr;
    void* m_mapping = nullptr;
#endif
};

} // namespace bd
