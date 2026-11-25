// SPDX-License-Identifier: GPL-3.0-or-later
#include "coding/Gf2.h"

#include <algorithm>
#include <bit>

namespace bd::coding {

Gf2Elimination::Gf2Elimination(std::size_t columns)
    : m_columns(columns), m_words((columns + 63) / 64), m_rowOfPivot(columns, -1), m_scratch(m_words) {}

bool Gf2Elimination::addRow(const std::uint64_t* row) {
    std::copy(row, row + m_words, m_scratch.begin());
    // Clear bits beyond the last column.
    if (m_columns % 64) {
        m_scratch[m_words - 1] &= (std::uint64_t{1} << (m_columns % 64)) - 1;
    }
    // Eliminate the leftmost set bit while it has a pivot; the first one without a pivot becomes a new pivot.
    for (std::size_t w = 0; w < m_words; ++w) {
        while (m_scratch[w]) {
            const std::size_t c = w * 64 + static_cast<std::size_t>(std::countr_zero(m_scratch[w]));
            const long long r = m_rowOfPivot[c];
            if (r < 0) {
                m_rowOfPivot[c] = static_cast<long long>(m_pivots.size());
                m_pivots.push_back(c);
                m_rows.insert(m_rows.end(), m_scratch.begin(), m_scratch.end());
                return true;
            }
            const std::uint64_t* basis = m_rows.data() + static_cast<std::size_t>(r) * m_words;
            for (std::size_t k = w; k < m_words; ++k) { // basis row has no bits left of its pivot
                m_scratch[k] ^= basis[k];
            }
        }
    }
    return false;
}

std::vector<const std::uint64_t*> Gf2Elimination::echelonRows() const {
    std::vector<std::size_t> order(m_pivots.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return m_pivots[a] < m_pivots[b]; });
    std::vector<const std::uint64_t*> rows;
    for (std::size_t i : order) rows.push_back(m_rows.data() + i * m_words);
    return rows;
}

void Gf2Elimination::reduce() {
    // Clear every pivot column in all other basis rows (back substitution), rightmost pivots first.
    std::vector<std::size_t> order(m_pivots.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return m_pivots[a] > m_pivots[b]; });
    for (std::size_t i : order) {
        const std::size_t c = m_pivots[i];
        const std::uint64_t* pivotRow = m_rows.data() + i * m_words;
        for (std::size_t j = 0; j < m_pivots.size(); ++j) {
            if (j == i) {
                continue;
            }
            std::uint64_t* row = m_rows.data() + j * m_words;
            if (bit(row, c)) {
                for (std::size_t k = c >> 6; k < m_words; ++k) {
                    row[k] ^= pivotRow[k];
                }
            }
        }
    }
}

std::vector<std::size_t> Gf2Elimination::pivotColumns() const {
    std::vector<std::size_t> p = m_pivots;
    std::sort(p.begin(), p.end());
    return p;
}

std::vector<std::size_t> Gf2Elimination::relation(std::size_t column) const {
    std::vector<std::size_t> rel;
    for (std::size_t c = 0; c < column; ++c) {
        const long long r = m_rowOfPivot[c];
        if (r >= 0 && bit(m_rows.data() + static_cast<std::size_t>(r) * m_words, column)) {
            rel.push_back(c);
        }
    }
    return rel;
}

const std::uint64_t* Gf2Elimination::pivotRow(std::size_t column) const {
    const long long r = m_rowOfPivot[column];
    return r < 0 ? nullptr : m_rows.data() + static_cast<std::size_t>(r) * m_words;
}

} // namespace bd::coding
