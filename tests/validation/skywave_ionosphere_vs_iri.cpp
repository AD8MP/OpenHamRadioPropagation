// Compares OHRP foF2, foE and hmF2 with PyIRI 0.1.7 (URSI foF2 option), using
// iri.csv from skywave_iri_points.py. Writes one row per point and prints a summary
// for each OHRP model choice (URSI-88 maps, CCIR-67 maps, simple formulas).
#include "core/skywave.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
using namespace ohrp; using namespace ohrp::sky;
static std::string rd(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
struct St { double n = 0, s = 0, s2 = 0, w = 0, a = 0;
    void add(double m, double r) { double e = m / r - 1; n++; s += e; s2 += e * e; if (std::fabs(e) <= 0.2) w++; a += std::fabs(m - r); }
    void pr(const char* k) const { std::fprintf(stderr, "%-34s n=%5.0f mean %+6.1f%% RMS %5.1f%% within20 %5.1f%% mean|d| %.2f MHz\n", k, n, 100 * s / n, 100 * std::sqrt(s2 / n), 100 * w / n, a / n); } };
int main(int argc, char** argv) {
    std::string src = argc > 1 ? argv[1] : ".";
    std::string c = rd(src + "/resources/data/ccir.bin"), g = rd(src + "/resources/data/igrf14coeffs.txt");
    iono::loadCcir(c.data(), c.size()); iono::loadIgrf(g.data(), g.size());
    const MapModel mm[3] = {MapModel::URSI, MapModel::CCIR, MapModel::Simple};
    const char* mn[3] = {"URSI-88", "CCIR-67", "Simple"};
    St all[3], day[3], night[3], grey[3], low[3], mid[3], high[3], fe[3], hmS[3]; double hmB[3] = {}, hmR[3] = {};
    std::ifstream in("iri.csv"); std::string line; std::getline(in, line);
    std::printf("F107,m,ut,lat,lon,iri_foF2,iri_foE,iri_hmF2,ursi_foF2,ursi_hmF2,ccir_foF2,ccir_hmF2,simple_foF2,simple_hmF2,ohrp_foE,chi\n");
    while (std::getline(in, line)) {
        double F, y, m, d, ut, la, lo, f2, fE, hm; char ch;
        std::stringstream ss(line); ss >> F >> ch >> y >> ch >> m >> ch >> d >> ch >> ut >> ch >> la >> ch >> lo >> ch >> f2 >> ch >> fE >> ch >> hm;
        IonoPoint p[3];
        for (int k = 0; k < 3; k++) {
            IonoInputs ii; ii.time = fromCivil((int)y, (int)m, (int)d, (int)ut, 0, 0); ii.sfi = F; ii.kp = 2; ii.maps = mm[k];
            p[k] = modelPoint(ii, la, lo);
            all[k].add(p[k].foF2, f2);
            (p[k].chi < 84 ? day[k] : p[k].chi > 96 ? night[k] : grey[k]).add(p[k].foF2, f2);
            (std::fabs(la) < 25 ? low[k] : std::fabs(la) < 55 ? mid[k] : high[k]).add(p[k].foF2, f2);
            if (p[k].chi < 84) fe[k].add(p[k].foE, fE);
            hmB[k] += p[k].hm - hm; hmR[k] += (p[k].hm - hm) * (p[k].hm - hm); hmS[k].n++;
        }
        std::printf("%g,%g,%g,%g,%g,%.3f,%.3f,%.1f,%.3f,%.1f,%.3f,%.1f,%.3f,%.1f,%.3f,%.1f\n", F, m, ut, la, lo, f2, fE, hm,
                    p[0].foF2, p[0].hm, p[1].foF2, p[1].hm, p[2].foF2, p[2].hm, p[0].foE, p[0].chi);
    }
    for (int k = 0; k < 3; k++) {
        std::string b = mn[k];
        all[k].pr((b + " foF2 all").c_str()); day[k].pr((b + " foF2 day").c_str()); grey[k].pr((b + " foF2 grey").c_str());
        night[k].pr((b + " foF2 night").c_str()); low[k].pr((b + " foF2 |lat|<25").c_str()); mid[k].pr((b + " foF2 25-55").c_str());
        high[k].pr((b + " foF2 >55").c_str()); fe[k].pr((b + " foE day").c_str());
        std::fprintf(stderr, "%-34s mean %+.1f km RMS %.1f km\n", (b + " hmF2").c_str(), hmB[k] / hmS[k].n, std::sqrt(hmR[k] / hmS[k].n));
    }
}
