#include "core/groundwave.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>

namespace ohrp::gw {

static const double PI = 3.14159265358979323846;
static inline double cabs(cd a) { return std::hypot(a.real(), a.imag()); }
static inline cd csqrt(cd a) {   // principal root, imaginary sign follows a.imag()
    double r = std::hypot(a.real(), a.imag());
    double re = std::sqrt((r + a.real()) / 2), im = std::sqrt(std::max(0.0, (r - a.real()) / 2));
    if (a.imag() < 0) im = -im;
    return {re, im};
}
static inline cd cexp(cd a) { double e = std::exp(a.real()); return {e * std::cos(a.imag()), e * std::sin(a.imag())}; }

// Faddeeva w(z), Humlicek W4 (rel. error ~1e-4), valid for Im z >= 0
static cd faddeevaUpper(cd z) {
    double x = z.real(), y = z.imag();
    cd t(y, -x);
    double s = std::fabs(x) + y;
    if (s >= 15) return (t * 0.5641896) / (cd(0.5, 0) + t * t);
    if (s >= 5.5) {
        cd u = t * t;
        return (t * (cd(1.410474, 0) + u * 0.5641896)) / (cd(0.75, 0) + u * (cd(3, 0) + u));
    }
    if (y >= 0.195 * std::fabs(x) - 0.176) {
        static const double P[] = {0.5642236, 3.778987, 11.96482, 20.20933, 16.4955};
        static const double Q[] = {1, 6.699398, 21.69274, 39.27121, 38.82363, 16.4955};
        cd n(P[0], 0); for (int i = 1; i < 5; i++) n = n * t + P[i];
        cd d(Q[0], 0); for (int i = 1; i < 6; i++) d = d * t + Q[i];
        return n / d;
    }
    cd u = t * t;
    cd n(0.56419, 0);
    static const double pn[] = {1.320522, 35.76683, 219.0313, 1540.787, 3321.9905, 36183.31};
    for (double c : pn) n = cd(c, 0) - u * n;
    cd d(1, 0);
    static const double qd[] = {1.841439, 61.57037, 364.2191, 2186.181, 9022.228, 24322.84, 32066.6};
    for (double c : qd) d = cd(c, 0) - u * d;
    return cexp(u) - (t * n) / d;
}
cd faddeeva(cd z) {
    if (z.imag() >= 0) return faddeevaUpper(z);
    return cexp(-(z * z)) * 2.0 - faddeevaUpper(-z);   // w(z) = 2e^{-z^2} - w(-z)
}

// ---- Airy zeros ----
static const double AI0[] = {2.338107410, 4.087949444, 5.520559828, 6.786708090, 7.944133587, 9.022650853, 10.04017434, 11.00852430, 11.93601556, 12.82877675};
static const double AIP0[] = {1.018792972, 3.248197582, 4.820099211, 6.163307356, 7.372177255, 8.488486734, 9.535449052, 10.52766040, 11.47505663, 12.38478837};
static double Tf(double t, double c) { return std::pow(t, 2.0 / 3) * (1 + c / (t * t)); }
static double aiZero(int s) { return s <= 10 ? AI0[s - 1] : Tf(3 * PI / 8 * (4 * s - 1), 5.0 / 48); }
static double aipZero(int s) { return s <= 10 ? AIP0[s - 1] : Tf(3 * PI / 8 * (4 * s - 3), -7.0 / 48); }
static const cd ROT = std::polar(1.0, -PI / 3);

template <class F>
static cd rk4(F f, cd y, cd h, double hs, int n) {
    for (int i = 0; i < n; i++) {
        double s = i * hs;
        cd k1 = f(s, y);
        cd k2 = f(s + hs / 2, y + k1 * h * 0.5);
        cd k3 = f(s + hs / 2, y + k2 * h * 0.5);
        cd k4 = f(s + hs, y + k3 * h);
        y = y + (k1 + k2 * 2.0 + (k3 * 2.0 + k4)) * h * (1.0 / 6);
    }
    return y;
}

std::vector<cd> residueRoots(cd q, int N) {
    std::vector<cd> out;
    const int steps = 160;
    double qa = cabs(q);
    for (int s = 1; s <= N; s++) {
        cd t;
        if (qa < 2.5) {   // integrate dt/dq = 1/(t - q^2) along q' = u*q
            t = rk4([&](double u, cd y) { cd qq = q * u; return cd(1, 0) / (y - qq * qq); },
                    ROT * aipZero(s), q * (1.0 / steps), 1.0 / steps, steps);
        } else {          // p = 1/q, dt/dp = 1/(1 - t p^2)
            cd p = cd(1, 0) / q;
            t = rk4([&](double u, cd y) { cd pp = p * u; return cd(1, 0) / (cd(1, 0) - y * (pp * pp)); },
                    ROT * aiZero(s), p * (1.0 / steps), 1.0 / steps, steps);
        }
        out.push_back(t);
    }
    return out;
}

static const double A_EFF = 8500e3;  // effective earth radius, m
static const double XC = 0.15, XB = 0.3;

PathModel::PathModel(double fMHz, double sigma, double epsr) {
    double lam = 299.792458 / fMHz;
    k = 2 * PI / lam;
    cd ec(epsr, -60 * sigma * lam);
    delta = csqrt(ec - 1.0) / ec;
    m = std::cbrt(k * A_EFF / 2);
    q = cd(0, -m) * delta;
    roots = residueRoots(q, 70);
}
double PathModel::flat(double dm) const {
    cd d2 = delta * delta;
    cd p = cd(0, -k * dm / 2) * d2;
    cd sp = csqrt(p);
    cd w = faddeeva(-sp);
    cd F = cd(1, 0) - cd(0, std::sqrt(PI)) * (sp * w);
    return cabs(F);
}
double PathModel::sphere(double dm) const {
    double x = m * dm / A_EFF;
    cd q2 = q * q, S(0, 0);
    for (const cd& t : roots) {
        cd term = cexp(cd(0, -x) * t) / (t - q2);
        S += term;
        if (cabs(term) < 1e-9 * cabs(S)) break;
    }
    return cabs(S) * std::sqrt(PI * x);
}
double PathModel::attDb(double dkm) const {
    double dm = std::max(dkm, 0.01) * 1000;
    double x = m * dm / A_EFF;
    if (x <= XC) return 20 * std::log10(flat(dm));
    double s = 20 * std::log10(sphere(dm));
    if (x >= XB) return s;
    double f = 20 * std::log10(flat(dm));
    double u = (x - XC) / (XB - XC);
    return f * (1 - u) + s * u;
}

double fieldDb(const PathModel& model, double dkm) {
    return 109.54 - 20 * std::log10(std::max(dkm, 0.01)) + model.attDb(dkm);
}

FieldTable::FieldTable(double fMHz, double sigma, double epsr, double dmax) {
    PathModel mod(fMHz, sigma, epsr);
    const int N = 240;
    l0_ = std::log(d0_); l1_ = std::log(dmax);
    v_.resize(N);
    for (int i = 0; i < N; i++) v_[i] = fieldDb(mod, std::exp(l0_ + (l1_ - l0_) * i / (N - 1)));
}
double FieldTable::at(double d) const {
    const int N = (int)v_.size();
    if (d <= d0_) return 109.54 - 20 * std::log10(std::max(d, 0.01)) + (v_[0] - (109.54 - 20 * std::log10(d0_)));
    double r = (std::log(d) - l0_) / (l1_ - l0_) * (N - 1);
    if (r >= N - 1) r = N - 1.0001;
    int i = (int)std::floor(r); double f = r - i;
    return v_[i] * (1 - f) + v_[i + 1] * f;
}

double millington(const std::vector<Segment>& segs) {
    if (segs.size() == 1) return segs[0].tab->at(segs[0].len);
    auto one = [](const Segment* s, size_t n, bool rev) {
        double e = 0, d = 0;
        for (size_t i = 0; i < n; i++) {
            const Segment& a = rev ? s[n - 1 - i] : s[i];
            d += a.len;
            e += a.tab->at(d);
            if (i < n - 1) { const Segment& b = rev ? s[n - 2 - i] : s[i + 1]; e -= b.tab->at(d); }
        }
        return e;
    };
    return (one(segs.data(), segs.size(), false) + one(segs.data(), segs.size(), true)) / 2;
}

// Norton height gain, vertical polarisation; capped at 2x the natural height.
double heightGainDb(double fMHz, double sigma, double epsr, double h) {
    struct C { double h0, hn; };
    static std::map<std::tuple<double, double, double>, C> cache;
    static std::mutex mu;
    C c;
    {
        std::lock_guard<std::mutex> lk(mu);
        auto key = std::make_tuple(fMHz, sigma, epsr);
        auto it = cache.find(key);
        if (it == cache.end()) {
            double lam = 299.792458 / fMHz;
            cd ec(epsr, -60 * sigma * lam);
            double d = cabs(csqrt(ec - 1.0) / ec);
            c = {lam / (2 * PI * d), std::cbrt(lam * lam * A_EFF / (8 * PI * PI))};
            cache[key] = c;
        } else c = it->second;
    }
    double hh = std::min(std::max(h, 0.0), 2 * c.hn);
    return 10 * std::log10(1 + std::pow(hh / c.h0, 2));
}

double knifeEdgeJ(double v) {
    return v > -0.78 ? 6.9 + 20 * std::log10(std::sqrt(std::pow(v - 0.1, 2) + 1) + v - 0.1) : 0;
}

// Bullington (P.526 s.4.5) diffraction parameter; d km, heights m, lam m.
static double bullNu(double D, const double* d, const double* z, int n, double hts, double hrs, double lam) {
    double Stim = -INFINITY;
    for (int i = 0; i < n; i++) Stim = std::max(Stim, (z[i] - hts) / d[i]);
    double Str = (hrs - hts) / D;
    if (Stim < Str) {
        double nu = -INFINITY;
        for (int i = 0; i < n; i++) {
            double h = z[i] - (hts * (D - d[i]) + hrs * d[i]) / D;
            nu = std::max(nu, h * std::sqrt(0.002 * D / (lam * d[i] * (D - d[i]))));
        }
        return nu;
    }
    double Srim = -INFINITY;
    for (int i = 0; i < n; i++) Srim = std::max(Srim, (z[i] - hrs) / (D - d[i]));
    double db = (hrs - hts + Srim * D) / (Stim + Srim);
    return (hts + Stim * db - (hts * (D - db) + hrs * db) / D) * std::sqrt(0.002 * D / (lam * db * (D - db)));
}

double terrainLossDb(double D, const double* d, const double* z, int n, double zt, double zr, double ht, double hr, double lam) {
    if (n < 1 || D <= 0) return 0;
    std::vector<double> zref(n);
    for (int i = 0; i < n; i++) zref[i] = zt + (zr - zt) * d[i] / D;
    double hts = zt + ht, hrs = zr + hr;
    return std::max(0.0, knifeEdgeJ(bullNu(D, d, z, n, hts, hrs, lam)) - knifeEdgeJ(bullNu(D, d, zref.data(), n, hts, hrs, lam)));
}

// ---- application tables ----
const GroundClass CLASSES[7] = {{"Very dry ground", 0.0003, 4}, {"Dry ground", 0.001, 7}, {"Medium ground", 0.003, 13},
    {"Wet ground", 0.01, 22}, {"Very wet / marsh", 0.02, 30}, {"Fresh water (lake)", 0.003, 80}, {"Sea water", 5, 70}};
const GwBand GW_BANDS[11] = {{"160", 1.9}, {"80", 3.7}, {"60", 5.36}, {"40", 7.15}, {"30", 10.12}, {"20", 14.2},
    {"17", 18.12}, {"15", 21.2}, {"12", 24.94}, {"10", 28.5}, {"AM", 1.0}};   // AM broadcast last: its frequency is set in kHz
const AntType ANTENNAS[5] = {
    {"qw", "Full-size 1/4 wave vertical, 32+ radials", [](double) { return 0.3; }},
    {"vfew", "Vertical, few radials / elevated", [](double) { return -4.0; }},
    {"whip", "Mobile whip (loaded)", [](double f) { return -std::min(26.0, std::max(1.5, 30 - 8.6 * std::log(f))); }},
    {"hpole", "Horizontal dipole or beam (cross-pol.)", [](double) { return -20.0; }},
    {"loop", "Small receive loop / active whip", [](double f) { return -std::max(6.0, 20 - 5 * std::log(f)); }}};
const NoiseEnv NOISE_ENV[4] = {{"city", "City", 76.8, 27.7}, {"res", "Residential", 72.5, 27.7},
    {"rural", "Rural", 67.2, 27.7}, {"quiet", "Quiet rural", 53.6, 28.6}};
const GwMode GW_MODES[5] = {{"ssb", "SSB (2.7 kHz, 6 dB SNR)", 2700, 6}, {"cw", "CW (500 Hz, 0 dB SNR)", 500, 0},
    {"ft8", "FT8 (2.5 kHz ref, -20 dB)", 2500, -20},
    {"am10", "AM (10 kHz, 10 dB SNR)", 10000, 10}, {"am6", "AM (6 kHz, 10 dB SNR)", 6000, 10}};

int moistureClass(double m, double t, bool haveT) {
    int c = m < 0.08 ? 0 : m < 0.15 ? 1 : m < 0.25 ? 2 : m < 0.35 ? 3 : 4;
    if (haveT && t < -1) c = std::max(0, c - 2);
    return c;
}

Budget budget(double f, double P, double coax, int txAnt, int rxAnt, int noise, int mode) {
    P = std::max(0.01, P); coax = std::max(0.0, coax);
    double tx = ANTENNAS[txAnt].eff(f), rx = ANTENNAS[rxAnt].eff(f);
    double lam = 299.792458 / f;
    double k = 10 * std::log10(P / 1000) + tx - coax - 120 - 10 * std::log10(120 * PI) + 10 * std::log10(3 * lam * lam / (4 * PI)) + 30;
    const NoiseEnv& nz = NOISE_ENV[noise];
    const GwMode& md = GW_MODES[mode];
    double fam = nz.c - nz.d * std::log10(f), N = fam - 174 + 10 * std::log10(md.bw);
    return {k, rx, N, md.snr, fam, mode, noise};
}

} // namespace ohrp::gw
