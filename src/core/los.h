// Line of sight: terrain path check, Fresnel clearance and viewshed
// (ported from the LineofSight planner by AD8MP). Distances in metres.
#pragma once
#include "core/geo.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace ohrp::los {

constexpr double R_M = 6371000.0;
constexpr int N_PROFILE = 200;

double distM(const LatLon& a, const LatLon& b);
double bearingDeg(const LatLon& a, const LatLon& b);
LatLon interp(const LatLon& a, const LatLon& b, double f);  // along the great circle
LatLon dest(const LatLon& p, double brgDeg, double dM);
// Largest zoom where a span needs at most maxTiles terrain tiles across.
int zoomFor(double lat, double spanM, int maxTiles);

struct Row { LatLon p; double d1, el, g, los, fr, clr, cover = 0; };   // g = terrain + cover + earth bulge
enum class Verdict { Clear, Fresnel, Blocked };

struct PathResult {
    std::vector<Row> rows;
    double D = 0, hA = 0, hB = 0, k = 4.0 / 3, fHz = 146.52e6;
    LatLon a, b;
    double minClr = 0, minRatio = 0, Jv = 0, fspl = 0;
    int worst = 0;
    std::vector<int> blocked;
    Verdict verdict() const;
    double horizon(double h) const { return std::sqrt(2 * k * R_M * h); }
};

// pts: N points from A to B; el: ground elevation at each (m).
PathResult analyse(const LatLon& a, const LatLon& b, const std::vector<LatLon>& pts, const std::vector<double>& el,
                   double hA, double hB, double fHz, double k, double cover = 0);
// Profile samples for a path: at least n, more on long paths so no terrain pixel is skipped (pxM = terrain pixel size).
int profileCount(double D, double pxM);
std::vector<LatLon> profilePoints(const LatLon& a, const LatLon& b, int n = N_PROFILE);

// ---- viewshed ----
struct ViewshedGrid { int nr = 0, ns = 0, z = 0; double range = 0; };
ViewshedGrid viewshedGrid(const LatLon& p, double range, bool hi);
std::vector<LatLon> viewshedPoints(const LatLon& p, const ViewshedGrid& g);
struct Viewshed { LatLon p; double range = 0; int nr = 0, ns = 0; std::vector<uint8_t> vis; bool seen(const LatLon& q) const; };
// el: ground at each point (bilinear); elMax: highest nearby sample, used where the ground is an obstacle.
// fresnel > 0 also requires that fraction of the first Fresnel zone (at fHz) to be clear; cover = trees/buildings (m) on obstacles.
Viewshed viewshed(const LatLon& p, const ViewshedGrid& g, const std::vector<double>& el, const std::vector<double>& elMax, double ground,
                  double hAnt, double hRx, double Re, double fHz, double fresnel, double cover);
// Automatic coverage radius as in the original program.
double autoRange(double ground, double hAnt, double hRx, double lowest, double Re);

} // namespace ohrp::los
