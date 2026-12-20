// Standard ionosphere maps and the earth's magnetic field.
//  - CCIR (1967) and URSI (1988) numerical maps of foF2 and M(3000)F2, the
//    coefficient sets used by ITU-R P.1239 and the International Reference
//    Ionosphere (IRI). Evaluated as in IRI: Fourier series in universal time,
//    spherical functions of modified dip latitude (modip), latitude and
//    longitude, linear in the solar index between its two levels, linear
//    between the mid-month maps.
//  - IGRF-14 (International Geomagnetic Reference Field, 14th generation,
//    IAGA 2024), spherical harmonics to degree 13, 1900-2030.
// The data are loaded once by the program (embedded files ccir.bin and
// igrf14coeffs.txt); without them the functions report not ready.
#pragma once
#include "core/geo.h"
#include <cstddef>

namespace ohrp::iono {

bool loadCcir(const void* data, size_t bytes);     // resources/data/ccir.bin
bool loadIgrf(const char* text, size_t bytes);     // resources/data/igrf14coeffs.txt
bool ccirReady();
bool igrfReady();

double decimalYear(TimeMs t);

// Magnetic field at a geodetic latitude/longitude (deg) and height (km).
struct Mag {
    double X = 0, Y = 0, Z = 0;      // north, east, down (nT)
    double F = 0, dip = 0, dec = 0;  // total (nT), inclination, declination (deg)
    double modip = 0;                // modified dip latitude, atan(I / sqrt(cos lat)) (deg)
    double fH = 0;                   // electron gyrofrequency (MHz)
};
Mag field(double lat, double lon, double hKm, double year);

// Solar indices from the 10.7 cm flux (same relations as IRI / PyIRI).
double r12FromF107(double f107);
double ig12FromR12(double r12);

enum class MapSet { CCIR = 0, URSI = 1 };

// foF2 (MHz) and M(3000)F2 from the maps for one time (precomputed per call
// of setTime) at many places.
class F2Maps {
public:
    // t: time (UT); r12: 12-month sunspot number; ig12: ionosonde index.
    // foF2 uses ig12 and M(3000)F2 uses r12, as IRI does.
    void setTime(TimeMs t, double r12, double ig12, MapSet set);
    struct Out { double foF2, M3000; };
    Out at(double lat, double lon, double modip) const;
    bool ok = false;
private:
    double cf_[2][76] = {}, cm_[2][49] = {};   // time-evaluated coefficients for the two months
    double w_[2] = {1, 0};                     // month weights
};

// hmF2 from M(3000)F2 (Bilitza, Sheikh & Eyfrig 1979, used by IRI).
double hmF2Bilitza(double M3000, double foE, double foF2, double modip, double r12);

} // namespace ohrp::iono
