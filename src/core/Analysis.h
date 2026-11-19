// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Job.h"

#include <vector>

namespace bd {

/// Byte entropy (0..8 bits per byte) of `blocks` equal parts of [begin, end), each estimated from at most
/// `sampleBytes` bytes. Progress is counted in blocks.
std::vector<float> blockEntropy(const BitSource& src, BitPos begin, BitPos end, std::size_t blocks,
                                std::size_t sampleBytes, JobControl& control);

enum : std::uint8_t { HitDiff = 4 };
enum : std::uint8_t { HitOnlyHere = 2 }; ///< diff: bits past the end of the other data

/// Compares `a` with `b` (b read from `offsetB` on) and stores one hit per run of differing bits (kind HitDiff).
/// Runs longer than 2^31 bits are split. When `a` is longer, the extra bits are one hit with HitOnlyHere.
JobResult diffSources(const BitSource& a, const BitSource& b, BitPos offsetB, ResultStore& store,
                      std::uint64_t maxHits, JobControl& control);

} // namespace bd
