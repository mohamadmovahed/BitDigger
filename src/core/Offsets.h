// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <optional>
#include <string>
#include <string_view>

namespace bd {

/// How row offsets are shown in the left gutter.
enum class OffsetStyle { ByteHex, BitDecimal, RowNumber };

/// "1A2B" for byte-aligned positions, "1A2B.3" when the bit inside the byte is not 0.
std::string formatByteBitHex(BitPos pos, int minDigits = 0);
std::string formatDecimal(std::uint64_t value, int minDigits = 0);

enum class OffsetUnit { Byte, Bit };

/// Parses a user-entered offset. Accepts decimal ("1234"), hex ("0x4D2", "4D2h"), and for byte units an
/// optional bit part ("0x4D2.5" = byte 0x4D2, bit 5). Simple arithmetic works too ("188*8", "(0x100+4)*2").
/// Returns the position in bits.
std::optional<BitPos> parseOffset(std::string_view text, OffsetUnit unit);

} // namespace bd
