// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace bd {

/// Collects the output bits of a tool. Bits stay in memory up to a limit, then go to an anonymous temporary
/// file, so outputs can be as large as the input. finish() turns the bits into a read-only BitSource
/// (memory-mapped for large outputs) with an exact bit length.
class BitWriter {
public:
    explicit BitWriter(std::uint64_t memoryLimitBytes = std::uint64_t{64} << 20);
    ~BitWriter();
    BitWriter(const BitWriter&) = delete;
    BitWriter& operator=(const BitWriter&) = delete;

    void writeBit(bool bit) {
        m_current = static_cast<std::uint8_t>(m_current | (bit ? 0x80u >> m_used : 0u));
        if (++m_used == 8) {
            pushByte();
        }
        ++m_bits;
    }

    /// Writes the low `count` bits of `value` (0..64), most significant first.
    void writeBits(std::uint64_t value, unsigned count);

    std::uint64_t bitCount() const { return m_bits; }

    /// Ends writing and returns the data. The writer must not be used afterwards.
    std::shared_ptr<const BitSource> finish(std::string name);

private:
    void pushByte();
    void flushBuffer();

    std::vector<std::uint8_t> m_buffer;
    std::uint64_t m_memoryLimit;
    std::FILE* m_file = nullptr;
    std::uint64_t m_fileBytes = 0;
    std::uint8_t m_current = 0;
    unsigned m_used = 0;
    std::uint64_t m_bits = 0;
};

} // namespace bd
