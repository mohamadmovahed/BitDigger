// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Job.h"
#include "core/RowLayout.h"

#include <string>
#include <vector>

namespace bd {

/// Per-column bit statistics over the rows of the data: how often each bit position inside a row is 1, and how
/// often it changes from one row to the next. Constant fields, counters and random (scrambled / encrypted)
/// fields have typical signatures.
struct ColumnStats {
    std::uint64_t rowBits = 0;
    std::uint64_t shift = 0;
    std::uint64_t rows = 0;       ///< complete rows analysed
    std::vector<float> ones;      ///< fraction of rows with a 1 (per column)
    std::vector<float> changes;   ///< fraction of row pairs where the bit changes (per column)
};

/// Analyses complete rows [firstRow, firstRow + maxRows). Progress is counted in rows.
ColumnStats computeColumnStats(const BitSource& src, const RowGeometry& rows, std::uint64_t firstRow,
                               std::uint64_t maxRows, JobControl& control);

enum class ColumnKind : std::uint8_t {
    Constant, ///< (almost) always the same value
    Counter,  ///< bits whose change rate halves from bit to bit: a binary counter (LSB changes every row)
    Random,   ///< 50 % ones, 50 % changes: scrambled, encrypted or compressed data
    Varying   ///< anything else
};

struct ColumnSegment {
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    ColumnKind kind = ColumnKind::Varying;
    bool lsbFirst = false;   ///< Counter: the least significant bit is the first (left) one
    std::string value;       ///< Constant: the bits, '0'/'1'
};

/// Kind of every column (same size as stats.ones).
std::vector<ColumnKind> classifyColumns(const ColumnStats& stats);
/// Adjacent columns of the same kind merged into segments, left to right.
std::vector<ColumnSegment> columnSegments(const ColumnStats& stats);
const char* columnKindName(ColumnKind kind);

} // namespace bd
