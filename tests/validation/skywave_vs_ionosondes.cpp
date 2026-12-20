// Compares OHRP foF2 with measured foF2 from ionosondes (prop.kc2g.com history,
// hourly values with autoscaling confidence >= 25), and tests the live blend by
// leaving each station out and predicting it from the others at the same hour.
// Input: obs.csv (code,lat,lon,t,cs,fof2,mufd,hmf2) and flux.csv (t,flux: daily
// noon 10.7 cm flux from NOAA SWPC). Kp is taken as 2 (no storm reduction).
#include "core/skywave.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
using namespace ohrp; using namespace ohrp::sky;

static std::string rd(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
struct O { std::string code; double lat, lon; long long t; double cs, f, m, h; double model[3], chi; };
struct Stat {
    double n = 0, s = 0, s2 = 0, w20 = 0;
    void add(double pred, double meas) { double e = std::log(pred / meas); n++; s += e; s2 += e * e; if (std::fabs(pred / meas - 1) <= 0.2) w20++; }
    void print(const char* name) const {
        if (!n) { std::printf("%-44s n=0\n", name); return; }
        double mean = s / n, rms = std::sqrt(s2 / n);
        std::printf("%-44s n=%6.0f  bias %+6.1f%%  RMS %5.1f%%  within 20%% %5.1f%%\n", name, n, (std::exp(mean) - 1) * 100, (std::exp(rms) - 1) * 100, 100 * w20 / n);
    }
};

int main(int argc, char** argv) {
    std::string src = argc > 1 ? argv[1] : ".";
    std::string c = rd(src + "/resources/data/ccir.bin"), g = rd(src + "/resources/data/igrf14coeffs.txt");
    iono::loadCcir(c.data(), c.size()); iono::loadIgrf(g.data(), g.size());
    std::vector<std::pair<long long, double>> flux;
    { std::ifstream f("flux.csv"); std::string l; std::getline(f, l); while (std::getline(f, l)) { long long t; double v; char ch; std::stringstream ss(l); ss >> t >> ch >> v; flux.push_back({t, v}); } }
    auto sfiAt = [&](long long t) { double v = flux.front().second; for (auto& p : flux) if (p.first <= t) v = p.second; return v; };
    std::vector<O> obs;
    { std::ifstream f("obs.csv"); std::string l; std::getline(f, l);
      while (std::getline(f, l)) { O o; std::stringstream ss(l); std::string x;
        std::getline(ss, o.code, ','); std::getline(ss, x, ','); o.lat = std::stod(x); std::getline(ss, x, ','); o.lon = std::stod(x);
        std::getline(ss, x, ','); o.t = std::stoll(x); std::getline(ss, x, ','); o.cs = std::stod(x); std::getline(ss, x, ','); o.f = std::stod(x);
        std::getline(ss, x, ','); o.m = std::stod(x); std::getline(ss, x, ','); o.h = std::stod(x); obs.push_back(o); } }
    const MapModel mm[3] = {MapModel::URSI, MapModel::CCIR, MapModel::Simple};
    const char* mn[3] = {"URSI-88 maps", "CCIR-67 maps", "Simple formulas"};
    Stat all[3], day[3], night[3], grey[3];
    for (auto& o : obs) {
        for (int k = 0; k < 3; k++) {
            IonoInputs in; in.time = o.t * 1000; in.sfi = sfiAt(o.t); in.kp = 2; in.maps = mm[k];
            IonoPoint p = modelPoint(in, o.lat, o.lon);
            o.model[k] = p.foF2; o.chi = p.chi;
            all[k].add(p.foF2, o.f);
            (o.chi < 84 ? day[k] : o.chi > 96 ? night[k] : grey[k]).add(p.foF2, o.f);
        }
    }
    std::printf("Model only (monthly median) vs measured foF2, %zu hourly readings\n", obs.size());
    for (int k = 0; k < 3; k++) {
        all[k].print((std::string(mn[k]) + " - all").c_str());
        day[k].print((std::string(mn[k]) + " - day").c_str());
        grey[k].print((std::string(mn[k]) + " - grey line").c_str());
        night[k].print((std::string(mn[k]) + " - night").c_str());
    }
    std::map<long long, std::vector<const O*>> byHour;
    for (auto& o : obs) byHour[o.t].push_back(&o);
    auto gc = [](double a, double b, double c2, double d) {
        double p1 = a * D2R, p2 = c2 * D2R; return std::acos(std::max(-1.0, std::min(1.0, std::sin(p1) * std::sin(p2) + std::cos(p1) * std::cos(p2) * std::cos((d - b) * D2R)))) * RE_KM; };
    // live tests with each model as background
    for (int k = 0; k < 3; k++) {
        for (double L : {500.0, 1000.0, 1500.0, 2000.0, 3000.0}) {
            Stat st, near1, near2, far;
            Stat single;
            BlendParams bp = g_blend; bp.lengthKm = L;
            for (auto& [t, v] : byHour) {
                for (size_t i = 0; i < v.size(); i++) {
                    std::vector<BlendObs> b; double best = 1e18; double bestR = 1;
                    for (size_t j = 0; j < v.size(); j++) if (j != i) {
                        b.push_back({v[j]->lat, v[j]->lon, std::log(v[j]->f / v[j]->model[k]), 0, false});
                        double d = gc(v[i]->lat, v[i]->lon, v[j]->lat, v[j]->lon);
                        if (d < best) { best = d; bestR = v[j]->f / v[j]->model[k]; }
                    }
                    if (b.empty()) continue;
                    Blender bl; bl.fit(b, bp);
                    double sc, dh, nk; bl.at(v[i]->lat, v[i]->lon, sc, dh, &nk);
                    double pred = v[i]->model[k] * sc;
                    st.add(pred, v[i]->f);
                    (nk < 1000 ? near1 : nk < 2000 ? near2 : far).add(pred, v[i]->f);
                    if (L == 1500) single.add(v[i]->model[k] * bestR, v[i]->f);
                }
            }
            char nm[96];
            std::snprintf(nm, sizeof nm, "%s + blend, L=%4.0f km - all", mn[k], L); st.print(nm);
            std::snprintf(nm, sizeof nm, "   nearest other station < 1000 km"); near1.print(nm);
            std::snprintf(nm, sizeof nm, "   nearest other station 1000-2000 km"); near2.print(nm);
            std::snprintf(nm, sizeof nm, "   nearest other station > 2000 km"); far.print(nm);
            if (L == 1500) { std::snprintf(nm, sizeof nm, "%s + nearest single station scale", mn[k]); single.print(nm); }
        }
    }
}
