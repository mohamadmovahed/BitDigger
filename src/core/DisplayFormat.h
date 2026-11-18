// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <array>
#include <string>
#include <string_view>

namespace bd {

/// How the bit stream is shown. Exactly one format is active at a time.
/// Every format renders one character per "unit" of unitBits() bits.
enum class DisplayFormat { Binary, Hex, Octal, Ascii };

inline constexpr std::array kAllDisplayFormats = {DisplayFormat::Binary, DisplayFormat::Hex,
                                                   DisplayFormat::Octal, DisplayFormat::Ascii};

unsigned unitBits(DisplayFormat format);
std::string_view formatName(DisplayFormat format);

/// Character for a unit value. `bits` may be smaller than unitBits() for a partial unit at the end of a row.
char unitChar(DisplayFormat format, std::uint64_t value, unsigned bits);

/// Marks per character produced by renderRow().
enum UnitFlag : char {
    UnitNormal = 0,
    UnitPartial = 1,     ///< Fewer bits than a full unit (end of row or end of data).
    UnitNonPrintable = 2 ///< ASCII byte outside 0x20..0x7E, shown as '.'.
};

/// Renders `bitCount` bits starting at `start` as one character per unit into `text`.
/// Bits beyond the end of the source are not rendered. `flags` (optional) receives a UnitFlag per character.
void renderRow(const BitSource& src, BitPos start, std::uint64_t bitCount, DisplayFormat format, std::string& text,
               std::string* flags = nullptr);

} // namespace bd
