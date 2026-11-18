// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <string>

namespace bd {

/// Text forms of a bit range for copying. All read `bits` bits starting at `pos` (any alignment) and stop
/// after about `maxChars` characters; `truncated` (optional) tells whether they stopped early.

/// "01001000 01101001" — groups of 8 bits separated by spaces.
std::string bitsAsBinary(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated = nullptr);
/// "48 69 21" — bytes in hex; a partial last byte is padded with zero bits.
std::string bitsAsHex(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                      bool* truncated = nullptr);
/// C/C++ array literal with 12 bytes per line; a partial last byte is padded with zero bits.
std::string bitsAsCArray(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated = nullptr);
/// Base64 of the bytes (partial last byte padded with zero bits).
std::string bitsAsBase64(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars,
                         bool* truncated = nullptr);

} // namespace bd
