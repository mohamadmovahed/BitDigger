// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Offsets.h"

#include "core/Expression.h"

#include <cctype>
#include <charconv>
#include <limits>

namespace bd {

namespace {
std::string padLeft(std::string s, int minDigits) {
    if (static_cast<int>(s.size()) < minDigits) {
        s.insert(0, static_cast<std::size_t>(minDigits) - s.size(), '0');
    }
    return s;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::optional<std::uint64_t> parsePlainNumber(std::string_view s);

/// A number, or simple arithmetic such as "8*188" or "(0x100+4)*8".
std::optional<std::uint64_t> parseNumber(std::string_view s) {
    if (auto v = parsePlainNumber(s)) return v;
    if (!isExpression(s)) return std::nullopt;
    const auto v = evaluateInteger(s);
    if (!v || *v < 0) return std::nullopt;
    return static_cast<std::uint64_t>(*v);
}

std::optional<std::uint64_t> parsePlainNumber(std::string_view s) {
    s = trim(s);
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s.remove_prefix(2);
        base = 16;
    } else if (s.size() > 1 && (s.back() == 'h' || s.back() == 'H')) {
        s.remove_suffix(1);
        base = 16;
    }
    std::string digits;
    for (char c : s) {
        if (c != '_' && c != '\'' && c != ',' && c != ' ') { // allow digit separators
            digits.push_back(c);
        }
    }
    if (digits.empty()) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value, base);
    if (ec != std::errc() || ptr != digits.data() + digits.size()) {
        return std::nullopt;
    }
    return value;
}
} // namespace

std::string formatByteBitHex(BitPos pos, int minDigits) {
    char buf[32];
    const auto [end, ec] = std::to_chars(buf, buf + sizeof buf, pos >> 3, 16);
    std::string s(buf, end);
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    s = padLeft(std::move(s), minDigits);
    if (pos & 7) {
        s += '.';
        s += static_cast<char>('0' + (pos & 7));
    }
    return s;
}

std::string formatDecimal(std::uint64_t value, int minDigits) {
    return padLeft(std::to_string(value), minDigits);
}

std::optional<BitPos> parseOffset(std::string_view text, OffsetUnit unit) {
    text = trim(text);
    if (unit == OffsetUnit::Bit) {
        return parseNumber(text);
    }
    std::string_view bytePart = text;
    unsigned bit = 0;
    if (const auto dot = text.find('.'); dot != std::string_view::npos) {
        bytePart = text.substr(0, dot);
        const std::string_view bitPart = trim(text.substr(dot + 1));
        if (bitPart.size() != 1 || bitPart[0] < '0' || bitPart[0] > '7') {
            return std::nullopt;
        }
        bit = static_cast<unsigned>(bitPart[0] - '0');
    }
    const auto bytes = parseNumber(bytePart);
    if (!bytes || *bytes > (std::numeric_limits<std::uint64_t>::max() >> 3)) {
        return std::nullopt;
    }
    return (*bytes << 3) + bit;
}

} // namespace bd
