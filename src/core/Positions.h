// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Position reports in data: text formats (NMEA 0183, APRS, MGRS / UTM, Plus Codes, coordinate text, GPX / KML /
// Cursor on Target, SBS-1) and binary ones (u-blox UBX, RTCM 3 station coordinates), each with its checksum where
// the format has one; and, for unknown binary records, latitude / longitude columns in the rows.

#include "core/Job.h"
#include "core/RowLayout.h"

#include <optional>
#include <string>
#include <vector>

namespace bd {

struct PositionReport {
    std::uint64_t byteOffset = 0;   ///< from the start of the searched bytes
    std::string protocol;           ///< "NMEA GGA", "APRS", "MGRS", "UBX NAV-PVT", ...
    double lat = 0, lon = 0;        ///< degrees
    std::optional<double> altitude; ///< metres
    std::string altitudeNote;       ///< "above mean sea level", "ellipsoid height", ...
    std::string time;               ///< as the report gives it
    std::string detail;             ///< speed, course, satellites, call sign, ...
    bool checked = false;           ///< a checksum or CRC matched
};

/// Scans bytes for every supported format (at most `maxReports`).
std::vector<PositionReport> findPositionReports(const std::vector<std::uint8_t>& bytes, JobControl& control,
                                                std::size_t maxReports = 100000);

enum class CoordFormat { Int32e7BE, Int32e7LE, Int32e6BE, Int32e6LE, SemicircleBE, SemicircleLE, FloatBE, FloatLE, DoubleBE, DoubleLE };
const char* coordFormatName(CoordFormat f);
unsigned coordFormatBits(CoordFormat f);
double readCoordinate(const BitSource& src, BitPos pos, CoordFormat f);

struct CoordinateColumns {
    std::uint64_t latOffset = 0, lonOffset = 0; ///< bits from the row start
    CoordFormat format = CoordFormat::Int32e7BE;
    std::uint64_t rows = 0;
    double valid = 0;                           ///< share of rows with a plausible, non-zero position
    double firstLat = 0, firstLon = 0, minLat = 0, maxLat = 0, minLon = 0, maxLon = 0;
    double typicalStep = 0;                     ///< median |change of lat| + |change of lon| from row to row
    std::vector<CoordFormat> alsoAs;            ///< the same bits are also plausible in these formats
};

/// Byte-aligned latitude / longitude pairs (adjacent, either order) in the rows whose values are plausible and
/// change smoothly from row to row.
std::vector<CoordinateColumns> findCoordinateColumns(const BitSource& src, const RowGeometry& rows, std::uint64_t firstRow,
                                                     std::uint64_t maxRows, JobControl& control);

} // namespace bd
