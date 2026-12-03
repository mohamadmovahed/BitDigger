// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bd::coding {

/// Feedback polynomial 1 + c1 x + ... + cL x^L of an LFSR, as tap exponents (1..64). Degree L = highest tap.
struct Polynomial {
    std::vector<unsigned> taps; ///< exponents with coefficient 1 (excluding the constant term), ascending
    unsigned degree() const { return taps.empty() ? 0 : taps.back(); }
    /// Tap mask: bit (i-1) set for each exponent i.
    std::uint64_t mask() const;
};

/// Parses "x^7 + x^4 + 1", "1 + x^14 + x^15", "x7+x4+1" (with or without ^ and spaces). Degree 1..64.
std::optional<Polynomial> parsePolynomial(std::string_view text, std::string* error = nullptr);
/// "x^7 + x^4 + 1"
std::string formatPolynomial(const Polynomial& p);

/// Parses a seed written as binary digits ("1011101") or hex ("0x5D"); returns the bits most significant first.
std::optional<std::vector<std::uint8_t>> parseSeed(std::string_view text, unsigned length, std::string* error = nullptr);

/// LFSR scrambler/descrambler. The register holds the last L sequence bits; cell 1 is the most recent.
/// The seed (L bits, written left to right) fills cells 1..L.
///
/// Additive (synchronous): s_k = XOR of c_i * s_{k-i}; output = input XOR s_k (the same for scramble and descramble;
/// the generator runs freely and must start from the right seed).
/// Multiplicative (self-synchronizing): descramble y_k = x_k XOR sum c_i x_{k-i} (x = received bits);
/// scramble y_k = d_k XOR sum c_i y_{k-i}. Synchronizes by itself after L bits.
class Scrambler {
public:
    enum class Type { Additive, Multiplicative };

    Scrambler(Polynomial polynomial, Type type, bool descramble, const std::vector<std::uint8_t>& seed);
    void reset();
    bool process(bool in);

private:
    std::uint64_t feedback() const;

    Polynomial m_poly;
    std::uint64_t m_mask;
    Type m_type;
    bool m_descramble;
    std::uint64_t m_seed = 0; ///< bit (i-1) = cell i
    std::uint64_t m_reg = 0;
};

/// Register contents (bit i-1 = cell i, as Scrambler stores its seed) as the seed vector Scrambler takes.
std::vector<std::uint8_t> seedFromRegister(std::uint64_t reg, unsigned length);

/// The seed (cells 1..L at the start, i.e. s_-1 .. s_-L) of an additive generator whose sequence has
/// s_offset .. s_offset+L-1 = window (L = degree bits). Runs the recurrence backwards from the window, so it needs
/// no search: any L consecutive sequence bits fix the phase. Returned as a register (bit i-1 = cell i).
std::uint64_t seedForWindow(const Polynomial& p, const std::uint8_t* window, std::uint64_t offset);

/// A linear map of registers over GF(2), as the images of the unit vectors.
struct RegisterMap {
    std::vector<std::uint64_t> columns; ///< columns[i] = image of bit i
    std::uint64_t operator()(std::uint64_t v) const;
};
/// The register n steps earlier as a function of the register now (the generator run backwards).
RegisterMap backStepMap(const Polynomial& p, std::uint64_t steps);
/// outer(inner(v)).
RegisterMap compose(const RegisterMap& outer, const RegisterMap& inner);
/// The register just after these L sequence bits (cell i = window[L - i]).
std::uint64_t windowRegister(const Polynomial& p, const std::uint8_t* window);

/// s_0 .. s_n-1 of the additive generator started from this register.
std::vector<std::uint8_t> lfsrSequence(const Polynomial& p, std::uint64_t reg, std::size_t n);

/// Shortest LFSR that generates `bits` (Berlekamp–Massey over GF(2)). Returns the linear complexity L and
/// the connection polynomial. The result is meaningful when bits.size() >= 2L.
struct LfsrFit {
    unsigned complexity = 0;
    Polynomial polynomial;
};
LfsrFit berlekampMassey(const std::vector<std::uint8_t>& bits);

} // namespace bd::coding
