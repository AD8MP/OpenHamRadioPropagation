#include "core/ionomap.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace ohrp::iono {

// ---------------------------------------------------------------------
// CCIR / URSI coefficient data
// ---------------------------------------------------------------------
namespace {
constexpr int NF = 1976, NM = 882, PER_MONTH = NF + NM + NF;   // CCIR foF2, CCIR M3000, URSI foF2
std::vector<float> g_ccir;                                    // 12 * PER_MONTH

// Highest powers of sin(modip) per longitude harmonic (IRI QF / QM + 1).
const int QF[9] = {12, 12, 9, 5, 2, 1, 1, 1, 1};
const int QM[7] = {7, 8, 6, 3, 2, 1, 1};

struct Igrf {
    std::vector<double> epochs;            // 1900, 1905, ... 2025
    std::vector<std::vector<double>> g, h; // [epoch][index n*(n+1)/2+m]
    std::vector<double> sg, sh;            // secular variation (nT/yr) after the last epoch
    int nmax = 0;
};
Igrf g_igrf;
inline int idx(int n, int m) { return n * (n + 1) / 2 + m; }
} // namespace

bool loadCcir(const void* data, size_t bytes) {
    if (!data || bytes < (size_t)12 * PER_MONTH * 4) return false;
    g_ccir.resize((size_t)12 * PER_MONTH);
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < g_ccir.size(); i++) {   // little-endian float32
        uint32_t u = (uint32_t)p[4 * i] | ((uint32_t)p[4 * i + 1] << 8) | ((uint32_t)p[4 * i + 2] << 16) | ((uint32_t)p[4 * i + 3] << 24);
        float f; std::memcpy(&f, &u, 4); g_ccir[i] = f;
    }
    return true;
}
bool ccirReady() { return !g_ccir.empty(); }

bool loadIgrf(const char* text, size_t bytes) {
    Igrf I;
    std::string s(text, bytes);
    size_t pos = 0;
    int nEp = 0;
    struct Row { char gh; int n, m; std::vector<double> v; };
    std::vector<Row> rows;
    while (pos < s.size()) {
        size_t e = s.find('\n', pos); if (e == std::string::npos) e = s.size();
        std::string line = s.substr(pos, e - pos); pos = e + 1;
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("g/h", 0) == 0) {          // header with the epochs
            const char* c = line.c_str() + 3; char* end;
            for (;;) {
                while (*c == ' ' || *c == '\t' || *c == 'n' || *c == 'm') c++;
                double y = std::strtod(c, &end);
                if (end == c) break;
                if (*end == '-') break;              // "2025-30" = secular variation column
                I.epochs.push_back(y); c = end;
            }
            nEp = (int)I.epochs.size();
            continue;
        }
        if (line[0] != 'g' && line[0] != 'h') continue;
        Row r; r.gh = line[0];
        const char* c = line.c_str() + 1; char* end;
        r.n = (int)std::strtol(c, &end, 10); c = end;
        r.m = (int)std::strtol(c, &end, 10); c = end;
        for (;;) { double v = std::strtod(c, &end); if (end == c) break; r.v.push_back(v); c = end; }
        rows.push_back(r);
        if (r.n > I.nmax) I.nmax = r.n;
    }
    if (nEp < 2 || I.nmax < 1) return false;
    int nc = idx(I.nmax, I.nmax) + 1;
    I.g.assign(nEp, std::vector<double>(nc, 0)); I.h = I.g;
    I.sg.assign(nc, 0); I.sh.assign(nc, 0);
    for (auto& r : rows) {
        if ((int)r.v.size() < nEp || r.n < 1 || r.m > r.n) continue;
        int k = idx(r.n, r.m);
        for (int e = 0; e < nEp; e++) (r.gh == 'g' ? I.g : I.h)[e][k] = r.v[e];
        double sv = (int)r.v.size() > nEp ? r.v[nEp] : 0;
        (r.gh == 'g' ? I.sg : I.sh)[k] = sv;
    }
    g_igrf = std::move(I);
    return true;
}
bool igrfReady() { return g_igrf.nmax > 0; }

double decimalYear(TimeMs t) {
    CivilTime c = toCivil(t);
    TimeMs a = fromCivil(c.year, 1, 1), b = fromCivil(c.year + 1, 1, 1);
    return c.year + (double)(t - a) / (double)(b - a);
}

// ---------------------------------------------------------------------
// IGRF synthesis (Schmidt semi-normalised spherical harmonics)
// ---------------------------------------------------------------------
Mag field(double lat, double lon, double hKm, double year) {
    Mag out;
    const Igrf& I = g_igrf;
    if (I.nmax < 1) return out;
    const int N = I.nmax, nc = idx(N, N) + 1;
    // coefficients at this date
    std::vector<double> g(nc), h(nc);
    int nE = (int)I.epochs.size();
    if (year >= I.epochs[nE - 1]) {
        double dt = std::min(year, I.epochs[nE - 1] + 5) - I.epochs[nE - 1];
        for (int k = 0; k < nc; k++) { g[k] = I.g[nE - 1][k] + I.sg[k] * dt; h[k] = I.h[nE - 1][k] + I.sh[k] * dt; }
    } else {
        double y = std::max(year, I.epochs[0]);
        int e = 0; while (e < nE - 2 && y >= I.epochs[e + 1]) e++;
        double w = (y - I.epochs[e]) / (I.epochs[e + 1] - I.epochs[e]);
        for (int k = 0; k < nc; k++) { g[k] = I.g[e][k] * (1 - w) + I.g[e + 1][k] * w; h[k] = I.h[e][k] * (1 - w) + I.h[e + 1][k] * w; }
    }
    // geodetic (WGS-84) -> geocentric
    const double A = 6378.137, Fl = 1 / 298.257223563, B = A * (1 - Fl);
    double gdcol = (90 - lat) * D2R;
    double ct = std::cos(gdcol), st = std::sin(gdcol);
    double a2 = A * A, b2 = B * B, c2 = ct * ct, s2 = 1 - c2;
    double rho = std::sqrt(a2 * s2 + b2 * c2);
    double rad = std::sqrt(hKm * (hKm + 2 * rho) + (a2 * a2 * s2 + b2 * b2 * c2) / (rho * rho));
    double cd = (hKm + rho) / rad, sd = (a2 - b2) * ct * st / (rho * rad);
    double cth = clampd(ct * cd - st * sd, -1, 1), sth = std::sqrt(1 - cth * cth);
    if (sth < 1e-9) sth = 1e-9;
    // Gauss-normalised Legendre functions and derivatives, then Schmidt factors
    std::vector<double> P(nc, 0), dP(nc, 0), S(nc, 0);
    P[0] = 1; dP[0] = 0; S[0] = 1;
    for (int n = 1; n <= N; n++) {
        for (int m = 0; m <= n; m++) {
            int k = idx(n, m);
            if (m == n) {
                P[k] = sth * P[idx(n - 1, n - 1)];
                dP[k] = sth * dP[idx(n - 1, n - 1)] + cth * P[idx(n - 1, n - 1)];
            } else {
                double K = n > 1 ? (double)((n - 1) * (n - 1) - m * m) / ((2 * n - 1) * (2 * n - 3)) : 0;
                double p2 = (n > 1 && m <= n - 2) ? P[idx(n - 2, m)] : 0, d2 = (n > 1 && m <= n - 2) ? dP[idx(n - 2, m)] : 0;
                P[k] = cth * P[idx(n - 1, m)] - K * p2;
                dP[k] = cth * dP[idx(n - 1, m)] - sth * P[idx(n - 1, m)] - K * d2;
            }
            if (m == 0) S[k] = S[idx(n - 1, 0)] * (2.0 * n - 1) / n;
            else S[k] = S[idx(n, m - 1)] * std::sqrt((double)(n - m + 1) * (m == 1 ? 2 : 1) / (n + m));
        }
    }
    const double RA = 6371.2;
    double ar = RA / rad, arn = ar * ar;   // (a/r)^(n+2) starts at n=1: ar^3
    double phi = lon * D2R;
    double Br = 0, Bt = 0, Bp = 0;
    for (int n = 1; n <= N; n++) {
        arn *= ar;
        for (int m = 0; m <= n; m++) {
            int k = idx(n, m);
            double cm = std::cos(m * phi), sm = std::sin(m * phi);
            double gg = g[k] * S[k], hh = h[k] * S[k];
            double t1 = gg * cm + hh * sm;
            Br += (n + 1) * arn * t1 * P[k];
            Bt -= arn * t1 * dP[k];
            Bp -= arn * m * (-gg * sm + hh * cm) * P[k] / sth;
        }
    }
    double X = -Bt, Y = Bp, Z = -Br;
    double t = X;                       // rotate back to geodetic
    X = X * cd + Z * sd;
    Z = Z * cd - t * sd;
    out.X = X; out.Y = Y; out.Z = Z;
    double H = std::hypot(X, Y);
    out.F = std::hypot(H, Z);
    out.dip = std::atan2(Z, H) * R2D;
    out.dec = std::atan2(Y, X) * R2D;
    double cl = std::max(std::cos(lat * D2R), 1e-6);
    out.modip = std::atan(out.dip * D2R / std::sqrt(cl)) * R2D;
    out.fH = 2.799249e-5 * out.F;       // e B / (2 pi m_e), MHz per nT
    return out;
}

// ---------------------------------------------------------------------
// Solar indices
// ---------------------------------------------------------------------
double r12FromF107(double F) {
    double a = 8.9e-4, b = 0.728, c = 63.75 - F, d = b * b - 4 * a * c;
    return std::max(0.0, (-b + std::sqrt(std::max(0.0, d))) / (2 * a));
}
double ig12FromR12(double R) { return -11.5634 + 1.5332 * R - 0.0031 * R * R; }

// ---------------------------------------------------------------------
// CCIR / URSI maps
// ---------------------------------------------------------------------
void F2Maps::setTime(TimeMs t, double r12, double ig12, MapSet set) {
    ok = ccirReady();
    if (!ok) return;
    CivilTime c = toCivil(t);
    // linear between the maps of neighbouring months, centred on the 15th
    int m0, m1; TimeMs t0, t1;
    if (c.day >= 15) { m0 = c.month; m1 = c.month % 12 + 1; t0 = fromCivil(c.year, c.month, 15); t1 = fromCivil(c.month == 12 ? c.year + 1 : c.year, m1, 15); }
    else { m1 = c.month; m0 = (c.month + 10) % 12 + 1; t1 = fromCivil(c.year, c.month, 15); t0 = fromCivil(c.month == 1 ? c.year - 1 : c.year, m0, 15); }
    double fr = clampd((double)(t - t0) / (double)(t1 - t0), 0, 1);
    w_[0] = 1 - fr; w_[1] = fr;
    double ut = c.hour + c.minute / 60.0 + c.second / 3600.0;
    double hou = (15 * ut - 180) * D2R;
    double S[7], C[7];
    for (int j = 1; j <= 6; j++) { S[j] = std::sin(j * hou); C[j] = std::cos(j * hou); }
    double rf = ig12 / 100, rm = r12 / 100;
    for (int k = 0; k < 2; k++) {
        const float* base = &g_ccir[(size_t)((k == 0 ? m0 : m1) - 1) * PER_MONTH];
        const float* ff = set == MapSet::URSI ? base + NF + NM : base;
        const float* fm = base + NF;
        for (int i = 0; i < 76; i++) {
            double v[2];
            for (int s = 0; s < 2; s++) {
                const float* a = ff + s * 988 + i * 13;
                double sum = a[0];
                for (int j = 1; j <= 6; j++) sum += a[2 * j - 1] * S[j] + a[2 * j] * C[j];
                v[s] = sum;
            }
            cf_[k][i] = v[0] * (1 - rf) + v[1] * rf;
        }
        for (int i = 0; i < 49; i++) {
            double v[2];
            for (int s = 0; s < 2; s++) {
                const float* a = fm + s * 441 + i * 9;
                double sum = a[0];
                for (int j = 1; j <= 4; j++) sum += a[2 * j - 1] * S[j] + a[2 * j] * C[j];
                v[s] = sum;
            }
            cm_[k][i] = v[0] * (1 - rm) + v[1] * rm;
        }
    }
}

static double evalMap(const double* coef, const int* Q, int nq, double lat, double lon, double modip) {
    double sm = std::sin(modip * D2R), cl = std::cos(lat * D2R);
    double xs[14]; xs[0] = 1;
    for (int i = 1; i < 14; i++) xs[i] = xs[i - 1] * sm;
    double sum = 0, clj = 1; int k = 0;
    for (int j = 0; j < nq; j++) {
        double c = std::cos(j * lon * D2R), s = std::sin(j * lon * D2R);
        for (int i = 0; i < Q[j]; i++) {
            if (j == 0) sum += coef[k++] * xs[i];
            else { sum += coef[k++] * xs[i] * clj * c; sum += coef[k++] * xs[i] * clj * s; }
        }
        clj *= cl;
    }
    return sum;
}

F2Maps::Out F2Maps::at(double lat, double lon, double modip) const {
    Out o{0, 0};
    if (!ok) return o;
    for (int k = 0; k < 2; k++) {
        o.foF2 += w_[k] * evalMap(cf_[k], QF, 9, lat, lon, modip);
        o.M3000 += w_[k] * evalMap(cm_[k], QM, 7, lat, lon, modip);
    }
    return o;
}

double hmF2Bilitza(double M, double foE, double foF2, double modip, double R) {
    double ratio = std::max(foF2 / std::max(foE, 0.1), 1.7);
    double f1 = 0.00232 * R + 0.222;
    double f2 = 1 - R / 150 * std::exp(-std::pow(modip / 40, 2));
    double f3 = 1.2 - 0.0116 * std::exp(R / 41.84);
    double f4 = 0.096 * (R - 25) / 150;
    double dM = f1 * f2 / (ratio - f3) + f4;
    return 1490 / (M + dM) - 176;
}

} // namespace ohrp::iono
