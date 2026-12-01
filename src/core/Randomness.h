// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Statistical randomness tests after NIST SP 800-22 rev. 1a. They tell encrypted or well-compressed data (passes)
// from scrambled-but-structured, biased or patterned data (fails). Each returns P-values: below 0.01 fails.

#include "core/Job.h"

#include <cstdint>
#include <string>
#include <vector>

namespace bd {

namespace nist {
/// Regularized upper incomplete gamma function Q(a, x).
double igamc(double a, double x);

// Bits are 0/1 values.
double monobit(const std::vector<std::uint8_t>& bits);
double blockFrequency(const std::vector<std::uint8_t>& bits, std::size_t blockBits);
double runs(const std::vector<std::uint8_t>& bits);
double longestRunOfOnes(const std::vector<std::uint8_t>& bits); ///< needs at least 128 bits
/// Two P-values (first and second differences of the pattern counts).
std::pair<double, double> serial(const std::vector<std::uint8_t>& bits, unsigned m);
double approximateEntropy(const std::vector<std::uint8_t>& bits, unsigned m);
double cumulativeSums(const std::vector<std::uint8_t>& bits, bool forward);
double linearComplexity(const std::vector<std::uint8_t>& bits, std::size_t blockBits);
/// Linear complexity of a bit sequence (Berlekamp-Massey).
std::size_t linearComplexityOf(const std::uint8_t* bits, std::size_t n);
} // namespace nist

struct RandomnessTest {
    std::string name;
    std::vector<double> pValues; ///< empty: not run (too few bits)
    std::string note;
    bool passed() const;
};

struct RandomnessReport {
    std::uint64_t bits = 0;
    std::vector<RandomnessTest> tests;
    int failed() const;
    /// "consistent with random", "not random", ...
    std::string verdict() const;
};

/// Runs every test on [begin, begin + bits) (at most `maxBits`). Progress is counted in tests.
RandomnessReport randomnessTests(const BitSource& src, BitPos begin, std::uint64_t bits, JobControl& control,
                                 std::uint64_t maxBits = std::uint64_t{1} << 23);

} // namespace bd
