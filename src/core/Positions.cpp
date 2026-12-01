// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Positions.h"

#include "core/BitSource.h"
#include "core/Geo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <regex>

namespace bd {

namespace {

using geo::LatLon;

std::string fmt(double v, int digits) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.*f", digits, v);
    return buf;
}

bool plausible(double lat, double lon) {
    return std::isfinite(lat) && std::isfinite(lon) && std::fabs(lat) <= 90 && std::fabs(lon) <= 180;
}

// ---- NMEA 0183 ----------------------------------------------------------------------------------------

/// "4807.038" + "N" -> 48.1173
std::optional<double> nmeaCoordinate(const std::string& value, const std::string& hemisphere, int degreeDigits) {
    if (value.size() < static_cast<std::size_t>(degreeDigits) + 2 || hemisphere.size() != 1) return std::nullopt;
    char* end = nullptr;
    const double deg = std::strtod(value.substr(0, static_cast<std::size_t>(degreeDigits)).c_str(), &end);
    const double min = std::strtod(value.substr(static_cast<std::size_t>(degreeDigits)).c_str(), &end);
    if (min >= 60) return std::nullopt;
    double v = deg + min / 60;
    if (hemisphere == "S" || hemisphere == "W") v = -v;
    else if (hemisphere != "N" && hemisphere != "E") return std::nullopt;
    return v;
}

std::string nmeaTime(const std::string& t) {
    if (t.size() < 6) return t;
    return t.substr(0, 2) + ":" + t.substr(2, 2) + ":" + t.substr(4) + " UTC";
}

void scanNmea(const std::string& text, std::vector<PositionReport>& out, std::size_t max) {
    std::size_t at = 0;
    while (out.size() < max && (at = text.find('$', at)) != std::string::npos) {
        const std::size_t start = at++;
        std::size_t end = text.find_first_of("\r\n$", start + 1);
        if (end == std::string::npos) end = text.size();
        if (end - start < 10 || end - start > 120) continue;
        std::string sentence = text.substr(start + 1, end - start - 1);
        bool checked = false;
        const std::size_t star = sentence.find('*');
        if (star != std::string::npos) {
            if (star + 3 > sentence.size()) continue;
            unsigned sum = 0;
            for (std::size_t k = 0; k < star; ++k) sum ^= static_cast<unsigned char>(sentence[k]);
            const unsigned given = static_cast<unsigned>(std::strtoul(sentence.substr(star + 1, 2).c_str(), nullptr, 16));
            if (given != sum) continue;
            checked = true;
            sentence.resize(star);
        }
        std::vector<std::string> f;
        std::size_t p = 0;
        for (;;) {
            const std::size_t c = sentence.find(',', p);
            f.push_back(sentence.substr(p, c == std::string::npos ? std::string::npos : c - p));
            if (c == std::string::npos) break;
            p = c + 1;
        }
        if (f[0].size() != 5) continue;
        const std::string type = f[0].substr(2);
        PositionReport r;
        r.byteOffset = start;
        r.checked = checked;
        r.protocol = "NMEA " + type + " (" + f[0].substr(0, 2) + ")";
        std::optional<double> lat, lon;
        if (type == "GGA" && f.size() >= 10) {
            if (f[6].empty() || f[6] == "0") continue; // no fix
            lat = nmeaCoordinate(f[2], f[3], 2);
            lon = nmeaCoordinate(f[4], f[5], 3);
            r.time = nmeaTime(f[1]);
            if (!f[9].empty()) {
                r.altitude = std::atof(f[9].c_str());
                r.altitudeNote = "above mean sea level";
            }
            static const char* quality[] = {"", "GPS fix", "DGPS fix", "PPS fix", "RTK fixed", "RTK float", "dead reckoning", "manual", "simulation"};
            const int q = std::atoi(f[6].c_str());
            r.detail = std::string(q >= 1 && q <= 8 ? quality[q] : "fix") + ", " + f[7] + " satellites, HDOP " + f[8];
        } else if (type == "RMC" && f.size() >= 10) {
            if (f[2] != "A") continue; // V = no valid fix
            lat = nmeaCoordinate(f[3], f[4], 2);
            lon = nmeaCoordinate(f[5], f[6], 3);
            // Two-digit years: 80-99 are 19xx, the rest 20xx (the usual NMEA pivot).
            const std::string century = f[9].size() == 6 && std::atoi(f[9].substr(4, 2).c_str()) >= 80 ? "19" : "20";
            r.time = (f[9].size() == 6 ? century + f[9].substr(4, 2) + "-" + f[9].substr(2, 2) + "-" + f[9].substr(0, 2) + " " : "") + nmeaTime(f[1]);
            if (!f[7].empty()) r.detail = f[7] + " kn";
            if (!f[8].empty()) r.detail += (r.detail.empty() ? "" : ", ") + ("course " + f[8]);
        } else if (type == "GLL" && f.size() >= 7) {
            if (f[6] != "A") continue;
            lat = nmeaCoordinate(f[1], f[2], 2);
            lon = nmeaCoordinate(f[3], f[4], 3);
            r.time = nmeaTime(f[5]);
        } else if (type == "GNS" && f.size() >= 10) {
            if (f[6].empty() || f[6].find_first_not_of('N') == std::string::npos) continue;
            lat = nmeaCoordinate(f[2], f[3], 2);
            lon = nmeaCoordinate(f[4], f[5], 3);
            r.time = nmeaTime(f[1]);
            if (!f[9].empty()) {
                r.altitude = std::atof(f[9].c_str());
                r.altitudeNote = "above mean sea level";
            }
            r.detail = "mode " + f[6] + ", " + f[7] + " satellites";
        } else {
            continue;
        }
        if (!lat || !lon || !plausible(*lat, *lon)) continue;
        r.lat = *lat;
        r.lon = *lon;
        out.push_back(r);
    }
}

// ---- line-based text formats --------------------------------------------------------------------------

const char* kDeg = "(?:\xC2\xB0|\xB0|\xC2\xBA|\\*)";
const std::string kMin = "(?:'|\xE2\x80\xB2)";
const std::string kSec = "(?:\"|''|\xE2\x80\xB3)";

double dms(const std::string& d, const std::string& m, const std::string& s, const std::string& hemisphere) {
    double v = std::atof(d.c_str()) + std::atof(m.c_str()) / 60 + (s.empty() ? 0 : std::atof(s.c_str()) / 3600);
    if (hemisphere == "S" || hemisphere == "W") v = -v;
    return v;
}

void scanLine(const std::string& line, std::uint64_t base, std::vector<PositionReport>& out) {
    // Mostly printable text only.
    std::size_t odd = 0, digits = 0;
    for (unsigned char c : line) {
        if ((c < 32 && c != '\t' && c != '\r') || c == 127) ++odd;
        if (std::isdigit(c)) ++digits;
    }
    if (digits < 4 || odd * 10 > line.size()) return;
    auto add = [&](std::size_t pos, const char* protocol, double lat, double lon, std::string detail = {}) {
        if (!plausible(lat, lon)) return;
        PositionReport r;
        r.byteOffset = base + pos;
        r.protocol = protocol;
        r.lat = lat;
        r.lon = lon;
        r.detail = std::move(detail);
        out.push_back(std::move(r));
    };
    // SBS-1 (BaseStation): MSG,type,...,callsign(10),altitude(11),speed(12),track(13),lat(14),lon(15)
    if (line.compare(0, 4, "MSG,") == 0) {
        std::vector<std::string> f;
        std::size_t p = 0;
        for (;;) {
            const std::size_t c = line.find(',', p);
            f.push_back(line.substr(p, c == std::string::npos ? std::string::npos : c - p));
            if (c == std::string::npos) break;
            p = c + 1;
        }
        if (f.size() >= 16 && !f[14].empty() && !f[15].empty()) {
            PositionReport r;
            r.byteOffset = base;
            r.protocol = "SBS-1 (BaseStation)";
            r.lat = std::atof(f[14].c_str());
            r.lon = std::atof(f[15].c_str());
            if (!f[11].empty()) {
                r.altitude = std::atof(f[11].c_str()) * 0.3048;
                r.altitudeNote = "barometric (" + f[11] + " ft)";
            }
            r.time = f[6] + " " + f[7];
            r.detail = "aircraft " + f[4] + (f[10].empty() ? std::string() : ", call sign " + f[10]);
            if (plausible(r.lat, r.lon)) out.push_back(r);
        }
        return;
    }
    std::smatch m;
    // APRS uncompressed position: !DDMM.mmN/DDDMM.mmW> (symbol table / code between and after)
    if (line.find('.') != std::string::npos) {
        static const std::regex aprs(R"(([!=]|[/@]\d{6}[zh/])(\d{2})(\d{2}\.\d{2})([NS])(.)(\d{3})(\d{2}\.\d{2})([EW])(.))");
        if (std::regex_search(line, m, aprs)) {
            double lat = std::atof(m[2].str().c_str()) + std::atof(m[3].str().c_str()) / 60;
            double lon = std::atof(m[6].str().c_str()) + std::atof(m[7].str().c_str()) / 60;
            if (m[4] == "S") lat = -lat;
            if (m[8] == "W") lon = -lon;
            std::string detail;
            static const std::regex call(R"(^([A-Z0-9]{1,6}(?:-\d{1,2})?)>)");
            std::smatch c;
            if (std::regex_search(line, c, call)) detail = "station " + c[1].str();
            PositionReport r;
            r.byteOffset = base + static_cast<std::size_t>(m.position(0));
            r.protocol = "APRS";
            r.lat = lat;
            r.lon = lon;
            r.detail = detail + (detail.empty() ? "" : ", ") + "symbol " + m[5].str() + m[9].str();
            static const std::regex alt(R"(/A=(-?\d{6}))");
            std::smatch a;
            if (std::regex_search(line, a, alt)) {
                r.altitude = std::atof(a[1].str().c_str()) * 0.3048;
                r.altitudeNote = "(" + a[1].str() + " ft)";
            }
            if (m[1].length() > 1) r.time = m[1].str().substr(1);
            if (plausible(lat, lon)) out.push_back(r);
            return;
        }
    }
    bool hasUpper = false;
    for (char c : line) hasUpper = hasUpper || (c >= 'A' && c <= 'Z');
    if (hasUpper) {
        // MGRS: 33UXP0458712345 / 33U XP 04587 12345
        static const std::regex mgrs(R"((?:^|[^A-Za-z0-9])(\d{1,2}[C-HJ-NP-X])\s?([A-HJ-NP-Z][A-HJ-NP-V])\s?(\d{2,10}|\d{1,5}\s\d{1,5})(?![0-9A-Za-z]))");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), mgrs); it != std::sregex_iterator(); ++it) {
            std::string digits = (*it)[3].str();
            const std::size_t space = digits.find(' ');
            if (space != std::string::npos && space * 2 + 1 != digits.size()) continue;
            if (space == std::string::npos && digits.size() % 2) continue;
            const std::string ref = (*it)[1].str() + (*it)[2].str() + digits;
            if (auto p = geo::fromMgrs(ref, true)) add(static_cast<std::size_t>(it->position(1)), "MGRS", p->lat, p->lon, ref);
        }
        // UTM: 33U 404587 5312345 (band letter), easting 6 digits, northing 7
        static const std::regex utm(R"((?:^|[^A-Za-z0-9])(\d{1,2})\s?([C-HJ-NP-X])\s+(\d{6}(?:\.\d+)?)\s*(?:m\s*)?E?\s+(\d{7}(?:\.\d+)?)\s*(?:m\s*)?N?(?![0-9]))");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), utm); it != std::sregex_iterator(); ++it) {
            geo::Utm u;
            u.zone = std::atoi((*it)[1].str().c_str());
            u.band = (*it)[2].str()[0];
            u.north = u.band >= 'N';
            u.easting = std::atof((*it)[3].str().c_str());
            u.northing = std::atof((*it)[4].str().c_str());
            if (u.zone < 1 || u.zone > 60 || u.easting < 100000 || u.easting > 900000) continue;
            const LatLon p = geo::fromUtm(u);
            add(static_cast<std::size_t>(it->position(1)), "UTM", p.lat, p.lon, it->str(0));
        }
        // Plus Codes (Open Location Code): 8FVC9G8F+6W
        if (line.find('+') != std::string::npos) {
            static const std::regex olc(R"((?:^|[^A-Z0-9+])([23456789C][23456789CFGHJMPQRV][23456789CFGHJMPQRVWX]{6}\+[23456789CFGHJMPQRVWX]{2,3})(?![A-Z0-9]))");
            for (auto it = std::sregex_iterator(line.begin(), line.end(), olc); it != std::sregex_iterator(); ++it)
                if (auto p = geo::fromPlusCode((*it)[1].str())) add(static_cast<std::size_t>(it->position(1)), "Plus Code", p->lat, p->lon, (*it)[1].str());
        }
        // Degrees, minutes, seconds: 48°07'02.3"N 11°31'00.1"E
        static const std::regex dmsRe(std::string(R"((\d{1,2})\s?)") + kDeg + R"(\s?(\d{1,2})\s?)" + kMin + R"(\s?(\d{1,2}(?:\.\d+)?)\s?)" + kSec +
                                      R"(\s?([NS])[,;\s]+(\d{1,3})\s?)" + kDeg + R"(\s?(\d{1,2})\s?)" + kMin + R"(\s?(\d{1,2}(?:\.\d+)?)\s?)" + kSec +
                                      R"(\s?([EW]))");
        bool found = false;
        for (auto it = std::sregex_iterator(line.begin(), line.end(), dmsRe); it != std::sregex_iterator(); ++it, found = true)
            add(static_cast<std::size_t>(it->position(0)), "degrees, minutes, seconds", dms((*it)[1], (*it)[2], (*it)[3], (*it)[4]),
                dms((*it)[5], (*it)[6], (*it)[7], (*it)[8]));
        // Hemisphere and degrees with decimal minutes: N48 07.038 E011 31.000 / N 48°07.038' E 11°31.000'
        static const std::regex dm(std::string(R"((?:^|[^A-Za-z])([NS])\s?(\d{1,2})(?:)") + kDeg + R"(|\s)\s?(\d{1,2}\.\d+))" + kMin +
                                   R"(?[,;\s]+([EW])\s?(\d{1,3})(?:)" + kDeg + R"(|\s)\s?(\d{1,2}\.\d+))" + kMin + "?");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), dm); !found && it != std::sregex_iterator(); ++it, found = true)
            add(static_cast<std::size_t>(it->position(1)), "degrees and decimal minutes", dms((*it)[2], (*it)[3], "", (*it)[1]),
                dms((*it)[5], (*it)[6], "", (*it)[4]));
        // Decimal degrees with hemispheres: 48.1173° N, 11.5167° E
        static const std::regex dd(std::string(R"((\d{1,2}\.\d{3,})\s?)") + kDeg + R"(?\s?([NS])[,;\s]+(\d{1,3}\.\d{3,})\s?)" + kDeg + R"(?\s?([EW]))");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), dd); !found && it != std::sregex_iterator(); ++it, found = true)
            add(static_cast<std::size_t>(it->position(0)), "decimal degrees", dms((*it)[1], "0", "", (*it)[2]), dms((*it)[3], "0", "", (*it)[4]));
        if (found) return;
    }
    // Signed decimal degrees "48.117300, 11.516700" (5+ decimals; not in XML, where KML writes lon,lat).
    if (line.find('<') == std::string::npos) {
        static const std::regex pair(R"((?:^|[^\d.\-])(-?\d{1,2}\.\d{5,})\s*,\s*(-?\d{1,3}\.\d{5,})(?![\d.]))");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), pair); it != std::sregex_iterator(); ++it)
            add(static_cast<std::size_t>(it->position(1)), "decimal degrees (lat, lon)", std::atof((*it)[1].str().c_str()),
                std::atof((*it)[2].str().c_str()));
    }
}

// ---- XML: GPX, KML, Cursor on Target ----------------------------------------------------------------------

std::optional<std::string> attribute(const std::string& tag, const char* name) {
    const std::regex re(std::string(R"((?:^|\s))") + name + R"(\s*=\s*["']([^"']*)["'])");
    std::smatch m;
    if (std::regex_search(tag, m, re)) return m[1].str();
    return std::nullopt;
}

void scanXml(const std::string& text, std::vector<PositionReport>& out, std::size_t max) {
    for (const char* name : {"<trkpt", "<wpt", "<rtept", "<point"}) {
        std::size_t at = 0;
        while (out.size() < max && (at = text.find(name, at)) != std::string::npos) {
            const std::size_t close = text.find('>', at);
            if (close == std::string::npos || close - at > 2000) break;
            const std::string tag = text.substr(at, close - at + 1);
            const auto lat = attribute(tag, "lat"), lon = attribute(tag, "lon");
            if (lat && lon) {
                PositionReport r;
                r.byteOffset = at;
                r.lat = std::atof(lat->c_str());
                r.lon = std::atof(lon->c_str());
                const bool cot = std::strcmp(name, "<point") == 0;
                r.protocol = cot ? "Cursor on Target" : std::string("GPX ") + (name + 1);
                if (cot) {
                    if (auto hae = attribute(tag, "hae"); hae && *hae != "9999999.0") {
                        r.altitude = std::atof(hae->c_str());
                        r.altitudeNote = "ellipsoid height";
                    }
                } else if (tag.back() != '/' && tag[tag.size() - 2] != '/') {
                    const std::size_t end = text.find("</" + std::string(name + 1), close);
                    const std::string body = text.substr(close, end == std::string::npos ? 400 : std::min<std::size_t>(end - close, 4000));
                    std::smatch m;
                    static const std::regex ele(R"(<ele>\s*([-\d.]+)\s*</ele>)"), time(R"(<time>\s*([^<]+?)\s*</time>)");
                    if (std::regex_search(body, m, ele)) {
                        r.altitude = std::atof(m[1].str().c_str());
                        r.altitudeNote = "elevation";
                    }
                    if (std::regex_search(body, m, time)) r.time = m[1].str();
                }
                if (plausible(r.lat, r.lon)) out.push_back(r);
            }
            at = close;
        }
    }
    // KML: <coordinates>lon,lat[,alt] lon,lat[,alt] ...</coordinates>
    std::size_t at = 0;
    while (out.size() < max && (at = text.find("<coordinates>", at)) != std::string::npos) {
        const std::size_t start = at + 13, end = text.find("</coordinates>", start);
        if (end == std::string::npos) break;
        std::size_t p = start;
        while (p < end && out.size() < max) {
            while (p < end && std::isspace(static_cast<unsigned char>(text[p]))) ++p;
            std::size_t q = p;
            while (q < end && !std::isspace(static_cast<unsigned char>(text[q]))) ++q;
            if (q > p) {
                const std::string tuple = text.substr(p, q - p);
                double lon = 0, lat = 0, alt = 0;
                const int n = std::sscanf(tuple.c_str(), "%lf,%lf,%lf", &lon, &lat, &alt);
                if (n >= 2 && plausible(lat, lon)) {
                    PositionReport r;
                    r.byteOffset = p;
                    r.protocol = "KML";
                    r.lat = lat;
                    r.lon = lon;
                    if (n == 3) {
                        r.altitude = alt;
                        r.altitudeNote = "altitude";
                    }
                    out.push_back(r);
                }
            }
            p = q;
        }
        at = end;
    }
}

// ---- binary: u-blox UBX, RTCM 3 ----------------------------------------------------------------------

std::int32_t le32s(const std::uint8_t* p) {
    return static_cast<std::int32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24));
}
std::uint16_t le16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

void scanUbx(const std::vector<std::uint8_t>& b, std::vector<PositionReport>& out, std::size_t max) {
    for (std::size_t i = 0; i + 8 <= b.size() && out.size() < max; ++i) {
        if (b[i] != 0xB5 || b[i + 1] != 0x62) continue;
        const std::size_t len = le16(&b[i + 4]);
        if (i + 8 + len > b.size()) continue;
        std::uint8_t ca = 0, cb = 0;
        for (std::size_t k = i + 2; k < i + 6 + len; ++k) {
            ca = static_cast<std::uint8_t>(ca + b[k]);
            cb = static_cast<std::uint8_t>(cb + ca);
        }
        if (ca != b[i + 6 + len] || cb != b[i + 7 + len]) continue;
        const std::uint8_t* p = &b[i + 6];
        PositionReport r;
        r.byteOffset = i;
        r.checked = true;
        if (b[i + 2] == 0x01 && b[i + 3] == 0x07 && len == 92) {
            const int fix = p[20];
            if (fix == 0) continue;
            r.protocol = "UBX NAV-PVT";
            r.lon = le32s(p + 24) * 1e-7;
            r.lat = le32s(p + 28) * 1e-7;
            r.altitude = le32s(p + 36) / 1000.0;
            r.altitudeNote = "above mean sea level (ellipsoid " + fmt(le32s(p + 32) / 1000.0, 3) + " m)";
            char t[48];
            std::snprintf(t, sizeof t, "%04u-%02u-%02u %02u:%02u:%02u UTC", le16(p + 4), p[6], p[7], p[8], p[9], p[10]);
            r.time = t;
            static const char* fixes[] = {"no fix", "dead reckoning", "2D fix", "3D fix", "GNSS + dead reckoning", "time only"};
            r.detail = std::string(fix <= 5 ? fixes[fix] : "fix") + ", " + std::to_string(p[23]) + " satellites, " +
                       fmt(le32s(p + 60) / 1000.0, 2) + " m/s, heading " + fmt(le32s(p + 64) * 1e-5, 1);
        } else if (b[i + 2] == 0x01 && b[i + 3] == 0x02 && len == 28) {
            r.protocol = "UBX NAV-POSLLH";
            r.lon = le32s(p + 4) * 1e-7;
            r.lat = le32s(p + 8) * 1e-7;
            r.altitude = le32s(p + 16) / 1000.0;
            r.altitudeNote = "above mean sea level (ellipsoid " + fmt(le32s(p + 12) / 1000.0, 3) + " m)";
            r.time = "GPS time of week " + fmt(static_cast<std::uint32_t>(le32s(p)) / 1000.0, 3) + " s";
        } else {
            continue;
        }
        if (plausible(r.lat, r.lon)) out.push_back(r);
        i += 7 + len;
    }
}

std::uint32_t crc24q(const std::uint8_t* data, std::size_t n) {
    std::uint32_t crc = 0;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= std::uint32_t(data[i]) << 16;
        for (int k = 0; k < 8; ++k) {
            crc <<= 1;
            if (crc & 0x1000000) crc ^= 0x1864CFB;
        }
    }
    return crc & 0xFFFFFF;
}

std::uint64_t bitsAt(const std::uint8_t* p, std::size_t pos, unsigned len) {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < len; ++i) v = (v << 1) | ((p[(pos + i) / 8] >> (7 - (pos + i) % 8)) & 1);
    return v;
}
std::int64_t signedBitsAt(const std::uint8_t* p, std::size_t pos, unsigned len) {
    const std::uint64_t v = bitsAt(p, pos, len);
    return (v >> (len - 1)) & 1 ? static_cast<std::int64_t>(v) - (std::int64_t{1} << len) : static_cast<std::int64_t>(v);
}

void scanRtcm(const std::vector<std::uint8_t>& b, std::vector<PositionReport>& out, std::size_t max) {
    for (std::size_t i = 0; i + 6 <= b.size() && out.size() < max; ++i) {
        if (b[i] != 0xD3 || (b[i + 1] & 0xFC)) continue;
        const std::size_t len = ((b[i + 1] & 3u) << 8) | b[i + 2];
        if (len < 2 || i + 6 + len > b.size()) continue;
        const std::uint32_t crc = (std::uint32_t(b[i + 3 + len]) << 16) | (b[i + 4 + len] << 8) | b[i + 5 + len];
        if (crc24q(&b[i], 3 + len) != crc) continue;
        const std::uint8_t* p = &b[i + 3];
        const unsigned type = static_cast<unsigned>(bitsAt(p, 0, 12));
        if ((type == 1005 && len >= 19) || (type == 1006 && len >= 21)) {
            const double x = signedBitsAt(p, 34, 38) * 1e-4, y = signedBitsAt(p, 74, 38) * 1e-4, z = signedBitsAt(p, 114, 38) * 1e-4;
            const geo::Geodetic g = geo::fromEcef(x, y, z);
            PositionReport r;
            r.byteOffset = i;
            r.checked = true;
            r.protocol = "RTCM 3 message " + std::to_string(type) + " (reference station)";
            r.lat = g.lat;
            r.lon = g.lon;
            r.altitude = g.height;
            r.altitudeNote = "ellipsoid height (ECEF " + fmt(x, 4) + ", " + fmt(y, 4) + ", " + fmt(z, 4) + " m)";
            r.detail = "station " + std::to_string(bitsAt(p, 12, 12));
            if (type == 1006) r.detail += ", antenna height " + fmt(bitsAt(p, 152, 16) * 1e-4, 4) + " m";
            if (plausible(r.lat, r.lon)) out.push_back(r);
        }
        i += 5 + len;
    }
}

} // namespace

std::vector<PositionReport> findPositionReports(const std::vector<std::uint8_t>& bytes, JobControl& control, std::size_t max) {
    std::vector<PositionReport> out;
    control.setTotal(5);
    const std::string text(bytes.begin(), bytes.end());
    scanNmea(text, out, max);
    control.advance(1);
    // Lines (long ones in pieces), skipping NMEA sentences already read.
    std::size_t start = 0;
    while (start < text.size() && out.size() < max && !control.cancelled()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        if (end - start > 4096) end = start + 4096;
        if (text[start] != '$' && text[start] != '!' && end > start) scanLine(text.substr(start, end - start), start, out);
        start = end + 1;
    }
    control.advance(1);
    scanXml(text, out, max);
    control.advance(1);
    scanUbx(bytes, out, max);
    control.advance(1);
    scanRtcm(bytes, out, max);
    control.advance(1);
    std::stable_sort(out.begin(), out.end(), [](const PositionReport& a, const PositionReport& b) { return a.byteOffset < b.byteOffset; });
    return out;
}

// ---- binary coordinate columns ------------------------------------------------------------------------

const char* coordFormatName(CoordFormat f) {
    switch (f) {
    case CoordFormat::Int32e7BE: return "32-bit integer, 1e-7 degree, big endian";
    case CoordFormat::Int32e7LE: return "32-bit integer, 1e-7 degree, little endian";
    case CoordFormat::Int32e6BE: return "32-bit integer, 1e-6 degree, big endian";
    case CoordFormat::Int32e6LE: return "32-bit integer, 1e-6 degree, little endian";
    case CoordFormat::SemicircleBE: return "32-bit semicircles (180 / 2^31 degree), big endian";
    case CoordFormat::SemicircleLE: return "32-bit semicircles (180 / 2^31 degree), little endian";
    case CoordFormat::FloatBE: return "32-bit float degrees, big endian";
    case CoordFormat::FloatLE: return "32-bit float degrees, little endian";
    case CoordFormat::DoubleBE: return "64-bit double degrees, big endian";
    case CoordFormat::DoubleLE: return "64-bit double degrees, little endian";
    }
    return "";
}

unsigned coordFormatBits(CoordFormat f) {
    return f == CoordFormat::DoubleBE || f == CoordFormat::DoubleLE ? 64 : 32;
}

double readCoordinate(const BitSource& src, BitPos pos, CoordFormat f) {
    const unsigned bits = coordFormatBits(f);
    std::uint64_t v = readBits(src, pos, bits);
    const bool le = f == CoordFormat::Int32e7LE || f == CoordFormat::Int32e6LE || f == CoordFormat::SemicircleLE || f == CoordFormat::FloatLE ||
                    f == CoordFormat::DoubleLE;
    if (le) {
        std::uint64_t s = 0;
        for (unsigned i = 0; i < bits / 8; ++i) s = (s << 8) | ((v >> (8 * i)) & 0xFF);
        v = s;
    }
    switch (f) {
    case CoordFormat::Int32e7BE: case CoordFormat::Int32e7LE: return static_cast<std::int32_t>(v) * 1e-7;
    case CoordFormat::Int32e6BE: case CoordFormat::Int32e6LE: return static_cast<std::int32_t>(v) * 1e-6;
    case CoordFormat::SemicircleBE: case CoordFormat::SemicircleLE: return static_cast<std::int32_t>(v) * (180.0 / 2147483648.0);
    case CoordFormat::FloatBE: case CoordFormat::FloatLE: {
        const std::uint32_t u = static_cast<std::uint32_t>(v);
        float x;
        std::memcpy(&x, &u, 4);
        return x;
    }
    case CoordFormat::DoubleBE: case CoordFormat::DoubleLE: {
        double x;
        std::memcpy(&x, &v, 8);
        return x;
    }
    }
    return 0;
}

std::vector<CoordinateColumns> findCoordinateColumns(const BitSource& src, const RowGeometry& g, std::uint64_t firstRow, std::uint64_t maxRows,
                                                     JobControl& control) {
    std::vector<CoordinateColumns> out;
    const std::uint64_t rows = g.rowCount() > firstRow ? std::min(maxRows, g.rowCount() - firstRow) : 0;
    if (rows < 4) return out;
    static const CoordFormat formats[] = {CoordFormat::Int32e7BE,    CoordFormat::Int32e7LE,    CoordFormat::Int32e6BE, CoordFormat::Int32e6LE,
                                          CoordFormat::SemicircleBE, CoordFormat::SemicircleLE, CoordFormat::FloatBE,   CoordFormat::FloatLE,
                                          CoordFormat::DoubleBE,     CoordFormat::DoubleLE};
    control.setTotal(g.rowBits / 8);
    for (std::uint64_t off = 0; off + 64 <= g.rowBits; off += 8) {
        control.advance(1);
        if (control.cancelled()) break;
        for (CoordFormat f : formats) {
            const unsigned w = coordFormatBits(f);
            for (int latFirst = 0; latFirst < 2; ++latFirst) {
                const std::uint64_t latOff = latFirst ? off : off + w, lonOff = latFirst ? off + w : off;
                if (std::max(latOff, lonOff) + w > g.rowBits) continue;
                std::uint64_t used = 0, valid = 0, smooth = 0, pairs = 0;
                double prevLat = 0, prevLon = 0, minLat = 1e9, maxLat = -1e9, minLon = 1e9, maxLon = -1e9, firstLat = 0, firstLon = 0;
                bool have = false;
                std::vector<double> steps;
                for (std::uint64_t r = firstRow; r < firstRow + rows && (used < 64 || valid * 10 >= used * 8); ++r) {
                    if (g.bitsInRow(r) < std::max(latOff, lonOff) + w) continue;
                    ++used;
                    const double lat = readCoordinate(src, g.rowStart(r) + latOff, f), lon = readCoordinate(src, g.rowStart(r) + lonOff, f);
                    if (!plausible(lat, lon) || (std::fabs(lat) < 1e-3 && std::fabs(lon) < 1e-3) || std::fabs(lat) < 1e-6 || std::fabs(lon) < 1e-6)
                        continue;
                    ++valid;
                    if (have) {
                        ++pairs;
                        if (std::fabs(lat - prevLat) < 0.5 && std::fabs(lon - prevLon) < 0.5) ++smooth;
                        if (steps.size() < 4096) steps.push_back(std::fabs(lat - prevLat) + std::fabs(lon - prevLon));
                    } else {
                        firstLat = lat;
                        firstLon = lon;
                    }
                    prevLat = lat;
                    prevLon = lon;
                    have = true;
                    minLat = std::min(minLat, lat);
                    maxLat = std::max(maxLat, lat);
                    minLon = std::min(minLon, lon);
                    maxLon = std::max(maxLon, lon);
                }
                if (used < 4 || valid * 10 < used * 9 || pairs == 0 || smooth * 10 < pairs * 9) continue;
                if (maxLat - minLat < 1e-7 && maxLon - minLon < 1e-7) continue; // never changes
                CoordinateColumns c;
                c.latOffset = latOff;
                c.lonOffset = lonOff;
                c.format = f;
                c.rows = used;
                c.valid = double(valid) / double(used);
                c.firstLat = firstLat;
                c.firstLon = firstLon;
                c.minLat = minLat;
                c.maxLat = maxLat;
                c.minLon = minLon;
                c.maxLon = maxLon;
                std::nth_element(steps.begin(), steps.begin() + static_cast<std::ptrdiff_t>(steps.size() / 2), steps.end());
                c.typicalStep = steps[steps.size() / 2];
                out.push_back(c);
            }
        }
    }
    // Overlapping readings of the same bytes: a pair read a byte off still changes smoothly, but in steps 256 times
    // larger. Keep the most valid, then the smallest step (a step of 0 last).
    auto stepKey = [](const CoordinateColumns& c) { return c.typicalStep > 0 ? c.typicalStep : 1e300; };
    // The same bits in another scale (1e-7 degree vs semicircles) cannot be told apart: the more common format
    // (earlier in CoordFormat) wins and the others are noted.
    std::stable_sort(out.begin(), out.end(), [&](const CoordinateColumns& a, const CoordinateColumns& b) {
        if (std::fabs(a.valid - b.valid) > 0.02) return a.valid > b.valid;
        if (a.latOffset == b.latOffset && a.lonOffset == b.lonOffset && coordFormatBits(a.format) == coordFormatBits(b.format))
            return static_cast<int>(a.format) < static_cast<int>(b.format);
        return stepKey(a) < stepKey(b);
    });
    std::vector<CoordinateColumns> kept;
    for (const auto& c : out) {
        const std::uint64_t a0 = std::min(c.latOffset, c.lonOffset), a1 = std::max(c.latOffset, c.lonOffset) + coordFormatBits(c.format);
        bool overlaps = false;
        for (CoordinateColumns& k : kept) {
            const std::uint64_t b0 = std::min(k.latOffset, k.lonOffset), b1 = std::max(k.latOffset, k.lonOffset) + coordFormatBits(k.format);
            if (a0 < b1 && b0 < a1) {
                overlaps = true;
                if (k.latOffset == c.latOffset && k.lonOffset == c.lonOffset && coordFormatBits(k.format) == coordFormatBits(c.format))
                    k.alsoAs.push_back(c.format);
                break;
            }
        }
        if (!overlaps) kept.push_back(c);
        if (kept.size() >= 10) break;
    }
    return kept;
}

} // namespace bd
