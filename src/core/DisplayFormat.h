// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Bcd.h"
#include "core/BitSource.h"

#include <array>
#include <string>
#include <string_view>

namespace bd {

/// How the bit stream is shown. Exactly one format is active at a time.
/// Text formats render one character per "unit" of unitBits() bits.
/// Image shows each unit of N bits (N chosen by the user) as one gray pixel; as text (copy) it renders like Binary.
enum class DisplayFormat { Image, Binary, Hex, Octal, Ascii, Bcd };

inline constexpr std::array kAllDisplayFormats = {DisplayFormat::Image, DisplayFormat::Binary, DisplayFormat::Hex,
                                                   DisplayFormat::Octal, DisplayFormat::Ascii, DisplayFormat::Bcd};

/// Bits per character for text formats (1 for Image, whose pixel width is configurable).
unsigned unitBits(DisplayFormat format);
std::string_view formatName(DisplayFormat format);

/// Character for a unit value. `bits` may be smaller than unitBits() for a partial unit at the end of a row.
char unitChar(DisplayFormat format, std::uint64_t value, unsigned bits);

/// Marks per character produced by renderRow().
enum UnitFlag : char {
    UnitNormal = 0,
    UnitPartial = 1,     ///< Fewer bits than a full unit (end of row or end of data).
    UnitNonPrintable = 2, ///< ASCII byte outside 0x20..0x7E, shown as '.'.
    UnitInvalid = 3,      ///< BCD nibble that is not a digit in the chosen code (shown as its hex digit).
    UnitSpecial = 4       ///< BCD filler or sign nibble.
};

/// Renders `bitCount` bits starting at `start` as one character per unit into `text`, in bit order
/// (BCD nibble swapping is a display step, see swapUnitPairs()).
/// Bits beyond the end of the source are not rendered. `flags` (optional) receives a UnitFlag per character.
/// `bcd` selects the BCD code; nullptr means standard 8421.
void renderRow(const BitSource& src, BitPos start, std::uint64_t bitCount, DisplayFormat format, std::string& text,
               std::string* flags = nullptr, const BcdTable* bcd = nullptr);

/// Swaps characters pairwise (0<->1, 2<->3, ...). An odd last character stays in place.
void swapUnitPairs(std::string& text);

/// Maximum bits per pixel in the Image format.
inline constexpr unsigned kMaxPixelBits = 16;

/// Gray level for an n-bit value: 0 maps to black and the maximum (all ones) to white, linearly in between.
/// With `oneIsWhite` false the scale is reversed (1 bits are dark).
inline std::uint8_t grayLevel(std::uint64_t value, unsigned bits, bool oneIsWhite) {
    const std::uint64_t maxValue = (std::uint64_t{1} << bits) - 1;
    const auto level = static_cast<std::uint8_t>((value * 255 + maxValue / 2) / maxValue);
    return oneIsWhite ? level : static_cast<std::uint8_t>(255 - level);
}

/// Writes one gray level per `pixelBits`-bit unit for `bitCount` bits from `start` into `out`
/// (which must hold ceil(bitCount / pixelBits) bytes). A shorter last unit is scaled by its own width.
/// Bits beyond the end of the source are not rendered. Returns the number of pixels written.
std::uint64_t renderGray(const BitSource& src, BitPos start, std::uint64_t bitCount, unsigned pixelBits,
                         bool oneIsWhite, std::uint8_t* out);

} // namespace bd
