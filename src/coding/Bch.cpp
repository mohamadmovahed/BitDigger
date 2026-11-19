// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Bch.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace bd::coding {

unsigned defaultFieldPoly(unsigned m) {
    static const unsigned polys[17] = {0, 0, 0x7, 0xB, 0x13, 0x25, 0x43, 0x89, 0x11D, 0x211, 0x409, 0x805, 0x1053,
                                       0x201B, 0x4443, 0x8003, 0x1100B};
    return m < 17 ? polys[m] : 0;
}

std::vector<std::uint8_t> bchGenerator(unsigned m, unsigned t, unsigned fieldPoly) {
    const unsigned nn = (1u << m) - 1;
    std::vector<unsigned> alpha(nn), logt(nn + 1, 0);
    unsigned x = 1;
    for (unsigned i = 0; i < nn; ++i) {
        alpha[i] = x;
        logt[x] = i;
        x <<= 1;
        if (x & (1u << m)) {
            x ^= fieldPoly;
        }
    }
    auto mul = [&](unsigned a, unsigned b) { return (a && b) ? alpha[(logt[a] + logt[b]) % nn] : 0u; };
    std::vector<std::uint8_t> g{1};
    std::set<unsigned> used;
    for (unsigned i = 1; i <= 2 * t; ++i) {
        if (used.count(i % nn)) {
            continue;
        }
        // Minimal polynomial: product over the cyclotomic coset of i.
        std::vector<unsigned> coset;
        unsigned j = i % nn;
        do {
            coset.push_back(j);
            used.insert(j);
            j = (j * 2) % nn;
        } while (j != i % nn);
        std::vector<unsigned> mp{1}; // coefficients in GF(2^m), lowest degree first
        for (unsigned c : coset) {
            std::vector<unsigned> next(mp.size() + 1, 0);
            for (std::size_t k = 0; k < mp.size(); ++k) {
                next[k + 1] ^= mp[k];               // * x
                next[k] ^= mul(mp[k], alpha[c]);    // * alpha^c
            }
            mp = std::move(next);
        }
        std::vector<std::uint8_t> next(g.size() + mp.size() - 1, 0);
        for (std::size_t a = 0; a < g.size(); ++a) {
            for (std::size_t b = 0; b < mp.size(); ++b) {
                if (g[a] && mp[b]) {
                    next[a + b] ^= 1; // mp has 0/1 coefficients
                }
            }
        }
        g = std::move(next);
    }
    if (g.size() > 64) {
        return {};
    }
    return g;
}

namespace {
std::vector<std::uint8_t> fromMask(std::uint64_t v) {
    std::vector<std::uint8_t> g;
    while (v) {
        g.push_back(v & 1);
        v >>= 1;
    }
    return g;
}
BlockCodeParams bch(const std::string& name, unsigned m, unsigned t, bool extended = false) {
    BlockCodeParams p;
    p.name = name;
    p.n = (1u << m) - 1;
    p.gen = bchGenerator(m, t, defaultFieldPoly(m));
    p.t = t;
    p.extended = extended;
    return p;
}
} // namespace

std::vector<BlockCodeParams> blockCodePresets() {
    std::vector<BlockCodeParams> v = {
        bch("Hamming (7,4)", 3, 1),
        bch("Hamming (8,4) extended (SECDED)", 3, 1, true),
        bch("Hamming (15,11)", 4, 1),
        bch("Hamming (16,11) extended", 4, 1, true),
        bch("Hamming (31,26)", 5, 1),
        bch("Hamming (63,57)", 6, 1),
        bch("BCH (15,7), t = 2", 4, 2),
        bch("BCH (15,5), t = 3", 4, 3),
        bch("BCH (31,21), t = 2 (POCSAG with parity bit)", 5, 2, true),
        bch("BCH (31,16), t = 3", 5, 3),
        bch("BCH (63,51), t = 2", 6, 2),
        bch("BCH (63,45), t = 3", 6, 3),
        bch("BCH (127,113), t = 2", 7, 2),
        bch("BCH (255,239), t = 2", 8, 2),
    };
    BlockCodeParams golay;
    golay.name = "Golay (23,12), t = 3";
    golay.n = 23;
    golay.gen = fromMask(0xC75);
    golay.t = 3;
    v.push_back(golay);
    golay.name = "Golay (24,12) extended";
    golay.extended = true;
    v.push_back(golay);
    return v;
}

std::vector<std::uint8_t> parseGenerator(const std::string& text) {
    std::string t;
    for (char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    if (t.empty()) {
        return {};
    }
    if (t.find('x') != std::string::npos && !(t.size() > 2 && t[0] == '0' && t[1] == 'x')) {
        std::vector<std::uint8_t> g;
        std::size_t pos = 0;
        while (pos < t.size()) {
            std::size_t end = t.find('+', pos);
            if (end == std::string::npos) end = t.size();
            const std::string term = t.substr(pos, end - pos);
            unsigned deg = 0;
            if (term == "1") {
                deg = 0;
            } else if (term == "x") {
                deg = 1;
            } else if (term.rfind("x^", 0) == 0 && term.size() > 2 && term.find_first_not_of("0123456789", 2) == std::string::npos) {
                deg = static_cast<unsigned>(std::stoul(term.substr(2)));
            } else {
                return {};
            }
            if (deg > 63) return {};
            if (g.size() <= deg) g.resize(deg + 1, 0);
            g[deg] ^= 1;
            pos = end + 1;
        }
        while (!g.empty() && !g.back()) g.pop_back();
        return g;
    }
    if (t.rfind("0x", 0) == 0) {
        t = t.substr(2);
    }
    if (t.empty() || t.size() > 16 || t.find_first_not_of("0123456789abcdef") != std::string::npos) {
        return {};
    }
    return fromMask(std::stoull(t, nullptr, 16));
}

BlockCode::BlockCode(const BlockCodeParams& p) : m_p(p) {
    if (p.gen.size() < 2 || !p.gen.front() || !p.gen.back()) {
        throw std::invalid_argument("The generator polynomial needs a constant term and degree >= 1");
    }
    m_r = static_cast<unsigned>(p.gen.size() - 1);
    if (m_r > 63 || p.n <= m_r || p.n > 4095) {
        throw std::invalid_argument("Need deg g < n <= 4095 and deg g <= 63");
    }
    m_k = p.n - m_r;
    // Syndrome of an error at position i (bit i is the coefficient of x^(n-1-i)): x^(n-1-i) mod g.
    std::uint64_t gmask = 0;
    for (unsigned i = 0; i < m_r; ++i) {
        gmask |= std::uint64_t{p.gen[i]} << i;
    }
    m_posSyndrome.assign(p.n, 0);
    std::uint64_t rem = 1; // x^0 mod g
    for (unsigned d = 0; d < p.n; ++d) {
        m_posSyndrome[p.n - 1 - d] = rem;
        const bool top = (rem >> (m_r - 1)) & 1;
        rem = (rem << 1) & ((m_r == 64) ? ~0ull : ((std::uint64_t{1} << m_r) - 1));
        if (top) rem ^= gmask;
    }
    // Table of all error patterns up to weight t.
    double entries = 0, comb = 1;
    for (unsigned w = 1; w <= p.t; ++w) {
        comb = comb * double(p.n - w + 1) / double(w);
        entries += comb;
    }
    if (entries > 6e6) {
        throw std::invalid_argument("Too many error patterns for a syndrome table: lower t");
    }
    m_table.reserve(static_cast<std::size_t>(entries) + 1);
    // By increasing weight, so the lowest-weight pattern wins when two share a syndrome.
    for (unsigned w = 1; w <= p.t; ++w) {
        std::vector<std::uint16_t> cur;
        auto addW = [&](auto&& self, unsigned start, std::uint64_t syn) -> void {
            if (cur.size() == w) {
                m_table.emplace(syn, cur);
                return;
            }
            for (unsigned i = start; i < p.n; ++i) {
                cur.push_back(static_cast<std::uint16_t>(i));
                self(self, i + 1, syn ^ m_posSyndrome[i]);
                cur.pop_back();
            }
        };
        addW(addW, 0, 0);
    }
}

std::uint64_t BlockCode::syndrome(const std::uint8_t* bits) const {
    std::uint64_t s = 0;
    for (unsigned i = 0; i < m_p.n; ++i) {
        if (bits[i] & 1) {
            s ^= m_posSyndrome[i];
        }
    }
    return s;
}

std::vector<std::uint8_t> BlockCode::encode(const std::vector<std::uint8_t>& msg) const {
    std::vector<std::uint8_t> cw(codeBits(), 0);
    for (unsigned i = 0; i < m_k && i < msg.size(); ++i) {
        cw[i] = msg[i] & 1;
    }
    // Parity = (msg(x) * x^r) mod g: the syndrome of the message part, placed in the last r positions.
    const std::uint64_t s = syndrome(cw.data());
    for (unsigned j = 0; j < m_r; ++j) {
        cw[m_k + j] = static_cast<std::uint8_t>((s >> (m_r - 1 - j)) & 1);
    }
    if (m_p.extended) {
        std::uint8_t par = 0;
        for (unsigned i = 0; i < m_p.n; ++i) par ^= cw[i];
        cw[m_p.n] = par;
    }
    return cw;
}

int BlockCode::decode(std::vector<std::uint8_t>& cw) const {
    if (cw.size() != codeBits()) {
        return -1;
    }
    const std::uint64_t s = syndrome(cw.data());
    int fixed = 0;
    if (s != 0) {
        const auto it = m_table.find(s);
        if (it == m_table.end()) {
            return -1;
        }
        for (std::uint16_t i : it->second) {
            cw[i] ^= 1;
        }
        fixed = static_cast<int>(it->second.size());
    }
    if (m_p.extended) {
        std::uint8_t par = 0;
        for (unsigned i = 0; i <= m_p.n; ++i) par ^= cw[i];
        if (par != 0) {
            // Odd parity after correcting `fixed` bits: the parity bit is wrong too (fixed + 1 errors), unless
            // that exceeds t: then t + 1 errors were detected.
            if (fixed >= static_cast<int>(m_p.t)) {
                return -1;
            }
            cw[m_p.n] ^= 1;
            return fixed + 1;
        }
    }
    return fixed;
}

} // namespace bd::coding
