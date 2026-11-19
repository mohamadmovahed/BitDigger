// SPDX-License-Identifier: GPL-3.0-or-later
// Binary cyclic block codes: BCH (including cyclic Hamming codes), the Golay code and custom generator
// polynomials. Systematic encoding (message bits first, then the remainder) and decoding with a syndrome
// table for up to t errors; optional overall parity bit (extended codes).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace bd::coding {

/// Generator polynomial (bit i = coefficient of x^i) of the narrow-sense binary BCH code of length 2^m - 1
/// correcting t errors, built from the minimal polynomials of alpha^1 .. alpha^2t in GF(2^m) defined by
/// `fieldPoly`. Empty when the degree exceeds 63.
std::vector<std::uint8_t> bchGenerator(unsigned m, unsigned t, unsigned fieldPoly);
unsigned defaultFieldPoly(unsigned m); ///< a primitive polynomial for m = 2..16

struct BlockCodeParams {
    std::string name;
    unsigned n = 7;                  ///< codeword length without the extension bit (may be shortened)
    std::vector<std::uint8_t> gen;   ///< generator polynomial coefficients, gen[i] = coefficient of x^i
    unsigned t = 1;                  ///< errors corrected by the syndrome table
    bool extended = false;           ///< an overall even-parity bit follows each codeword
};

/// Presets: Hamming (7,4) ... (63,57), BCH (15,7), (15,5), (31,21), (31,16), (63,51), (63,45), (127,113),
/// (255,239), Golay (23,12) and the extended versions where common.
std::vector<BlockCodeParams> blockCodePresets();

/// Parses "0xC75" / "x^11 + x^10 + ..." style generator text into coefficients. Empty on error.
std::vector<std::uint8_t> parseGenerator(const std::string& text);

class BlockCode {
public:
    /// Throws std::invalid_argument for impossible parameters or a syndrome table that would be too large.
    explicit BlockCode(const BlockCodeParams& p);

    unsigned codeBits() const { return m_p.n + (m_p.extended ? 1 : 0); }
    unsigned dataBits() const { return m_k; }

    /// `msg` has dataBits() bits (0/1); returns codeBits() bits.
    std::vector<std::uint8_t> encode(const std::vector<std::uint8_t>& msg) const;
    /// Corrects `cw` (codeBits() bits) in place. Returns the number of corrected bits, or -1 if uncorrectable.
    int decode(std::vector<std::uint8_t>& cw) const;

private:
    std::uint64_t syndrome(const std::uint8_t* bits) const;

    BlockCodeParams m_p;
    unsigned m_k = 0;
    unsigned m_r = 0;                         ///< parity bits = deg g
    std::vector<std::uint64_t> m_posSyndrome; ///< syndrome of a single error at each position
    std::unordered_map<std::uint64_t, std::vector<std::uint16_t>> m_table; ///< syndrome -> error positions
};

} // namespace bd::coding
