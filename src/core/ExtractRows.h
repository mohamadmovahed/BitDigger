// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitWriter.h"
#include "core/Job.h"
#include "core/RowLayout.h"

#include <functional>
#include <utility>
#include <vector>

namespace bd {

enum class RowExtraction {
    ContainingResults, ///< every row (frame) that contains at least part of a result, once, in file order
    StartAtResult      ///< one row of the frame width starting exactly at each result (aligns rows on the match)
};

/// Writes the selected rows of `src` to `out`. `results` must be sorted by position (search results are).
/// Returns the number of rows written.
std::uint64_t extractRows(const BitSource& src, const ResultStore& results, const RowGeometry& frames,
                          RowExtraction mode, BitWriter& out, JobControl& control);

/// Writes every complete row whose bits [column, column + value.size()) match `value` where `care` is 1
/// (keepEqual) or do not match (!keepEqual). A row matches with at most `maxErrors` differing bits. An empty
/// `value` checks no bits. `rowFilter`, when set, must also accept the row (e.g. a packet length condition). The
/// indices of the rows written go to `keptRows`. Returns {rows written, rows checked}.
std::pair<std::uint64_t, std::uint64_t> filterRows(const BitSource& src, const RowGeometry& rows, std::uint64_t column,
                                                   const std::vector<std::uint8_t>& value,
                                                   const std::vector<std::uint8_t>& care, bool keepEqual, BitWriter& out,
                                                   JobControl& control, unsigned maxErrors = 0,
                                                   const std::function<bool(std::uint64_t row)>& rowFilter = {},
                                                   std::vector<std::uint64_t>* keptRows = nullptr);

/// How InsertData puts one data (B) into another (A). Rows are rows of each data's own geometry; where one is
/// shorter, zero bits fill in, so nothing is lost.
enum class InsertMode {
    RowsAt,     ///< all of B, cut into rows of A's width, before / after row `index` of A
    ColumnsAt,  ///< row i of B before / after column `index` in row i of A (rows get wider by B's width)
    Interleave, ///< row i of B before / after row i of A
    EveryN      ///< the next row of B before / after every `everyN` rows of A
};

struct InsertSpec {
    InsertMode mode = InsertMode::RowsAt;
    bool after = true;
    std::uint64_t index = 0;  ///< row (RowsAt) or column (ColumnsAt) of A, from 0
    std::uint64_t everyN = 1; ///< EveryN
};

/// Writes A with B inserted; returns the row width of the result. A's bits before its first row (shift) come first
/// unchanged; B's bits before its first row are not used.
std::uint64_t insertData(const BitSource& a, const RowGeometry& ga, const BitSource& b, const RowGeometry& gb,
                         const InsertSpec& spec, BitWriter& out, JobControl& control);

} // namespace bd
