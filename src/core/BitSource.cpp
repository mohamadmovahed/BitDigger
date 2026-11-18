// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitSource.h"

#include <algorithm>
#include <utility>

namespace bd {

MemorySource::MemorySource(std::vector<std::uint8_t> bytes, std::string name)
    : m_bytes(std::move(bytes)), m_name(std::move(name)) {}

namespace {
std::uint8_t reverseBits(std::uint8_t b) {
    b = static_cast<std::uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = static_cast<std::uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = static_cast<std::uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}
} // namespace

TransformSource::TransformSource(std::shared_ptr<const BitSource> base, BitTransform transform)
    : m_base(std::move(base)), m_transform(transform) {
    const std::uint8_t* inner = m_base->byteMap();
    for (int i = 0; i < 256; ++i) {
        std::uint8_t b = inner ? inner[i] : static_cast<std::uint8_t>(i);
        if (transform.lsbFirst) {
            b = reverseBits(b);
        }
        if (transform.invert) {
            b = static_cast<std::uint8_t>(~b);
        }
        m_map[static_cast<std::size_t>(i)] = b;
    }
}

std::shared_ptr<const BitSource> applyTransform(std::shared_ptr<const BitSource> base, BitTransform transform) {
    if (!base || transform.isIdentity()) {
        return base;
    }
    return std::make_shared<TransformSource>(std::move(base), transform);
}

namespace {
template <typename ByteAt>
std::uint64_t readBitsImpl(ByteAt byteAt, std::uint64_t byteSize, BitPos pos, unsigned count) {
    const std::uint64_t byte = pos >> 3;
    const unsigned shift = static_cast<unsigned>(pos & 7);

    // Fast path: the requested bits lie inside one 8-byte big-endian word.
    if (count + shift <= 64 && byte + 8 <= byteSize) {
        std::uint64_t w = 0;
        for (int i = 0; i < 8; ++i) {
            w = (w << 8) | byteAt(byte + i);
        }
        w <<= shift;
        return w >> (64 - count);
    }

    // General path: near the end of the data, or spanning 9 bytes.
    std::uint64_t value = 0;
    unsigned remaining = count;
    while (remaining > 0) {
        const std::uint8_t b = byteAt(pos >> 3);
        const unsigned bitInByte = static_cast<unsigned>(pos & 7);
        const unsigned avail = 8 - bitInByte;
        const unsigned take = std::min(avail, remaining);
        const unsigned bits = (b >> (avail - take)) & ((1u << take) - 1u);
        value = (value << take) | bits;
        remaining -= take;
        pos += take;
    }
    return value;
}
} // namespace

std::uint64_t readBits(const std::uint8_t* data, std::uint64_t byteSize, BitPos pos, unsigned count,
                       const std::uint8_t* map) {
    if (count == 0) {
        return 0;
    }
    if (map) {
        return readBitsImpl([=](std::uint64_t i) { return map[data[i]]; }, byteSize, pos, count);
    }
    return readBitsImpl([=](std::uint64_t i) { return data[i]; }, byteSize, pos, count);
}

} // namespace bd
