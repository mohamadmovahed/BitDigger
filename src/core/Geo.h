// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Geodesy on the WGS 84 ellipsoid: UTM, MGRS, Earth-centred (ECEF) coordinates and Open Location Codes (Plus Codes).

#include <optional>
#include <string>

namespace bd::geo {

struct LatLon {
    double lat = 0, lon = 0; ///< degrees
};

struct Utm {
    int zone = 0;          ///< 1..60
    bool north = true;
    char band = 0;         ///< latitude band C..X (0 when unknown)
    double easting = 0, northing = 0; ///< metres
};

/// Lat / lon to UTM (with the Norway and Svalbard zone exceptions). Nothing outside -80..84 degrees.
std::optional<Utm> toUtm(LatLon p);
LatLon fromUtm(const Utm& u);
char latitudeBand(double lat);

/// "33UXP0458712345" (precision: digits per coordinate, 1..5). Nothing outside -80..84 degrees.
std::optional<std::string> toMgrs(LatLon p, int digits = 5);
/// Parses an MGRS reference ("33UXP0458712345", "33U XP 04587 12345"); the south-west corner of its square, or the
/// centre with `centre`. Nothing when it is not valid.
std::optional<LatLon> fromMgrs(const std::string& text, bool centre = false, std::string* error = nullptr);

struct Geodetic {
    double lat = 0, lon = 0, height = 0; ///< degrees, metres above the ellipsoid
};
Geodetic fromEcef(double x, double y, double z);
void toEcef(const Geodetic& g, double& x, double& y, double& z);

/// Decodes a full Plus Code ("8FVC9G8F+6W"); the centre of its area.
std::optional<LatLon> fromPlusCode(const std::string& code);

/// "48.11730 N, 11.51670 E"
std::string formatLatLon(LatLon p, int decimals = 5);

} // namespace bd::geo
