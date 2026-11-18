// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Bcd.h"
#include "core/BitSource.h"

#include <string>
#include <vector>

namespace bd {

/// One line of the value inspector: what the bits mean under one interpretation.
struct InspectorRow {
    std::string label;
    std::string value;
};

/// Interpretations of exactly the selected bits [start, start + bits): integers (BE/LE, signed/unsigned),
/// floats when 32/64 bits, hex, binary, ASCII, BCD and TBCD. Long selections show a prefix of the text forms.
std::vector<InspectorRow> inspectSelection(const BitSource& src, BitPos start, std::uint64_t bits,
                                           const BcdOptions& bcd);

/// Interpretations of the common widths (8/16/32/64 bits) starting at `pos`, like a hex editor's inspector.
std::vector<InspectorRow> inspectAt(const BitSource& src, BitPos pos, const BcdOptions& bcd);

// Helpers (exposed for tests)
std::int64_t signExtend(std::uint64_t value, unsigned bits);
std::uint64_t swapBytes(std::uint64_t value, unsigned bytes);
std::string formatFloat32(std::uint32_t raw);
std::string formatFloat64(std::uint64_t raw);
/// 8-bit characters from `bits` bits at `pos` (whole bytes only), non-printable as '.', at most maxChars.
std::string asciiText(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars);
/// Digits of the nibbles at `pos` using `bcd` (nibble pairs swapped if bcd.swapNibbles), at most maxDigits.
std::string bcdText(const BitSource& src, BitPos pos, std::uint64_t bits, const BcdOptions& bcd,
                    std::size_t maxDigits);

} // namespace bd
