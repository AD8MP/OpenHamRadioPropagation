#include "ui/coast.h"
#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <mutex>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);

namespace ohrp {

static std::vector<GeoPoly> load(const char* name) {
    std::vector<GeoPoly> out;
    size_t n = 0;
    const unsigned char* d = ohrp_embedded(name, &n);
    if (!d) return out;
    auto j = nlohmann::json::parse(d, d + n, nullptr, false);
    if (j.is_discarded()) return out;
    auto addPoly = [&](const nlohmann::json& rings) {
        GeoPoly p;
        for (auto& r : rings) {
            std::vector<LatLon> ring;
            for (auto& c : r) {
                double lon = c[0].get<double>(), lat = c[1].get<double>();
                ring.push_back({lat, lon});
                p.w = std::min(p.w, lon); p.e = std::max(p.e, lon); p.s = std::min(p.s, lat); p.n = std::max(p.n, lat);
            }
            p.rings.push_back(std::move(ring));
        }
        out.push_back(std::move(p));
    };
    for (auto& f : j["features"]) {
        auto& g = f["geometry"];
        if (g.is_null()) continue;
        std::string t = g["type"].get<std::string>();
        if (t == "Polygon") addPoly(g["coordinates"]);
        else if (t == "MultiPolygon") for (auto& p : g["coordinates"]) addPoly(p);
    }
    return out;
}

const std::vector<GeoPoly>& land110m() { static std::vector<GeoPoly> v = load("land110m.geojson"); return v; }
const std::vector<GeoPoly>& land50m() { static std::vector<GeoPoly> v = load("land50m.geojson"); return v; }
const std::vector<GeoPoly>& lakes50m() { static std::vector<GeoPoly> v = load("lakes50m.geojson"); return v; }

void rasterize(const std::vector<GeoPoly>& polys, double w, double e, double s, double n, int W, int H, uint8_t value,
               std::vector<uint8_t>& mask) {
    if ((int)mask.size() != W * H) mask.assign((size_t)W * H, 0);
    std::vector<double> xs;
    std::vector<uint8_t> parity((size_t)W);
    for (const GeoPoly& p : polys) {
        for (double sh : {0.0, -360.0, 360.0}) {
            if (p.e + sh < w || p.w + sh > e || p.n < s || p.s > n) continue;
            int y0 = std::max(0, (int)std::floor((n - p.n) / (n - s) * H)), y1 = std::min(H - 1, (int)std::ceil((n - p.s) / (n - s) * H));
            for (int y = y0; y <= y1; y++) {
                double lat = n - (y + 0.5) / H * (n - s);
                xs.clear();
                for (const auto& ring : p.rings) {
                    size_t m = ring.size();
                    for (size_t i = 0, k = m - 1; i < m; k = i++) {
                        const LatLon &a = ring[k], &b = ring[i];
                        if ((a.lat > lat) != (b.lat > lat)) {
                            double lon = a.lon + (lat - a.lat) / (b.lat - a.lat) * (b.lon - a.lon) + sh;
                            xs.push_back((lon - w) / (e - w) * W);
                        }
                    }
                }
                std::sort(xs.begin(), xs.end());
                for (size_t i = 0; i + 1 < xs.size(); i += 2) {
                    int x0 = std::max(0, (int)std::ceil(xs[i] - 0.5)), x1 = std::min(W - 1, (int)std::floor(xs[i + 1] - 0.5));
                    for (int x = x0; x <= x1; x++) mask[(size_t)y * W + x] = value;
                }
            }
        }
    }
}

} // namespace ohrp
