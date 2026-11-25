// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"

#include <memory>
#include <optional>
#include <vector>

namespace bd {

/// `base` from bit `start` on. Byte-aligned starts share the data; other starts copy it.
std::shared_ptr<const BitSource> sliceSource(std::shared_ptr<const BitSource> base, BitPos start);

/// A run of differing bits. Bits past the end of the shorter source count as different.
struct DiffRun {
    BitPos start = 0;
    std::uint64_t length = 0;
    bool operator==(const DiffRun&) const = default;
};

/// Runs of bits that differ between `a` and `b` (bit i against bit i) inside [from, to), appended to `out`.
/// Runs are clipped to the range.
void differenceRuns(const BitSource& a, const BitSource& b, BitPos from, BitPos to, std::vector<DiffRun>& out);

/// First differing bit at or after `from`, or nothing.
std::optional<BitPos> nextDifference(const BitSource& a, const BitSource& b, BitPos from);

/// Last differing bit before `before`, or nothing.
std::optional<BitPos> previousDifference(const BitSource& a, const BitSource& b, BitPos before);

/// Start of the run of differences that `pos` lies in (pos itself when it is not in one).
BitPos differenceRunStart(const BitSource& a, const BitSource& b, BitPos pos);

/// End (exclusive) of the run of differences that `pos` lies in (pos itself when it is not in one).
BitPos differenceRunEnd(const BitSource& a, const BitSource& b, BitPos pos);

/// Number of differing bits, including bits past the end of the shorter source.
std::uint64_t countDifferences(const BitSource& a, const BitSource& b);

} // namespace bd
