// SPDX-License-Identifier: GPL-3.0-or-later
// Reed-Solomon codes over GF(2^m), m = 3..12: systematic encoding and Berlekamp-Massey / Chien / Forney
// decoding, shortened codes, and the CCSDS dual-basis symbol representation.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bd::coding {

struct RsParams {
    std::string name;
    unsigned symbolBits = 8;      ///< m
    unsigned fieldPoly = 0x11D;   ///< primitive polynomial of GF(2^m), including x^m
    unsigned firstRoot = 0;       ///< fcr: the generator's roots are alpha^((fcr + i) * prim)
    unsigned primElement = 1;     ///< prim
    unsigned parity = 16;         ///< number of parity symbols (2t)
    unsigned length = 255;        ///< codeword length n in symbols (< 2^m - 1 for shortened codes)
    bool dualBasis = false;       ///< CCSDS: symbols are in Berlekamp's dual basis (8-bit symbols only)
};

const std::vector<RsParams>& rsPresets();

class ReedSolomon {
public:
    /// Throws std::invalid_argument for impossible parameters.
    explicit ReedSolomon(const RsParams& p);

    const RsParams& params() const { return m_p; }
    unsigned dataSymbols() const { return m_p.length - m_p.parity; }

    /// Returns the codeword (data then parity) for `dataSymbols()` symbols.
    std::vector<std::uint16_t> encode(const std::vector<std::uint16_t>& data) const;
    /// Corrects `codeword` (length() symbols) in place. Returns the number of corrected symbols, or -1 when the
    /// codeword has more errors than the code can correct.
    int decode(std::vector<std::uint16_t>& codeword) const;

private:
    unsigned mul(unsigned a, unsigned b) const;
    unsigned toConv(unsigned s) const { return m_p.dualBasis ? m_fromDual[s] : s; }
    unsigned toWire(unsigned s) const { return m_p.dualBasis ? m_toDual[s] : s; }

    RsParams m_p;
    unsigned m_nn = 255; ///< 2^m - 1
    std::vector<unsigned> m_alpha; ///< alpha^i
    std::vector<int> m_log;        ///< log_alpha(x), -1 for 0
    std::vector<unsigned> m_gen;   ///< generator polynomial, highest degree first (gen[0] = 1)
    std::vector<unsigned> m_toDual, m_fromDual;
};

} // namespace bd::coding
