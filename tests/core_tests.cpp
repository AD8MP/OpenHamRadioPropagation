// Core math tests. Run with no arguments for self-checks; "sky-json" prints
// the reference scenarios used to compare against the original JavaScript.
#include "core/geo.h"
#include "core/groundwave.h"
#include "core/los.h"
#include "core/skywave.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using namespace ohrp;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

struct SkyCase { const char* grid; double az; TimeMs t; double sfi, kp, f; bool wa, pse, es; double foEs, esAt; };
static const SkyCase CASES[] = {
    {"EN82nm", 45, fromCivil(2026, 12, 12, 0, 24), 111, 2.33, 28.425, true, false, false, 8, 900},
    {"EN82nm", 177.8, fromCivil(2026, 6, 21, 18, 0), 180, 4.5, 14.2, true, true, true, 9, 900},
    {"JN58", 300, fromCivil(2026, 3, 20, 6, 30), 75, 1, 7.15, false, false, false, 8, 900},
    {"PM95vr", 90, fromCivil(2026, 9, 1, 12, 0), 250, 6, 3.6, true, true, false, 8, 900},
};

static void skyJson() {
    std::printf("[");
    bool firstC = true;
    for (const SkyCase& c : CASES) {
        sky::IonoInputs in;
        in.tx = *gridToLL(c.grid); in.az = c.az; in.time = c.t; in.sfi = c.sfi; in.kp = c.kp;
        in.winterAnomaly = c.wa; in.postSunset = c.pse; in.es = c.es; in.foEs = c.foEs; in.esAtKm = c.esAt;
        sky::Ionosphere io; io.build(in);
        auto p = io.at(0);
        std::printf("%s{\"io\":[%.17g,%.17g,%.17g,%.17g,%.17g,%.17g],\"fpg\":[%.17g,%.17g,%.17g],\"rays\":[",
                    firstC ? "" : ",", p.foD, p.foE, p.foF1, p.foF2, p.hm, p.chi, io.fpg[1000], io.fpg[50000], io.fpg[200000]);
        firstC = false;
        bool fr = true;
        for (double el : {2, 5, 10, 20, 35, 60, 85}) {
            sky::Ray r = sky::traceRay(io, el, c.f);
            std::printf("%s{\"el\":%g,\"fate\":\"%s\",\"n\":%zu,\"dist\":%.17g,\"loss\":%.17g,\"maxH\":%.17g,\"land\":[", fr ? "" : ",",
                        el, sky::fateKey(r.fate), r.landings.size(), r.dist, r.loss, r.maxH);
            fr = false;
            for (size_t k = 0; k < r.landings.size() && k < 3; k++)
                std::printf("%s[%.17g,%.17g,%.17g]", k ? "," : "", r.landings[k].dist, r.landings[k].loss, r.landings[k].path);
            std::printf("],\"ap\":[");
            for (size_t k = 0; k < r.apexes.size() && k < 3; k++)
                std::printf("%s[%.17g,\"%s\"]", k ? "," : "", r.apexes[k].h, r.apexes[k].layer.c_str());
            std::printf("],\"npts\":%zu,\"len\":%.17g}", r.pts.size() / 3, r.len);
        }
        double muf = sky::mufAtAngle(io, 10), luf = sky::lufAtAngle(io, 10, muf);
        std::printf("],\"muf\":%.17g,\"luf\":", muf);
        if (luf < 0) std::printf("null}"); else std::printf("%.17g}", luf);
    }
    std::printf("]\n");
}

static void gwJson() {
    std::printf("[");
    bool first = true;
    for (double f : {1.9, 3.7, 7.15, 14.2, 28.5})
        for (int c : {0, 2, 4, 5, 6}) {
            gw::FieldTable t(f, gw::CLASSES[c].sigma, gw::CLASSES[c].epsr, 170);
            std::printf("%s[%.17g,%.17g,%.17g,%.17g,%.17g]", first ? "" : ",", t.at(0.3), t.at(5), t.at(30), t.at(100), t.at(160));
            first = false;
        }
    std::printf("]\n");
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "sky-json")) { skyJson(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "gw-json")) { gwJson(); return 0; }

    // geography
    auto en = gridToLL("EN82nm");
    CHECK(en && near(en->lat, 42.5208333, 1e-6) && near(en->lon, -82.875, 1e-9));
    CHECK(llToGrid(42.5208, -82.875) == "EN82nm");
    CHECK(!gridToLL("ZZ99"));
    auto ll = parseLocation("-33.9, 151.2");
    CHECK(ll && near(ll->lat, -33.9, 1e-12));
    auto bd = bearingDist({42.5625, -82.9583}, {51.5, -0.12});
    CHECK(near(bd.dist, 6012, 5) && near(bd.az, 49.7, 0.2));
    // time
    TimeMs t = fromCivil(2026, 12, 19, 18, 25);
    auto c = toCivil(t);
    CHECK(c.year == 2026 && c.month == 12 && c.day == 19 && c.hour == 18 && c.minute == 25);
    CHECK(dayOfYear(t) == 353);
    CHECK(parseIsoUtc("2026-12-19T18:25") == t);
    // sun at the June solstice is ~23.4 N
    CHECK(near(sunPos(fromCivil(2026, 6, 21, 12)).dec, 23.43, 0.1));
    // sky wave sanity: 7 MHz daytime NVIS returns
    {
        sky::IonoInputs in; in.tx = *en; in.time = fromCivil(2026, 6, 21, 17); in.sfi = 150;
        sky::Ionosphere io; io.build(in);
        CHECK(sky::returnsAt(io, 80, 3.6));
        CHECK(!sky::returnsAt(io, 80, 50));
    }
    // ground wave: sea carries further than dry ground
    {
        gw::FieldTable dry(3.7, 0.001, 7, 200), sea(3.7, 5, 70, 200);
        CHECK(sea.at(100) > dry.at(100) + 10);
        CHECK(dry.at(0.5) < 109.54 - 20 * std::log10(0.5));
    }
    // line of sight over flat ground, 10 km apart, 30 m masts: clear
    {
        LatLon a{40, -105}, b{40.09, -105};
        auto pts = los::profilePoints(a, b);
        std::vector<double> el(pts.size(), 1600.0);
        auto r = los::analyse(a, b, pts, el, 100, 100, 146.52e6, 4.0 / 3);
        CHECK(r.verdict() == los::Verdict::Clear);
        el[100] = 1800;
        r = los::analyse(a, b, pts, el, 100, 100, 146.52e6, 4.0 / 3);
        CHECK(r.verdict() == los::Verdict::Blocked);
    }
    // the map lookup returns the scan result of the nearest sample
    {
        los::Viewshed v; v.p = {40, -105}; v.range = 30000; v.nr = 360; v.ns = 100;
        v.vis.resize(360 * 100);
        for (size_t k = 0; k < v.vis.size(); k++) v.vis[k] = (k * 7919) % 3 == 0;
        int bad = 0;
        for (int i = 0; i < 360; i += 7)
            for (int j = 0; j < 100; j += 3) {
                LatLon q = los::dest(v.p, i * 1.0, 30000.0 * (j + 1) / 100);
                if (v.seen(q) != (v.vis[(size_t)i * 100 + j] != 0)) bad++;
            }
        CHECK(bad == 0);
    }
    // viewshed must agree with the single-path analysis it summarises
    {
        unsigned seed = 12345;
        auto rnd = [&] { seed = seed * 1103515245u + 12345u; return (seed >> 8) / 16777216.0; };
        int disagree = 0, visCount = 0;
        for (int trial = 0; trial < 40; trial++) {
            const int ns = 120; const double range = 40000, step = range / ns;
            los::ViewshedGrid vg; vg.nr = 1; vg.ns = ns; vg.range = range; vg.z = 12;
            std::vector<double> el(ns);
            double h = 200;
            for (int j = 0; j < ns; j++) { h += (rnd() - 0.5) * 40; if (rnd() < 0.03) h += 120 * rnd(); el[j] = std::max(0.0, h); }
            double ground = 210, hAnt = 15 + 40 * rnd(), hRx = 10, f = 146.52e6, k = 4.0 / 3, cover = trial % 2 ? 8 : 0;
            LatLon P{40, -105};
            for (double fres : {0.0, 0.6}) {
                auto v = los::viewshed(P, vg, el, el, ground, hAnt, hRx, k * los::R_M, f, fres, cover);
                for (int j = 1; j < ns; j++) {
                    std::vector<LatLon> pts(j + 2); std::vector<double> e(j + 2);
                    double D = step * (j + 1);
                    for (int q = 0; q <= j + 1; q++) { pts[q] = los::dest(P, 0, D * q / (j + 1)); e[q] = q == 0 ? ground : el[q - 1]; }
                    auto r = los::analyse(P, pts.back(), pts, e, hAnt, hRx, f, k, cover);
                    bool pathOk = r.blocked.empty() && (fres == 0 || r.minRatio >= fres - 1e-9);
                    bool vs = v.vis[j] != 0;
                    if (vs) visCount++;
                    if (pathOk != vs) disagree++;
                }
            }
        }
        if (disagree) std::printf("viewshed/path disagreements: %d\n", disagree);
        CHECK(disagree == 0);
        CHECK(visCount > 100);
    }
    // ---- standard maps and IGRF-14 ----
    {
        auto rd = [](const char* name) {
            std::string p = std::string(OHRP_SOURCE_DIR) + "/resources/data/" + name, out;
            if (FILE* f = std::fopen(p.c_str(), "rb")) { char b[65536]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n); std::fclose(f); }
            return out;
        };
        std::string c = rd("ccir.bin"), g = rd("igrf14coeffs.txt");
        CHECK(iono::loadCcir(c.data(), c.size()));
        CHECK(iono::loadIgrf(g.data(), g.size()));
        // IGRF: geodetic 40N 105W, 300 km, 2025.5; reference = numerical derivative of the IGRF-14 potential
        iono::Mag m = iono::field(40, -105, 300, 2025.5);
        CHECK(std::fabs(m.X - 17826.79) < 0.1);
        CHECK(std::fabs(m.Y - 2199.27) < 0.1);
        // URSI / CCIR maps against PyIRI 0.1.7 (June, 00 UT on the 15th, both solar levels)
        iono::F2Maps M;
        M.setTime(fromCivil(2024, 6, 15), 0, 0, iono::MapSet::CCIR);
        auto o = M.at(40, -105, 52.46950607432123);
        CHECK(std::fabs(o.foF2 - 5.107008950769085) < 0.001);
        CHECK(std::fabs(o.M3000 - 3.169038228155423) < 0.001);
        M.setTime(fromCivil(2024, 6, 15), 100, 100, iono::MapSet::CCIR);
        o = M.at(0, -75, 18.283674135051236);
        CHECK(std::fabs(o.foF2 - 9.529522039565204) < 0.001);
        CHECK(std::fabs(o.M3000 - 2.63843614991186) < 0.001);
        // the ray tracer still works with the maps and the field on
        sky::IonoInputs in; in.tx = {42.3, -83.0}; in.az = 90; in.time = fromCivil(2024, 6, 15, 18); in.sfi = 150;
        sky::Ionosphere io; io.build(in);
        CHECK(io.mapsUsed && io.fieldUsed);
        CHECK(io.foF2[0] > 3 && io.foF2[0] < 15);
        sky::Ray r = sky::traceRay(io, 15, 7.15);
        CHECK(!r.landings.empty());
    }
    std::printf(fails ? "%d check(s) failed\n" : "all checks passed\n", fails);
    return fails ? 1 : 0;
}
