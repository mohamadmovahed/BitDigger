// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Inspector.h"

#include "core/DisplayFormat.h"

#include <algorithm>
#include <bit>
#include <cstdio>

namespace bd {

namespace {
constexpr std::size_t kMaxText = 64;

std::string hexString(std::uint64_t v, unsigned bits) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    const unsigned digits = std::max(1u, (bits + 3) / 4);
    std::string s(digits, '0');
    for (unsigned i = 0; i < digits; ++i) {
        s[digits - 1 - i] = kHex[(v >> (4 * i)) & 0xF];
    }
    return "0x" + s;
}

std::string binaryString(std::uint64_t v, unsigned bits) {
    std::string s;
    for (unsigned i = 0; i < bits; ++i) {
        if (i > 0 && i % 8 == 0) {
            s += ' ';
        }
        s += ((v >> (bits - 1 - i)) & 1u) ? '1' : '0';
    }
    return s;
}

std::string ellipsis(std::string text, bool truncated) {
    return truncated ? text + "…" : text;
}
} // namespace

std::int64_t signExtend(std::uint64_t value, unsigned bits) {
    if (bits == 0 || bits >= 64) {
        return static_cast<std::int64_t>(value);
    }
    const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
    value &= (sign << 1) - 1;
    return static_cast<std::int64_t>((value ^ sign) - sign);
}

std::uint64_t swapBytes(std::uint64_t value, unsigned bytes) {
    std::uint64_t out = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        out = (out << 8) | ((value >> (8 * i)) & 0xFF);
    }
    return out;
}

std::string formatFloat32(std::uint32_t raw) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(std::bit_cast<float>(raw)));
    return buf;
}

std::string formatFloat64(std::uint64_t raw) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", std::bit_cast<double>(raw));
    return buf;
}

std::string asciiText(const BitSource& src, BitPos pos, std::uint64_t bits, std::size_t maxChars) {
    std::string s;
    const std::uint64_t chars = std::min<std::uint64_t>(bits / 8, maxChars);
    for (std::uint64_t i = 0; i < chars; ++i) {
        const auto c = static_cast<char>(readBits(src, pos + i * 8, 8));
        s += (c >= 0x20 && c <= 0x7E) ? c : '.';
    }
    return s;
}

std::string bcdText(const BitSource& src, BitPos pos, std::uint64_t bits, const BcdOptions& bcd,
                    std::size_t maxDigits) {
    const BcdTable table = makeBcdTable(bcd);
    std::string s;
    const std::uint64_t digits = std::min<std::uint64_t>(bits / 4, maxDigits);
    for (std::uint64_t i = 0; i < digits; ++i) {
        s += table.chars[readBits(src, pos + i * 4, 4)];
    }
    if (bcd.swapNibbles) {
        swapUnitPairs(s);
    }
    return s;
}

std::vector<InspectorRow> inspectSelection(const BitSource& src, BitPos start, std::uint64_t bits,
                                           const BcdOptions& bcd) {
    std::vector<InspectorRow> rows;
    const std::uint64_t total = src.bitSize();
    if (start >= total) {
        return rows;
    }
    bits = std::min(bits, total - start);

    std::string length = std::to_string(bits) + " bits";
    if (bits >= 8) {
        length += " (" + std::to_string(bits / 8) + " bytes" + (bits % 8 ? " + " + std::to_string(bits % 8) + " bits" : "") + ")";
    }
    rows.push_back({"Length", length});

    if (bits <= 64) {
        const auto n = static_cast<unsigned>(bits);
        const std::uint64_t v = readBits(src, start, n);
        rows.push_back({"Unsigned", std::to_string(v)});
        rows.push_back({"Signed", std::to_string(signExtend(v, n))});
        rows.push_back({"Hex", hexString(v, n)});
        rows.push_back({"Binary", binaryString(v, n)});
        if (n % 8 == 0 && n > 8) {
            const std::uint64_t le = swapBytes(v, n / 8);
            rows.push_back({"Unsigned LE", std::to_string(le)});
            rows.push_back({"Signed LE", std::to_string(signExtend(le, n))});
        }
        if (n == 32) {
            rows.push_back({"Float32", formatFloat32(static_cast<std::uint32_t>(v))});
            rows.push_back({"Float32 LE", formatFloat32(static_cast<std::uint32_t>(swapBytes(v, 4)))});
        } else if (n == 64) {
            rows.push_back({"Float64", formatFloat64(v)});
            rows.push_back({"Float64 LE", formatFloat64(swapBytes(v, 8))});
        }
    } else {
        std::string hex;
        const std::uint64_t bytes = std::min<std::uint64_t>(bits / 8, 32);
        for (std::uint64_t i = 0; i < bytes; ++i) {
            hex += hexString(readBits(src, start + i * 8, 8), 8).substr(2);
            hex += ' ';
        }
        if (!hex.empty()) {
            hex.pop_back();
        }
        rows.push_back({"Hex", ellipsis(hex, bits / 8 > 32)});
    }

    if (bits >= 8) {
        rows.push_back({"ASCII", ellipsis(asciiText(src, start, bits, kMaxText), bits / 8 > kMaxText)});
    }
    if (bits >= 4) {
        BcdOptions plain = bcd;
        plain.swapNibbles = false;
        BcdOptions swapped = bcd;
        swapped.swapNibbles = true;
        const bool cut = bits / 4 > kMaxText;
        rows.push_back({"BCD", ellipsis(bcdText(src, start, bits, plain, kMaxText), cut)});
        rows.push_back({"TBCD", ellipsis(bcdText(src, start, bits, swapped, kMaxText), cut)});
    }
    return rows;
}

std::vector<InspectorRow> inspectAt(const BitSource& src, BitPos pos, const BcdOptions& bcd) {
    std::vector<InspectorRow> rows;
    const std::uint64_t total = src.bitSize();
    if (pos >= total) {
        return rows;
    }
    const std::uint64_t avail = total - pos;
    auto have = [&](unsigned n) { return avail >= n; };

    if (have(8)) {
        const std::uint64_t v = readBits(src, pos, 8);
        rows.push_back({"Binary (8)", binaryString(v, 8)});
        rows.push_back({"UInt8", std::to_string(v)});
        rows.push_back({"Int8", std::to_string(signExtend(v, 8))});
        rows.push_back({"Char", asciiText(src, pos, 8, 1)});
        rows.push_back({"BCD (8)", bcdText(src, pos, 8, bcd, 2)});
    }
    for (unsigned n : {16u, 32u, 64u}) {
        if (!have(n)) {
            break;
        }
        const std::uint64_t be = readBits(src, pos, n);
        const std::uint64_t le = swapBytes(be, n / 8);
        const std::string w = std::to_string(n);
        rows.push_back({"UInt" + w + " BE", std::to_string(be)});
        rows.push_back({"UInt" + w + " LE", std::to_string(le)});
        rows.push_back({"Int" + w + " BE", std::to_string(signExtend(be, n))});
        rows.push_back({"Int" + w + " LE", std::to_string(signExtend(le, n))});
        if (n == 32) {
            rows.push_back({"Float32 BE", formatFloat32(static_cast<std::uint32_t>(be))});
            rows.push_back({"Float32 LE", formatFloat32(static_cast<std::uint32_t>(le))});
        } else if (n == 64) {
            rows.push_back({"Float64 BE", formatFloat64(be)});
            rows.push_back({"Float64 LE", formatFloat64(le)});
        }
    }
    return rows;
}

} // namespace bd
