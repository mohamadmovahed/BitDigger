// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Lfsr.h"

#include <algorithm>
#include <bit>
#include <cctype>

namespace bd::coding {

namespace {
void setError(std::string* e, std::string m) {
    if (e) {
        *e = std::move(m);
    }
}
} // namespace

std::uint64_t Polynomial::mask() const {
    std::uint64_t m = 0;
    for (unsigned t : taps) {
        m |= std::uint64_t{1} << (t - 1);
    }
    return m;
}

std::optional<Polynomial> parsePolynomial(std::string_view text, std::string* error) {
    std::string s;
    for (char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    if (s.empty()) {
        setError(error, "Enter a polynomial such as x^7 + x^4 + 1 or taps such as 7 4 0");
        return std::nullopt;
    }
    // Tap list form: exponents separated by spaces or commas, e.g. "15 14 0" = x^15 + x^14 + 1.
    if (s.find('x') == std::string::npos && s.find('+') == std::string::npos) {
        Polynomial taps;
        std::string number;
        bool any = false;
        auto flush = [&]() -> bool {
            if (number.empty()) return true;
            if (number.size() > 3) return false;
            const auto e = static_cast<unsigned>(std::stoul(number));
            number.clear();
            any = true;
            if (e == 0) return true; // the constant term (always present)
            if (e > 64) return false;
            taps.taps.push_back(e);
            return true;
        };
        for (char c : text) {
            if (std::isdigit(static_cast<unsigned char>(c))) {
                number += c;
            } else if (std::isspace(static_cast<unsigned char>(c)) || c == ',' || c == ';' || c == '[' || c == ']' ||
                       c == '(' || c == ')' || c == '{' || c == '}') {
                if (!flush()) {
                    setError(error, "Tap exponents must be between 0 and 64");
                    return std::nullopt;
                }
            } else {
                setError(error, std::string("Unexpected character '") + c + "' (use x^n terms or tap numbers like 15 14 0)");
                return std::nullopt;
            }
        }
        if (!flush()) {
            setError(error, "Tap exponents must be between 0 and 64");
            return std::nullopt;
        }
        std::sort(taps.taps.begin(), taps.taps.end());
        taps.taps.erase(std::unique(taps.taps.begin(), taps.taps.end()), taps.taps.end());
        if (!any || taps.taps.empty()) {
            setError(error, "Enter at least one nonzero tap, e.g. 15 14 0");
            return std::nullopt;
        }
        return taps;
    }
    Polynomial p;
    bool constant = false;
    std::size_t i = 0;
    while (i < s.size()) {
        std::size_t j = s.find('+', i);
        if (j == std::string::npos) {
            j = s.size();
        }
        const std::string term = s.substr(i, j - i);
        i = j + 1;
        if (term == "1") {
            constant = true;
            continue;
        }
        if (term.empty() || term[0] != 'x') {
            setError(error, "Unexpected term \"" + term + "\" (use x^n, x and 1)");
            return std::nullopt;
        }
        std::string exp = term.substr(1);
        if (!exp.empty() && exp[0] == '^') {
            exp.erase(0, 1);
        }
        unsigned e = 1;
        if (!exp.empty()) {
            if (!std::all_of(exp.begin(), exp.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }) ||
                exp.size() > 3) {
                setError(error, "Bad exponent in \"" + term + "\"");
                return std::nullopt;
            }
            e = static_cast<unsigned>(std::stoul(exp));
        }
        if (e < 1 || e > 64) {
            setError(error, "Exponents must be between 1 and 64");
            return std::nullopt;
        }
        p.taps.push_back(e);
    }
    if (!constant) {
        setError(error, "The polynomial needs the constant term 1");
        return std::nullopt;
    }
    std::sort(p.taps.begin(), p.taps.end());
    p.taps.erase(std::unique(p.taps.begin(), p.taps.end()), p.taps.end());
    if (p.taps.empty()) {
        setError(error, "The polynomial needs at least one x term");
        return std::nullopt;
    }
    return p;
}

std::string formatPolynomial(const Polynomial& p) {
    std::string s;
    for (auto it = p.taps.rbegin(); it != p.taps.rend(); ++it) {
        s += *it == 1 ? std::string("x") : "x^" + std::to_string(*it);
        s += " + ";
    }
    return s + "1";
}

std::optional<std::vector<std::uint8_t>> parseSeed(std::string_view text, unsigned length, std::string* error) {
    std::string s;
    for (char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '_') {
            s += c;
        }
    }
    std::vector<std::uint8_t> bits;
    if (s.empty()) {
        bits.assign(length, 0);
        return bits;
    }
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        std::uint64_t v = 0;
        for (char c : s.substr(2)) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                setError(error, "Bad hex digit in the seed");
                return std::nullopt;
            }
            v = v << 4 | static_cast<unsigned>(std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(c) - 'a' + 10);
        }
        for (unsigned i = 0; i < length; ++i) {
            bits.push_back(static_cast<std::uint8_t>((v >> (length - 1 - i)) & 1u));
        }
        return bits;
    }
    for (char c : s) {
        if (c != '0' && c != '1') {
            setError(error, "The seed must be binary digits (or 0x hex)");
            return std::nullopt;
        }
        bits.push_back(static_cast<std::uint8_t>(c - '0'));
    }
    if (bits.size() != length) {
        setError(error, "The seed needs " + std::to_string(length) + " bits (the polynomial degree)");
        return std::nullopt;
    }
    return bits;
}

Scrambler::Scrambler(Polynomial polynomial, Type type, bool descramble, const std::vector<std::uint8_t>& seed)
    : m_poly(std::move(polynomial)), m_mask(m_poly.mask()), m_type(type), m_descramble(descramble) {
    for (std::size_t i = 0; i < seed.size() && i < 64; ++i) {
        if (seed[i]) {
            m_seed |= std::uint64_t{1} << i; // seed[0] -> cell 1
        }
    }
    reset();
}

void Scrambler::reset() {
    m_reg = m_seed;
}

std::uint64_t Scrambler::feedback() const {
    return static_cast<std::uint64_t>(std::popcount(m_reg & m_mask) & 1);
}

bool Scrambler::process(bool in) {
    const unsigned L = m_poly.degree();
    const std::uint64_t keep = L >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << L) - 1;
    const bool fb = feedback() != 0;
    bool out = false;
    std::uint64_t shiftIn = 0;
    if (m_type == Type::Additive) {
        out = in != fb;
        shiftIn = fb; // the generator runs on its own sequence
    } else {
        out = in != fb;
        shiftIn = m_descramble ? in : out; // the register holds the scrambled stream
    }
    m_reg = ((m_reg << 1) | shiftIn) & keep;
    return out;
}

std::vector<std::uint8_t> seedFromRegister(std::uint64_t reg, unsigned length) {
    std::vector<std::uint8_t> seed(length);
    for (unsigned i = 0; i < length && i < 64; ++i) seed[i] = static_cast<std::uint8_t>((reg >> i) & 1);
    return seed;
}

namespace {
/// One step back: the register one bit earlier.
std::uint64_t backStep(std::uint64_t reg, std::uint64_t low, unsigned L) {
    // s_k = s_(k-L) xor sum (i < L) c_i s_(k-i), so s_(k-L) = s_k xor sum c_i s_(k-i); s_(k-i) is bit i now.
    const std::uint64_t older = (reg & 1) ^ static_cast<std::uint64_t>(std::popcount(reg & low) & 1);
    return (reg >> 1) | (older << (L - 1));
}
std::uint64_t lowTaps(const Polynomial& p) {
    std::uint64_t low = 0;
    for (unsigned t : p.taps)
        if (t < p.degree()) low |= std::uint64_t{1} << t;
    return low;
}
} // namespace

std::uint64_t RegisterMap::operator()(std::uint64_t v) const {
    std::uint64_t out = 0;
    for (std::size_t i = 0; v && i < columns.size(); ++i, v >>= 1)
        if (v & 1) out ^= columns[i];
    return out;
}

RegisterMap backStepMap(const Polynomial& p, std::uint64_t steps) {
    const unsigned L = p.degree();
    RegisterMap m;
    m.columns.resize(L);
    if (L == 0) return m;
    // Square and multiply: maps for 1, 2, 4, ... steps.
    RegisterMap power;
    power.columns.resize(L);
    const std::uint64_t low = lowTaps(p);
    for (unsigned i = 0; i < L; ++i) {
        m.columns[i] = std::uint64_t{1} << i;
        power.columns[i] = backStep(std::uint64_t{1} << i, low, L);
    }
    for (; steps; steps >>= 1) {
        if (steps & 1) m = compose(power, m);
        if (steps > 1) power = compose(power, power);
    }
    return m;
}

RegisterMap compose(const RegisterMap& outer, const RegisterMap& inner) {
    RegisterMap m;
    m.columns.resize(inner.columns.size());
    for (std::size_t i = 0; i < inner.columns.size(); ++i) m.columns[i] = outer(inner.columns[i]);
    return m;
}

std::uint64_t windowRegister(const Polynomial& p, const std::uint8_t* window) {
    const unsigned L = p.degree();
    std::uint64_t reg = 0;
    for (unsigned i = 1; i <= L; ++i)
        if (window[L - i]) reg |= std::uint64_t{1} << (i - 1);
    return reg;
}

std::uint64_t seedForWindow(const Polynomial& p, const std::uint8_t* window, std::uint64_t offset) {
    const unsigned L = p.degree();
    if (L == 0) return 0;
    std::uint64_t reg = windowRegister(p, window);
    const std::uint64_t low = lowTaps(p);
    for (std::uint64_t step = 0; step < offset + L; ++step) reg = backStep(reg, low, L);
    return reg;
}

std::vector<std::uint8_t> lfsrSequence(const Polynomial& p, std::uint64_t reg, std::size_t n) {
    const unsigned L = p.degree();
    const std::uint64_t mask = p.mask(), keep = L >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << L) - 1;
    std::vector<std::uint8_t> out(n);
    for (std::size_t k = 0; k < n; ++k) {
        const std::uint64_t s = static_cast<std::uint64_t>(std::popcount(reg & mask) & 1);
        out[k] = static_cast<std::uint8_t>(s);
        reg = ((reg << 1) | s) & keep;
    }
    return out;
}

LfsrFit berlekampMassey(const std::vector<std::uint8_t>& s) {
    const std::size_t n = s.size();
    std::vector<std::uint8_t> c(n + 1, 0), b(n + 1, 0), t;
    c[0] = b[0] = 1;
    std::size_t L = 0;
    std::ptrdiff_t m = -1;
    for (std::size_t k = 0; k < n; ++k) {
        std::uint8_t d = s[k];
        for (std::size_t i = 1; i <= L; ++i) {
            d ^= static_cast<std::uint8_t>(c[i] & s[k - i]);
        }
        if (!d) {
            continue;
        }
        t = c;
        const std::size_t shift = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(k) - m);
        for (std::size_t i = 0; i + shift <= n; ++i) {
            c[i + shift] ^= b[i];
        }
        if (2 * L <= k) {
            L = k + 1 - L;
            m = static_cast<std::ptrdiff_t>(k);
            b = t;
        }
    }
    LfsrFit fit;
    fit.complexity = static_cast<unsigned>(L);
    for (std::size_t i = 1; i <= L && i <= 64; ++i) {
        if (c[i]) {
            fit.polynomial.taps.push_back(static_cast<unsigned>(i));
        }
    }
    return fit;
}

} // namespace bd::coding
