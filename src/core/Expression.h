// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace bd {

/// Simple arithmetic typed into number boxes: "8*10", "(8+10)*2", "0x100 - 1", "2^10", "1504/8".
/// Operators: + - * / % ( ), ^ or ** (power), << >>, unary + and -. Numbers: decimal, 0x hex, 0b binary,
/// "4D2h" hex; _ and ' may separate digits. The integer form uses whole-number division (it truncates).
std::optional<std::int64_t> evaluateInteger(std::string_view text, std::string* error = nullptr);
/// The same with real numbers ("1.5e3 / 2"); hex and binary numbers still work.
std::optional<double> evaluateReal(std::string_view text, std::string* error = nullptr);

/// True when the text is more than a single (signed) number, i.e. it holds an operator or parentheses.
bool isExpression(std::string_view text);

} // namespace bd
