// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/BitSource.h"
#include "core/Compare.h" // DiffRun
#include "core/Job.h"

#include <cstdint>
#include <vector>

namespace bd {

/// Bits packed 64 to a word, most significant bit first.
struct PackedBits {
    std::vector<std::uint64_t> words;
    std::uint64_t size = 0;
    bool at(std::uint64_t i) const { return (words[i >> 6] >> (63 - (i & 63))) & 1u; }
};

/// The bits of `ranges`, one after the other, at most `maxBits`.
PackedBits packBits(const BitSource& src, const std::vector<DiffRun>& ranges, std::uint64_t maxBits);

/// Normalised autocorrelation of the bits taken as -1 (0) and +1 (1), so the result has no bias from the share of
/// ones: r(k) = sum x(i) x(i+k) / (N - k) for k = 0 .. maxLag (r(0) = 1; -1 .. +1). Uses several threads;
/// progress is counted in lags.
/// With `removeMean`, x is centred on its mean m first (data with more ones than zeros otherwise sits at m^2):
/// r(k) = sum (x(i) - m)(x(i+k) - m) / ((N - k)(1 - m^2)).
/// Two ways to the same exact sums: Direct compares 64 bits at a time (cost N x L / 64, best for small lags);
/// Fft correlates blocks by FFT (cost about N log L, best for large lags); Auto picks the faster.
enum class AutocorrMethod { Auto, Direct, Fft };
AutocorrMethod chooseAutocorrMethod(std::uint64_t bits, std::uint64_t maxLag);
std::vector<double> autocorrelation(const PackedBits& bits, std::uint64_t maxLag, JobControl& control, unsigned threads = 0,
                                    bool removeMean = false, AutocorrMethod method = AutocorrMethod::Auto);

} // namespace bd
