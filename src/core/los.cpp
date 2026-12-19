#include "core/los.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ohrp::los {

static double rad(double d) { return d * PI / 180; }
static double deg(double r) { return r * 180 / PI; }

double distM(const LatLon& a, const LatLon& b) {
    double dl = rad(b.lat - a.lat), dn = rad(b.lon - a.lon);
    double h = std::pow(std::sin(dl / 2), 2) + std::cos(rad(a.lat)) * std::cos(rad(b.lat)) * std::pow(std::sin(dn / 2), 2);
    return 2 * R_M * std::asin(std::sqrt(std::min(1.0, h)));
}
double bearingDeg(const LatLon& a, const LatLon& b) {
    double y = std::sin(rad(b.lon - a.lon)) * std::cos(rad(b.lat));
    double x = std::cos(rad(a.lat)) * std::sin(rad(b.lat)) - std::sin(rad(a.lat)) * std::cos(rad(b.lat)) * std::cos(rad(b.lon - a.lon));
    return std::fmod(deg(std::atan2(y, x)) + 360, 360);
}
LatLon interp(const LatLon& a, const LatLon& b, double f) {
    double p1 = rad(a.lat), l1 = rad(a.lon), p2 = rad(b.lat), l2 = rad(b.lon), d = distM(a, b) / R_M;
    if (d < 1e-9) return a;
    double A = std::sin((1 - f) * d) / std::sin(d), B = std::sin(f * d) / std::sin(d);
    double x = A * std::cos(p1) * std::cos(l1) + B * std::cos(p2) * std::cos(l2);
    double y = A * std::cos(p1) * std::sin(l1) + B * std::cos(p2) * std::sin(l2);
    double z = A * std::sin(p1) + B * std::sin(p2);
    return {deg(std::atan2(z, std::hypot(x, y))), deg(std::atan2(y, x))};
}
LatLon dest(const LatLon& p, double brg, double d) {
    double p1 = rad(p.lat), l1 = rad(p.lon), t = rad(brg), a = d / R_M;
    double p2 = std::asin(std::sin(p1) * std::cos(a) + std::cos(p1) * std::sin(a) * std::cos(t));
    return {deg(p2), deg(l1 + std::atan2(std::sin(t) * std::sin(a) * std::cos(p1), std::cos(a) - std::sin(p1) * std::sin(p2)))};
}
int zoomFor(double lat, double spanM, int maxTiles) {
    for (int z = 13; z > 6; z--)
        if (spanM / (40075016 * std::cos(rad(lat)) / std::pow(2, z)) + 1 <= maxTiles) return z;
    return 6;
}

Verdict PathResult::verdict() const {
    if (!blocked.empty()) return Verdict::Blocked;
    return minRatio >= 0.6 ? Verdict::Clear : Verdict::Fresnel;
}

std::vector<LatLon> profilePoints(const LatLon& a, const LatLon& b, int n) {
    std::vector<LatLon> pts(n);
    for (int i = 0; i < n; i++) pts[i] = interp(a, b, (double)i / (n - 1));
    return pts;
}

PathResult analyse(const LatLon& a, const LatLon& b, const std::vector<LatLon>& pts, const std::vector<double>& el,
                   double hA, double hB, double f, double k, double cover) {
    PathResult r;
    const int N = (int)pts.size();
    r.a = a; r.b = b; r.hA = hA; r.hB = hB; r.fHz = f; r.k = k;
    double D = r.D = distM(a, b);
    double lam = 3e8 / f, Re = k * R_M, top0 = el[0] + hA, top1 = el[N - 1] + hB;
    double minClr = std::numeric_limits<double>::infinity(), minRatio = minClr;
    int worst = 0;
    r.rows.resize(N);
    for (int i = 0; i < N; i++) {
        double cv = (i > 0 && i < N - 1) ? cover : 0;
        double d1 = D * i / (N - 1), d2 = D - d1, bulge = d1 * d2 / (2 * Re), g = el[i] + cv + bulge, los = top0 + (top1 - top0) * d1 / D;
        double fr = std::sqrt(lam * d1 * d2 / D), clr = los - g;
        if (i > 0 && i < N - 1) {
            if (clr < minClr) { minClr = clr; worst = i; }
            double q = clr / fr; if (q < minRatio) minRatio = q;
            if (clr < 0) r.blocked.push_back(i);
        }
        r.rows[i] = {pts[i], d1, el[i], g, los, fr, clr, cv};
    }
    // single knife-edge diffraction (ITU-R P.526) at the worst point
    const Row& w = r.rows[worst];
    double hObs = -w.clr, v = hObs * std::sqrt(2 / lam * D / (w.d1 * (D - w.d1)));
    r.Jv = v > -0.78 ? 6.9 + 20 * std::log10(std::sqrt(std::pow(v - 0.1, 2) + 1) + v - 0.1) : 0;
    r.fspl = 20 * std::log10(D / 1000) + 20 * std::log10(f / 1e6) + 32.44;
    r.minClr = minClr; r.minRatio = minRatio; r.worst = worst;
    return r;
}

int profileCount(double D, double pxM) {
    return std::max(N_PROFILE, std::min(3000, (int)std::ceil(D / std::max(1.0, pxM)) + 1));
}

ViewshedGrid viewshedGrid(const LatLon& p, double range, bool hi) {
    ViewshedGrid g;
    g.z = zoomFor(p.lat, 2 * range, hi ? 12 : 7);
    double pxm = 40075016 * std::cos(rad(p.lat)) / std::pow(2, g.z) / 256;
    g.nr = hi ? 720 : 360;
    g.ns = std::min(hi ? 1500 : 600, (int)std::ceil(range / pxm));
    g.range = range;
    return g;
}
std::vector<LatLon> viewshedPoints(const LatLon& p, const ViewshedGrid& g) {
    std::vector<LatLon> pts; pts.reserve((size_t)g.nr * g.ns);
    for (int i = 0; i < g.nr; i++)
        for (int j = 1; j <= g.ns; j++) pts.push_back(dest(p, i * 360.0 / g.nr, g.range * j / g.ns));
    return pts;
}
// Radial terrain scan: which points around p can see (or be seen by) an antenna hRx above the ground there.
// Conservative: obstacles use the highest nearby terrain sample plus any tree/building cover, and with
// fresnel > 0 the beam must also clear that fraction of the first Fresnel zone over every obstacle.
Viewshed viewshed(const LatLon& p, const ViewshedGrid& g, const std::vector<double>& el, const std::vector<double>& elMax, double ground,
                  double hAnt, double hRx, double Re, double fHz, double fresnel, double cover) {
    Viewshed v; v.p = p; v.range = g.range; v.nr = g.nr; v.ns = g.ns;
    v.vis.assign((size_t)g.nr * g.ns, 0);
    const double h0 = ground + hAnt, lam = 3e8 / fHz, step = g.range / g.ns;
    std::vector<double> O(g.ns), dd(g.ns);
    for (int i = 0; i < g.nr; i++) {
        double smax = -std::numeric_limits<double>::infinity();
        for (int j = 0; j < g.ns; j++) {
            size_t k = (size_t)i * g.ns + j;
            double d = step * (j + 1), drop = d * d / (2 * Re);
            dd[j] = d;
            double T = el[k] + hRx - drop;                       // receiving antenna top, curved-earth frame
            bool vis = (T - h0) / d >= smax;                     // bare line of sight over everything nearer
            if (vis && fresnel > 0) {
                double slope = (T - h0) / d;
                for (int q = 0; q < j; q++) {
                    double dq = dd[q], fr = fresnel * std::sqrt(lam * dq * (d - dq) / d);
                    if (h0 + slope * dq - O[q] < fr) { vis = false; break; }
                }
            }
            if (vis) v.vis[k] = 1;
            O[j] = elMax[k] + cover - drop;                      // this point as an obstacle for farther ones
            double s = (O[j] - h0) / d; if (s > smax) smax = s;
        }
    }
    return v;
}
bool Viewshed::seen(const LatLon& q) const {
    double d = distM(p, q); if (d > range * 1.000001) return false;
    int j = (int)std::lround(d / (range / ns)) - 1;
    if (j < 0) return true;
    if (j >= ns) j = ns - 1;
    int i = (int)std::lround(bearingDeg(p, q) / (360.0 / nr)) % nr;
    return vis[(size_t)i * ns + j] != 0;
}
double autoRange(double g, double h, double hrx, double low, double Re) {
    return std::min(150e3, std::max(15e3, 1.2 * (std::sqrt(2 * Re * (h + std::max(0.0, g - low))) + std::sqrt(2 * Re * std::max(hrx, 2.0)))));
}

} // namespace ohrp::los
