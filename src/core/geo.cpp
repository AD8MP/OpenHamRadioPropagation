#include "core/geo.h"
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <regex>

namespace ohrp {

std::optional<LatLon> parseLatLon(const std::string& text) {
    static const std::regex re(R"(^\s*(-?\d+(?:\.\d+)?)\s*[,; ]\s*(-?\d+(?:\.\d+)?)\s*$)");
    std::smatch m;
    if (!std::regex_match(text, m, re)) return std::nullopt;
    double lat = std::stod(m[1].str()), lon = std::stod(m[2].str());
    if (std::fabs(lat) > 90 || std::fabs(lon) > 180) return std::nullopt;
    return LatLon{lat, lon};
}

std::optional<LatLon> gridToLL(const std::string& in) {
    std::string g;
    for (char c : in) if (!std::isspace((unsigned char)c)) g += (char)std::toupper((unsigned char)c);
    static const std::regex re("^[A-R]{2}[0-9]{2}([A-X]{2}([0-9]{2})?)?$");
    if (!std::regex_match(g, re)) return std::nullopt;
    double lon = (g[0] - 'A') * 20 - 180, lat = (g[1] - 'A') * 10 - 90, dlon = 2, dlat = 1;
    lon += (g[2] - '0') * 2; lat += (g[3] - '0');
    if (g.size() >= 6) { lon += (g[4] - 'A') * 5.0 / 60; lat += (g[5] - 'A') * 2.5 / 60; dlon = 5.0 / 60; dlat = 2.5 / 60; }
    if (g.size() >= 8) { lon += (g[6] - '0') * 0.5 / 60; lat += (g[7] - '0') * 0.25 / 60; dlon = 0.5 / 60; dlat = 0.25 / 60; }
    return LatLon{lat + dlat / 2, lon + dlon / 2};
}

std::optional<LatLon> parseLocation(const std::string& text) {
    if (auto ll = parseLatLon(text)) return ll;
    return gridToLL(text);
}

std::string llToGrid(double lat, double lon) {
    double x = clampd(lon, -180, 179.9999) + 180, y = clampd(lat, -90, 89.9999) + 90;
    std::string s;
    s += char('A' + (int)std::floor(x / 20));
    s += char('A' + (int)std::floor(y / 10));
    x = std::fmod(x, 20); y = std::fmod(y, 10);
    s += char('0' + (int)std::floor(x / 2));
    s += char('0' + (int)std::floor(y));
    x = std::fmod(x, 2); y = std::fmod(y, 1);
    s += char('a' + (int)std::floor(x * 12));
    s += char('a' + (int)std::floor(y * 24));
    return s;
}

LatLon destPoint(double lat, double lon, double az, double d) {
    double dl = d / RE_KM, p1 = lat * D2R, l1 = lon * D2R, t = az * D2R;
    double sp2 = std::sin(p1) * std::cos(dl) + std::cos(p1) * std::sin(dl) * std::cos(t);
    double p2 = std::asin(clampd(sp2, -1, 1));
    double l2 = l1 + std::atan2(std::sin(t) * std::sin(dl) * std::cos(p1), std::cos(dl) - std::sin(p1) * sp2);
    double lo = std::fmod(std::fmod(l2 * R2D + 540, 360) + 360, 360) - 180;
    return {p2 * R2D, lo};
}

BearingDist bearingDist(const LatLon& a, const LatLon& b) {
    double p1 = a.lat * D2R, p2 = b.lat * D2R, dl = (b.lon - a.lon) * D2R;
    double y = std::sin(dl) * std::cos(p2), x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double az = wrap360(std::atan2(y, x) * R2D);
    double h = std::pow(std::sin((p2 - p1) / 2), 2) + std::cos(p1) * std::cos(p2) * std::pow(std::sin(dl / 2), 2);
    return {az, 2 * RE_KM * std::asin(std::min(1.0, std::sqrt(h)))};
}

TimeMs nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// Howard Hinnant's civil-from-days / days-from-civil
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

CivilTime toCivil(TimeMs t) {
    int64_t secs = (t >= 0 ? t / 1000 : (t - 999) / 1000);
    int64_t z = (secs >= 0 ? secs / 86400 : (secs - 86399) / 86400);
    int64_t rem = secs - z * 86400;
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    return {(int)(y + (m <= 2)), (int)m, (int)d, (int)(rem / 3600), (int)(rem % 3600 / 60), (int)(rem % 60)};
}

TimeMs fromCivil(int y, int mo, int d, int h, int mi, int s) {
    return (daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s) * 1000LL;
}

std::string isoUtc(TimeMs t, bool sec) {
    CivilTime c = toCivil(t);
    char b[40];
    if (sec) std::snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", c.year, c.month, c.day, c.hour, c.minute, c.second);
    else std::snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d", c.year, c.month, c.day, c.hour, c.minute);
    return b;
}

std::optional<TimeMs> parseIsoUtc(const std::string& s) {
    static const std::regex re(R"(^\s*(\d{4})-(\d{1,2})-(\d{1,2})(?:[T ](\d{1,2}):(\d{2})(?::(\d{2})(?:\.\d+)?)?)?\s*(Z|z|[+-]00:?00)?\s*$)");
    std::smatch m;
    if (!std::regex_match(s, m, re)) return std::nullopt;
    auto n = [&](int i) { return m[i].matched ? std::stoi(m[i].str()) : 0; };
    int mo = n(2), d = n(3), h = n(4), mi = n(5), se = n(6);
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return std::nullopt;
    return fromCivil(n(1), mo, d, h, mi, se);
}

int dayOfYear(TimeMs t) {
    CivilTime c = toCivil(t);
    return (int)std::floor((double)(t - fromCivil(c.year, 1, 1)) / 86400000.0) + 1;
}

SunPos sunPos(TimeMs ms) {
    double n = (double)ms / 86400000.0 + 2440587.5 - 2451545.0;
    double L = wrap360(280.460 + 0.9856474 * n);
    double g = wrap360(357.528 + 0.9856003 * n) * D2R;
    double lam = (L + 1.915 * std::sin(g) + 0.020 * std::sin(2 * g)) * D2R;
    double eps = (23.439 - 0.0000004 * n) * D2R;
    double dec = std::asin(std::sin(eps) * std::sin(lam));
    double ra = std::atan2(std::cos(eps) * std::sin(lam), std::cos(lam)) * R2D;
    double gmst = wrap360(280.46061837 + 360.98564736629 * n);
    // JS: (((ra-gmst)%360)+540)%360-180 with truncated %, ra-gmst in (-540,180)
    double lon = std::fmod(std::fmod(ra - gmst, 360.0) + 540.0, 360.0) - 180.0;
    return {dec * R2D, lon, std::sin(dec), std::cos(dec)};
}

double cosZenith(double lat, double lon, const SunPos& s) {
    double p = lat * D2R;
    return std::sin(p) * s.sd + std::cos(p) * s.cd * std::cos((lon - s.lon) * D2R);
}
double zenith(double lat, double lon, const SunPos& s) {
    return std::acos(clampd(cosZenith(lat, lon, s), -1, 1)) * R2D;
}

} // namespace ohrp
