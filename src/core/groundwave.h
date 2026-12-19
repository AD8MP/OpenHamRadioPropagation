// Ground wave: smooth-earth ground-wave field strength (ported from
// HFGroundwave by AD8MP). ITU-R P.368 style: Sommerfeld-Norton flat earth
// near the antenna, Bremmer/Fock residue series beyond, Millington's method
// for mixed land/water paths, Norton height gain, Bullington knife-edge
// terrain loss (ITU-R P.526).
#pragma once
#include <complex>
#include <memory>
#include <vector>

namespace ohrp::gw {

using cd = std::complex<double>;

cd faddeeva(cd z);                         // w(z) = exp(-z^2) erfc(-iz)
std::vector<cd> residueRoots(cd q, int N); // roots of w1'(t) = q w1(t)

// Attenuation model for one frequency and one ground type.
class PathModel {
public:
    PathModel(double fMHz, double sigma, double epsr);
    double attDb(double dkm) const;        // 20 log10 |attenuation factor|
    double flat(double dm) const;
    double sphere(double dm) const;
    cd q, delta; double m = 0, k = 0;
    std::vector<cd> roots;
};
// field strength dB(uV/m) for 1 kW from a short monopole on homogeneous ground
double fieldDb(const PathModel& model, double dkm);

// Field-strength table in log distance, for speed.
class FieldTable {
public:
    FieldTable(double fMHz, double sigma, double epsr, double dmaxKm);
    double at(double dkm) const;
private:
    std::vector<double> v_;
    double d0_ = 0.5, l0_ = 0, l1_ = 0;
};

struct Segment { const FieldTable* tab; double len; };
double millington(const std::vector<Segment>& segs);

double heightGainDb(double fMHz, double sigma, double epsr, double h);
double knifeEdgeJ(double v);   // ITU-R P.526 single knife-edge loss
// Extra loss (dB) from terrain standing above the straight ground line between the ends.
// d: distances (km) along the path, z: terrain heights (m), n points.
double terrainLossDb(double D, const double* d, const double* z, int n, double zt, double zr, double ht, double hr, double lam);

// ---- application tables (as in the original program) ----
struct GroundClass { const char* name; double sigma, epsr; };
extern const GroundClass CLASSES[7];
constexpr int LAKE = 5, SEA = 6;
struct GwBand { const char* name; double mhz; };
extern const GwBand GW_BANDS[11];
constexpr int GW_AM = 10;   // AM broadcast band (530-1700 kHz)
struct AntType { const char* key; const char* name; double (*eff)(double f); };
extern const AntType ANTENNAS[5];
struct NoiseEnv { const char* key; const char* name; double c, d; };
extern const NoiseEnv NOISE_ENV[4];
struct GwMode { const char* key; const char* name; double bw, snr; };
extern const GwMode GW_MODES[5];
int moistureClass(double m, double tempC, bool haveTemp);

struct Budget { double k, rx, N, thr, fam; int mode, noise; };
// dBm = E(dBuV/m, 1 kW) + k + rx
Budget budget(double fMHz, double powerW, double coaxDb, int txAnt, int rxAnt, int noise, int mode);
inline double sOf(double dbm) { return (dbm + 127) / 6; }   // S units, S9 = -73 dBm, 6 dB/S

} // namespace ohrp::gw
