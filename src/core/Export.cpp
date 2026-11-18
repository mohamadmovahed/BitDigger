// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Export.h"

#include <algorithm>

namespace bd {

namespace {
/// Byte i of the range: 8 bits from pos + 8i, zero padded past the end of the range.
std::uint8_t byteAt(const BitSource& src, BitPos pos, std::uint64_t bits, std::uint64_t i) {
    const std::uint64_t start = i * 8;
    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(8, bits - start));
    return static_cast<std::uint8_t>(readBits(src, pos + start, n) << (8 - n));
}

std::uint64_t clampBits(const BitSource& src, BitPos pos, std::uint64_t bits) {
    return pos >= src.bitSize() ? 0 : std::min(bits, src.bitSize() - pos);
}

void setTruncated(bool* truncated, bool value) {
    if (truncated) {
        *truncated = value;
    }
}

constexpr char kHex[] = "0123456789ABCDEF";
} // namespace

std::string bitsAsBinary(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated) {
    bits = clampBits(src, pos, bits);
    std::string s;
    s.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(bits + bits / 8, maxChars)));
    for (std::uint64_t i = 0; i < bits; ++i) {
        if (s.size() >= maxChars) {
            setTruncated(truncated, true);
            return s;
        }
        if (i > 0 && i % 8 == 0) {
            s += ' ';
        }
        s += readBit(src, pos + i) ? '1' : '0';
    }
    setTruncated(truncated, false);
    return s;
}

std::string bitsAsHex(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars, bool* truncated) {
    bits = clampBits(src, pos, bits);
    const std::uint64_t bytes = (bits + 7) / 8;
    std::string s;
    for (std::uint64_t i = 0; i < bytes; ++i) {
        if (s.size() >= maxChars) {
            setTruncated(truncated, true);
            return s;
        }
        if (i > 0) {
            s += ' ';
        }
        const std::uint8_t b = byteAt(src, pos, bits, i);
        s += kHex[b >> 4];
        s += kHex[b & 15];
    }
    setTruncated(truncated, false);
    return s;
}

std::string bitsAsCArray(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated) {
    bits = clampBits(src, pos, bits);
    const std::uint64_t bytes = (bits + 7) / 8;
    std::string s = "const unsigned char data[" + std::to_string(bytes) + "] = {";
    bool cut = false;
    for (std::uint64_t i = 0; i < bytes; ++i) {
        if (s.size() >= maxChars) {
            cut = true;
            break;
        }
        s += i % 12 == 0 ? "\n    " : " ";
        const std::uint8_t b = byteAt(src, pos, bits, i);
        s += "0x";
        s += kHex[b >> 4];
        s += kHex[b & 15];
        if (i + 1 < bytes) {
            s += ',';
        }
    }
    s += cut ? "\n    /* ... truncated ... */\n};" : "\n};";
    setTruncated(truncated, cut);
    return s;
}

std::string bitsAsBase64(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    bits = clampBits(src, pos, bits);
    const std::uint64_t bytes = (bits + 7) / 8;
    std::string s;
    for (std::uint64_t i = 0; i < bytes; i += 3) {
        if (s.size() >= maxChars) {
            setTruncated(truncated, true);
            return s;
        }
        const std::uint32_t b0 = byteAt(src, pos, bits, i);
        const std::uint32_t b1 = i + 1 < bytes ? byteAt(src, pos, bits, i + 1) : 0;
        const std::uint32_t b2 = i + 2 < bytes ? byteAt(src, pos, bits, i + 2) : 0;
        const std::uint32_t v = b0 << 16 | b1 << 8 | b2;
        s += kTable[(v >> 18) & 63];
        s += kTable[(v >> 12) & 63];
        s += i + 1 < bytes ? kTable[(v >> 6) & 63] : '=';
        s += i + 2 < bytes ? kTable[v & 63] : '=';
    }
    setTruncated(truncated, false);
    return s;
}

} // namespace bd
