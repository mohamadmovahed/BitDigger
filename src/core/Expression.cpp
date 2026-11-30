// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Expression.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <type_traits>

namespace bd {

namespace {

template <typename T>
class Parser {
public:
    explicit Parser(std::string_view s) : m_s(s) {}

    std::optional<T> parse(std::string* error) {
        auto v = expr();
        skip();
        if (v && m_pos != m_s.size()) fail("Unexpected \"" + std::string(m_s.substr(m_pos, 8)) + "\"");
        if (!m_error.empty()) {
            if (error) *error = m_error;
            return std::nullopt;
        }
        return v;
    }

private:
    using Opt = std::optional<T>;
    static constexpr bool kInteger = std::is_integral_v<T>;

    Opt fail(std::string message) {
        if (m_error.empty()) m_error = std::move(message);
        return std::nullopt;
    }
    void skip() {
        while (m_pos < m_s.size() && std::isspace(static_cast<unsigned char>(m_s[m_pos]))) ++m_pos;
    }
    bool eat(std::string_view op) {
        skip();
        if (m_s.substr(m_pos, op.size()) == op) {
            m_pos += op.size();
            return true;
        }
        return false;
    }
    char peek() {
        skip();
        return m_pos < m_s.size() ? m_s[m_pos] : '\0';
    }

    // Checked integer arithmetic (no 128-bit types: MSVC has none).
    Opt add(T a, T b) {
        if constexpr (kInteger) {
            if ((b > 0 && a > std::numeric_limits<T>::max() - b) || (b < 0 && a < std::numeric_limits<T>::min() - b))
                return fail("The number is too large");
        }
        return a + b;
    }
    Opt mul(T a, T b) {
        if constexpr (kInteger) {
            if (a != 0 && b != 0) {
                const T r = static_cast<T>(static_cast<std::uint64_t>(a) * static_cast<std::uint64_t>(b));
                if (r / b != a || (a == -1 && b == std::numeric_limits<T>::min()) ||
                    (b == -1 && a == std::numeric_limits<T>::min()))
                    return fail("The number is too large");
                return r;
            }
        }
        return a * b;
    }

    Opt expr() { return shift(); }
    Opt shift() {
        auto a = sum();
        while (a) {
            if (eat("<<")) {
                auto b = sum();
                if (!b) return std::nullopt;
                if constexpr (kInteger) {
                    if (*b < 0 || *b > 62) return fail("Shift by 0 to 62 bits");
                    a = mul(*a, T(1) << *b);
                } else {
                    a = *a * std::pow(2.0, *b);
                }
            } else if (eat(">>")) {
                auto b = sum();
                if (!b) return std::nullopt;
                if constexpr (kInteger) {
                    if (*b < 0 || *b > 63) return fail("Shift by 0 to 63 bits");
                    a = *a >> *b;
                } else {
                    a = *a / std::pow(2.0, *b);
                }
            } else {
                break;
            }
        }
        return a;
    }
    Opt sum() {
        auto a = product();
        while (a) {
            const char c = peek();
            if (c == '+' || c == '-') {
                ++m_pos;
                auto b = product();
                if (!b) return std::nullopt;
                if constexpr (kInteger) {
                    if (c == '-' && *b == std::numeric_limits<T>::min()) return fail("The number is too large");
                }
                a = add(*a, c == '+' ? *b : -*b);
            } else {
                break;
            }
        }
        return a;
    }
    Opt product() {
        auto a = unary();
        while (a) {
            const char c = peek();
            if (c == '*' && m_s.substr(m_pos, 2) != "**") {
                ++m_pos;
                auto b = unary();
                if (!b) return std::nullopt;
                a = mul(*a, *b);
            } else if (c == '/' || c == '%') {
                ++m_pos;
                auto b = unary();
                if (!b) return std::nullopt;
                if (*b == 0) return fail("Division by zero");
                if constexpr (kInteger) {
                    if (*a == std::numeric_limits<T>::min() && *b == -1) return fail("The number is too large");
                    a = c == '/' ? *a / *b : *a % *b;
                } else {
                    a = c == '/' ? *a / *b : std::fmod(*a, *b);
                }
            } else {
                break;
            }
        }
        return a;
    }
    Opt unary() {
        const char c = peek();
        if (c == '+' || c == '-') {
            ++m_pos;
            auto v = unary();
            if (!v) return std::nullopt;
            if constexpr (kInteger) {
                if (c == '-' && *v == std::numeric_limits<T>::min()) return fail("The number is too large");
            }
            return c == '-' ? -*v : *v;
        }
        return power();
    }
    Opt power() {
        auto base = primary();
        if (!base) return std::nullopt;
        if (eat("**") || eat("^")) {
            auto e = unary(); // right associative: 2^3^2 = 2^9
            if (!e) return std::nullopt;
            if constexpr (kInteger) {
                if (*e < 0) return fail("Use a non-negative power");
                T r = 1;
                for (T i = 0; i < *e; ++i) {
                    auto next = mul(r, *base);
                    if (!next) return std::nullopt;
                    r = *next;
                    if (r == 0 || r == 1) break;
                }
                if (*base == -1 && (*e % 2) == 0) r = 1;
                return r;
            } else {
                return std::pow(*base, *e);
            }
        }
        return base;
    }
    Opt primary() {
        const char c = peek();
        if (c == '(') {
            ++m_pos;
            auto v = expr();
            if (!v) return std::nullopt;
            if (!eat(")")) return fail("Missing )");
            return v;
        }
        return number();
    }
    Opt number() {
        skip();
        const std::size_t start = m_pos;
        // A number token: letters, digits, separators and (for reals) a point and exponent sign.
        while (m_pos < m_s.size()) {
            const char ch = m_s[m_pos];
            if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '\'' || ch == '.') {
                ++m_pos;
            } else if ((ch == '+' || ch == '-') && !kInteger && m_pos > start &&
                       (m_s[m_pos - 1] == 'e' || m_s[m_pos - 1] == 'E') &&
                       !(m_pos - start > 1 && (m_s[start + 1] == 'x' || m_s[start + 1] == 'X'))) {
                ++m_pos; // 1e-3
            } else {
                break;
            }
        }
        std::string token;
        for (char ch : m_s.substr(start, m_pos - start)) {
            if (ch != '_' && ch != '\'') token += ch;
        }
        if (token.empty()) {
            return fail(m_pos < m_s.size() ? "Unexpected \"" + std::string(1, m_s[m_pos]) + "\"" : "A number is missing");
        }
        int base = 10;
        std::string digits = token;
        if (token.size() > 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) {
            base = 16;
            digits = token.substr(2);
        } else if (token.size() > 2 && token[0] == '0' && (token[1] == 'b' || token[1] == 'B')) {
            base = 2;
            digits = token.substr(2);
        } else if (token.size() > 1 && (token.back() == 'h' || token.back() == 'H')) {
            base = 16;
            digits = token.substr(0, token.size() - 1);
        }
        if (base == 10 && !kInteger) {
            double v = 0;
            const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
            if (ec != std::errc() || ptr != digits.data() + digits.size()) return fail("Bad number \"" + token + "\"");
            return static_cast<T>(v);
        }
        std::uint64_t v = 0;
        const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v, base);
        if (ec == std::errc::result_out_of_range) return fail("The number is too large");
        if (ec != std::errc() || ptr != digits.data() + digits.size() || digits.empty())
            return fail("Bad number \"" + token + "\"");
        if constexpr (kInteger) {
            if (v > static_cast<std::uint64_t>(std::numeric_limits<T>::max())) return fail("The number is too large");
        }
        return static_cast<T>(v);
    }

    std::string_view m_s;
    std::size_t m_pos = 0;
    std::string m_error;
};

template <typename T>
std::optional<T> evaluate(std::string_view text, std::string* error) {
    bool blank = true;
    for (char c : text) blank = blank && std::isspace(static_cast<unsigned char>(c));
    if (blank) {
        if (error) *error = "Enter a number";
        return std::nullopt;
    }
    return Parser<T>(text).parse(error);
}

} // namespace

std::optional<std::int64_t> evaluateInteger(std::string_view text, std::string* error) {
    return evaluate<std::int64_t>(text, error);
}

std::optional<double> evaluateReal(std::string_view text, std::string* error) {
    auto v = evaluate<double>(text, error);
    if (v && !std::isfinite(*v)) {
        if (error) *error = "The result is not a finite number";
        return std::nullopt;
    }
    return v;
}

bool isExpression(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) ++i; // a leading sign is still a plain number
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '(' || c == ')' || c == '*' || c == '/' || c == '%' || c == '^' || c == '<' || c == '>') return true;
        if ((c == '+' || c == '-') && !(i > 0 && (text[i - 1] == 'e' || text[i - 1] == 'E') &&
                                        !(text.find("0x") != std::string_view::npos ||
                                          text.find("0X") != std::string_view::npos)))
            return true;
    }
    return false;
}

} // namespace bd
