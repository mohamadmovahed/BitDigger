// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/DisplayFormat.h"

#include <algorithm>
#include <utility>

namespace bd {

unsigned unitBits(DisplayFormat format) {
    switch (format) {
    case DisplayFormat::Image:
    case DisplayFormat::Binary:
        return 1;
    case DisplayFormat::Hex:
        return 4;
    case DisplayFormat::Octal:
        return 3;
    case DisplayFormat::Ascii:
        return 8;
    case DisplayFormat::Bcd:
        return 4;
    }
    return 1;
}

std::string_view formatName(DisplayFormat format) {
    switch (format) {
    case DisplayFormat::Image:
        return "Image";
    case DisplayFormat::Binary:
        return "Binary";
    case DisplayFormat::Hex:
        return "Hex";
    case DisplayFormat::Octal:
        return "Octal";
    case DisplayFormat::Ascii:
        return "ASCII";
    case DisplayFormat::Bcd:
        return "BCD";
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
    case DisplayFormat::Image:
    case DisplayFormat::Binary:
        return value ? '1' : '0';
    case DisplayFormat::Hex:
    case DisplayFormat::Octal:
    case DisplayFormat::Bcd:
        return kDigits[value & 0xF];
    case DisplayFormat::Ascii:
        return (bits == 8 && isPrintableAscii(value)) ? static_cast<char>(value) : '.';
    }
    return '?';
}

void swapUnitPairs(std::string& text) {
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        std::swap(text[i], text[i + 1]);
    }
}

void renderRow(const BitSource& src, BitPos start, std::uint64_t bitCount, DisplayFormat format, std::string& text,
               std::string* flags, const BcdTable* bcd) {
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
    const std::uint8_t* map = src.byteMap();
    const std::uint64_t size = src.byteSize();
    BitPos pos = start;
    std::uint64_t left = bitCount;

    if (format == DisplayFormat::Binary || format == DisplayFormat::Image) {
        for (std::uint64_t i = 0; i < units; ++i, ++pos) {
            const std::uint8_t b = map ? map[data[pos >> 3]] : data[pos >> 3];
            text.push_back(((b >> (7 - (pos & 7))) & 1u) ? '1' : '0');
        }
        if (flags) {
            flags->assign(units, UnitNormal);
        }
        return;
    }

    static const BcdTable kStandardBcd = makeBcdTable(BcdOptions{});
    if (format == DisplayFormat::Bcd && !bcd) {
        bcd = &kStandardBcd;
    }

    for (std::uint64_t i = 0; i < units; ++i) {
        const unsigned bits = static_cast<unsigned>(std::min<std::uint64_t>(ub, left));
        const std::uint64_t value = readBits(data, size, pos, bits, map);
        if (format == DisplayFormat::Bcd && bits == 4) {
            text.push_back(bcd->chars[value]);
            if (flags) {
                flags->push_back(bcd->flags[value]);
            }
            pos += bits;
            left -= bits;
            continue;
        }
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

std::uint64_t renderGray(const BitSource& src, BitPos start, std::uint64_t bitCount, unsigned pixelBits,
                         bool oneIsWhite, std::uint8_t* out) {
    const std::uint64_t total = src.bitSize();
    if (start >= total || pixelBits == 0 || pixelBits > kMaxPixelBits) {
        return 0;
    }
    bitCount = std::min(bitCount, total - start);
    const std::uint8_t* data = src.data();

    if (pixelBits == 1) {
        // Fast path: one bit per pixel.
        const std::uint8_t one = oneIsWhite ? 255 : 0;
        const std::uint8_t zero = static_cast<std::uint8_t>(255 - one);
        const std::uint8_t* map = src.byteMap();
        BitPos pos = start;
        for (std::uint64_t i = 0; i < bitCount; ++i, ++pos) {
            const std::uint8_t b = map ? map[data[pos >> 3]] : data[pos >> 3];
            out[i] = ((b >> (7 - (pos & 7))) & 1u) ? one : zero;
        }
        return bitCount;
    }

    const std::uint64_t size = src.byteSize();
    const std::uint64_t pixels = (bitCount + pixelBits - 1) / pixelBits;
    BitPos pos = start;
    std::uint64_t left = bitCount;
    for (std::uint64_t i = 0; i < pixels; ++i) {
        const unsigned bits = static_cast<unsigned>(std::min<std::uint64_t>(pixelBits, left));
        out[i] = grayLevel(readBits(data, size, pos, bits, src.byteMap()), bits, oneIsWhite);
        pos += bits;
        left -= bits;
    }
    return pixels;
}

} // namespace bd
