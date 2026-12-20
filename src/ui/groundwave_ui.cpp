// Ground wave tab: HF ground-wave coverage map (from HFGroundwave by AD8MP).
// Predicted S-meter readings around the station over real ground and water:
// live soil moisture (Open-Meteo), Natural Earth coast and lake outlines,
// AWS terrain tiles, ITU-R P.368 smooth-earth field with Millington mixed
// paths, Norton height gain and Bullington hill loss.
#include "app.h"
#include "core/geo.h"
#include "core/groundwave.h"
#include "platform/platform.h"
#include "ui/coast.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "ui/setups.h"
#include "ui/tilemap.h"
#include "imgui.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace ohrp {
namespace {

using ui::fmt;
using namespace gw;

constexpr int RING_N = 5;
const double RING_KM[RING_N] = {3, 5, 8, 12, 15};
constexpr double SMAX = 9 + 40.0 / 6;
const double LEVELS[13] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 9 + 10.0 / 6, 9 + 20.0 / 6, 9 + 30.0 / 6, 9 + 40.0 / 6};
const int RANGES[5] = {100, 200, 400, 700, 1000};
const ImU32 RED = IM_COL32(228, 0, 43, 255), BLUE = IM_COL32(11, 61, 145, 255);

// ---- geometry, as in the original (haversine, R = 6371 km) ----
double hav(double a, double b, double c, double d) {
    double x = std::pow(std::sin((c - a) * D2R / 2), 2) + std::cos(a * D2R) * std::cos(c * D2R) * std::pow(std::sin((d - b) * D2R / 2), 2);
    return 2 * RE_KM * std::asin(std::min(1.0, std::sqrt(x)));
}
double brg(double a, double b, double c, double d) {
    double y = std::sin((d - b) * D2R) * std::cos(c * D2R);
    double x = std::cos(a * D2R) * std::sin(c * D2R) - std::sin(a * D2R) * std::cos(c * D2R) * std::cos((d - b) * D2R);
    return wrap360(std::atan2(y, x) * R2D);
}

// ---- colour: d3.interpolateTurbo ----
ImU32 turbo(double t, int a = 255) {
    t = clampd(t, 0, 1);
    auto ch = [](double v) { return (int)std::lround(clampd(v, 0, 1) * 255); };
    double r = 0.13572138 + t * (4.61539260 + t * (-42.66032258 + t * (132.13108234 + t * (-152.94239396 + t * 59.28637943))));
    double g = 0.09140261 + t * (2.19418839 + t * (4.84296658 + t * (-14.18503333 + t * (4.27729857 + t * 2.82956604))));
    double b = 0.10667330 + t * (12.64194608 + t * (-60.58204836 + t * (110.36276771 + t * (-89.90310912 + t * 27.34824973))));
    return IM_COL32(ch(r), ch(g), ch(b), a);
}
ImU32 sCol(double v, int a = 255) { return turbo(0.08 + 0.9 * clampd(v / SMAX, 0, 1), a); }
std::string lvName(double v) { return v <= 9.001 ? fmt("S%d", (int)std::lround(v)) : fmt("S9+%d", (int)std::lround((v - 9) * 6)); }
std::string sTxt(double dbm) {
    if (dbm < -121) return "below S1";
    if (dbm <= -73) return fmt("S%d", (int)std::floor(sOf(dbm) + 1e-9));
    return fmt("S9+%d dB", (int)std::lround(dbm + 73));
}
std::string gridTxt(double lat, double lon) {
    std::string g = llToGrid(lat, lon);
    for (size_t i = 0; i < g.size() && i < 4; i++) g[i] = (char)std::toupper((unsigned char)g[i]);
    for (size_t i = 4; i < g.size(); i++) g[i] = (char)std::tolower((unsigned char)g[i]);
    return g;
}

// ---- the computation area: land/water mask, soil classes, terrain ----
struct SoilPt { double lat = 0, lon = 0, m = NAN, t = NAN, snow = NAN; std::string time; };

struct Area {
    double lat = 0, lon = 0, R = 0;           // key
    double s = 0, n = 0, w = 0, e = 0;
    int RW = 0, RH = 0;
    std::vector<uint8_t> mask;                // 0 sea, 1 land, 2 lake
    static constexpr int G = 24;
    std::array<uint8_t, G * G> lcg{};
    std::vector<SoilPt> soil;
    std::vector<int> good;
    std::string soilErr, elevErr;
    std::shared_ptr<ElevationSampler> M, MF;
    double fs = 0, fn = 0, fw = 0, fe = 0;    // fine-terrain box
    std::vector<double> ring;                 // [0] station, then 16 bearings x RING_N

    int classify(double la, double lo, int manual) const {
        double u = (lo - w) / (e - w), v = (n - la) / (n - s);
        if (!mask.empty() && u >= 0 && u < 1 && v >= 0 && v < 1) {
            int t = mask[(size_t)(int)(v * RH) * RW + (int)(u * RW)];
            if (t == 0) return SEA;
            if (t == 2) return LAKE;
        }
        if (manual >= 0) return manual;
        int i = std::min(G - 1, std::max(0, (int)((la - s) / (n - s) * G))), j = std::min(G - 1, std::max(0, (int)(u * G)));
        return lcg[i * G + j];
    }
    double elevAt(double la, double lo) const {
        if (!M) return 0;
        if (MF) {
            double mx = (fe - fw) * 0.01, my = (fn - fs) * 0.01;
            if (la > fs + my && la < fn - my && lo > fw + mx && lo < fe - mx) return MF->at(la, lo);
        }
        return M->at(la, lo);
    }
    double ringMean(double b) const {
        auto m = [&](int k) { double sm = 0; for (int i = 0; i < RING_N; i++) sm += ring[1 + k * RING_N + i]; return sm / RING_N; };
        double x = wrap360(b) / 22.5, fl = std::floor(x), f = x - fl;
        int i = (int)fl % 16;
        return m(i) * (1 - f) + m((i + 1) % 16) * f;
    }
};

std::mutex g_soilMu;
std::map<std::string, std::vector<SoilPt>> g_soilCache;

bool fetchSoil(double s, double n, double w, double e, std::vector<SoilPt>& out, std::string& err) {
    std::string key = fmt("%.2f,%.2f,%.2f,%.2f", s, n, w, e);
    {
        std::lock_guard<std::mutex> lk(g_soilMu);
        auto it = g_soilCache.find(key);
        if (it != g_soilCache.end()) { out = it->second; return true; }
    }
    const int N = 6;
    std::vector<double> la, lo;
    std::string ls, os;
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            std::string a = fmt("%.3f", s + (n - s) * (i + .5) / N), b = fmt("%.3f", w + (e - w) * (j + .5) / N);
            la.push_back(std::atof(a.c_str())); lo.push_back(std::atof(b.c_str()));
            ls += (ls.empty() ? "" : ",") + a; os += (os.empty() ? "" : ",") + b;
        }
    auto r = platform::httpGet("https://api.open-meteo.com/v1/forecast?latitude=" + ls + "&longitude=" + os +
                               "&current=soil_moisture_3_to_9cm,soil_temperature_0cm,snow_depth");
    if (!r.ok()) { err = r.error.empty() ? fmt("HTTP %d", r.status) : r.error; return false; }
    json j = json::parse(r.body, nullptr, false);
    if (j.is_discarded()) { err = "bad reply"; return false; }
    if (!j.is_array()) j = json::array({j});
    out.clear();
    for (size_t i = 0; i < j.size() && i < la.size(); i++) {
        SoilPt p; p.lat = la[i]; p.lon = lo[i];
        if (j[i].contains("current") && j[i]["current"].is_object()) {
            const json& c = j[i]["current"];
            auto num = [&](const char* k) { return c.contains(k) && c[k].is_number() ? c[k].get<double>() : NAN; };
            p.m = num("soil_moisture_3_to_9cm"); p.t = num("soil_temperature_0cm"); p.snow = num("snow_depth");
            if (c.contains("time") && c["time"].is_string()) p.time = c["time"].get<std::string>();
        }
        out.push_back(p);
    }
    std::lock_guard<std::mutex> lk(g_soilMu);
    g_soilCache[key] = out;
    return true;
}

int tileCount(double w, double e, double s, double n, int z) {
    return ((int)std::floor(lonToX(e, z) / 256) - (int)std::floor(lonToX(w, z) / 256) + 1) *
           ((int)std::floor(latToY(s, z) / 256) - (int)std::floor(latToY(n, z) / 256) + 1);
}

std::shared_ptr<Area> prepareArea(double lat, double lon, double R, const std::function<void(std::string)>& status) {
    auto A = std::make_shared<Area>();
    A->lat = lat; A->lon = lon; A->R = R;
    double dLat = R / 111.2 * 1.05, dLon = R / (111.2 * std::max(0.05, std::cos(lat * D2R))) * 1.05;
    A->s = std::max(-85.0, lat - dLat); A->n = std::min(85.0, lat + dLat); A->w = lon - dLon; A->e = lon + dLon;
    A->RW = 600;
    A->RH = (int)std::lround(600 * std::min(2.0, (A->n - A->s) / (A->e - A->w) / std::cos(lat * D2R)));
    if (A->RH <= 0) A->RH = 600;
    // coast and lakes (Natural Earth 1:50m, built in)
    A->mask.assign((size_t)A->RW * A->RH, 0);
    rasterize(land50m(), A->w, A->e, A->s, A->n, A->RW, A->RH, 1, A->mask);
    rasterize(lakes50m(), A->w, A->e, A->s, A->n, A->RW, A->RH, 2, A->mask);
    // soil
    status("Fetching soil moisture...");
    std::string err;
    if (!fetchSoil(A->s, A->n, A->w, A->e, A->soil, err)) A->soilErr = "Soil data unavailable (" + err + "); medium ground assumed.";
    for (int i = 0; i < (int)A->soil.size(); i++) if (std::isfinite(A->soil[i].m) && A->soil[i].m > 0.02) A->good.push_back(i);
    const int G = Area::G;
    for (int i = 0; i < G; i++)
        for (int j = 0; j < G; j++) {
            double la = A->s + (A->n - A->s) * (i + .5) / G, lo = A->w + (A->e - A->w) * (j + .5) / G;
            double sw = 0, sm = 0, stt = 0;
            for (int k : A->good) {
                const SoilPt& p = A->soil[k];
                double wt = 1 / std::pow(std::max(1.0, std::pow(p.lat - la, 2) + std::pow((p.lon - lo) * std::cos(la * D2R), 2)), 1.5);
                sw += wt; sm += wt * p.m; stt += wt * (std::isfinite(p.t) ? p.t : 5);
            }
            A->lcg[i * G + j] = (uint8_t)(sw ? moistureClass(sm / sw, stt / sw, true) : 2);
        }
    // terrain: ~1 km over the area, ~60 m within ~20 km of the station
    status("Downloading terrain...");
    int z = 10;
    while (z > 3 && tileCount(A->w, A->e, A->s, A->n, z) > 30) z--;
    double fl = 0.2, fo = 0.2 / std::max(0.1, std::cos(lat * D2R));
    A->fs = lat - fl; A->fn = lat + fl; A->fw = lon - fo; A->fe = lon + fo;
    auto M = std::make_shared<ElevationSampler>(), MF = std::make_shared<ElevationSampler>();
    std::string e1, e2;
    if (M->loadBox(z, A->w, A->e, A->s, A->n, e1) && MF->loadBox(11, A->fw, A->fe, A->fs, A->fn, e2)) {
        A->M = M; A->MF = MF;
        A->ring.assign(1 + 16 * RING_N, 0);
        A->ring[0] = MF->at(lat, lon);
        for (int b = 0; b < 16; b++)
            for (int i = 0; i < RING_N; i++) {
                LatLon p = destPoint(lat, lon, b * 22.5, RING_KM[i]);
                A->ring[1 + b * RING_N + i] = MF->at(p.lat, p.lon);
            }
    } else {
        A->elevErr = "Elevation data unavailable (" + (e1.empty() ? e2 : e1) + "); terrain ignored.";
    }
    return A;
}

// ---- field tables (cached) ----
std::mutex g_tabMu;
std::map<std::string, std::shared_ptr<const FieldTable>> g_tabs;
std::shared_ptr<const FieldTable> table(double f, int c, double dmax) {
    std::string k = fmt("%g|%d|%g", f, c, dmax);
    {
        std::lock_guard<std::mutex> lk(g_tabMu);
        auto it = g_tabs.find(k);
        if (it != g_tabs.end()) return it->second;
    }
    auto t = std::make_shared<const FieldTable>(f, CLASSES[c].sigma, CLASSES[c].epsr, dmax);
    std::lock_guard<std::mutex> lk(g_tabMu);
    if (g_tabs.size() > 200) g_tabs.clear();
    g_tabs[k] = t;
    return t;
}

struct Inputs {
    LatLon S; double R = 400; int band = 1; double fMHz = 3.7;
    double pwr = 100, coax = 1, tah = 5, rah = 2, selev = NAN;
    bool terrain = true;
    int txAnt = 0, rxAnt = 0, soil = -1, noise = 1, mode = 0;
};

struct Terrain {
    bool on = false; double f = 0, lam = 0, zs = 0, ht = 0, hr = 0; int cTx = 2;
    double meanHtx = 0, zsAuto = NAN, ringAvg = NAN;
};

Terrain terrainCtx(const Area& A, const Inputs& in, double f) {
    Terrain T;
    T.on = in.terrain && A.M != nullptr;
    T.f = f; T.lam = 299.792458 / f;
    T.zs = !T.on ? 0 : (std::isfinite(in.selev) ? in.selev : A.ring[0]);
    T.ht = std::max(0.0, in.tah); T.hr = std::max(0.0, in.rah);
    T.cTx = A.classify(in.S.lat + 0.0001, in.S.lon, in.soil);
    double sumH = 0;
    for (int b = 0; b < 16; b++) sumH += T.on ? std::max(T.ht, T.ht + T.zs - A.ringMean(b * 22.5)) : T.ht;
    T.meanHtx = sumH / 16;
    if (!A.ring.empty()) {
        T.zsAuto = A.ring[0];
        double s = 0; for (int b = 0; b < 16; b++) s += A.ringMean(b * 22.5);
        T.ringAvg = s / 16;
    }
    return T;
}

struct PathOut { double e = 0, htx = 0, hrx = 0, gT = 0, gR = 0, tl = 0, zr = 0; double mix[7] = {0}; };
using Tabs = std::array<std::shared_ptr<const FieldTable>, 7>;

PathOut pathField(const Area& A, const LatLon& S, double lat, double lon, double d, const Tabs& tabs, int manual, bool fine,
                  const Terrain& T, std::vector<double>& PD, std::vector<double>& PZ) {
    int n = std::max(6, std::min(fine ? 400 : 90, (int)std::ceil(d / (fine ? 1 : 4))));
    double step = d / n, dl = std::fmod(lon - S.lon + 540, 360.0) - 180;
    if (dl < -180) dl += 360;
    PD.resize(n); PZ.resize(n);
    PathOut o;
    std::vector<Segment> segs;
    int cur = -1; double len = 0;
    for (int i = 0; i < n; i++) {
        double f = (i + .5) / n, la = S.lat + (lat - S.lat) * f, lo = S.lon + dl * f;
        int c = A.classify(la, lo, manual);
        o.mix[c] += step;
        if (T.on) { PD[i] = f * d; PZ[i] = A.elevAt(la, lo); }
        if (c == cur) len += step;
        else { if (cur >= 0) segs.push_back({tabs[cur].get(), len}); cur = c; len = step; }
    }
    segs.push_back({tabs[cur].get(), len});
    double e = millington(segs);
    double htx = T.ht, hrx = T.hr, tl = 0, zr = 0;
    if (T.on) {
        zr = A.elevAt(lat, lon);
        htx = std::max(T.ht, T.ht + T.zs - A.ringMean(brg(S.lat, S.lon, lat, lon)));
        double sm = 0; int c = 0;
        for (double k : RING_KM) {
            if (k >= d) break;
            double f = 1 - k / d;
            sm += A.elevAt(S.lat + (lat - S.lat) * f, S.lon + dl * f); c++;
        }
        if (c) hrx = std::max(T.hr, T.hr + zr - sm / c);
        if (d > 1) tl = terrainLossDb(d, PD.data(), PZ.data(), n, T.zs, zr, T.ht, T.hr, T.lam);
    }
    o.gT = heightGainDb(T.f, CLASSES[T.cTx].sigma, CLASSES[T.cTx].epsr, htx);
    o.gR = heightGainDb(T.f, CLASSES[cur].sigma, CLASSES[cur].epsr, hrx);
    o.e = e + o.gT + o.gR - tl; o.htx = htx; o.hrx = hrx; o.tl = tl; o.zr = zr;
    return o;
}

// ---- contour lines (marching squares, joined into polylines) ----
using Pt = std::pair<double, double>;
std::vector<std::vector<Pt>> contourLines(const std::vector<float>& v, int NX, int NY, double thr) {
    int PW = NX + 2, PH = NY + 2;
    auto val = [&](int i, int j) -> double {   // padded; outside = far below every level
        if (i < 1 || j < 1 || i > NX || j > NY) return -1e9;
        double x = v[(size_t)(j - 1) * NX + (i - 1)];
        return std::isfinite(x) ? x : -1e9;
    };
    std::unordered_map<int64_t, Pt> epos;
    std::unordered_map<int64_t, std::array<int, 2>> eseg;
    std::vector<std::array<int64_t, 2>> segs;
    auto hEdge = [&](int i, int j) { return ((int64_t)j * PW + i) * 2; };
    auto vEdge = [&](int i, int j) { return ((int64_t)j * PW + i) * 2 + 1; };
    auto interp = [&](double a, double b) { double t = (thr - a) / (b - a); return clampd(t, 0, 1); };
    auto point = [&](int64_t id, int i, int j, bool horiz) {
        if (epos.count(id)) return;
        // padded index i -> grid x = i - 0.5 (value centred in its cell)
        if (horiz) { double t = interp(val(i, j), val(i + 1, j)); epos[id] = {i - 0.5 + t, j - 0.5}; }
        else { double t = interp(val(i, j), val(i, j + 1)); epos[id] = {i - 0.5, j - 0.5 + t}; }
    };
    auto add = [&](int64_t a, int64_t b) {
        int k = (int)segs.size();
        segs.push_back({a, b});
        for (int64_t id : {a, b}) {
            auto it = eseg.find(id);
            if (it == eseg.end()) eseg[id] = {k, -1};
            else it->second[1] = k;
        }
    };
    for (int j = 0; j < PH - 1; j++)
        for (int i = 0; i < PW - 1; i++) {
            int c = (val(i, j) >= thr ? 8 : 0) | (val(i + 1, j) >= thr ? 4 : 0) | (val(i + 1, j + 1) >= thr ? 2 : 0) | (val(i, j + 1) >= thr ? 1 : 0);
            if (c == 0 || c == 15) continue;
            int64_t T = hEdge(i, j), B = hEdge(i, j + 1), L = vEdge(i, j), Rr = vEdge(i + 1, j);
            auto need = [&](int64_t id) {
                if (id == T) point(T, i, j, true); else if (id == B) point(B, i, j + 1, true);
                else if (id == L) point(L, i, j, false); else point(Rr, i + 1, j, false);
            };
            auto seg = [&](int64_t a, int64_t b) { need(a); need(b); add(a, b); };
            switch (c) {
                case 1: case 14: seg(L, B); break;
                case 2: case 13: seg(B, Rr); break;
                case 4: case 11: seg(T, Rr); break;
                case 8: case 7: seg(T, L); break;
                case 3: case 12: seg(L, Rr); break;
                case 6: case 9: seg(T, B); break;
                case 5: seg(T, Rr); seg(L, B); break;
                case 10: seg(T, L); seg(B, Rr); break;
            }
        }
    std::vector<char> used(segs.size(), 0);
    std::vector<std::vector<Pt>> out;
    auto other = [&](int64_t id, int not_k) {
        auto& p = eseg[id];
        if (p[0] >= 0 && p[0] != not_k && !used[p[0]]) return p[0];
        if (p[1] >= 0 && p[1] != not_k && !used[p[1]]) return p[1];
        return -1;
    };
    for (int s0 = 0; s0 < (int)segs.size(); s0++) {
        if (used[s0]) continue;
        used[s0] = 1;
        std::vector<int64_t> fwd{segs[s0][0], segs[s0][1]}, back;
        for (int dir = 0; dir < 2; dir++) {
            std::vector<int64_t>& chain = dir == 0 ? fwd : back;
            int64_t end = dir == 0 ? segs[s0][1] : segs[s0][0];
            int k = s0;
            while (true) {
                int nk = other(end, k);
                if (nk < 0) break;
                used[nk] = 1;
                int64_t nx = segs[nk][0] == end ? segs[nk][1] : segs[nk][0];
                chain.push_back(nx);
                end = nx; k = nk;
            }
        }
        std::vector<Pt> line;
        for (auto it = back.rbegin(); it != back.rend(); ++it) line.push_back(epos[*it]);
        for (int64_t id : fwd) line.push_back(epos[id]);
        out.push_back(std::move(line));
    }
    return out;
}

// ---- one finished computation ----
struct IsoLine { double level; std::vector<LatLon> pts; };
struct Label { LatLon p; std::string t; };
struct Series { std::string band; double f; std::vector<Pt> pts; };

struct Result {
    Inputs in;
    double f = 0; int manual = -1;
    Tabs tabs;
    Budget bud{};
    Terrain T;
    int NX = 0, NY = 0;
    std::vector<uint8_t> rgba;          // heat map (alpha 255; drawn translucent)
    std::vector<IsoLine> iso;
    std::vector<std::vector<LatLon>> edge;
    std::vector<Label> labels;
    std::vector<Series> chart;
    std::string chartSub;
    std::vector<std::pair<std::string, std::string>> cond;
    std::vector<std::string> errs;
};

std::shared_ptr<Result> compute(const Area& A, const Inputs& in) {
    auto r = std::make_shared<Result>();
    r->in = in;
    double f = in.fMHz;
    r->f = f; r->manual = in.soil;
    double R = in.R, dmax = std::ceil(R * 1.5 + 20);
    for (int c = 0; c < 7; c++) r->tabs[c] = table(f, c, dmax);
    r->bud = budget(f, in.pwr, in.coax, in.txAnt, in.rxAnt, in.noise, in.mode);
    r->T = terrainCtx(A, in, f);
    const LatLon S = in.S;
    // raster in web-mercator so the image lines up with the map
    double yn = ui::mercY(A.n), ys = ui::mercY(A.s);
    int NX = 170, NY = std::max(60, std::min(340, (int)std::lround(NX * (ys - yn) / ((A.e - A.w) / 360))));
    r->NX = NX; r->NY = NY;
    std::vector<float> val((size_t)NX * NY), snr((size_t)NX * NY);
    int nth = std::max(1, std::min(8, (int)std::thread::hardware_concurrency()));
    std::vector<std::thread> th;
    for (int t = 0; t < nth; t++)
        th.emplace_back([&, t] {
            std::vector<double> PD, PZ;
            for (int row = t; row < NY; row += nth) {
                double lat = ui::mercLat(yn + (row + .5) / NY * (ys - yn));
                for (int c = 0; c < NX; c++) {
                    double lon = A.w + (c + .5) / NX * (A.e - A.w);
                    double d = hav(S.lat, S.lon, lat, lon);
                    size_t i = (size_t)row * NX + c;
                    if (d > R) { val[i] = NAN; snr[i] = -99; continue; }
                    double e = pathField(A, S, lat, lon, std::max(d, 0.3), r->tabs, r->manual, false, r->T, PD, PZ).e;
                    double dbm = e + r->bud.k + r->bud.rx;
                    val[i] = (float)sOf(dbm);
                    snr[i] = (float)(dbm - r->bud.rx - r->bud.N);
                }
            }
        });
    for (auto& x : th) x.join();
    r->rgba.assign((size_t)NX * NY * 4, 0);
    for (size_t i = 0; i < val.size(); i++) {
        float v = val[i];
        if (!(v >= 0.5f)) continue;
        ImU32 c = sCol(v);
        r->rgba[i * 4] = c & 0xFF; r->rgba[i * 4 + 1] = (c >> 8) & 0xFF; r->rgba[i * 4 + 2] = (c >> 16) & 0xFF; r->rgba[i * 4 + 3] = 255;
    }
    auto toLL = [&](const Pt& p) { return LatLon{ui::mercLat(yn + p.second / NY * (ys - yn)), A.w + p.first / NX * (A.e - A.w)}; };
    std::vector<float> v2(val);
    for (auto& x : v2) if (!std::isfinite(x)) x = -5;
    for (double lv : LEVELS) {
        for (auto& line : contourLines(v2, NX, NY, lv)) {
            if (line.size() < 8) continue;
            IsoLine il{lv, {}};
            for (auto& p : line) il.pts.push_back(toLL(p));
            for (double b : {135.0, 315.0}) {
                int k = 0; double bd = 1e9;
                for (int i = 0; i < (int)il.pts.size(); i++) {
                    double a = std::fabs(std::fmod(brg(S.lat, S.lon, il.pts[i].lat, il.pts[i].lon) - b + 540, 360.0) - 180);
                    if (a < bd) { bd = a; k = i; }
                }
                if (bd < 25) r->labels.push_back({il.pts[k], lvName(lv)});
            }
            r->iso.push_back(std::move(il));
        }
    }
    for (auto& line : contourLines(snr, NX, NY, r->bud.thr)) {
        if (line.size() < 8) continue;
        std::vector<LatLon> ll;
        for (auto& p : line) ll.push_back(toLL(p));
        r->edge.push_back(std::move(ll));
    }
    // chart: S vs distance, all bands, uniform ground of the station's type, no hills
    int c0 = in.soil >= 0 ? in.soil : A.classify(S.lat + 0.0001, S.lon, -1);
    int cHome = c0 >= 5 ? 2 : c0;
    const GroundClass& G = CLASSES[cHome];
    std::string cn = G.name; for (auto& ch : cn) ch = (char)std::tolower((unsigned char)ch);
    r->chartSub = fmt("Over uniform %s (\xCF\x83 %g S/m, \xCE\xB5r %g), the ground at your station, with your power and antennas, TX %s above surrounding terrain%s, RX %s, no hills. Selected band in bold.",
                      cn.c_str(), G.sigma, G.epsr, ui::fmtHeight(r->T.meanHtx).c_str(), r->T.on ? " (average)" : "", ui::fmtHeight(r->T.hr).c_str());
    for (int bi = 0; bi < 11; bi++) {
        const GwBand& b = GW_BANDS[bi];
        double bf = bi == GW_AM ? (in.band == GW_AM ? in.fMHz : b.mhz) : b.mhz;
        auto t = table(bf, cHome, dmax);
        Budget bd = budget(bf, in.pwr, in.coax, in.txAnt, in.rxAnt, in.noise, in.mode);
        double hg = heightGainDb(bf, G.sigma, G.epsr, r->T.meanHtx) + heightGainDb(bf, G.sigma, G.epsr, r->T.hr);
        Series s{bi == GW_AM ? std::string("AM") : std::string(b.name) + " m", bf, {}};
        for (int i = 1; i <= 60; i++) { double d = R * i / 60; s.pts.push_back({d, sOf(t->at(d) + bd.k + bd.rx + hg)}); }
        r->chart.push_back(std::move(s));
    }
    // inputs pulled from the web
    const SoilPt* home = nullptr;
    for (int k : A.good) if (!home || hav(S.lat, S.lon, A.soil[k].lat, A.soil[k].lon) < hav(S.lat, S.lon, home->lat, home->lon)) home = &A.soil[k];
    long w = 0, l = 0, s = 0;
    for (uint8_t v : A.mask) (v == 1 ? l : v == 2 ? w : s)++;
    double tot = std::max(1L, w + l + s);
    int cH = in.soil >= 0 ? in.soil : A.classify(S.lat + 0.0001, S.lon, -1);
    const Budget& bud = r->bud;
    auto& C = r->cond;
    C.push_back({"Soil moisture near station (3-9 cm)", home ? fmt("%.3f m\xC2\xB3/m\xC2\xB3", home->m) : "-"});
    C.push_back({"Soil temperature near station", home && std::isfinite(home->t) ? fmt("%.1f \xC2\xB0""C%s", home->t, home->t < -1 ? " (frozen)" : "") : "-"});
    C.push_back({"Snow depth near station", home && std::isfinite(home->snow) ? (ui::imperial() ? fmt("%.0f in", home->snow * 39.37) : fmt("%.0f cm", home->snow * 100)) : "-"});
    C.push_back({"Ground used at station", fmt("%s, \xCF\x83 %g S/m, \xCE\xB5r %g%s", CLASSES[cH].name, CLASSES[cH].sigma, CLASSES[cH].epsr, in.soil >= 0 ? " (manual)" : "")});
    C.push_back({"Soil samples in area", A.soil.empty() ? "-" : fmt("%d land / %d points", (int)A.good.size(), (int)A.soil.size())});
    C.push_back({"Map area: land / lake / sea", fmt("%.0f%% / %.0f%% / %.0f%%", l / tot * 100, w / tot * 100, s / tot * 100)});
    C.push_back({"Station ground elevation", std::isfinite(r->T.zsAuto) ? ui::fmtHeight(r->T.zsAuto) + (std::isfinite(in.selev) ? " (using " + ui::fmtHeight(r->T.zs) + " entered)" : "") : "-"});
    C.push_back({ui::imperial() ? "Mean terrain 2-9 mi around station" : "Mean terrain 3-15 km around station", std::isfinite(r->T.ringAvg) ? ui::fmtHeight(r->T.ringAvg) : "-"});
    C.push_back({"TX effective height (average of 16 bearings)", ui::fmtHeight(r->T.meanHtx) + (r->T.on ? "" : " (terrain off)")});
    C.push_back({"Elevation resolution", A.M ? "~" + ui::fmtHeight(40075016 * std::cos(S.lat * D2R) / (256 * std::pow(2, A.M->zoom()))) + " over map, ~" +
                                                  ui::fmtHeight(40075016 * std::cos(S.lat * D2R) / (256 * std::pow(2, A.MF->zoom()))) + " near station" : "-"});
    std::string nz = NOISE_ENV[in.noise].name; for (auto& ch : nz) ch = (char)std::tolower((unsigned char)ch);
    C.push_back({"Man-made noise Fam (" + nz + ")", fmt("%.1f dB", bud.fam)});
    C.push_back({"Noise floor at your receiver", sTxt(bud.N + bud.rx) + fmt(" (%.0f dBm in %g Hz)", bud.N + bud.rx, GW_MODES[in.mode].bw)});
    C.push_back({"Data time (UTC)", home && !home->time.empty() ? home->time : "-"});
    for (const std::string* e : {&A.soilErr, &A.elevErr}) if (!e->empty()) r->errs.push_back(*e);
    return r;
}

// ---- the tab ----
class GroundWaveTab : public Tab {
public:
    GroundWaveTab() : map_(ui::withTopoMaps({&ui::TILE_ESRI, &ui::TILE_OSM, &ui::TILE_TOPO})) { map_.setView(42.5, -82.9, 7); }
    ~GroundWaveTab() override { ui::deleteTexture(tex_); }
    const char* title() const override { return "  Ground wave  "; }
    const char* key() const override { return "groundwave"; }
    void draw() override;
    void loadState(const json& j) override;
    json saveState() const override;
    bool animating() const override { return busy_ || pendingRun_ > 0; }

private:
    char grid_[32] = "EN82nm", selev_[32] = "";
    int band_ = 1, disp_ = 2, range_ = 2;
    double pwr_ = 100, coax_ = 1, tah_ = 5, rah_ = 2, amKhz_ = 1000;
    bool terrain_ = true, showGrid_ = true, full_ = false;
    int txAnt_ = 0, rxAnt_ = 0, soil_ = -1, noise_ = 1, mode_ = 0;

    std::string gridErr_, status_;
    bool busy_ = false, first_ = true, fitPending_ = false;
    double pendingRun_ = 0;
    std::atomic<int> gen_{0};
    std::shared_ptr<Area> area_;
    std::shared_ptr<Result> res_;
    unsigned tex_ = 0;
    ui::TileMap map_;
    ui::SetupStore setups_{"groundwave", "name, e.g. Home 80 m"};

    void run();
    bool lastImp_ = ui::imperial();
    void later() { pendingRun_ = ImGui::GetTime() + 0.25; markStateDirty(); }
    void changed() { markStateDirty(); run(); }
    Inputs inputs() const;
    void drawControls();
    void drawMap(ImVec2 size);
    void drawChart(ImVec2 size);
    void drawCond();
};

void GroundWaveTab::loadState(const json& j) {
    if (!j.is_object()) return;
    auto str = [&](const char* k, char* buf, size_t n) { if (j.contains(k) && j[k].is_string()) std::snprintf(buf, n, "%s", j[k].get<std::string>().c_str()); };
    str("grid", grid_, sizeof grid_); str("selev", selev_, sizeof selev_);
    {   // stored in metres; shown in the chosen units
        char* end = nullptr; double v = std::strtod(selev_, &end);
        if (selev_[0] && end && *end == 0 && std::isfinite(v)) std::snprintf(selev_, sizeof selev_, "%.0f", ui::mToH(v));
        lastImp_ = ui::imperial();
    }
    auto idx = [&](const char* k, int& v, int n) { if (j.contains(k) && j[k].is_number_integer()) v = std::max(0, std::min(n - 1, j[k].get<int>())); };
    idx("band", band_, 11); idx("disp", disp_, 3); idx("range", range_, 5); idx("txant", txAnt_, 5); idx("rxant", rxAnt_, 5);
    idx("noise", noise_, 4); idx("mode", mode_, 5);
    if (j.contains("soil") && j["soil"].is_number_integer()) soil_ = std::max(-1, std::min(4, j["soil"].get<int>()));
    amKhz_ = clampd(j.value("amKhz", amKhz_), 530, 1700); pwr_ = j.value("pwr", pwr_); coax_ = j.value("coax", coax_); tah_ = j.value("tah", tah_); rah_ = j.value("rah", rah_);
    terrain_ = j.value("terrain", terrain_); showGrid_ = j.value("showgrid", showGrid_); full_ = j.value("full", full_);
    map_.sourceIndex = std::max(0, std::min(7, j.value("layer", 0)));
}
json GroundWaveTab::saveState() const {
    std::string se;
    { char* end = nullptr; double v = std::strtod(selev_, &end); if (selev_[0] && end && *end == 0 && std::isfinite(v)) se = fmt("%.0f", ui::hToM(v)); }
    return {{"grid", grid_}, {"selev", se}, {"band", band_}, {"amKhz", amKhz_}, {"disp", disp_}, {"range", range_}, {"txant", txAnt_}, {"rxant", rxAnt_},
            {"noise", noise_}, {"mode", mode_}, {"soil", soil_}, {"pwr", pwr_}, {"coax", coax_}, {"tah", tah_}, {"rah", rah_},
            {"terrain", terrain_}, {"showgrid", showGrid_}, {"full", full_}, {"layer", map_.sourceIndex}};
}

Inputs GroundWaveTab::inputs() const {
    Inputs in;
    in.R = RANGES[range_]; in.band = band_;
    in.fMHz = band_ == GW_AM ? clampd(amKhz_, 530, 1700) / 1000 : GW_BANDS[band_].mhz;
    in.pwr = std::max(0.01, pwr_ > 0 ? pwr_ : 100); in.coax = std::max(0.0, coax_);
    in.tah = std::max(0.0, tah_); in.rah = std::max(0.0, rah_);
    std::string se = selev_;
    char* end = nullptr;
    double v = std::strtod(se.c_str(), &end);
    in.selev = (!se.empty() && end && *end == 0 && std::isfinite(v)) ? ui::hToM(v) : NAN;   // typed in the chosen units
    in.terrain = terrain_; in.txAnt = txAnt_; in.rxAnt = rxAnt_; in.soil = soil_; in.noise = noise_; in.mode = mode_;
    return in;
}

void GroundWaveTab::run() {
    pendingRun_ = 0;
    auto ll = gridToLL(grid_);
    if (!ll) { gridErr_ = "Not a valid grid square (e.g. EN82nm)."; return; }
    gridErr_.clear();
    Inputs in = inputs();
    in.S = *ll;
    int g = ++gen_;
    busy_ = true;
    status_ = "Fetching ground data...";
    auto area = area_;
    runAsync([this, g, in, area]() mutable {
        bool fresh = false;
        if (!area || area->lat != in.S.lat || area->lon != in.S.lon || area->R != in.R) {
            area = prepareArea(in.S.lat, in.S.lon, in.R, [this, g](std::string m) { postToMain([this, g, m] { if (g == gen_) status_ = m; }); });
            fresh = true;
        }
        if (g != gen_) return;
        postToMain([this, g] { if (g == gen_) status_ = "Computing ground wave..."; });
        auto res = compute(*area, in);
        postToMain([this, g, area, res, fresh] {
            if (g != gen_) return;
            area_ = area;
            res_ = res;
            ui::deleteTexture(tex_);
            tex_ = ui::createTexture(res->rgba.data(), res->NX, res->NY, true);
            res->rgba.clear(); res->rgba.shrink_to_fit();
            if (fresh) fitPending_ = true;
            busy_ = false;
            status_.clear();
        });
    });
}

void GroundWaveTab::drawControls() {
    auto label = [](const char* t) { ImGui::PushFont(ui::fonts().bold); ImGui::TextUnformatted(t); ImGui::PopFont(); };
    auto hint = [](const std::string& t) { ImGui::PushFont(ui::fonts().small); ui::wrappedMuted(t.c_str()); ImGui::PopFont(); };
    label("Saved setups");
    setups_.draw([this] { return saveState(); }, [this](const json& j) { loadState(j); changed(); });
    ImGui::Separator();
    ImGui::Spacing();
    label("Station grid square");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##grid", grid_, sizeof grid_, ImGuiInputTextFlags_EnterReturnsTrue)) changed();
    else if (ImGui::IsItemDeactivatedAfterEdit()) changed();
    if (!gridErr_.empty()) ui::coloredText(RED, "%s", gridErr_.c_str());
    else if (res_) hint(fmt("%.3f\xC2\xB0, %.3f\xC2\xB0 - click the map to move the station.", res_->in.S.lat, res_->in.S.lon));
    else hint("Or click the map to move the station.");
    ImGui::Spacing();

    label("Band");
    float bw = (ImGui::GetContentRegionAvail().x - 4 * ImGui::GetStyle().ItemSpacing.x) / 5;
    for (int i = 0; i < 10; i++) {
        if (i % 5) ImGui::SameLine();
        bool sel = i == band_;
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(fmt("%s m##b%d", GW_BANDS[i].name, i).c_str(), ImVec2(bw, 0)) && !sel) { band_ = i; changed(); }
        if (sel) ImGui::PopStyleColor();
    }
    {
        bool sel = band_ == GW_AM;
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button("AM broadcast", ImVec2(bw * 2 + ImGui::GetStyle().ItemSpacing.x, 0)) && !sel) { band_ = GW_AM; changed(); }
        if (sel) ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(bw * 1.6f);
        if (ImGui::InputDouble("##amkhz", &amKhz_, 10, 100, "%.0f")) {
            amKhz_ = clampd(amKhz_, 530, 1700);
            if (band_ != GW_AM) band_ = GW_AM;
            later();
        }
        ImGui::SameLine(); ImGui::TextUnformatted("kHz");
        if (sel) { ImGui::PushFont(ui::fonts().small); ui::wrappedMuted(ui::imperial() ? "AM broadcast: 530-1700 kHz. At night sky wave also arrives beyond ~90 mi and is not shown here."
                                                                                          : "AM broadcast: 530-1700 kHz. At night sky wave also arrives beyond ~150 km and is not shown here."); ImGui::PopFont(); }
    }
    ImGui::Spacing();

    auto pair = [&](const char* id, auto left, auto right) {
        if (ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn(); left();
            ImGui::TableNextColumn(); right();
            ImGui::EndTable();
        }
    };
    auto num = [&](const char* lab, const char* id, double& v, const char* f) {
        label(lab);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputDouble(id, &v, 0, 0, f)) later();
    };
    pair("##p1", [&] { num("TX power (W)", "##pwr", pwr_, "%g"); }, [&] { num("Feedline loss (dB)", "##coax", coax_, "%g"); });
    auto numH = [&](const char* lab, const char* id, double& vm) {   // stored in metres, shown in the chosen units
        label(fmt("%s (%s)", lab, ui::heightUnit()).c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        double v = std::round(ui::mToH(vm) * 10) / 10;
        if (ImGui::InputDouble(id, &v, 0, 0, "%g")) { vm = ui::hToM(v); later(); }
    };
    pair("##p2", [&] { numH("TX ant. height", "##tah", tah_); }, [&] { numH("RX ant. height", "##rah", rah_); });
    pair("##p3",
         [&] {
             label(ui::imperial() ? "Station elev. (ft)" : "Station elev. (m)");
             ImGui::SetNextItemWidth(-FLT_MIN);
             if (ImGui::InputTextWithHint("##selev", "auto", selev_, sizeof selev_, ImGuiInputTextFlags_CharsScientific)) later();
         },
         [&] {
             label("Terrain");
             if (ImGui::Checkbox("Include hills", &terrain_)) changed();
         });
    hint("Heights are above the ground at each antenna. Leave elevation blank to use the online elevation model.");
    ImGui::Spacing();

    auto combo = [&](const char* lab, const char* id, int& v, int n, auto name, int first = 0) {
        label(lab);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo(id, name(v).c_str())) {
            for (int i = first; i < n; i++)
                if (ImGui::Selectable(name(i).c_str(), i == v) && i != v) { v = i; changed(); }
            ImGui::EndCombo();
        }
    };
    auto antName = [](int i) { return std::string(ANTENNAS[i].name); };
    combo("TX antenna", "##txant", txAnt_, 5, antName);
    combo("RX antenna", "##rxant", rxAnt_, 5, antName);
    combo("Ground constants", "##soil", soil_, 5, [](int i) {
        return i < 0 ? std::string("Auto - live data") : fmt("%s (\xCF\x83 %g S/m, \xCE\xB5r %g)", CLASSES[i].name, CLASSES[i].sigma, CLASSES[i].epsr);
    }, -1);
    hint("Auto uses live soil moisture and frost, plus coastline and lake outlines.");
    pair("##p4", [&] { combo("Noise site", "##noise", noise_, 4, [](int i) { return std::string(NOISE_ENV[i].name); }); },
         [&] { combo("Mode", "##mode", mode_, 5, [](int i) { return std::string(GW_MODES[i].name); }); });
    combo("Map radius", "##range", range_, 5, [](int i) { return ui::fmtDist(RANGES[i]); });
    ImGui::Spacing();

    label("Display");
    const char* dn[3] = {"Heat map", "Isolines", "Both"};
    float dw = (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
    for (int i = 0; i < 3; i++) {
        if (i) ImGui::SameLine();
        bool sel = i == disp_;
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(dn[i], ImVec2(dw, 0))) { disp_ = i; markStateDirty(); }
        if (sel) ImGui::PopStyleColor();
    }
    if (ImGui::Checkbox("Maidenhead grid lines", &showGrid_)) markStateDirty();
}

void GroundWaveTab::drawMap(ImVec2 size) {
    map_.draw("##gwmap", size);
    const Area* A = area_.get();
    if (fitPending_ && A) { map_.fitBounds(A->s, A->w, A->n, A->e, 0.02); fitPending_ = false; }
    ImDrawList* dl = map_.drawList();
    ImVec2 o = map_.origin(), sz = map_.size();
    const Result* r = res_.get();
    if (r && A) {
        if (disp_ != 1 && tex_) map_.image(tex_, A->s, A->w, A->n, A->e, disp_ == 2 ? 140 / 255.0f : 170 / 255.0f);
        if (showGrid_) {
            ImU32 gc = IM_COL32(11, 61, 145, 90);
            for (double lo = std::floor(A->w / 2) * 2; lo <= A->e; lo += 2) map_.polyline({{A->s, lo}, {A->n, lo}}, gc, 1);
            for (double la = std::floor(A->s); la <= A->n; la++) map_.polyline({{la, A->w}, {la, A->e}}, gc, 1);
            ImGui::PushFont(ui::fonts().small);
            for (double lo = std::floor(A->w / 2) * 2; lo < A->e; lo += 2)
                for (double la = std::floor(A->s); la < A->n; la++) {
                    ImVec2 q = map_.toScreenWrapped(la + 1, lo);
                    dl->AddText(ImVec2(q.x + 4, q.y + 2), IM_COL32(11, 61, 145, 200), gridTxt(la + .5, lo + 1).substr(0, 4).c_str());
                }
            ImGui::PopFont();
        }
        if (disp_ != 0)
            for (auto& il : r->iso) map_.polyline(il.pts, disp_ == 2 ? IM_COL32(26, 26, 26, 217) : sCol(il.level, 217), il.level == 9 ? 2.5f : 1.4f);
        for (auto& e : r->edge) map_.polyline(e, RED, 3, true);
        if (disp_ != 0) {
            std::vector<ImVec2> used;
            ImGui::PushFont(ui::fonts().bold);
            for (auto& l : r->labels) {
                ImVec2 p = map_.toScreenWrapped(l.p.lat, l.p.lon);
                bool clash = false;
                for (auto& u : used) if (std::fabs(u.x - p.x) < 40 && std::fabs(u.y - p.y) < 16) { clash = true; break; }
                if (clash) continue;
                used.push_back(p);
                ImVec2 tp(p.x - 14, p.y - 8);
                for (int dx = -2; dx <= 2; dx++)
                    for (int dy = -2; dy <= 2; dy++)
                        if (dx || dy) dl->AddText(ImVec2(tp.x + dx, tp.y + dy), IM_COL32(255, 255, 255, 170), l.t.c_str());
                dl->AddText(tp, IM_COL32(17, 17, 17, 255), l.t.c_str());
            }
            ImGui::PopFont();
        }
        const LatLon& S = r->in.S;
        map_.circleMetres(S, r->in.R * 1000, BLUE, 1, true);
        ImVec2 q = map_.toScreenWrapped(S.lat, S.lon);
        dl->AddCircleFilled(q, 7, RED); dl->AddCircle(q, 7, IM_COL32_WHITE, 0, 2);
    }
    // hover readout (top right, under the layer picker)
    {
        std::vector<std::string> lines; std::string big; bool ok = false;
        if (r && A && map_.hovered) {
            const LatLon& S = r->in.S;
            LatLon h = map_.hoverLL;
            double d = hav(S.lat, S.lon, h.lat, h.lon);
            std::string g = gridTxt(h.lat, h.lon);
            if (d > r->in.R * 1.4) { lines = {g + " - " + ui::fmtDist(d), "Outside the computed area."}; }
            else {
                std::vector<double> PD, PZ;
                PathOut p = pathField(*A, S, h.lat, h.lon, std::max(d, 0.3), r->tabs, r->manual, true, r->T, PD, PZ);
                double dbm = p.e + r->bud.k + r->bud.rx, sn = dbm - r->bud.rx - r->bud.N;
                ok = sn >= r->bud.thr;
                big = sTxt(dbm);
                lines.push_back(fmt("%s - %s - %.0f\xC2\xB0", g.c_str(), ui::fmtDist(d).c_str(), brg(S.lat, S.lon, h.lat, h.lon)));
                lines.push_back(fmt("%.1f dBm - %.1f dB\xC2\xB5V/m - SNR %.0f dB %s", dbm, p.e + 10 * std::log10(r->in.pwr / 1000), sn, ok ? "\xE2\x9C\x93" : "\xE2\x9C\x97"));
                double tot = 0, land = 0, lake = p.mix[LAKE], sea = p.mix[SEA];
                for (int c = 0; c < 7; c++) tot += p.mix[c];
                land = tot - lake - sea;
                std::string mix;
                for (auto [v, n] : std::vector<std::pair<double, const char*>>{{land, "land"}, {lake, "lake"}, {sea, "sea"}})
                    if (v > 0) mix += (mix.empty() ? "" : ", ") + fmt("%.0f%% %s", v / tot * 100, n);
                lines.push_back("Path: " + mix);
                auto sg = [](double v) { return fmt("%s%.1f", v >= 0 ? "+" : "-", std::fabs(v)); };
                if (r->T.on) {
                    lines.push_back(fmt("RX ground %s - eff. height TX %s (%s dB), RX %s (%s dB)", ui::fmtHeight(p.zr).c_str(), ui::fmtHeight(p.htx).c_str(), sg(p.gT).c_str(), ui::fmtHeight(p.hrx).c_str(), sg(p.gR).c_str()));
                    lines.push_back(fmt("Hills -%.1f dB", p.tl));
                } else lines.push_back(fmt("Height gain TX %s dB, RX %s dB - terrain off", sg(p.gT).c_str(), sg(p.gR).c_str()));
            }
        } else lines = {"Move over the map for a reading."};
        ImFont* sm = ui::fonts().small;
        float w = 0, h = 0;
        ImVec2 bs(0, 0);
        if (!big.empty()) { ImGui::PushFont(ui::fonts().title); bs = ImGui::CalcTextSize(big.c_str()); ImGui::PopFont(); bs.y *= 1.3f; }
        w = bs.x; h = bs.y;
        for (auto& l : lines) { ImVec2 t = sm->CalcTextSizeA(sm->FontSize, 1e9f, 0, l.c_str()); w = std::max(w, t.x); h += t.y + 2; }
        float fh = ImGui::GetFrameHeight();
        ImVec2 p(o.x + sz.x - w - 26, o.y + fh + 18);
        dl->AddRectFilled(p, ImVec2(p.x + w + 16, p.y + h + 12), IM_COL32(255, 255, 255, 235), 6);
        dl->AddRect(p, ImVec2(p.x + w + 16, p.y + h + 12), IM_COL32(200, 205, 215, 255), 6);
        float y = p.y + 6;
        if (!big.empty()) {
            ImFont* tf = ui::fonts().title;
            dl->AddText(tf, tf->FontSize * 1.3f, ImVec2(p.x + 8, y), BLUE, big.c_str());
            y += bs.y;
        }
        for (size_t i = 0; i < lines.size(); i++) {
            ImU32 c = (!big.empty() && i >= 2) ? IM_COL32(91, 101, 118, 255) : IM_COL32(17, 23, 34, 255);
            dl->AddText(sm, sm->FontSize, ImVec2(p.x + 8, y), c, lines[i].c_str());
            y += sm->FontSize + 2;
        }
    }
    // legend (bottom left, above the scale bar)
    if (r) {
        ImFont* sm = ui::fonts().small;
        float bwid = 260, lh = sm->FontSize;
        std::string mn = GW_MODES[r->in.mode].name, nn = NOISE_ENV[r->in.noise].name;
        mn = r->in.mode == 3 ? "AM 10 kHz" : r->in.mode == 4 ? "AM 6 kHz" : mn.substr(0, mn.find(" ("));
        for (auto& ch : nn) ch = (char)std::tolower((unsigned char)ch);
        std::string wl = "- - -  " + mn + " workable edge (" + nn + " noise)";
        float boxH = lh * 4 + 14 + 14;
        ImVec2 p(o.x + 10, o.y + sz.y - 40 - boxH);
        dl->AddRectFilled(p, ImVec2(p.x + bwid + 20, p.y + boxH), IM_COL32(255, 255, 255, 230), 6);
        dl->AddText(ui::fonts().bold, ui::fonts().bold->FontSize, ImVec2(p.x + 10, p.y + 5), IM_COL32(17, 23, 34, 255), "Signal at receiver");
        float by = p.y + 8 + lh + 4;
        int nseg = (int)std::ceil(SMAX / 0.25);
        for (int i = 0; i < nseg; i++) {
            float x0 = p.x + 10 + bwid * i / nseg, x1 = p.x + 10 + bwid * (i + 1) / nseg;
            dl->AddRectFilled(ImVec2(x0, by), ImVec2(x1 + 0.5f, by + 14), sCol(i * 0.25));
        }
        const char* labs[5] = {"S1", "S5", "S9", "+20", "+40"};
        for (int i = 0; i < 5; i++) {
            ImVec2 t = sm->CalcTextSizeA(lh, 1e9f, 0, labs[i]);
            float x = p.x + 10 + bwid * i / 4 - (i == 0 ? 0 : i == 4 ? t.x : t.x / 2);
            dl->AddText(sm, lh, ImVec2(x, by + 16), IM_COL32(40, 40, 40, 255), labs[i]);
        }
        dl->AddText(sm, lh, ImVec2(p.x + 10, by + 18 + lh), RED, wl.c_str());
    }
    // status pill
    if (busy_ && !status_.empty()) {
        ImVec2 t = ImGui::CalcTextSize(status_.c_str());
        ImVec2 p(o.x + sz.x / 2 - t.x / 2 - 14, o.y + 10);
        dl->AddRectFilled(p, ImVec2(p.x + t.x + 28, p.y + t.y + 10), BLUE, 20);
        dl->AddText(ImVec2(p.x + 14, p.y + 5), IM_COL32_WHITE, status_.c_str());
    }
    // click to move the station
    if (map_.clicked) {
        std::string g = gridTxt(map_.clickLL.lat, map_.clickLL.lon);
        std::snprintf(grid_, sizeof grid_, "%s", g.c_str());
        changed();
    }
    map_.end();
    // expand / restore button (top left, beside the zoom buttons)
    ImVec2 keep = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(o.x + ImGui::GetFrameHeight() + 16, o.y + 8));
    if (ImGui::Button(full_ ? "Restore map" : "Expand map")) { full_ = !full_; markStateDirty(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", full_ ? "Show the chart and data panels again" : "Let the map fill the tab");
    ImGui::SetCursorScreenPos(keep);
}

void GroundWaveTab::drawChart(ImVec2 size) {
    const Result* r = res_.get();
    ImGui::PushFont(ui::fonts().title);
    ImGui::TextUnformatted("S-meter vs distance, all bands");
    ImGui::PopFont();
    if (!r) { ui::mutedText("Waiting for the first calculation..."); return; }
    ImGui::PushFont(ui::fonts().small);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x);
    ui::wrappedMuted(r->chartSub.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float W = size.x, H = std::max(120.0f, ImGui::GetContentRegionAvail().y - 4);
    ImGui::Dummy(ImVec2(W, H));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float ml = 52, mr = 52, mt = 10, mb = 26;
    double R = r->in.R;
    auto X = [&](double d) { return p0.x + ml + (float)(d / R) * (W - ml - mr); };
    auto Y = [&](double s) { return p0.y + mt + (float)(1 - s / SMAX) * (H - mt - mb); };
    ImU32 line = IM_COL32(60, 70, 90, 255), mute = IM_COL32(154, 166, 184, 255);
    ImFont* sm = ui::fonts().small;
    for (double v : {1.0, 3.0, 5.0, 7.0, 9.0, 9 + 20.0 / 6, SMAX}) {
        dl->AddLine(ImVec2(X(0), Y(v)), ImVec2(X(R), Y(v)), line);
        std::string t = lvName(v);
        ImVec2 ts = sm->CalcTextSizeA(sm->FontSize, 1e9f, 0, t.c_str());
        dl->AddText(sm, sm->FontSize, ImVec2(X(0) - 6 - ts.x, Y(v) - ts.y / 2), mute, t.c_str());
    }
    double RU = ui::kmToU(R);   // axis in the chosen units
    double step = RU <= 70 ? 10 : RU <= 100 ? 20 : RU <= 250 ? 50 : RU <= 450 ? 50 : RU <= 700 ? 100 : 200;
    if (W < 520) step *= 2;
    for (double v = 0; v <= RU + 1e-6; v += step) {
        std::string t = v == 0 ? "0" : fmt("%g %s", v, ui::distUnit());
        ImVec2 ts = sm->CalcTextSizeA(sm->FontSize, 1e9f, 0, t.c_str());
        dl->AddText(sm, sm->FontSize, ImVec2(X(ui::uToKm(v)) - ts.x / 2, p0.y + H - mb + 6), mute, t.c_str());
    }
    struct End { std::string b; bool sel; float x, y; };
    std::vector<End> ends;
    dl->PushClipRect(ImVec2(p0.x, p0.y), ImVec2(p0.x + W, p0.y + H), true);
    ImU32 blue = IM_COL32(127, 168, 255, 140), red = RED;
    for (int pass = 0; pass < 2; pass++)
        for (auto& s : r->chart) {
            bool sel = s.f == r->f;
            if (sel != (pass == 1)) continue;
            std::vector<ImVec2> pts;
            for (auto& q : s.pts) pts.push_back(ImVec2(X(q.first), Y(clampd(q.second, 0, SMAX))));
            dl->AddPolyline(pts.data(), (int)pts.size(), sel ? red : blue, ImDrawFlags_None, sel ? 3.0f : 1.3f);
            const Pt* at = &s.pts.back();
            for (auto& q : s.pts) if (q.second <= 3) { at = &q; break; }
            ends.push_back({s.band, sel, X(at->first), Y(clampd(at->second, 0, SMAX))});
        }
    std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.x < b.x; });
    std::vector<End> placed;
    for (auto& e : ends) {
        bool moved = true;
        while (moved) {
            moved = false;
            for (auto& p : placed) if (std::fabs(p.y - e.y) < 13 && std::fabs(p.x - e.x) < 34) { e.y -= 13; moved = true; }
        }
        placed.push_back(e);
    }
    for (auto& e : placed) {
        std::string t = e.b;
        ImFont* f = e.sel ? ui::fonts().bold : sm;
        dl->AddText(f, sm->FontSize, ImVec2(std::min(X(R) + 4, e.x + 4), e.y - sm->FontSize / 2), e.sel ? red : IM_COL32(127, 168, 255, 255), t.c_str());
    }
    dl->PopClipRect();
}

void GroundWaveTab::drawCond() {
    ImGui::PushFont(ui::fonts().title);
    ImGui::TextUnformatted("Inputs pulled from the web");
    ImGui::PopFont();
    const Result* r = res_.get();
    if (r && ImGui::BeginTable("##cond", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        for (auto& [k, v] : r->cond) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextWrapped("%s", k.c_str());
            ImGui::TableNextColumn(); ImGui::TextWrapped("%s", v.c_str());
        }
        ImGui::EndTable();
        for (auto& e : r->errs) ui::coloredText(RED, "%s", e.c_str());
    }
    ImGui::Spacing();
    ImGui::PushFont(ui::fonts().small);
    ui::wrappedMuted("Sources: soil moisture and temperature from Open-Meteo (current hour); terrain elevation from AWS Terrain Tiles "
                     "(SRTM, USGS 3DEP and others); coastlines and lakes from Natural Earth 1:50m (built in); map tiles (c) Esri and "
                     "OpenStreetMap contributors. Model: smooth-earth ground wave per ITU-R P.368, Millington's method across coast and "
                     "lake boundaries, Norton height gain, Bullington knife-edge loss (ITU-R P.526) for hills, ground constants after "
                     "ITU-R P.527, man-made noise after ITU-R P.372. Sky wave is not included: at night on 160/80 m it will dominate beyond ~100 km (60 mi).");
    ImGui::PopFont();
    ui::linkText("Open-Meteo", "https://open-meteo.com/"); ImGui::SameLine();
    ui::linkText("AWS Terrain Tiles", "https://registry.opendata.aws/terrain-tiles/"); ImGui::SameLine();
    ui::linkText("Natural Earth", "https://www.naturalearthdata.com/");
}

void GroundWaveTab::draw() {
    if (lastImp_ != ui::imperial()) {   // units changed: convert the typed elevation and redo the readouts
        bool was = lastImp_;
        lastImp_ = ui::imperial();
        char* end = nullptr;
        double v = std::strtod(selev_, &end);
        if (selev_[0] && end && *end == 0 && std::isfinite(v))
            std::snprintf(selev_, sizeof selev_, "%.0f", was ? v * 0.3048 : v / 0.3048);
        if (!first_) changed();
    }
    if (first_) { first_ = false; run(); }
    if (pendingRun_ > 0 && ImGui::GetTime() >= pendingRun_) run();
    float sideW = ImGui::GetFontSize() * 21;
    ImGui::BeginChild("##gwside", ImVec2(sideW, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    drawControls();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##gwmain", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float lowH = full_ ? 0 : std::max(230.0f, avail.y * 0.36f);
    drawMap(ImVec2(avail.x, full_ ? avail.y : avail.y - lowH - ImGui::GetStyle().ItemSpacing.y));
    if (!full_) {
        float cw = avail.x * 0.6f;
        ImGui::BeginChild("##gwchart", ImVec2(cw, lowH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
        drawChart(ImVec2(cw - 8, lowH));
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##gwcond", ImVec2(0, lowH), ImGuiChildFlags_None);
        drawCond();
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

} // namespace

std::unique_ptr<Tab> makeGroundWaveTab() { return std::make_unique<GroundWaveTab>(); }

} // namespace ohrp
