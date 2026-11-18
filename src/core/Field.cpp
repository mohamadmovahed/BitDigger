// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Field.h"

#include "core/Inspector.h"

#include <algorithm>

namespace bd {

std::string_view fieldTypeName(FieldType type) {
    switch (type) {
    case FieldType::Unsigned:
        return "Unsigned";
    case FieldType::Signed:
        return "Signed";
    case FieldType::UnsignedLE:
        return "Unsigned LE";
    case FieldType::SignedLE:
        return "Signed LE";
    case FieldType::Hex:
        return "Hex";
    case FieldType::Binary:
        return "Binary";
    case FieldType::Ascii:
        return "ASCII";
    case FieldType::Bcd:
        return "BCD";
    case FieldType::Tbcd:
        return "TBCD";
    }
    return "?";
}

namespace {
/// Reads up to 64 bits, padding with zeros past the end of the data.
std::uint64_t readPadded(const BitSource& src, BitPos start, unsigned bits) {
    const std::uint64_t total = src.bitSize();
    if (start >= total || bits == 0) {
        return 0;
    }
    const auto avail = static_cast<unsigned>(std::min<std::uint64_t>(bits, total - start));
    return readBits(src, start, avail) << (bits - avail);
}

bool isLittleEndian(FieldType t) {
    return t == FieldType::UnsignedLE || t == FieldType::SignedLE;
}
} // namespace

std::string formatField(const BitSource& src, BitPos start, std::uint64_t bits, FieldType type,
                        const BcdOptions& bcd, std::size_t maxChars) {
    if (bits == 0 || start >= src.bitSize()) {
        return {};
    }
    bits = std::min(bits, src.bitSize() - start);
    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
    switch (type) {
    case FieldType::Unsigned:
    case FieldType::Signed:
    case FieldType::UnsignedLE:
    case FieldType::SignedLE: {
        std::uint64_t v = readBits(src, start, n);
        if (isLittleEndian(type) && n % 8 == 0) {
            v = swapBytes(v, n / 8);
        }
        const bool isSigned = type == FieldType::Signed || type == FieldType::SignedLE;
        return isSigned ? std::to_string(signExtend(v, n)) : std::to_string(v);
    }
    case FieldType::Hex: {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string s;
        const std::uint64_t digits = (bits + 3) / 4;
        for (std::uint64_t i = 0; i < digits && s.size() < maxChars; ++i) {
            const auto b = static_cast<unsigned>(std::min<std::uint64_t>(4, bits - i * 4));
            s += kHex[readBits(src, start + i * 4, b) << (4 - b)];
        }
        return s;
    }
    case FieldType::Binary: {
        std::string s;
        for (std::uint64_t i = 0; i < bits && s.size() < maxChars; ++i) {
            s += readBit(src, start + i) ? '1' : '0';
        }
        return s;
    }
    case FieldType::Ascii:
        return asciiText(src, start, bits, maxChars);
    case FieldType::Bcd:
    case FieldType::Tbcd: {
        BcdOptions o = bcd;
        o.swapNibbles = type == FieldType::Tbcd;
        return bcdText(src, start, bits, o, maxChars);
    }
    }
    return {};
}

std::uint64_t fieldSortKey(const BitSource& src, BitPos start, std::uint64_t bits, FieldType type) {
    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(bits, 64));
    if (n == 0) {
        return 0;
    }
    std::uint64_t v = readPadded(src, start, n);
    if (isLittleEndian(type) && n % 8 == 0) {
        v = swapBytes(v, n / 8);
    }
    if (type == FieldType::Tbcd) {
        // Digits are stored low nibble first: swap the nibbles of each byte so the digits compare in order.
        std::uint64_t swapped = 0;
        for (unsigned i = 0; i + 8 <= n; i += 8) {
            const unsigned shift = n - 8 - i;
            const std::uint64_t byte = (v >> shift) & 0xFF;
            swapped |= (((byte & 0x0F) << 4) | (byte >> 4)) << shift;
        }
        if (n % 8) {
            swapped |= v & ((std::uint64_t{1} << (n % 8)) - 1);
        }
        v = swapped;
    }
    // Left-align so that fields compare from their first bit; offset signed values.
    if (type == FieldType::Signed || type == FieldType::SignedLE) {
        v ^= std::uint64_t{1} << (n - 1);
    }
    return n == 64 ? v : v << (64 - n);
}

} // namespace bd
