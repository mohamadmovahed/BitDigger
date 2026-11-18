// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitWriter.h"
#include "core/Job.h"
#include "core/RowLayout.h"

namespace bd {

enum class RowExtraction {
    ContainingResults, ///< every row (frame) that contains at least part of a result, once, in file order
    StartAtResult      ///< one row of the frame width starting exactly at each result (aligns rows on the match)
};

/// Writes the selected rows of `src` to `out`. `results` must be sorted by position (search results are).
/// Returns the number of rows written.
std::uint64_t extractRows(const BitSource& src, const ResultStore& results, const RowGeometry& frames,
                          RowExtraction mode, BitWriter& out, JobControl& control);

} // namespace bd
