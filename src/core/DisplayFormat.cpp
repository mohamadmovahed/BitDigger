// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/DisplayFormat.h"

#include <algorithm>

namespace bd {

unsigned unitBits(DisplayFormat format) {
    switch (format) {
    case DisplayFormat::Binary:
        return 1;
    case DisplayFormat::Hex:
        return 4;
    case DisplayFormat::Octal:
        return 3;
    case DisplayFormat::Ascii:
        return 8;
    }
    return 1;
}

std::string_view formatName(DisplayFormat format) {
    switch (format) {
    case DisplayFormat::Binary:
        return "Binary";
    case DisplayFormat::Hex:
        return "Hex";
    case DisplayFormat::Octal:
        return "Octal";
    case DisplayFormat::Ascii:
        return "ASCII";
    }
    return "?";
}

namespace {
inline bool isPrintableAscii(std::uint64_t v) {
    return v >= 0x20 && v <= 0x7E;
}
} // namespace

char unitChar(DisplayFormat format, std::uint64_t value, unsigned bits) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    switch (format) {
    case DisplayFormat::Binary:
        return value ? '1' : '0';
    case DisplayFormat::Hex:
    case DisplayFormat::Octal:
        return kDigits[value & 0xF];
    case DisplayFormat::Ascii:
        return (bits == 8 && isPrintableAscii(value)) ? static_cast<char>(value) : '.';
    }
    return '?';
}

void renderRow(const BitSource& src, BitPos start, std::uint64_t bitCount, DisplayFormat format, std::string& text,
               std::string* flags) {
    text.clear();
    if (flags) {
        flags->clear();
    }
    const std::uint64_t total = src.bitSize();
    if (start >= total) {
        return;
    }
    bitCount = std::min(bitCount, total - start);
    const unsigned ub = unitBits(format);
    const std::uint64_t units = (bitCount + ub - 1) / ub;
    text.reserve(units);
    if (flags) {
        flags->reserve(units);
    }

    const std::uint8_t* data = src.data();
    const std::uint64_t size = src.byteSize();
    BitPos pos = start;
    std::uint64_t left = bitCount;

    if (format == DisplayFormat::Binary) {
        for (std::uint64_t i = 0; i < units; ++i, ++pos) {
            text.push_back(((data[pos >> 3] >> (7 - (pos & 7))) & 1u) ? '1' : '0');
        }
        if (flags) {
            flags->assign(units, UnitNormal);
        }
        return;
    }

    for (std::uint64_t i = 0; i < units; ++i) {
        const unsigned bits = static_cast<unsigned>(std::min<std::uint64_t>(ub, left));
        const std::uint64_t value = readBits(data, size, pos, bits);
        text.push_back(unitChar(format, value, bits));
        if (flags) {
            char flag = UnitNormal;
            if (bits < ub) {
                flag = UnitPartial;
            } else if (format == DisplayFormat::Ascii && !isPrintableAscii(value)) {
                flag = UnitNonPrintable;
            }
            flags->push_back(flag);
        }
        pos += bits;
        left -= bits;
    }
}

} // namespace bd
