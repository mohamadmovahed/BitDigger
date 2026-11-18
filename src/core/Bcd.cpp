// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Bcd.h"

#include "core/DisplayFormat.h"

namespace bd {

std::string_view bcdCodeName(BcdCode code) {
    switch (code) {
    case BcdCode::Bcd8421:
        return "8421 (standard)";
    case BcdCode::Excess3:
        return "Excess-3";
    case BcdCode::Aiken2421:
        return "2421 (Aiken)";
    case BcdCode::Bcd5421:
        return "5421";
    case BcdCode::Custom:
        return "Custom";
    }
    return "?";
}

bool isValidCustomBcd(std::string_view table) {
    if (table.size() != 16) {
        return false;
    }
    for (char c : table) {
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

BcdTable makeBcdTable(const BcdOptions& options) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    BcdTable t;
    t.swapNibbles = options.swapNibbles;
    // Start with every nibble invalid, shown as its hex digit.
    for (int n = 0; n < 16; ++n) {
        t.chars[n] = kHex[n];
        t.flags[n] = UnitInvalid;
    }
    auto digit = [&](int nibble, int value) {
        t.chars[nibble] = static_cast<char>('0' + value);
        t.flags[nibble] = UnitNormal;
    };
    switch (options.code) {
    case BcdCode::Bcd8421:
        for (int d = 0; d <= 9; ++d) {
            digit(d, d);
        }
        break;
    case BcdCode::Excess3:
        for (int d = 0; d <= 9; ++d) {
            digit(d + 3, d);
        }
        break;
    case BcdCode::Aiken2421:
        for (int d = 0; d <= 4; ++d) {
            digit(d, d);
            digit(d + 11, d + 5);
        }
        break;
    case BcdCode::Bcd5421:
        for (int d = 0; d <= 4; ++d) {
            digit(d, d);
            digit(d + 8, d + 5);
        }
        break;
    case BcdCode::Custom: {
        const std::string table = isValidCustomBcd(options.custom) ? options.custom : "0123456789......";
        for (int n = 0; n < 16; ++n) {
            if (table[static_cast<std::size_t>(n)] != '.') {
                t.chars[n] = table[static_cast<std::size_t>(n)];
                t.flags[n] = UnitNormal;
            }
        }
        break;
    }
    }
    if (options.signCD) {
        if (t.flags[0xC] == UnitInvalid) {
            t.chars[0xC] = '+';
            t.flags[0xC] = UnitSpecial;
        }
        if (t.flags[0xD] == UnitInvalid) {
            t.chars[0xD] = '-';
            t.flags[0xD] = UnitSpecial;
        }
    }
    if (options.fillerF && t.flags[0xF] == UnitInvalid) {
        t.chars[0xF] = 'F';
        t.flags[0xF] = UnitSpecial;
    }
    return t;
}

} // namespace bd
