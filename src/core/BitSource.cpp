// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/BitSource.h"

#include <algorithm>
#include <utility>

namespace bd {

MemorySource::MemorySource(std::vector<std::uint8_t> bytes, std::string name)
    : m_bytes(std::move(bytes)), m_name(std::move(name)) {}

std::uint64_t readBits(const std::uint8_t* data, std::uint64_t byteSize, BitPos pos, unsigned count) {
    if (count == 0) {
        return 0;
    }
    const std::uint64_t byte = pos >> 3;
    const unsigned shift = static_cast<unsigned>(pos & 7);

    // Fast path: the requested bits lie inside one 8-byte big-endian word.
    if (count + shift <= 64 && byte + 8 <= byteSize) {
        std::uint64_t w = 0;
        for (int i = 0; i < 8; ++i) {
            w = (w << 8) | data[byte + i];
        }
        w <<= shift;
        return w >> (64 - count);
    }

    // General path: near the end of the data, or spanning 9 bytes.
    std::uint64_t value = 0;
    unsigned remaining = count;
    while (remaining > 0) {
        const std::uint8_t b = data[pos >> 3];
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

} // namespace bd
