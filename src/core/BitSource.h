// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bd {

/// Position of a bit inside a source, counted from the first bit of the first byte.
/// 64 bits cover files far beyond 100 GB (8e11 bits).
using BitPos = std::uint64_t;

/// Read-only random-access bit stream. Bits are numbered MSB-first within each byte
/// (bit 0 is the most significant bit of byte 0).
class BitSource {
public:
    virtual ~BitSource() = default;

    virtual std::uint64_t byteSize() const = 0;

    /// Contiguous read-only view of all bytes (memory-mapped for files).
    /// May be nullptr when byteSize() is 0.
    virtual const std::uint8_t* data() const = 0;

    virtual std::string displayName() const = 0;

    std::uint64_t bitSize() const { return byteSize() * 8; }
};

/// In-memory source, used for tests and for small derived data.
class MemorySource final : public BitSource {
public:
    explicit MemorySource(std::vector<std::uint8_t> bytes, std::string name = "memory");

    std::uint64_t byteSize() const override { return m_bytes.size(); }
    const std::uint8_t* data() const override { return m_bytes.data(); }
    std::string displayName() const override { return m_name; }

private:
    std::vector<std::uint8_t> m_bytes;
    std::string m_name;
};

/// Reads `count` bits (0..64) starting at `pos`, MSB-first, returned right-aligned.
/// The caller must ensure pos + count <= bitSize.
std::uint64_t readBits(const std::uint8_t* data, std::uint64_t byteSize, BitPos pos, unsigned count);

inline std::uint64_t readBits(const BitSource& src, BitPos pos, unsigned count) {
    return readBits(src.data(), src.byteSize(), pos, count);
}

inline bool readBit(const BitSource& src, BitPos pos) {
    return (src.data()[pos >> 3] >> (7 - (pos & 7))) & 1u;
}

} // namespace bd
