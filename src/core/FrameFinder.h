// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Job.h"

#include <string>
#include <vector>

namespace bd {

/// A guess at how the bits are framed: a period from the autocorrelation, and a sync word from the bits that are
/// constant in every frame, checked against the data.
struct FrameCandidate {
    std::uint64_t period = 0;       ///< frame length in bits
    double correlation = 0;         ///< autocorrelation at the period (bits as ±1, mean removed)
    double noise = 0;               ///< typical |correlation| of random bits of the same length
    std::uint64_t shift = 0;        ///< bits before the first frame start (< period): rows of `period` from here
    std::string sync;               ///< '0'/'1' bits constant at the frame start (up to 64); empty: none found
    std::uint64_t constantBits = 0; ///< length of that constant run (it can be longer than `sync`)
    double syncHits = 0;            ///< share of frames whose first bits match `sync` (a few bit errors allowed)
    double confidence = 0;          ///< 0..1
};

struct FrameFinderOptions {
    BitPos begin = 0;
    BitPos end = ~BitPos{0};
    std::uint64_t maxPeriod = 0;    ///< 0: up to 65536 bits or a third of the sample
    std::uint64_t minPeriod = 8;
    std::uint64_t sampleBits = std::uint64_t{1} << 25; ///< analysed from `begin`
    unsigned maxCandidates = 3;
};

/// Candidates, the most likely first; empty when nothing periodic stands out.
std::vector<FrameCandidate> findFrameStructure(const BitSource& src, const FrameFinderOptions& options, JobControl& control);

} // namespace bd
