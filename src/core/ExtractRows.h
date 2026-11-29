// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitWriter.h"
#include "core/Job.h"
#include "core/RowLayout.h"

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
/// (keepEqual) or do not match (!keepEqual). A row matches with at most `maxErrors` differing bits.
/// Returns {rows written, rows checked}.
std::pair<std::uint64_t, std::uint64_t> filterRows(const BitSource& src, const RowGeometry& rows, std::uint64_t column,
                                                   const std::vector<std::uint8_t>& value,
                                                   const std::vector<std::uint8_t>& care, bool keepEqual, BitWriter& out,
                                                   JobControl& control, unsigned maxErrors = 0);

} // namespace bd
