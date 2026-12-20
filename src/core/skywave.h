// Sky wave: HF ionospheric ray tracer (ported from HFProp by AD8MP).
// 2-D Haselgrove ray equations (RK4) through a Chapman-layer D/E/F1/F2
// ionosphere that varies along the great-circle path with the real sun.
// foF2 and M(3000)F2 come from the URSI-88 or CCIR-67 maps (as in IRI and
// ITU-R P.1239) or from OHRP's older simple formulas; the earth's magnetic
// field (IGRF-14) gives modip for the maps and the gyrofrequency for absorption.
#pragma once
#include "core/geo.h"
#include "core/ionomap.h"
#include <array>
#include <string>
#include <vector>

namespace ohrp::sky {

constexpr int NTH = 720;          // ionosphere samples along the great circle
constexpr double DTH = 0.5;       // degrees between samples
constexpr double H0 = 50, H1 = 1000, DH = 2.5;
constexpr int NH = 381;           // (H1-H0)/DH + 1
constexpr double GROUND_LOSS = 2.0;  // dB per ground reflection
constexpr double LOSS_MAX = 150;     // dB: ray considered absorbed

struct Band { const char* name; double mhz; };
extern const std::array<Band, 12> BANDS;

enum class FoF2Source { Model, Manual, Live };
enum class MapModel { URSI, CCIR, Simple };

// A live ionosonde reading used to calibrate the model.
struct Ionosonde {
    std::string name, code;
    double lat = 0, lon = 0;
    double fof2 = 0, mufd = 0, hmf2 = 0, foe = 0, cs = -1;   // 0 = missing
    TimeMs t = 0;
    double distKm = 0;  // from the first-hop control point
};

struct IonoInputs {
    LatLon tx;
    double az = 45;
    TimeMs time = 0;
    double sfi = 150, kp = 2;
    FoF2Source src = FoF2Source::Model;
    double manualFoF2 = 8.5;
    double manualMUF = 0;          // 0 = blank
    const Ionosonde* live = nullptr;
    MapModel maps = MapModel::URSI;
    bool blend = true;                 // live: blend every usable station near the path
    std::vector<Ionosonde> stations;   // live: all stations (for blending)
    bool es = false; double foEs = 8, esAtKm = 900;
    bool winterAnomaly = true, postSunset = false;
};

struct IonoPoint { double foD, foE, foF1, foF2, hm, aur, es, chi; };

struct ModelOpts { int doy = 1; bool wa = true, pse = false; MapModel maps = MapModel::URSI; };

// Optimal-interpolation settings for blending live ionosonde readings.
struct BlendParams { double lengthKm = 1500, sigmaModel = 0.20, sigmaMeas = 0.05, maxAgeH = 3; };
extern BlendParams g_blend;
struct BlendObs { double lat, lon, lnr, dh; bool hasH; };   // lnr = ln(measured / model foF2)
class Blender {
public:
    bool fit(const std::vector<BlendObs>& obs, const BlendParams& bp);
    // foF2 factor and hmF2 offset (km) at a place; nearestKm = distance to the nearest station.
    void at(double lat, double lon, double& scale, double& dh, double* nearestKm = nullptr) const;
    size_t size() const { return obs_.size(); }
private:
    std::vector<BlendObs> obs_; std::vector<double> wF_, wH_; double L_ = 1500;
};
// Monthly-median model (no calibration) at one place, as the ionosphere uses it.
IonoPoint modelPoint(const IonoInputs& in, double lat, double lon);

double ssnFromSfi(double sfi);
double hmF2FromM(double M, double foF2, double foE, double R);
double magLat(double lat, double lon);
struct Winter { double m, s; };
Winter winterFactor(const ModelOpts& mo, double lat, double R);
struct PostSunset { double E, dh, f; };
PostSunset postSunset(const ModelOpts& mo, double lat, double lon, const SunPos& sun, double R);
const char* regime(double chi);   // "day" / "grey" / "night"

// The ionosphere along the current path.
class Ionosphere {
public:
    void build(const IonoInputs& in);
    double fp2At(double h, double thDeg) const;    // plasma frequency^2 (MHz^2)
    IonoPoint at(double thDeg) const;
    const char* layerAt(double h, double thDeg) const;
    double fpLookup(double aDeg, double h) const;  // from the drawing grid
    std::vector<float> foD, foE, foF1, foF2, hm, aur, es, chi;
    std::vector<float> fpg;                        // NTH x NH plasma frequency (MHz)
    std::vector<float> fHal, fHup;                 // gyrofrequency at 100 km: along-path horizontal and upward parts (MHz)
    std::vector<float> fH300, dip300, modip300;    // field at 300 km (MHz, deg, deg)
    double fLAt(double thDeg, double kh, double kv) const;  // |longitudinal gyrofrequency| for a ray direction
    bool mapsUsed = false, fieldUsed = false;
    int blendCount = 0;                            // live stations used in the blend
    double blendNearestKm = 0;
    SunPos sun;
    double R = 0;
    bool esOn = false;
    std::string calLabel;
    ModelOpts model;
    bool valid = false;
};

struct Apex { double th, h, dist; std::string layer; };
struct Landing { double th, dist, loss, path; };
enum class Fate { Ground, Around, Space, Absorbed, Steps, Back, Stop };
const char* fateText(Fate f);
const char* fateKey(Fate f);

struct Ray {
    double el = 0, f = 0;
    std::vector<float> pts;        // th(deg), h(km), loss(dB) triples
    std::vector<Landing> landings;
    std::vector<Apex> apexes;
    Fate fate = Fate::Steps;
    double loss = 0, dist = 0, maxH = 0;
    std::vector<float> cum;        // cumulative path length per point
    double len = 0;
    std::string label;             // band name in sweep mode
};

struct TraceOpts { int maxHops = 1000000000; bool record = true; double stopDist = CIRC_KM; };
Ray traceRay(const Ionosphere& io, double el, double f, const TraceOpts& o = {});
bool returnsAt(const Ionosphere& io, double el, double f);
double mufAtAngle(const Ionosphere& io, double el);
double lufAtAngle(const Ionosphere& io, double el, double muf, double limitDb = 20); // <0 = none

// ---- link budget ----
enum class Mode { SSB, CW, FT8, AM10, AM6 };
enum class Noise { City, Residential, Rural, Quiet };
struct ModeInfo { double bw, good, weak; const char* name; };
const ModeInfo& modeInfo(Mode m);
struct LinkInputs { double pwrW = 100, gtDbi = 2.15, grDbi = 2.15, xlossDb = 6; Mode mode = Mode::SSB; Noise noise = Noise::Residential; };
double noiseDbm(const LinkInputs& li, double fMHz);
std::string sUnits(double dbm);
enum class Quality { Good, Weak, None };
struct Signal { double prx, fspl, snr; std::string s; Quality q; };
Signal signalAt(const LinkInputs& li, const Landing& L, double fMHz);

// ---- helpers ----
// Take-off angle of a horizontal dipole's main lobe over flat ground.
double dipoleLobeDeg(double heightFt, double fMHz);
struct BestAngle { bool found = false; double el = 0, err = 0, loss = 0, dist = 0; int hops = 0; Landing L{}; };
BestAngle bestAngle(const Ionosphere& io, double fMHz, double targetDistKm);

} // namespace ohrp::sky
