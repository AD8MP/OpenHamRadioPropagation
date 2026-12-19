// Natural Earth coastlines and lakes (public domain), embedded in the program.
#pragma once
#include "core/geo.h"
#include <cstdint>
#include <vector>

namespace ohrp {

struct GeoPoly {
    std::vector<std::vector<LatLon>> rings;   // first = outer, rest = holes
    double w = 180, e = -180, s = 90, n = -90;
};
const std::vector<GeoPoly>& land110m();   // world map (sky wave)
const std::vector<GeoPoly>& land50m();    // land/water mask (ground wave)
const std::vector<GeoPoly>& lakes50m();

// Even-odd scanline fill into mask (row 0 = north edge n, linear in lat/lon).
void rasterize(const std::vector<GeoPoly>& polys, double w, double e, double s, double n, int W, int H, uint8_t value,
               std::vector<uint8_t>& mask);

} // namespace ohrp
