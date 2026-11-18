// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Bcd.h"
#include "core/BitSource.h"

#include <array>
#include <string>
#include <string_view>

namespace bd {

/// How a field's bits are interpreted for display and sorting.
enum class FieldType { Unsigned, Signed, UnsignedLE, SignedLE, Hex, Binary, Ascii, Bcd, Tbcd };

inline constexpr std::array kAllFieldTypes = {FieldType::Unsigned, FieldType::Signed,  FieldType::UnsignedLE,
                                              FieldType::SignedLE, FieldType::Hex,     FieldType::Binary,
                                              FieldType::Ascii,    FieldType::Bcd,     FieldType::Tbcd};

std::string_view fieldTypeName(FieldType type);

/// Value of `bits` bits at `start` as text. Integer types use at most 64 bits; LE types need whole bytes
/// (otherwise they fall back to big-endian). Text types show at most `maxChars` characters.
std::string formatField(const BitSource& src, BitPos start, std::uint64_t bits, FieldType type,
                        const BcdOptions& bcd = {}, std::size_t maxChars = 64);

/// 64-bit key whose unsigned order matches the field's natural order (first 64 bits for longer fields):
/// signed values are offset, little-endian values byte-swapped, TBCD digit pairs reordered.
/// Bits beyond the end of the data read as 0.
std::uint64_t fieldSortKey(const BitSource& src, BitPos start, std::uint64_t bits, FieldType type);

} // namespace bd
