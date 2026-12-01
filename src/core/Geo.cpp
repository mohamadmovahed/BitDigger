// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Geo.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bd::geo {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kA = 6378137.0;                 // WGS 84 semi-major axis
constexpr double kF = 1 / 298.257223563;
constexpr double kE2 = kF * (2 - kF);
constexpr double kEp2 = kE2 / (1 - kE2);
constexpr double kK0 = 0.9996;
constexpr const char* kCols = "ABCDEFGHJKLMNPQRSTUVWXYZ"; // 100 km column letters (no I, O)
constexpr const char* kRows = "ABCDEFGHJKLMNPQRSTUV";     // 100 km row letters
constexpr const char* kBands = "CDEFGHJKLMNPQRSTUVWX";

double rad(double d) { return d * kPi / 180; }
double deg(double r) { return r * 180 / kPi; }

double meridionalArc(double phi) {
    const double e4 = kE2 * kE2, e6 = e4 * kE2;
    return kA * ((1 - kE2 / 4 - 3 * e4 / 64 - 5 * e6 / 256) * phi - (3 * kE2 / 8 + 3 * e4 / 32 + 45 * e6 / 1024) * std::sin(2 * phi) +
                 (15 * e4 / 256 + 45 * e6 / 1024) * std::sin(4 * phi) - (35 * e6 / 3072) * std::sin(6 * phi));
}

/// The lowest northing of a latitude band (northern bands from 0, southern with the 10 000 km false northing).
double bandMinNorthing(char band) {
    static const double table[] = {1100000, 2000000, 2800000, 3700000, 4600000, 5500000, 6400000, 7300000, 8200000, 9100000,
                                   0,       800000,  1700000, 2600000, 3500000, 4400000, 5300000, 6200000, 7000000, 7900000};
    const char* p = std::strchr(kBands, band);
    return p ? table[p - kBands] : 0;
}
} // namespace

char latitudeBand(double lat) {
    if (lat < -80 || lat > 84) return 0;
    const int i = std::min(19, static_cast<int>(std::floor((lat + 80) / 8)));
    return kBands[i];
}

std::optional<Utm> toUtm(LatLon p) {
    if (p.lat < -80 || p.lat > 84 || !std::isfinite(p.lon)) return std::nullopt;
    double lon = std::fmod(p.lon + 180, 360);
    if (lon < 0) lon += 360;
    lon -= 180;
    int zone = static_cast<int>(std::floor((lon + 180) / 6)) + 1;
    if (zone > 60) zone = 60;
    if (p.lat >= 56 && p.lat < 64 && lon >= 3 && lon < 12) zone = 32;
    if (p.lat >= 72 && p.lat < 84) {
        if (lon >= 0 && lon < 9) zone = 31;
        else if (lon >= 9 && lon < 21) zone = 33;
        else if (lon >= 21 && lon < 33) zone = 35;
        else if (lon >= 33 && lon < 42) zone = 37;
    }
    const double phi = rad(p.lat), lambda0 = rad((zone - 1) * 6 - 180 + 3);
    const double n = kA / std::sqrt(1 - kE2 * std::sin(phi) * std::sin(phi));
    const double t = std::tan(phi) * std::tan(phi), c = kEp2 * std::cos(phi) * std::cos(phi);
    const double a = std::cos(phi) * (rad(lon) - lambda0);
    const double m = meridionalArc(phi);
    Utm u;
    u.zone = zone;
    u.band = latitudeBand(p.lat);
    u.north = p.lat >= 0;
    u.easting = kK0 * n * (a + (1 - t + c) * a * a * a / 6 + (5 - 18 * t + t * t + 72 * c - 58 * kEp2) * std::pow(a, 5) / 120) + 500000;
    u.northing = kK0 * (m + n * std::tan(phi) * (a * a / 2 + (5 - t + 9 * c + 4 * c * c) * std::pow(a, 4) / 24 +
                                                 (61 - 58 * t + t * t + 600 * c - 330 * kEp2) * std::pow(a, 6) / 720));
    if (!u.north) u.northing += 10000000;
    return u;
}

LatLon fromUtm(const Utm& u) {
    const double x = u.easting - 500000, y = u.north ? u.northing : u.northing - 10000000;
    const double e4 = kE2 * kE2, e6 = e4 * kE2;
    const double mu = y / kK0 / (kA * (1 - kE2 / 4 - 3 * e4 / 64 - 5 * e6 / 256));
    const double e1 = (1 - std::sqrt(1 - kE2)) / (1 + std::sqrt(1 - kE2));
    const double phi1 = mu + (3 * e1 / 2 - 27 * std::pow(e1, 3) / 32) * std::sin(2 * mu) +
                        (21 * e1 * e1 / 16 - 55 * std::pow(e1, 4) / 32) * std::sin(4 * mu) + (151 * std::pow(e1, 3) / 96) * std::sin(6 * mu) +
                        (1097 * std::pow(e1, 4) / 512) * std::sin(8 * mu);
    const double s = std::sin(phi1), c1 = kEp2 * std::cos(phi1) * std::cos(phi1), t1 = std::tan(phi1) * std::tan(phi1);
    const double n1 = kA / std::sqrt(1 - kE2 * s * s), r1 = kA * (1 - kE2) / std::pow(1 - kE2 * s * s, 1.5);
    const double d = x / (n1 * kK0);
    const double lat = phi1 - (n1 * std::tan(phi1) / r1) *
                                  (d * d / 2 - (5 + 3 * t1 + 10 * c1 - 4 * c1 * c1 - 9 * kEp2) * std::pow(d, 4) / 24 +
                                   (61 + 90 * t1 + 298 * c1 + 45 * t1 * t1 - 252 * kEp2 - 3 * c1 * c1) * std::pow(d, 6) / 720);
    const double lon = rad((u.zone - 1) * 6 - 180 + 3) +
                       (d - (1 + 2 * t1 + c1) * std::pow(d, 3) / 6 + (5 - 2 * c1 + 28 * t1 - 3 * c1 * c1 + 8 * kEp2 + 24 * t1 * t1) * std::pow(d, 5) / 120) /
                           std::cos(phi1);
    return {deg(lat), deg(lon)};
}

std::optional<std::string> toMgrs(LatLon p, int digits) {
    const auto u = toUtm(p);
    if (!u) return std::nullopt;
    digits = std::clamp(digits, 1, 5);
    const int set = u->zone % 6 == 0 ? 6 : u->zone % 6;
    const int colOrigin = set % 3 == 1 ? 0 : set % 3 == 2 ? 8 : 16;
    const int rowOffset = set % 2 == 0 ? 5 : 0;
    const int e100k = static_cast<int>(std::floor(u->easting / 100000));
    const int n100k = static_cast<int>(std::floor(std::fmod(u->northing, 2000000) / 100000));
    if (e100k < 1 || e100k > 8) return std::nullopt;
    const char col = kCols[(colOrigin + e100k - 1) % 24], row = kRows[(n100k + rowOffset) % 20];
    const double div = std::pow(10.0, 5 - digits);
    const long e = static_cast<long>(std::floor(std::fmod(u->easting, 100000) / div));
    const long n = static_cast<long>(std::floor(std::fmod(u->northing, 100000) / div));
    char buf[40];
    std::snprintf(buf, sizeof buf, "%d%c%c%c%0*ld%0*ld", u->zone, u->band, col, row, digits, e, digits, n);
    return std::string(buf);
}

std::optional<LatLon> fromMgrs(const std::string& text, bool centre, std::string* error) {
    std::string s;
    for (char c : text)
        if (!std::isspace(static_cast<unsigned char>(c))) s += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    auto fail = [&](const char* why) -> std::optional<LatLon> {
        if (error) *error = why;
        return std::nullopt;
    };
    std::size_t i = 0;
    int zone = 0;
    while (i < s.size() && i < 2 && std::isdigit(static_cast<unsigned char>(s[i]))) zone = zone * 10 + (s[i++] - '0');
    if (zone < 1 || zone > 60) return fail("zone must be 1..60");
    if (i + 3 > s.size()) return fail("too short");
    const char band = s[i++];
    if (!std::strchr(kBands, band)) return fail("bad latitude band");
    const char col = s[i++], row = s[i++];
    const char* cp = std::strchr(kCols, col);
    const char* rp = std::strchr(kRows, row);
    if (!cp || !rp || !col || !row) return fail("bad 100 km square letters");
    const std::string digitsText = s.substr(i);
    if (digitsText.size() % 2 || digitsText.size() > 10 ||
        !std::all_of(digitsText.begin(), digitsText.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
        return fail("the easting and northing need the same number of digits (up to 5 each)");
    const int set = zone % 6 == 0 ? 6 : zone % 6;
    const int colOrigin = set % 3 == 1 ? 0 : set % 3 == 2 ? 8 : 16;
    const int rowOffset = set % 2 == 0 ? 5 : 0;
    const int e100k = static_cast<int>(cp - kCols) - colOrigin + 1;
    if (e100k < 1 || e100k > 8) return fail("the column letter does not belong to this zone");
    const int n100k = ((static_cast<int>(rp - kRows) - rowOffset) % 20 + 20) % 20;
    const std::size_t half = digitsText.size() / 2;
    const double scale = half ? std::pow(10.0, 5 - static_cast<int>(half)) : 100000;
    const double e = half ? std::stod(digitsText.substr(0, half)) * scale : 0, n = half ? std::stod(digitsText.substr(half)) * scale : 0;
    Utm u;
    u.zone = zone;
    u.band = band;
    u.north = band >= 'N';
    u.easting = e100k * 100000.0 + e + (centre ? scale / 2 : 0);
    double northing = n100k * 100000.0 + n + (centre ? scale / 2 : 0);
    const double minN = bandMinNorthing(band);
    while (northing < minN) northing += 2000000;
    u.northing = northing;
    const LatLon p = fromUtm(u);
    // The band letter must fit the latitude (a neighbouring band is fine: a coarse square can straddle the edge).
    const char* got = std::strchr(kBands, latitudeBand(p.lat));
    const char* want = std::strchr(kBands, band);
    if (!got || !latitudeBand(p.lat) || std::abs(got - want) > 1) return fail("the latitude band does not match the position");
    return p;
}

Geodetic fromEcef(double x, double y, double z) {
    const double b = kA * (1 - kF);
    const double p = std::sqrt(x * x + y * y);
    const double theta = std::atan2(z * kA, p * b);
    const double st = std::sin(theta), ct = std::cos(theta);
    const double lat = std::atan2(z + kEp2 * b * st * st * st, p - kE2 * kA * ct * ct * ct);
    const double n = kA / std::sqrt(1 - kE2 * std::sin(lat) * std::sin(lat));
    Geodetic g;
    g.lat = deg(lat);
    g.lon = deg(std::atan2(y, x));
    g.height = p / std::cos(lat) - n;
    return g;
}

void toEcef(const Geodetic& g, double& x, double& y, double& z) {
    const double lat = rad(g.lat), lon = rad(g.lon);
    const double n = kA / std::sqrt(1 - kE2 * std::sin(lat) * std::sin(lat));
    x = (n + g.height) * std::cos(lat) * std::cos(lon);
    y = (n + g.height) * std::cos(lat) * std::sin(lon);
    z = (n * (1 - kE2) + g.height) * std::sin(lat);
}

std::optional<LatLon> fromPlusCode(const std::string& text) {
    static const char* alphabet = "23456789CFGHJMPQRVWX";
    std::string code;
    for (char c : text) {
        if (c == '+') continue;
        code += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    if (code.size() < 8 || text.find('+') != 8) return std::nullopt;
    static const double res[] = {20, 1, 0.05, 0.0025, 0.000125};
    double lat = 0, lon = 0, latStep = 0, lonStep = 0;
    std::size_t i = 0;
    for (int pair = 0; pair < 5 && i + 1 < code.size() + 1; ++pair) {
        if (i >= code.size() || code[i] == '0') break;
        const char* a = std::strchr(alphabet, code[i]);
        const char* b = i + 1 < code.size() ? std::strchr(alphabet, code[i + 1]) : nullptr;
        if (!a || !b || !code[i] || !code[i + 1]) return std::nullopt;
        lat += static_cast<double>(a - alphabet) * res[pair];
        lon += static_cast<double>(b - alphabet) * res[pair];
        latStep = lonStep = res[pair];
        i += 2;
    }
    for (; i < code.size() && i < 15; ++i) { // grid refinement: 4 columns x 5 rows per digit
        const char* d = std::strchr(alphabet, code[i]);
        if (!d || !code[i]) return std::nullopt;
        latStep /= 5;
        lonStep /= 4;
        const int v = static_cast<int>(d - alphabet);
        lat += (v / 4) * latStep;
        lon += (v % 4) * lonStep;
    }
    LatLon p{lat - 90 + latStep / 2, lon - 180 + lonStep / 2};
    if (p.lat < -90 || p.lat > 90 || p.lon < -180 || p.lon > 180) return std::nullopt;
    return p;
}

std::string formatLatLon(LatLon p, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f %c, %.*f %c", decimals, std::fabs(p.lat), p.lat < 0 ? 'S' : 'N', decimals, std::fabs(p.lon),
                  p.lon < 0 ? 'W' : 'E');
    return buf;
}

} // namespace bd::geo
