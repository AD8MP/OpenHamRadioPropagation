#include "core/skywave.h"
#include <cmath>
#include <cstdio>
#include <limits>

namespace ohrp::sky {

const std::array<Band, 12> BANDS = {{{"AM bc", 1.0}, {"160 m", 1.9}, {"80 m", 3.6}, {"60 m", 5.357}, {"40 m", 7.15}, {"30 m", 10.12},
    {"20 m", 14.2}, {"17 m", 18.11}, {"15 m", 21.2}, {"12 m", 24.94}, {"10 m", 28.4}, {"6 m", 50.15}}};

static const double NaN = std::numeric_limits<double>::quiet_NaN();

// Sunlight reaches height h until the zenith angle exceeds 90 deg + shadow angle.
static double SHA(double h) { return std::acos(RE_KM / (RE_KM + h)) * R2D; }
static const double SH75 = SHA(75), SH110 = SHA(110), SH190 = SHA(190), SH300 = SHA(300);
static double effCos(double chi, double sh) { double x = chi * 90 / (90 + sh); return x >= 90 ? 0 : std::cos(x * D2R); }

double ssnFromSfi(double F) {
    double a = 0.00089, b = 0.728, c = 63.7 - F, d = b * b - 4 * a * c;
    return std::max(0.0, (-b + std::sqrt(std::max(0.0, d))) / (2 * a));
}

// hmF2 from M(3000)F2 with the Bradley & Dudeney (1973) correction used in ITU-R P.533.
double hmF2FromM(double M, double foF2, double foE, double R) {
    double y = std::max(foF2 / std::max(foE, 0.1), 1.8);
    return 1490 / (M + 0.18 / (y - 1.4) + 0.096 * (std::min(R, 160.0) - 25) / 150) - 176;
}

static const LatLon MAGPOLE{80.8, -72.7};   // IGRF dipole north pole (approx.)
double magLat(double lat, double lon) {
    double p = lat * D2R, pp = MAGPOLE.lat * D2R;
    return std::asin(clampd(std::sin(p) * std::sin(pp) + std::cos(p) * std::cos(pp) * std::cos((lon - MAGPOLE.lon) * D2R), -1, 1)) * R2D;
}

// F2 winter (seasonal) anomaly: daytime foF2 higher in local winter than summer at mid-latitudes.
Winter winterFactor(const ModelOpts& mo, double lat, double R) {
    double season = std::cos(2 * PI * (mo.doy - 355) / 365.25) * (lat >= 0 ? 1 : -1);
    double al = std::fabs(lat), L = smoothstep(15, 35, al) * (1 - smoothstep(62, 75, al));
    double A = std::min(0.45, 0.10 + 0.0025 * R);
    return {1 + A * season * L, season * L};
}

// Post-sunset enhancement: F layer lifted and foF2 held up for a few hours after F-region sunset.
PostSunset postSunset(const ModelOpts& mo, double lat, double lon, const SunPos& sun, double R) {
    double p = lat * D2R, d = sun.dec * D2R;
    double cosH = (std::cos((90 + SH300) * D2R) - std::sin(p) * std::sin(d)) / (std::cos(p) * std::cos(d));
    if (!(cosH > -1 && cosH < 1)) return {0, 0, 1};
    double Hh = std::acos(cosH) * R2D / 15;
    double lst = 12 + (lon - sun.lon) / 15; lst -= std::floor(lst / 24) * 24;
    double t = lst - (12 + Hh); if (t > 12) t -= 24; if (t < -12) t += 24;
    double E = std::exp(-std::pow((t - 0.5) / 1.5, 2));
    double ml = std::fabs(magLat(lat, lon)), Q = std::exp(-std::pow(ml / 15, 2)), C = std::exp(-std::pow((ml - 15) / 7, 2));
    double Mf = smoothstep(25, 35, ml) * (1 - smoothstep(55, 65, ml));
    double sol = clampd(0.5 + R / 200, 0.5, 1.5), eqx = 0.7 + 0.3 * std::cos(4 * PI * (mo.doy - 80) / 365.25);
    return {E, E * (70 * Q + 20 * Mf) * sol * eqx, 1 + E * (0.30 * C + 0.10 * Mf) * sol * eqx};
}

const char* regime(double chi) { return chi < 84 ? "day" : (chi <= 96 ? "grey" : "night"); }

struct Raw { double chi, foE, foF1, foF2, hmF2, foD, aur; };
// Uncalibrated climatological layer parameters at one place and time.
static Raw rawIono(const ModelOpts& mo, double lat, double lon, const SunPos& sun, const SunPos& sunLag, double R, double kp) {
    double chi = zenith(lat, lon, sun);
    double chiL = zenith(lat, lon, sunLag);
    double cE = effCos(chi, SH110);
    double foE = 0.9 * std::pow((180 + 1.44 * R) * cE, 0.25);
    foE = std::sqrt(foE * foE + 0.16);
    double c1 = effCos(chi, SH190);
    double foF1 = (4.3 + 0.0105 * R) * std::pow(c1, 0.2) * smoothstep(0.2, 0.5, c1);
    double cD = effCos(chi, SH75);
    double foD = (0.24 + 0.0009 * R) * std::sqrt(cD) + 0.012;
    double g = std::pow(effCos(chiL, SH300), 0.35);
    double RF = std::min(R, 160.0);
    double alat = std::fabs(lat);
    double latf = 1 - 0.28 * std::pow(alat / 90, 2);
    double day = (3.4 + 0.040 * RF) * g, hmAdj = 0;
    if (mo.wa) { Winter w = winterFactor(mo, lat, RF); day *= w.m; hmAdj -= 15 * w.s; }
    double foF2 = (2.3 + 0.018 * RF + day) * latf;
    if (mo.pse) { PostSunset ps = postSunset(mo, lat, lon, sun, RF); foF2 *= ps.f; hmAdj += ps.dh; }
    if (kp > 3) foF2 *= std::max(0.5, 1 - (kp - 3) * (alat > 45 ? 0.08 : 0.04));
    double aur = (kp >= 4 && alat > 55) ? (kp - 3) * smoothstep(55, 67, alat) * 3 : 0;
    double M = 2.85 + 0.45 * g;
    return {chi, foE, foF1, foF2, 1490 / M - 176 + hmAdj, foD, aur};
}

static inline double chap(double z) { return z < -6 ? 0 : std::exp(0.5 * (1 - z - std::exp(-z))); }
static double prof(double h, double foD, double foE, double foF1, double foF2, double hm, double aur, double es) {
    double v = 0;
    if (h < 130) v += foD * foD * (1 + aur) * chap((h - 82) / 7);
    if (h < 250) v += foE * foE * chap((h - 110) / 10);
    if (es > 0 && h > 94 && h < 116) v += es * es * std::exp(-std::pow((h - 105) / 2.2, 2));
    double f2 = foF2 * foF2 * chap((h - hm) / (h < hm ? 48 : 65));
    if (foF1 > 0) { double f1 = foF1 * foF1 * chap((h - 195) / 28); v += std::sqrt(std::sqrt(f1 * f1 * f1 * f1 + f2 * f2 * f2 * f2)); }
    else v += f2;
    return v;
}

static std::string ageTxt(TimeMs t) {
    if (!(t > 0)) return "time unknown";
    long m = std::lround((double)(nowMs() - t) / 60000.0);
    char b[40];
    if (m < 90) std::snprintf(b, sizeof b, "%ld min old", m); else std::snprintf(b, sizeof b, "%.1f h old", m / 60.0);
    return b;
}

BlendParams g_blend;

// Solve A x = b (n x n, symmetric positive definite) by Gaussian elimination with pivoting.
static bool solve(std::vector<double> A, std::vector<double>& b, int n) {
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++) if (std::fabs(A[r * n + c]) > std::fabs(A[p * n + c])) p = r;
        if (std::fabs(A[p * n + c]) < 1e-12) return false;
        if (p != c) { for (int k = 0; k < n; k++) std::swap(A[c * n + k], A[p * n + k]); std::swap(b[c], b[p]); }
        for (int r = c + 1; r < n; r++) {
            double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int c = n - 1; c >= 0; c--) {
        double v = b[c];
        for (int k = c + 1; k < n; k++) v -= A[c * n + k] * b[k];
        b[c] = v / A[c * n + c];
    }
    return true;
}

static double gcKm(double la1, double lo1, double la2, double lo2) {
    double p1 = la1 * D2R, p2 = la2 * D2R, dl = (lo2 - lo1) * D2R;
    double c = std::sin(p1) * std::sin(p2) + std::cos(p1) * std::cos(p2) * std::cos(dl);
    return std::acos(clampd(c, -1, 1)) * RE_KM;
}

bool Blender::fit(const std::vector<BlendObs>& obs, const BlendParams& bp) {
    obs_ = obs; L_ = bp.lengthKm; wF_.clear(); wH_.clear();
    int n = (int)obs_.size();
    if (n == 0) return false;
    std::vector<double> K((size_t)n * n);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            double d = gcKm(obs_[i].lat, obs_[i].lon, obs_[j].lat, obs_[j].lon) / L_;
            K[(size_t)i * n + j] = std::exp(-d * d) + (i == j ? std::pow(bp.sigmaMeas / bp.sigmaModel, 2) : 0);
        }
    wF_.resize(n); wH_.resize(n);
    for (int i = 0; i < n; i++) { wF_[i] = obs_[i].lnr; wH_[i] = obs_[i].hasH ? obs_[i].dh : 0; }
    if (!solve(K, wF_, n) || !solve(K, wH_, n)) { obs_.clear(); wF_.clear(); wH_.clear(); return false; }
    return true;
}
void Blender::at(double lat, double lon, double& scale, double& dh, double* nearestKm) const {
    double lf = 0, h = 0, nearest = 1e18;
    for (size_t k = 0; k < obs_.size(); k++) {
        double dk = gcKm(lat, lon, obs_[k].lat, obs_[k].lon);
        if (dk < nearest) nearest = dk;
        double c = std::exp(-std::pow(dk / L_, 2));
        lf += c * wF_[k]; h += c * wH_[k];
    }
    scale = std::exp(lf); dh = clampd(h, -150, 220);
    if (nearestKm) *nearestKm = nearest;
}

// Layer parameters at one place: simple formulas, or the maps for foF2 and M(3000)F2.
struct MapCtx {
    bool use = false; double year = 2000; iono::F2Maps maps;
    void init(const IonoInputs& in, double R) {
        year = iono::decimalYear(in.time);
        use = in.maps != MapModel::Simple && iono::ccirReady() && iono::igrfReady();
        if (use) maps.setTime(in.time, R, iono::ig12FromR12(R), in.maps == MapModel::CCIR ? iono::MapSet::CCIR : iono::MapSet::URSI);
    }
};
static Raw rawAtCtx(const MapCtx& mc, const ModelOpts& mo, double lat, double lon, const SunPos& sun, const SunPos& sunLag, double R, double kp) {
    Raw r = rawIono(mo, lat, lon, sun, sunLag, R, kp);
    if (mc.use) {
        iono::Mag m = iono::field(lat, lon, 300, mc.year);
        auto o = mc.maps.at(lat, lon, m.modip);
        double alat = std::fabs(lat);
        double f2 = std::max(o.foF2, 0.5);
        if (kp > 3) f2 *= std::max(0.5, 1 - (kp - 3) * (alat > 45 ? 0.08 : 0.04));
        r.foF2 = f2;
        r.hmF2 = iono::hmF2Bilitza(o.M3000, r.foE, f2, m.modip, R);
    }
    return r;
}

IonoPoint modelPoint(const IonoInputs& in, double lat, double lon) {
    double R = ssnFromSfi(in.sfi);
    SunPos sun = sunPos(in.time), sunLag = sunPos(in.time - (TimeMs)(1.5 * 3600e3));
    ModelOpts mo{dayOfYear(in.time), in.winterAnomaly, in.postSunset, in.maps};
    MapCtx mc; mc.init(in, R);
    Raw r = rawAtCtx(mc, mo, lat, lon, sun, sunLag, R, in.kp);
    return {r.foD, r.foE, r.foF1, r.foF2, r.hmF2, r.aur, 0, r.chi};
}

void Ionosphere::build(const IonoInputs& in) {
    R = ssnFromSfi(in.sfi);
    sun = sunPos(in.time);
    SunPos sunLag = sunPos(in.time - (TimeMs)(1.5 * 3600e3));
    model = {dayOfYear(in.time), in.winterAnomaly, in.postSunset, in.maps};
    esOn = in.es;
    const double year = iono::decimalYear(in.time);
    fieldUsed = iono::igrfReady();
    MapCtx mc; mc.init(in, R);
    mapsUsed = mc.use;
    auto rawAt = [&](double lat, double lon) { return rawAtCtx(mc, model, lat, lon, sun, sunLag, R, in.kp); };
    double scale = 1, hmOff = 0;
    auto calAt = [&](double lat, double lon, double fo, double hmv, double M, double foEm) {
        Raw r = rawAt(lat, lon);
        if (fo > 0) scale = fo / r.foF2;
        if (!(hmv > 0) && M > 0 && fo > 0) hmv = hmF2FromM(M, fo, foEm > 0 ? foEm : r.foE, R);
        if (hmv > 0) hmOff = hmv - r.hmF2;
    };
    // Live blend: optimal interpolation of ln(measured/model foF2) and the hmF2 difference.
    std::vector<BlendObs> obs;
    Blender blender;
    blendCount = 0; blendNearestKm = 0;
    const BlendParams bp = g_blend;
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s - sun position + solar flux %g (SSN~%ld)",
                  mapsUsed ? (in.maps == MapModel::CCIR ? "CCIR-67 maps" : "URSI-88 maps") : "Simple formulas", in.sfi, std::lround(R));
    calLabel = buf;
    if (in.src == FoF2Source::Manual && in.manualFoF2 > 0) {
        double muf = in.manualMUF;
        calAt(in.tx.lat, in.tx.lon, in.manualFoF2, NaN, muf > 0 ? muf / in.manualFoF2 : NaN, NaN);
        std::snprintf(buf, sizeof buf, "Your values: foF2 %.1f MHz", in.manualFoF2);
        calLabel = buf;
        if (muf > 0) { std::snprintf(buf, sizeof buf, ", MUF(3000) %.1f MHz", muf); calLabel += buf; }
        calLabel += " at your station";
    } else if (in.src == FoF2Source::Live && in.blend && !in.stations.empty()) {
        for (const Ionosonde& st : in.stations) {
            if (!(st.fof2 > 0)) continue;
            if (st.cs >= 0 && st.cs < 25) continue;                       // low-confidence autoscaling
            if (st.t > 0 && std::fabs((double)(in.time - st.t)) > bp.maxAgeH * 3600e3) continue;
            Raw r = rawAt(st.lat, st.lon);
            BlendObs o{st.lat, st.lon, std::log(clampd(st.fof2 / r.foF2, 0.25, 4.0)), 0, false};
            double hmv = st.hmf2 > 0 ? st.hmf2 : NaN;
            if (!(hmv > 0) && st.mufd > 0) hmv = hmF2FromM(st.mufd / st.fof2, st.fof2, st.foe > 0 ? st.foe : r.foE, R);
            if (hmv > 0) { o.dh = clampd(hmv - r.hmF2, -150, 220); o.hasH = true; }
            obs.push_back(o);
        }
        if (!blender.fit(obs, bp)) obs.clear();
        blendCount = (int)obs.size();
        std::snprintf(buf, sizeof buf, "Live: %d ionosondes blended into the %s", blendCount,
                      mapsUsed ? (in.maps == MapModel::CCIR ? "CCIR-67 maps" : "URSI-88 maps") : "simple formulas");
        calLabel = buf;
        if (blendCount == 0) calLabel = "Live: no usable ionosonde readings for this time - using the model only.";
    } else if (in.src == FoF2Source::Live) {
        if (const Ionosonde* st = in.live) {
            calAt(st->lat, st->lon, st->fof2, st->hmf2 > 0 ? st->hmf2 : NaN, st->mufd > 0 ? st->mufd / st->fof2 : NaN, st->foe);
            std::snprintf(buf, sizeof buf, "Live: %s ionosonde, foF2 %.2f MHz", st->name.c_str(), st->fof2);
            calLabel = buf;
            if (st->mufd > 0) { std::snprintf(buf, sizeof buf, ", MUF(3000) %.1f MHz", st->mufd); calLabel += buf; }
            calLabel += " (" + ageTxt(st->t) + ")";
        } else calLabel = "Live data not loaded yet - using model. Press \"Fetch live\".";
    }
    scale = clampd(scale, 0.25, 3.5); hmOff = clampd(hmOff, -150, 220);
    const int N = NTH + 1;
    for (auto* v : {&foD, &foE, &foF1, &foF2, &hm, &aur, &es, &chi, &fHal, &fHup, &fH300, &dip300, &modip300}) v->assign(N, 0.f);
    double nearest = 1e18;
    for (int i = 0; i < N; i++) {
        double d = i * DTH * D2R * RE_KM;
        LatLon p = destPoint(in.tx.lat, in.tx.lon, in.az, d);
        Raw r = rawAt(p.lat, p.lon);
        double sc = scale, ho = hmOff;
        if (!obs.empty()) { double nk; blender.at(p.lat, p.lon, sc, ho, &nk); nearest = std::min(nearest, nk); }
        double f2 = r.foF2 * sc;
        double f1 = std::min(r.foF1, 0.92 * f2);
        double e = std::min(r.foE, 0.88 * f2);
        if (f1 < e * 1.08) f1 = 0;
        foD[i] = (float)r.foD; foE[i] = (float)e; foF1[i] = (float)f1; foF2[i] = (float)f2;
        hm[i] = (float)clampd(r.hmF2 + ho, 220, 520); aur[i] = (float)r.aur; chi[i] = (float)r.chi;
        if (in.es) {
            double dd = std::min(std::fabs(d - in.esAtKm), CIRC_KM - std::fabs(d - in.esAtKm));
            es[i] = (float)(in.foEs * std::exp(-std::pow(dd / 450, 2)));
        }
        if (fieldUsed) {
            iono::Mag m1 = iono::field(p.lat, p.lon, 100, year), m3 = iono::field(p.lat, p.lon, 300, year);
            LatLon q = destPoint(in.tx.lat, in.tx.lon, in.az, d + 10);
            double az = bearingDist(p, q).az * D2R;    // local direction of the path
            double along = m1.X * std::cos(az) + m1.Y * std::sin(az);
            double k = m1.F > 0 ? m1.fH / m1.F : 0;
            fHal[i] = (float)(along * k); fHup[i] = (float)(-m1.Z * k);
            fH300[i] = (float)m3.fH; dip300[i] = (float)m3.dip; modip300[i] = (float)m3.modip;
        }
    }
    blendNearestKm = obs.empty() ? 0 : nearest;
    valid = true;
    fpg.assign((size_t)NTH * NH, 0.f);
    for (int i = 0; i < NTH; i++)
        for (int j = 0; j < NH; j++) fpg[(size_t)i * NH + j] = (float)std::sqrt(fp2At(H0 + j * DH, i * DTH));
}

double Ionosphere::fLAt(double th, double kh, double kv) const {
    if (!fieldUsed || fHal.empty()) return 0;
    double t = th / DTH; t -= std::floor(t / NTH) * NTH;
    int i = (int)t; if (i >= NTH) i = 0;
    double w = t - i, a = 1 - w; int j = i + 1;
    double bh = fHal[i] * a + fHal[j] * w, bv = fHup[i] * a + fHup[j] * w;
    return std::fabs(bh * kh + bv * kv);
}

double Ionosphere::fp2At(double h, double th) const {
    if (h < 55 || h > 1400) return 0;
    double t = th / DTH; t -= std::floor(t / NTH) * NTH;
    int i = (int)t; if (i >= NTH) i = 0;
    double w = t - i, a = 1 - w; int j = i + 1;
    return prof(h, foD[i] * a + foD[j] * w, foE[i] * a + foE[j] * w, foF1[i] * a + foF1[j] * w,
                foF2[i] * a + foF2[j] * w, hm[i] * a + hm[j] * w, aur[i] * a + aur[j] * w, es[i] * a + es[j] * w);
}

IonoPoint Ionosphere::at(double th) const {
    double t = th / DTH; t -= std::floor(t / NTH) * NTH;
    int i = (int)t; if (i >= NTH) i = 0;
    double w = t - i, a = 1 - w; int j = i + 1;
    auto L = [&](const std::vector<float>& v) { return v[i] * a + v[j] * w; };
    return {L(foD), L(foE), L(foF1), L(foF2), L(hm), L(aur), L(es), L(chi)};
}

const char* Ionosphere::layerAt(double h, double th) const {
    IonoPoint P = at(th);
    struct { const char* n; double v; } c[] = {
        {"D", P.foD * P.foD * (1 + P.aur) * chap((h - 82) / 7)},
        {"E", P.foE * P.foE * chap((h - 110) / 10)},
        {"Es", P.es > 0 ? P.es * P.es * std::exp(-std::pow((h - 105) / 2.2, 2)) : 0},
        {"F1", P.foF1 > 0 ? P.foF1 * P.foF1 * chap((h - 195) / 28) : 0},
        {"F2", P.foF2 * P.foF2 * chap((h - P.hm) / (h < P.hm ? 48 : 65))}};
    const char* best = "F2"; double bv = -1;
    for (auto& k : c) if (k.v > bv) { bv = k.v; best = k.n; }
    return best;
}

double Ionosphere::fpLookup(double a, double h) const {
    double fi = a / DTH, hj = (h - H0) / DH;
    int i0 = (int)fi; double wi = fi - i0; i0 %= NTH; if (i0 < 0) i0 += NTH;
    int i1 = (i0 + 1) % NTH;
    int j0 = (int)hj; double wj = hj - j0;
    if (j0 < 0) return 0;
    if (j0 >= NH - 1) return fpg[(size_t)i0 * NH + NH - 1];
    const float* g = fpg.data();
    return (g[i0 * NH + j0] * (1 - wj) + g[i0 * NH + j0 + 1] * wj) * (1 - wi) +
           (g[i1 * NH + j0] * (1 - wj) + g[i1 * NH + j0 + 1] * wj) * wi;
}

// collisional absorption, dB per km
static const double NU_K = 0.65;
static const double ABS_K = 8.686 * 5.31e-3 * 1e12 / 80.6;
// fL: longitudinal component of the electron gyrofrequency (ordinary wave,
// quasi-longitudinal approximation: absorption goes as 1 / ((f + fL)^2 + (nu/2pi)^2)).
static double absorb(double h, double fp2, double f, double n, double fL) {
    if (h < 55 || h > 170 || fp2 <= 0) return 0;
    double nu = 1.816e11 * std::exp(-0.15 * h) * NU_K, w = 2 * PI * (f + fL) * 1e6;
    return ABS_K * fp2 * nu / (w * w + nu * nu) / std::max(n, 0.12);
}

static inline void deriv(const Ionosphere& io, double x, double y, double px, double py, double f2, double* o) {
    o[0] = px; o[1] = py; o[2] = 0; o[3] = 0;
    double r = std::sqrt(x * x + y * y), h = r - RE_KM;
    if (h < 54 || h > 1401) return;
    double a = std::atan2(x, y) * R2D;
    double c = io.fp2At(h, a), cr = io.fp2At(h + 0.02, a), ct = io.fp2At(h, a + (0.3 / r) * R2D);
    if (c == 0 && cr == 0 && ct == 0) return;
    double gr = -(cr - c) / 0.02 / f2, gt = -(ct - c) / 0.3 / f2, ux = x / r, uy = y / r;
    o[2] = 0.5 * (gr * ux + gt * uy); o[3] = 0.5 * (gr * uy - gt * ux);
}

Ray traceRay(const Ionosphere& io, double el, double f, const TraceOpts& opt) {
    const bool rec = opt.record;
    const double f2 = f * f, stopDist = opt.stopDist;
    const bool esOn = io.esOn;
    double x = 0, y = RE_KM, px = std::cos(el * D2R), py = std::sin(el * D2R);
    double ang = 0, prevA = 0, loss = 0, s = 0, lastRec = 0, prevVr = py, maxH = 0;
    Fate fate = Fate::Steps;
    Ray res; res.el = el; res.f = f;
    auto& pts = res.pts;
    if (rec) { pts.reserve(3000); pts.insert(pts.end(), {0.f, 0.f, 0.f}); }
    double K1[4], K2[4], K3[4], K4[4];
    for (int step = 0; step < 400000; step++) {
        double r = std::sqrt(x * x + y * y), h = r - RE_KM;
        double fp = (h >= 55 && h <= 1400) ? io.fp2At(h, std::atan2(x, y) * R2D) : 0, ratio = fp / f2;
        double ds;
        if (fp <= 0) ds = (h < 40 || h > 1300) ? 20 : 5;
        else {
            double nn = 1 - ratio;
            ds = nn < 0.08 ? 0.4 : (nn < 0.5 ? 1.0 : (ratio > 0.03 ? 2 : 3.5));
            if (h < 130) ds = std::min(ds, 1.5);
            if (esOn && h > 92 && h < 118) ds = std::min(ds, 0.4);
        }
        double pn = std::sqrt(px * px + py * py), dt = ds / std::max(pn, 0.15);
        deriv(io, x, y, px, py, f2, K1);
        deriv(io, x + .5 * dt * K1[0], y + .5 * dt * K1[1], px + .5 * dt * K1[2], py + .5 * dt * K1[3], f2, K2);
        deriv(io, x + .5 * dt * K2[0], y + .5 * dt * K2[1], px + .5 * dt * K2[2], py + .5 * dt * K2[3], f2, K3);
        deriv(io, x + dt * K3[0], y + dt * K3[1], px + dt * K3[2], py + dt * K3[3], f2, K4);
        double ox = x, oy = y;
        x += dt / 6 * (K1[0] + 2 * K2[0] + 2 * K3[0] + K4[0]); y += dt / 6 * (K1[1] + 2 * K2[1] + 2 * K3[1] + K4[1]);
        px += dt / 6 * (K1[2] + 2 * K2[2] + 2 * K3[2] + K4[2]); py += dt / 6 * (K1[3] + 2 * K2[3] + 2 * K3[3] + K4[3]);
        bool hit = false;
        if (x * x + y * y < RE_KM * RE_KM) { // back up to where this step crossed the ground
            double dx = x - ox, dy = y - oy, a2 = dx * dx + dy * dy, b = ox * dx + oy * dy, c = ox * ox + oy * oy - RE_KM * RE_KM;
            double t = clampd((-b - std::sqrt(std::max(0.0, b * b - a2 * c))) / a2, 0, 1);
            x = ox + t * dx; y = oy + t * dy; hit = true;
        }
        double seg = std::hypot(x - ox, y - oy); s += seg;
        r = std::sqrt(x * x + y * y); h = r - RE_KM;
        double fpN = (h >= 55 && h <= 1400) ? io.fp2At(h, std::atan2(x, y) * R2D) : 0, n2 = 1 - fpN / f2;
        if (n2 > 1e-4) { double k = std::sqrt(n2) / std::sqrt(px * px + py * py); px *= k; py *= k; }
        if (fpN > 0 && h >= 55 && h <= 170) {
            double fL = 0;
            if (io.fieldUsed) {
                double pn = std::sqrt(px * px + py * py), kh = (px * y - py * x) / (r * pn), kv = (px * x + py * y) / (r * pn);
                fL = io.fLAt(std::atan2(x, y) * R2D, kh, kv);
            }
            loss += absorb(h, fpN, f, std::sqrt(std::max(n2, 0.0)), fL) * seg;
        }
        double a = std::atan2(x, y), da = a - prevA;
        if (da > PI) da -= 2 * PI; if (da < -PI) da += 2 * PI;
        ang += da; prevA = a;
        double dist = ang * RE_KM; if (h > maxH) maxH = h;
        double vr = (px * x + py * y) / r;
        bool ev = false;
        if (prevVr > 0 && vr <= 0 && h > 50) { res.apexes.push_back({ang * R2D, h, dist, io.layerAt(h, ang * R2D)}); ev = true; }
        prevVr = vr;
        if (hit) {
            x *= RE_KM / r; y *= RE_KM / r; r = RE_KM; h = 0;
            double v = (px * x + py * y) / RE_KM;
            if (v < 0) { px -= 2 * v * x / RE_KM; py -= 2 * v * y / RE_KM; }
            res.landings.push_back({ang * R2D, dist, loss, s}); loss += GROUND_LOSS; prevVr = 1; ev = true;
            if ((int)res.landings.size() >= opt.maxHops) {
                fate = Fate::Ground;
                if (rec) pts.insert(pts.end(), {(float)(ang * R2D), 0.f, (float)loss});
                break;
            }
        }
        if (rec && (ev || s - lastRec >= (ratio > 0.3 ? 1.5 : (fp > 0 ? 4 : 25)))) {
            pts.insert(pts.end(), {(float)(ang * R2D), (float)h, (float)loss}); lastRec = s;
        }
        if (dist >= CIRC_KM) { fate = Fate::Around; break; }
        if (dist >= stopDist) { fate = Fate::Stop; break; }
        if (h > 1400) { fate = Fate::Space; break; }
        if (loss > LOSS_MAX) { fate = Fate::Absorbed; break; }
        if (ang < -0.2) { fate = Fate::Back; break; }
    }
    if (rec && fate != Fate::Ground) pts.insert(pts.end(), {(float)(ang * R2D), (float)(std::sqrt(x * x + y * y) - RE_KM), (float)loss});
    res.fate = fate; res.loss = loss; res.dist = std::max(0.0, ang * RE_KM); res.maxH = maxH;
    if (rec) {
        size_t n = pts.size() / 3; res.cum.assign(n, 0.f); double c = 0;
        for (size_t i = 1; i < n; i++) {
            double t0 = pts[3 * i - 3] * D2R, h0 = pts[3 * i - 2], t1 = pts[3 * i] * D2R, h1 = pts[3 * i + 1];
            c += std::hypot((t1 - t0) * (RE_KM + (h0 + h1) / 2), h1 - h0); res.cum[i] = (float)c;
        }
        res.len = c;
    }
    return res;
}

bool returnsAt(const Ionosphere& io, double el, double f) {
    return !traceRay(io, el, f, {1, false, 12000}).landings.empty();
}
double mufAtAngle(const Ionosphere& io, double el) {
    double f = 60; if (returnsAt(io, el, f)) return f;
    for (f = 59.5; f > 0.5; f -= 0.5) if (returnsAt(io, el, f)) break;
    double lo = f, hi = f + 0.5;
    for (int k = 0; k < 8; k++) { double m = (lo + hi) / 2; if (returnsAt(io, el, m)) lo = m; else hi = m; }
    return lo;
}
double lufAtAngle(const Ionosphere& io, double el, double muf, double limitDb) {
    auto first = [&](double f) { Ray r = traceRay(io, el, f, {1, false, 12000}); return r.landings.empty() ? 1e9 : r.landings[0].loss; };
    if (first(muf * 0.98) > limitDb) return -1;
    double lo = 0.3, hi = muf * 0.98;
    for (int k = 0; k < 18; k++) { double m = (lo + hi) / 2; if (first(m) <= limitDb) hi = m; else lo = m; }
    return hi;
}

const char* fateText(Fate f) {
    switch (f) {
    case Fate::Ground: return "Returned to Earth";
    case Fate::Around: return "Went all the way around the world";
    case Fate::Space: return "Penetrated the ionosphere -> into space";
    case Fate::Absorbed: return "Absorbed (signal faded out)";
    case Fate::Steps: return "Trace stopped";
    case Fate::Back: return "Turned back by a day/night gradient";
    case Fate::Stop: return "Stopped";
    }
    return "";
}
const char* fateKey(Fate f) {
    switch (f) {
    case Fate::Ground: return "ground"; case Fate::Around: return "around"; case Fate::Space: return "space";
    case Fate::Absorbed: return "absorbed"; case Fate::Steps: return "steps"; case Fate::Back: return "back"; case Fate::Stop: return "stop";
    }
    return "";
}

// ---- link budget ----
static const double NOISE_TBL[4][2] = {{76.8, 27.7}, {72.5, 27.7}, {67.2, 27.7}, {53.6, 28.6}};
// AM: carrier-to-noise for good copy 20 dB, readable 10 dB
static const ModeInfo MODES[5] = {{2700, 10, 3, "SSB"}, {500, 6, 0, "CW"}, {2500, -12, -21, "FT8"}, {10000, 20, 10, "AM 10 kHz"}, {6000, 20, 10, "AM 6 kHz"}};
const ModeInfo& modeInfo(Mode m) { return MODES[(int)m]; }

double noiseDbm(const LinkInputs& li, double f) {
    const double* cd = NOISE_TBL[(int)li.noise];
    double Fm = cd[0] - cd[1] * std::log10(f), Fg = 52 - 23 * std::log10(f);
    double Fa = 10 * std::log10(std::pow(10, Fm / 10) + std::pow(10, Fg / 10));
    return Fa + 10 * std::log10(modeInfo(li.mode).bw) - 174;
}
std::string sUnits(double dbm) {
    char b[24];
    if (dbm >= -73) { std::snprintf(b, sizeof b, "S9+%ld", std::lround(dbm + 73)); return b; }
    double su = 9 + (dbm + 73) / 6;
    if (su < 0.5) return "S0";
    std::snprintf(b, sizeof b, "S%ld", std::lround(su)); return b;
}
Signal signalAt(const LinkInputs& li, const Landing& L, double f) {
    double pathKm = L.path > 0 ? L.path : L.dist;
    double fspl = 32.45 + 20 * std::log10(f) + 20 * std::log10(std::max(pathKm, 1.0));
    double ptx = 10 * std::log10(std::max(li.pwrW, 0.001) * 1000);
    double prx = ptx + li.gtDbi + li.grDbi - fspl - L.loss - li.xlossDb;
    double snr = prx - noiseDbm(li, f);
    const ModeInfo& m = modeInfo(li.mode);
    Quality q = snr >= m.good ? Quality::Good : (snr >= m.weak ? Quality::Weak : Quality::None);
    return {prx, fspl, snr, sUnits(prx), q};
}

double dipoleLobeDeg(double heightFt, double f) {
    double lam = 299.792458 / f, hm = heightFt * 0.3048, sn = lam / (4 * hm);
    return std::round((sn >= 1 ? 90 : std::asin(sn) * R2D) * 10) / 10;
}

BestAngle bestAngle(const Ionosphere& io, double f, double D) {
    BestAngle best; double bestScore = 1e300;
    auto test = [&](double el) {
        Ray r = traceRay(io, el, f, {1000000000, false, D + 2500});
        for (size_t k = 0; k < r.landings.size(); k++) {
            const Landing& L = r.landings[k];
            double err = std::fabs(L.dist - D), score = err + L.loss * 15;
            if (!best.found || score < bestScore) { best = {true, el, err, L.loss, L.dist, (int)k + 1, L}; bestScore = score; }
        }
    };
    for (int el = 1; el <= 89; el++) test(el);
    if (best.found) {
        double c = best.el;
        for (double el = std::max(0.2, c - 1); el <= std::min(89.0, c + 1) + 1e-9; el += 0.1) test(std::round(el * 100) / 100);
    }
    return best;
}

} // namespace ohrp::sky
