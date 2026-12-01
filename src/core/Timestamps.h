// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Finding timestamps: integers that read as plausible dates in common formats. In rows (frames, packets) a column
// whose values are dates that rarely go backwards is a timestamp; in a plain stream, chains of increasing dates.

#include "core/Job.h"
#include "core/RowLayout.h"

#include <optional>
#include <string>
#include <vector>

namespace bd {

enum class TimeFormat {
    Unix32BE, Unix32LE, Unix64BE, Unix64LE, UnixMs64BE, UnixMs64LE, UnixUs64BE, UnixUs64LE,
    Ntp64BE, Gps32BE, Gps32LE, FileTime64LE
};
const std::vector<TimeFormat>& allTimeFormats();
const char* timeFormatName(TimeFormat format);
unsigned timeFormatBits(TimeFormat format);
/// Seconds since 1970 for a value read most significant byte first (little-endian formats swap it).
double toUnixSeconds(TimeFormat format, std::uint64_t value);
/// "2026-12-01 10:15:30 UTC" (fractions when not whole seconds).
std::string formatUtc(double unixSeconds);
double unixSecondsOfYear(int year);

struct TimestampColumn {
    std::uint64_t offset = 0;  ///< bits from the row start
    TimeFormat format = TimeFormat::Unix32BE;
    std::uint64_t rows = 0;
    double inRange = 0;        ///< share of rows with a date in the range
    double nondecreasing = 0;  ///< share of consecutive dates that do not go back
    double first = 0, last = 0, typicalStep = 0; ///< seconds
    std::vector<TimeFormat> alsoAs; ///< the same bits also read as dates in these formats (e.g. GPS for Unix)
};

/// Byte-aligned columns of the rows that hold timestamps between `fromYear` and `toYear`.
std::vector<TimestampColumn> findTimestampColumns(const BitSource& src, const RowGeometry& rows, std::uint64_t firstRow,
                                                  std::uint64_t maxRows, int fromYear, int toYear, JobControl& control);

struct TimestampRun {
    BitPos pos = 0;  ///< the first timestamp
    TimeFormat format = TimeFormat::Unix32BE;
    std::uint64_t count = 0;
    double first = 0, last = 0;
    std::uint64_t typicalGapBytes = 0;
};

/// Chains of at least `minChain` timestamps in [begin, end), each within 1024 bytes after the previous one and at most a
/// day later. Byte positions from `begin`.
std::vector<TimestampRun> findTimestampRuns(const BitSource& src, BitPos begin, BitPos end, int fromYear, int toYear, unsigned minChain,
                                            JobControl& control);

} // namespace bd
