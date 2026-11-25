// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bd::coding {

/// Rank analysis of a binary matrix by Gaussian elimination over GF(2).
///
/// Columns keep their order: rows may be swapped to find a pivot, columns never. A column without a pivot is
/// therefore a linear combination (XOR) of the pivot columns to its left, and the pivot columns are the first
/// independent columns from the left (the column rank profile).
///
/// Rows are added one at a time; only an echelon basis of at most `columns` rows is kept, so any number of rows
/// can be analyzed.
class Gf2Elimination {
public:
    explicit Gf2Elimination(std::size_t columns);

    std::size_t columns() const { return m_columns; }
    std::size_t words() const { return m_words; }

    /// Adds a row (`words()` 64-bit words, bit c of the row = bit (c % 64) of word c / 64). Returns true when the
    /// rank grew.
    bool addRow(const std::uint64_t* row);
    std::size_t rank() const { return m_pivots.size(); }
    bool fullRank() const { return rank() == m_columns; }

    /// The kept rows in row echelon (upper triangular) form, ordered by pivot column: each row's first 1 is its
    /// pivot, everything left of it is 0, and every pivot is further right than the one above. Only row operations
    /// were used. Valid before reduce() (which also clears the bits above each pivot).
    std::vector<const std::uint64_t*> echelonRows() const;

    /// Brings the kept rows to reduced row echelon form (call once, after the last addRow).
    void reduce();

    bool isPivot(std::size_t column) const { return m_rowOfPivot[column] >= 0; }
    /// Pivot columns in increasing order (valid after reduce()).
    std::vector<std::size_t> pivotColumns() const;
    /// For a non-pivot column: the pivot columns whose XOR equals it in every row (empty = always 0).
    /// Valid after reduce().
    std::vector<std::size_t> relation(std::size_t column) const;
    /// Row of the reduced matrix for a pivot column (after reduce()).
    const std::uint64_t* pivotRow(std::size_t column) const;

private:
    bool bit(const std::uint64_t* row, std::size_t c) const { return (row[c >> 6] >> (c & 63)) & 1u; }

    std::size_t m_columns;
    std::size_t m_words;
    std::vector<std::uint64_t> m_rows;   ///< basis rows, rank() x words()
    std::vector<std::size_t> m_pivots;   ///< pivot column of each basis row
    std::vector<long long> m_rowOfPivot; ///< basis row index for each column, or -1
    std::vector<std::uint64_t> m_scratch;
};

} // namespace bd::coding
