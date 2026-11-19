// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/ReedSolomon.h"

#include <stdexcept>

namespace bd::coding {

const std::vector<RsParams>& rsPresets() {
    static const std::vector<RsParams> presets = {
        {"CCSDS (255,223), dual basis", 8, 0x187, 112, 11, 32, 255, true},
        {"CCSDS (255,239), dual basis", 8, 0x187, 120, 11, 16, 255, true},
        {"CCSDS (255,223), conventional basis", 8, 0x187, 112, 11, 32, 255, false},
        {"DVB-S / DVB-T / ATSC MPEG-TS (204,188)", 8, 0x11D, 0, 1, 16, 204, false},
        {"ATSC (207,187)", 8, 0x11D, 0, 1, 20, 207, false},
        {"(255,223) conventional, fcr 0", 8, 0x11D, 0, 1, 32, 255, false},
        {"(255,239) conventional, fcr 0", 8, 0x11D, 0, 1, 16, 255, false},
        {"(255,247) conventional, fcr 0", 8, 0x11D, 0, 1, 8, 255, false},
        {"Reed-Solomon (15,11) 4-bit, fcr 1", 4, 0x13, 1, 1, 4, 15, false},
    };
    return presets;
}

ReedSolomon::ReedSolomon(const RsParams& p) : m_p(p) {
    if (p.symbolBits < 3 || p.symbolBits > 12) {
        throw std::invalid_argument("Symbol size must be 3 to 12 bits");
    }
    m_nn = (1u << p.symbolBits) - 1;
    if (p.length > m_nn || p.length <= p.parity || p.parity == 0) {
        throw std::invalid_argument("Need 0 < parity symbols < codeword length <= 2^m - 1");
    }
    if (p.dualBasis && p.symbolBits != 8) {
        throw std::invalid_argument("The dual basis is defined for 8-bit symbols only");
    }
    m_alpha.assign(m_nn + 1, 0);
    m_log.assign(m_nn + 1, -1);
    unsigned x = 1;
    for (unsigned i = 0; i < m_nn; ++i) {
        if (m_log[x] != -1) {
            throw std::invalid_argument("The field polynomial is not primitive");
        }
        m_alpha[i] = x;
        m_log[x] = static_cast<int>(i);
        x <<= 1;
        if (x & (1u << p.symbolBits)) {
            x ^= p.fieldPoly;
        }
        x &= m_nn;
    }
    if (x != 1) {
        throw std::invalid_argument("The field polynomial is not primitive");
    }
    auto gcd = [](unsigned a, unsigned b) {
        while (b) {
            const unsigned t = a % b;
            a = b;
            b = t;
        }
        return a;
    };
    if (p.primElement == 0 || gcd(p.primElement % m_nn, m_nn) != 1) {
        throw std::invalid_argument("The primitive element exponent must be coprime to 2^m - 1");
    }
    // g(x) = prod (x - alpha^((fcr + i) * prim)), coefficients highest degree first.
    m_gen = {1};
    for (unsigned i = 0; i < p.parity; ++i) {
        const unsigned root = m_alpha[((p.firstRoot + i) * static_cast<std::uint64_t>(p.primElement)) % m_nn];
        std::vector<unsigned> next(m_gen.size() + 1, 0);
        for (std::size_t k = 0; k < m_gen.size(); ++k) {
            next[k] ^= m_gen[k];
            next[k + 1] ^= mul(m_gen[k], root);
        }
        m_gen = std::move(next);
    }
    if (p.dualBasis) {
        // Berlekamp's dual basis (CCSDS 131.0-B): conventional -> dual basis transform.
        static const unsigned tal[8] = {0x8d, 0xef, 0xec, 0x86, 0xfa, 0x99, 0xaf, 0x7b};
        m_toDual.assign(256, 0);
        m_fromDual.assign(256, 0);
        for (unsigned i = 0; i < 256; ++i) {
            unsigned t = 0;
            for (unsigned j = 0; j < 8; ++j) {
                for (unsigned k = 0; k < 8; ++k) {
                    if (i & (1u << k)) {
                        t ^= tal[7 - k] & (1u << j);
                    }
                }
            }
            m_toDual[i] = t;
            m_fromDual[t] = i;
        }
    }
}

unsigned ReedSolomon::mul(unsigned a, unsigned b) const {
    if (a == 0 || b == 0) {
        return 0;
    }
    return m_alpha[(static_cast<unsigned>(m_log[a]) + static_cast<unsigned>(m_log[b])) % m_nn];
}

std::vector<std::uint16_t> ReedSolomon::encode(const std::vector<std::uint16_t>& data) const {
    const unsigned k = dataSymbols(), nr = m_p.parity;
    std::vector<unsigned> rem(nr, 0); // remainder of data(x) * x^nr mod g(x)
    for (unsigned i = 0; i < k; ++i) {
        const unsigned d = i < data.size() ? toConv(data[i] & m_nn) : 0;
        const unsigned fb = d ^ rem[0];
        for (unsigned j = 0; j + 1 < nr; ++j) {
            rem[j] = rem[j + 1] ^ mul(fb, m_gen[j + 1]);
        }
        rem[nr - 1] = mul(fb, m_gen[nr]);
    }
    std::vector<std::uint16_t> cw(m_p.length);
    for (unsigned i = 0; i < k; ++i) {
        cw[i] = static_cast<std::uint16_t>(i < data.size() ? data[i] & m_nn : 0);
    }
    for (unsigned j = 0; j < nr; ++j) {
        cw[k + j] = static_cast<std::uint16_t>(toWire(rem[j]));
    }
    return cw;
}

int ReedSolomon::decode(std::vector<std::uint16_t>& cw) const {
    const unsigned n = m_p.length, nr = m_p.parity, nn = m_nn;
    if (cw.size() != n) {
        return -1;
    }
    std::vector<unsigned> r(n);
    for (unsigned i = 0; i < n; ++i) {
        r[i] = toConv(cw[i] & nn);
    }
    // Symbol r[i] is the coefficient of x^(n - 1 - i). Syndromes S_j = r(beta_j), beta_j = alpha^((fcr+j)*prim).
    std::vector<unsigned> s(nr, 0);
    bool clean = true;
    for (unsigned j = 0; j < nr; ++j) {
        const unsigned beta = m_alpha[((m_p.firstRoot + j) * static_cast<std::uint64_t>(m_p.primElement)) % nn];
        unsigned acc = 0;
        for (unsigned i = 0; i < n; ++i) {
            acc = mul(acc, beta) ^ r[i];
        }
        s[j] = acc;
        clean &= acc == 0;
    }
    if (clean) {
        return 0;
    }
    auto inv = [&](unsigned a) { return m_alpha[(nn - static_cast<unsigned>(m_log[a])) % nn]; };
    // Berlekamp-Massey: error locator lambda(x) = prod (1 - X_k x), lowest degree first.
    std::vector<unsigned> lambda(nr + 1, 0), prev(nr + 1, 0), tmp;
    lambda[0] = prev[0] = 1;
    unsigned L = 0, m = 1, b = 1;
    for (unsigned k = 0; k < nr; ++k) {
        unsigned d = s[k];
        for (unsigned i = 1; i <= L; ++i) {
            d ^= mul(lambda[i], s[k - i]);
        }
        if (d == 0) {
            ++m;
            continue;
        }
        const unsigned coef = mul(d, inv(b));
        tmp = lambda;
        for (unsigned i = 0; i + m <= nr; ++i) {
            lambda[i + m] ^= mul(coef, prev[i]);
        }
        if (2 * L <= k) {
            L = k + 1 - L;
            prev = tmp;
            b = d;
            m = 1;
        } else {
            ++m;
        }
    }
    if (L == 0 || 2 * L > nr) {
        return -1;
    }
    // omega(x) = S(x) lambda(x) mod x^nr
    std::vector<unsigned> omega(nr, 0);
    for (unsigned i = 0; i < nr; ++i) {
        for (unsigned j = 0; j <= i && j <= L; ++j) {
            omega[i] ^= mul(lambda[j], s[i - j]);
        }
    }
    // Chien search over the n transmitted positions: degree p = n - 1 - i, X = alpha^(prim * p).
    int found = 0;
    std::vector<std::pair<unsigned, unsigned>> fixes;
    for (unsigned i = 0; i < n; ++i) {
        const unsigned p = n - 1 - i;
        const unsigned xlog = static_cast<unsigned>((static_cast<std::uint64_t>(m_p.primElement) * p) % nn);
        const unsigned xinvLog = (nn - xlog) % nn;
        unsigned val = 0;
        for (unsigned j = 0; j <= L; ++j) {
            if (lambda[j]) {
                val ^= m_alpha[(static_cast<unsigned>(m_log[lambda[j]]) + j * static_cast<std::uint64_t>(xinvLog)) % nn];
            }
        }
        if (val != 0) {
            continue;
        }
        // Forney: e = X^(1 - fcr) * omega(X^-1) / lambda'(X^-1)
        unsigned num = 0, den = 0;
        for (unsigned j = 0; j < nr; ++j) {
            if (omega[j]) {
                num ^= m_alpha[(static_cast<unsigned>(m_log[omega[j]]) + j * static_cast<std::uint64_t>(xinvLog)) % nn];
            }
        }
        for (unsigned j = 1; j <= L; j += 2) {
            if (lambda[j]) {
                den ^= m_alpha[(static_cast<unsigned>(m_log[lambda[j]]) + (j - 1) * static_cast<std::uint64_t>(xinvLog)) % nn];
            }
        }
        if (den == 0) {
            return -1;
        }
        const long long ex = (static_cast<long long>(xlog) * (1 - static_cast<long long>(m_p.firstRoot))) % static_cast<long long>(nn);
        const unsigned xPow = m_alpha[static_cast<unsigned>((ex + nn) % nn)];
        const unsigned e = mul(mul(num, inv(den)), xPow);
        fixes.emplace_back(i, e);
        ++found;
    }
    if (found != static_cast<int>(L)) {
        return -1; // roots outside the (shortened) codeword: too many errors
    }
    for (const auto& [i, e] : fixes) {
        r[i] ^= e;
    }
    for (unsigned i = 0; i < n; ++i) {
        cw[i] = static_cast<std::uint16_t>(toWire(r[i]));
    }
    return found;
}

} // namespace bd::coding
