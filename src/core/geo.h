// Geography, time and sun-position helpers shared by all three calculators.
#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace ohrp {

constexpr double PI = 3.14159265358979323846;
constexpr double RE_KM = 6371.0;                 // mean Earth radius, km
constexpr double D2R = PI / 180.0, R2D = 180.0 / PI;
constexpr double CIRC_KM = 2 * PI * RE_KM;
constexpr double KM_TO_MI = 0.621371;

inline double clampd(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
inline double smoothstep(double a, double b, double x) {
    double t = clampd((x - a) / (b - a), 0, 1);
    return t * t * (3 - 2 * t);
}
// JavaScript-style floored modulo for angles
inline double wrap360(double a) { a = std::fmod(a, 360.0); return a < 0 ? a + 360 : a; }

struct LatLon { double lat = 0, lon = 0; };

// Maidenhead locator (2, 4, 6 or 8 characters) -> centre of the square.
std::optional<LatLon> gridToLL(const std::string& grid);
// Accepts "lat, lon" / "lat lon" / "lat;lon" as well as a locator.
std::optional<LatLon> parseLocation(const std::string& text);
std::optional<LatLon> parseLatLon(const std::string& text);
// 6-character locator, e.g. "EN82nm".
std::string llToGrid(double lat, double lon);

// Great-circle destination (distance in km).
LatLon destPoint(double lat, double lon, double azDeg, double distKm);
struct BearingDist { double az = 0, dist = 0; }; // degrees, km
BearingDist bearingDist(const LatLon& a, const LatLon& b);

// ---- time ----
using TimeMs = int64_t;                  // milliseconds since 1970-01-01 UTC
TimeMs nowMs();
struct CivilTime { int year, month, day, hour, minute, second; };
CivilTime toCivil(TimeMs t);
TimeMs fromCivil(int y, int mo, int d, int h = 0, int mi = 0, int s = 0);
std::string isoUtc(TimeMs t, bool withSeconds = false);   // "2026-12-19 18:25"
std::optional<TimeMs> parseIsoUtc(const std::string& s);   // "2026-12-19T18:25[:00][Z]"
int dayOfYear(TimeMs t);

// ---- sun ----
struct SunPos { double dec = 0, lon = 0, sd = 0, cd = 1; };  // subsolar point (deg)
SunPos sunPos(TimeMs t);
double cosZenith(double lat, double lon, const SunPos& s);
double zenith(double lat, double lon, const SunPos& s);    // degrees

} // namespace ohrp
