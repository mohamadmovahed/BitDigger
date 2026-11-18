// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bd {

/// Position of a bit inside a source, counted from the first bit of the first byte.
/// 64 bits cover files far beyond 100 GB (8e11 bits).
using BitPos = std::uint64_t;

/// Read-only random-access bit stream. Bits are numbered MSB-first within each byte
/// (bit 0 is the most significant bit of byte 0), after applying byteMap().
class BitSource {
public:
    virtual ~BitSource() = default;

    virtual std::uint64_t byteSize() const = 0;

    /// Contiguous read-only view of all raw bytes (memory-mapped for files).
    /// May be nullptr when byteSize() is 0. Readers must apply byteMap() to each byte.
    virtual const std::uint8_t* data() const = 0;

    /// Optional 256-entry translation applied to every byte when reading (bit order reversal, inversion).
    /// nullptr means identity.
    virtual const std::uint8_t* byteMap() const { return nullptr; }

    virtual std::string displayName() const = 0;

    /// Number of valid bits. Normally byteSize() * 8; derived data may end inside the last byte.
    virtual std::uint64_t bitSize() const { return byteSize() * 8; }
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

/// Byte-local view transforms that cost nothing to apply: the data is not copied.
struct BitTransform {
    bool lsbFirst = false; ///< Read the bits of each byte least-significant first.
    bool invert = false;   ///< Invert every bit.

    bool isIdentity() const { return !lsbFirst && !invert; }
    bool operator==(const BitTransform&) const = default;
};

/// Wraps another source and applies a BitTransform through byteMap().
class TransformSource final : public BitSource {
public:
    TransformSource(std::shared_ptr<const BitSource> base, BitTransform transform);

    std::uint64_t byteSize() const override { return m_base->byteSize(); }
    std::uint64_t bitSize() const override { return m_base->bitSize(); }
    const std::uint8_t* data() const override { return m_base->data(); }
    const std::uint8_t* byteMap() const override { return m_map.data(); }
    std::string displayName() const override { return m_base->displayName(); }

    const std::shared_ptr<const BitSource>& base() const { return m_base; }
    BitTransform transform() const { return m_transform; }

private:
    std::shared_ptr<const BitSource> m_base;
    BitTransform m_transform;
    std::array<std::uint8_t, 256> m_map{};
};

/// Applies `transform` to `base`; returns `base` itself for the identity transform.
std::shared_ptr<const BitSource> applyTransform(std::shared_ptr<const BitSource> base, BitTransform transform);

/// Reads `count` bits (0..64) starting at `pos`, MSB-first, returned right-aligned.
/// `map` is an optional per-byte translation (see BitSource::byteMap()).
/// The caller must ensure pos + count <= byteSize * 8.
std::uint64_t readBits(const std::uint8_t* data, std::uint64_t byteSize, BitPos pos, unsigned count,
                       const std::uint8_t* map = nullptr);

inline std::uint64_t readBits(const BitSource& src, BitPos pos, unsigned count) {
    return readBits(src.data(), src.byteSize(), pos, count, src.byteMap());
}

inline std::uint8_t readByte(const BitSource& src, std::uint64_t index) {
    const std::uint8_t* map = src.byteMap();
    const std::uint8_t b = src.data()[index];
    return map ? map[b] : b;
}

inline bool readBit(const BitSource& src, BitPos pos) {
    return (readByte(src, pos >> 3) >> (7 - (pos & 7))) & 1u;
}

} // namespace bd
