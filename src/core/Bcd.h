// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace bd {

/// Digit codes for 4-bit BCD.
enum class BcdCode {
    Bcd8421,   ///< Standard / packed BCD: 0000..1001
    Excess3,   ///< Digit + 3: 0011..1100
    Aiken2421, ///< 0-4 = 0000..0100, 5-9 = 1011..1111
    Bcd5421,   ///< 0-4 = 0000..0100, 5-9 = 1000..1100
    Custom     ///< User table of 16 characters
};

inline constexpr std::array kAllBcdCodes = {BcdCode::Bcd8421, BcdCode::Excess3, BcdCode::Aiken2421,
                                            BcdCode::Bcd5421, BcdCode::Custom};

std::string_view bcdCodeName(BcdCode code);

struct BcdOptions {
    BcdCode code = BcdCode::Bcd8421;
    /// Low nibble first in each byte (TBCD, used in GSM/3GPP for IMSI and phone numbers).
    bool swapNibbles = false;
    /// Nibble 0xF is a filler (shown as F, not as an error) when it is not a digit in the chosen code.
    bool fillerF = true;
    /// Packed-decimal sign nibbles: C = '+', D = '-' (when not a digit in the chosen code).
    bool signCD = false;
    /// For BcdCode::Custom: character for each nibble value 0..15; '.' marks an invalid nibble.
    std::string custom = "0123456789......";

    bool operator==(const BcdOptions&) const = default;
};

/// Decoding table for one BcdOptions: display character and UnitFlag for each nibble value.
struct BcdTable {
    std::array<char, 16> chars{};
    std::array<char, 16> flags{};
    bool swapNibbles = false;
};

BcdTable makeBcdTable(const BcdOptions& options);

/// A custom table is valid when it has exactly 16 printable ASCII characters.
bool isValidCustomBcd(std::string_view table);

} // namespace bd
