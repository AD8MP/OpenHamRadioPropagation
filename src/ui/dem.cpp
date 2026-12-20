#include "ui/dem.h"
#include "platform/platform.h"
#include "stb_image.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>

namespace ohrp {

void clearElevationCache();   // fetch.cpp

namespace fs = std::filesystem;
static fs::path u8(const std::string& s) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

const std::string& mapsDir() {
    static std::string dir = [] {
        std::string d = platform::joinPath(platform::exeDir(), "maps");
        std::string probe = platform::joinPath(d, ".write-test");
        if (platform::makeDirs(d) && platform::writeFile(probe, "ok")) {
            std::error_code ec; fs::remove(u8(probe), ec);
            return d;
        }
        d = platform::joinPath(platform::userDataDir(), "maps");
        platform::makeDirs(d);
        return d;
    }();
    return dir;
}

static const DemInfo DEMS[DEM_COUNT] = {
    {"terrain-tiles", "Terrain Tiles (AWS, mixed sources)", "World", 0},
    {"usgs-3dep-30m", "USGS 3DEP 30 m (1 arc-second)", "United States", 45},
    {"usgs-3dep-10m", "USGS 3DEP 10 m (1/3 arc-second)", "United States", 300},
    {"copernicus-glo30", "Copernicus GLO-30 (30 m)", "World", 30},
    {"srtm-hgt", "SRTM 30 m (1 arc-second HGT)", "World, 60 S to 60 N best", 7},
};
const DemInfo& demInfo(int s) { return DEMS[(s >= 0 && s < DEM_COUNT) ? s : 0]; }

static std::atomic<int> g_src{DEM_TERRARIUM};
int demSource() { return g_src; }
void setDemSource(int s) {
    if (s < 0 || s >= DEM_COUNT) s = 0;
    if (g_src.exchange(s) != s) clearElevationCache();
}

// ---- file names ----
static std::string ns(int lat, bool upper) { return std::string(1, lat >= 0 ? (upper ? 'N' : 'n') : (upper ? 'S' : 's')) + (std::abs(lat) < 10 ? "0" : "") + std::to_string(std::abs(lat)); }
static std::string ew(int lon, bool upper, int width) {
    std::string d = std::to_string(std::abs(lon));
    while ((int)d.size() < width) d = "0" + d;
    return std::string(1, lon >= 0 ? (upper ? 'E' : 'e') : (upper ? 'W' : 'w')) + d;
}
static std::string cellFile(int src, int latS, int lonW) {
    switch (src) {
    case DEM_3DEP30: return "USGS_1_" + ns(latS + 1, false) + ew(lonW, false, 3) + ".tif";   // named by the north-west corner
    case DEM_3DEP10: return "USGS_13_" + ns(latS + 1, false) + ew(lonW, false, 3) + ".tif";
    case DEM_COP30: return "Copernicus_DSM_COG_10_" + ns(latS, true) + "_00_" + ew(lonW, true, 3) + "_00_DEM.tif";
    case DEM_SRTM: return ns(latS, true) + ew(lonW, true, 3) + ".hgt.gz";
    }
    return {};
}
std::string demCellUrl(int src, int latS, int lonW) {
    std::string f = cellFile(src, latS, lonW);
    std::string nw = ns(latS + 1, false) + ew(lonW, false, 3);
    switch (src) {
    case DEM_3DEP30: return "https://prd-tnm.s3.amazonaws.com/StagedProducts/Elevation/1/TIFF/current/" + nw + "/" + f;
    case DEM_3DEP10: return "https://prd-tnm.s3.amazonaws.com/StagedProducts/Elevation/13/TIFF/current/" + nw + "/" + f;
    case DEM_COP30: return "https://copernicus-dem-30m.s3.amazonaws.com/" + f.substr(0, f.size() - 4) + "/" + f;
    case DEM_SRTM: return "https://s3.amazonaws.com/elevation-tiles-prod/skadi/" + ns(latS, true) + "/" + f;
    }
    return {};
}
std::string demCellPath(int src, int latS, int lonW) {
    return platform::joinPath(platform::joinPath(platform::joinPath(mapsDir(), "elevation"), demInfo(src).key), cellFile(src, latS, lonW));
}
CellState demCellState(int src, int latS, int lonW) {
    std::error_code ec;
    std::string p = demCellPath(src, latS, lonW);
    if (fs::exists(u8(p), ec)) return CellState::Present;
    if (fs::exists(u8(p + ".none"), ec)) return CellState::NoData;
    return CellState::NotDownloaded;
}

namespace {
std::mutex lockMu;
std::map<std::string, std::shared_ptr<std::mutex>> cellLocks;
std::shared_ptr<std::mutex> cellLock(const std::string& p) {
    std::lock_guard<std::mutex> lk(lockMu);
    auto& m = cellLocks[p];
    if (!m) m = std::make_shared<std::mutex>();
    return m;
}
} // namespace

bool demEnsureCell(int src, int latS, int lonW, bool& noData, std::string& err, const std::function<bool(uint64_t, uint64_t)>& progress) {
    noData = false;
    if (src <= DEM_TERRARIUM || src >= DEM_COUNT) return true;
    std::string p = demCellPath(src, latS, lonW);
    auto m = cellLock(p);
    std::lock_guard<std::mutex> lk(*m);   // one download per file at a time
    CellState st = demCellState(src, latS, lonW);
    if (st == CellState::Present) return true;
    if (st == CellState::NoData) { noData = true; return true; }
    auto r = platform::httpGetToFile(demCellUrl(src, latS, lonW), p, progress);
    if (r.ok()) return true;
    if (r.status == 404 || r.status == 403) {   // S3 answers 403/404 for files that do not exist
        platform::writeFile(p + ".none", "no data from this provider here\n");
        noData = true;
        return true;
    }
    err = "Could not download " + std::string(demInfo(src).name) + " elevation (" + r.error + ").";
    return false;
}

// ---------------------------------------------------------------- readers
namespace {
constexpr float NaNf = std::numeric_limits<float>::quiet_NaN();

class Raster {
public:
    virtual ~Raster() = default;
    virtual float at(double lat, double lon) = 0;   // bilinear, NaN where no data
};

// TIFF LZW (MSB first, early change), as used by USGS 3DEP.
bool lzwDecode(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t expect) {
    out.clear(); out.reserve(expect);
    std::vector<std::pair<int, uint8_t>> dict(4096);   // prefix code, last byte
    std::vector<int> len(4096);
    for (int i = 0; i < 256; i++) { dict[i] = {-1, (uint8_t)i}; len[i] = 1; }
    int next = 258, width = 9, prev = -1;
    size_t bitPos = 0;
    std::vector<uint8_t> tmp;
    auto emit = [&](int code) {
        tmp.resize(len[code]);
        for (int c = code, k = len[code] - 1; c >= 0; c = dict[c].first, k--) tmp[k] = dict[c].second;
        out.insert(out.end(), tmp.begin(), tmp.end());
    };
    auto first = [&](int code) { while (dict[code].first >= 0) code = dict[code].first; return dict[code].second; };
    while (bitPos + width <= n * 8) {
        int code = 0;
        for (int b = 0; b < width; b++, bitPos++) code = (code << 1) | ((in[bitPos >> 3] >> (7 - (bitPos & 7))) & 1);
        if (code == 257) break;
        if (code == 256) { next = 258; width = 9; prev = -1; continue; }
        if (prev < 0) { if (code > 255) return false; emit(code); prev = code; continue; }
        if (code < next) {
            emit(code);
            if (next < 4096) { dict[next] = {prev, first(code)}; len[next] = len[prev] + 1; next++; }
        } else if (code == next && next < 4096) {
            dict[next] = {prev, first(prev)}; len[next] = len[prev] + 1; next++;
            emit(code);
        } else return false;
        prev = code;
        if (next + 1 >= (1 << width) && width < 12) width++;   // early change
        if (out.size() >= expect) break;
    }
    return out.size() >= expect;
}

class GeoTiff : public Raster {
public:
    bool open(const std::string& path, std::string& err) {
        path_ = path;
        f_.open(u8(path), std::ios::binary);
        if (!f_) { err = "cannot open " + path; return false; }
        uint8_t h[8];
        if (!read(0, h, 8)) { err = "not a TIFF"; return false; }
        le_ = h[0] == 'I';
        if (u16(h + 2) != 42) { err = "unsupported TIFF (BigTIFF)"; return false; }
        uint64_t ifd = u32(h + 4);
        uint8_t nb[2]; read(ifd, nb, 2);
        int n = u16(nb);
        std::vector<uint8_t> e((size_t)n * 12);
        read(ifd + 2, e.data(), e.size());
        int comp = 1, spp = 1, planar = 1, fmt = 1, rasterType = 1;
        std::vector<double> scale, tie;
        std::string noData;
        for (int i = 0; i < n; i++) {
            const uint8_t* q = &e[(size_t)i * 12];
            int tag = u16(q), type = u16(q + 2);
            uint32_t cnt = u32(q + 4);
            auto vals = [&]() {   // numeric values of a SHORT/LONG/DOUBLE tag
                std::vector<double> v;
                int sz = type == 3 ? 2 : type == 4 ? 4 : type == 12 ? 8 : type == 2 || type == 1 ? 1 : 4;
                std::vector<uint8_t> b((size_t)cnt * sz);
                if (b.size() <= 4) std::memcpy(b.data(), q + 8, b.size());
                else read(u32(q + 8), b.data(), b.size());
                for (uint32_t k = 0; k < cnt; k++) {
                    const uint8_t* p = &b[(size_t)k * sz];
                    if (type == 3) v.push_back(u16(p));
                    else if (type == 4) v.push_back(u32(p));
                    else if (type == 12) { uint64_t x = u64(p); double d; std::memcpy(&d, &x, 8); v.push_back(d); }
                    else v.push_back(p[0]);
                }
                return v;
            };
            switch (tag) {
            case 256: W_ = (int)vals()[0]; break;
            case 257: H_ = (int)vals()[0]; break;
            case 258: bps_ = (int)vals()[0]; break;
            case 259: comp = (int)vals()[0]; break;
            case 277: spp = (int)vals()[0]; break;
            case 284: planar = (int)vals()[0]; break;
            case 317: pred_ = (int)vals()[0]; break;
            case 322: tw_ = (int)vals()[0]; break;
            case 323: th_ = (int)vals()[0]; break;
            case 324: { auto v = vals(); off_.assign(v.begin(), v.end()); break; }
            case 325: { auto v = vals(); cnt_.assign(v.begin(), v.end()); break; }
            case 339: fmt = (int)vals()[0]; break;
            case 33550: scale = vals(); break;
            case 33922: tie = vals(); break;
            case 34735: {
                auto v = vals();
                for (size_t k = 4; k + 3 < v.size(); k += 4)
                    if ((int)v[k] == 1025 && (int)v[k + 1] == 0) rasterType = (int)v[k + 3];
                break;
            }
            case 42113: { auto v = vals(); noData.assign(v.begin(), v.end()); break; }
            }
        }
        if (comp != 1 && comp != 5 && comp != 8 && comp != 32946) { err = "unsupported TIFF compression " + std::to_string(comp); return false; }
        comp_ = comp;
        if (spp != 1 || planar != 1 || !(bps_ == 32 && fmt == 3) || tw_ <= 0 || th_ <= 0 || off_.empty() || off_.size() != cnt_.size()) {
            err = "unsupported elevation GeoTIFF layout"; return false;
        }
        if (scale.size() < 2 || tie.size() < 6) { err = "GeoTIFF has no georeferencing"; return false; }
        dx_ = scale[0]; dy_ = scale[1];
        // longitude of pixel centre col: x0_ + col*dx_
        double half = rasterType == 2 ? 0 : 0.5;
        x0_ = tie[3] + (half - tie[0]) * dx_;
        y0_ = tie[4] - (half - tie[1]) * dy_;
        if (!noData.empty()) noData_ = (float)std::atof(noData.c_str());
        across_ = (W_ + tw_ - 1) / tw_;
        return true;
    }
    float at(double lat, double lon) override {
        double fc = (lon - x0_) / dx_, fr = (y0_ - lat) / dy_;
        fc = std::max(0.0, std::min(W_ - 1.0, fc)); fr = std::max(0.0, std::min(H_ - 1.0, fr));
        int c0 = std::min(W_ - 2, (int)fc), r0 = std::min(H_ - 2, (int)fr);
        double u = fc - c0, v = fr - r0;
        float a = px(c0, r0), b = px(c0 + 1, r0), c = px(c0, r0 + 1), d = px(c0 + 1, r0 + 1);
        if (std::isnan(a) || std::isnan(b) || std::isnan(c) || std::isnan(d)) {
            float best = u < 0.5 ? (v < 0.5 ? a : c) : (v < 0.5 ? b : d);   // nearest when a neighbour is missing
            return best;
        }
        return (float)((a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v);
    }

private:
    std::string path_;
    std::ifstream f_;
    std::mutex mu_;
    bool le_ = true;
    int W_ = 0, H_ = 0, bps_ = 0, pred_ = 1, tw_ = 0, th_ = 0, comp_ = 1, across_ = 1;
    std::vector<uint64_t> off_, cnt_;
    double x0_ = 0, y0_ = 0, dx_ = 1, dy_ = 1;
    float noData_ = NaNf;
    std::list<std::pair<int, std::shared_ptr<std::vector<float>>>> lru_;

    uint16_t u16(const uint8_t* p) const { return le_ ? (uint16_t)(p[0] | p[1] << 8) : (uint16_t)(p[0] << 8 | p[1]); }
    uint32_t u32(const uint8_t* p) const { return le_ ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                                                      : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3]; }
    uint64_t u64(const uint8_t* p) const { uint64_t a = u32(p), b = u32(p + 4); return le_ ? (b << 32 | a) : (a << 32 | b); }
    bool read(uint64_t at, void* dst, size_t n) {
        f_.clear(); f_.seekg((std::streamoff)at); f_.read((char*)dst, (std::streamsize)n);
        return (size_t)f_.gcount() == n;
    }
    std::shared_ptr<std::vector<float>> tile(int idx) {
        for (auto it = lru_.begin(); it != lru_.end(); ++it)
            if (it->first == idx) { lru_.splice(lru_.begin(), lru_, it); return lru_.front().second; }
        auto t = std::make_shared<std::vector<float>>((size_t)tw_ * th_, NaNf);
        if (idx >= 0 && idx < (int)off_.size() && cnt_[idx] > 0) decode(idx, *t);
        lru_.emplace_front(idx, t);
        if (lru_.size() > 24) lru_.pop_back();
        return t;
    }
    void decode(int idx, std::vector<float>& out) {
        std::vector<uint8_t> raw((size_t)cnt_[idx]);
        if (!read(off_[idx], raw.data(), raw.size())) return;
        size_t need = (size_t)tw_ * th_ * 4;
        std::vector<uint8_t> b;
        if (comp_ == 1) b = std::move(raw);
        else if (comp_ == 5) { if (!lzwDecode(raw.data(), raw.size(), b, need)) return; }
        else {
            b.resize(need);
            int got = stbi_zlib_decode_buffer((char*)b.data(), (int)need, (const char*)raw.data(), (int)raw.size());
            if (got < (int)need) return;
        }
        if (b.size() < need) return;
        if (pred_ == 3) {   // floating-point predictor: byte differences, then MSB-first byte planes per row
            std::vector<uint8_t> row((size_t)tw_ * 4);
            for (int r = 0; r < th_; r++) {
                uint8_t* p = &b[(size_t)r * tw_ * 4];
                for (int i = 1; i < tw_ * 4; i++) p[i] = (uint8_t)(p[i] + p[i - 1]);
                for (int c = 0; c < tw_; c++) {
                    uint8_t be[4] = {p[c], p[tw_ + c], p[2 * tw_ + c], p[3 * tw_ + c]};
                    uint32_t v = (uint32_t)be[0] << 24 | (uint32_t)be[1] << 16 | (uint32_t)be[2] << 8 | be[3];
                    std::memcpy(&row[(size_t)c * 4], &v, 4);
                }
                std::memcpy(p, row.data(), row.size());
            }
            for (size_t i = 0; i < out.size(); i++) std::memcpy(&out[i], &b[i * 4], 4);
        } else {
            for (size_t i = 0; i < out.size(); i++) {
                const uint8_t* p = &b[i * 4];
                uint32_t v = le_ ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                                 : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
                std::memcpy(&out[i], &v, 4);
            }
        }
        for (auto& v : out) if (!(v > -1000 && v < 10000) || v == noData_) v = NaNf;
    }
    float px(int c, int r) {
        std::lock_guard<std::mutex> lk(mu_);
        int idx = (r / th_) * across_ + c / tw_;
        auto t = tile(idx);
        return (*t)[(size_t)(r % th_) * tw_ + (c % tw_)];
    }
};

// SRTM .hgt(.gz): big-endian int16 grid, rows north to south, corners on the degree lines.
class Hgt : public Raster {
public:
    bool open(const std::string& path, int latS, int lonW, std::string& err) {
        latS_ = latS; lonW_ = lonW;
        std::string gz;
        if (!platform::readFile(path, gz) || gz.size() < 18) { err = "cannot read " + path; return false; }
        const uint8_t* p = (const uint8_t*)gz.data();
        if (p[0] != 0x1f || p[1] != 0x8b || p[2] != 8) { err = "not a gzip file"; return false; }
        size_t o = 10;
        int flg = p[3];
        if (flg & 4) o += 2 + (p[10] | p[11] << 8);
        if (flg & 8) while (o < gz.size() && p[o++]) {}
        if (flg & 16) while (o < gz.size() && p[o++]) {}
        if (flg & 2) o += 2;
        uint32_t isize = (uint32_t)p[gz.size() - 4] | (uint32_t)p[gz.size() - 3] << 8 | (uint32_t)p[gz.size() - 2] << 16 | (uint32_t)p[gz.size() - 1] << 24;
        std::vector<char> b(isize);
        int got = stbi_zlib_decode_noheader_buffer(b.data(), (int)isize, (const char*)p + o, (int)(gz.size() - o));
        if (got != (int)isize) { err = "could not unpack " + path; return false; }
        N_ = (int)std::lround(std::sqrt(isize / 2.0));
        if ((size_t)N_ * N_ * 2 != isize) { err = "unexpected HGT size"; return false; }
        h_.resize((size_t)N_ * N_);
        for (size_t i = 0; i < h_.size(); i++) h_[i] = (int16_t)((uint8_t)b[i * 2] << 8 | (uint8_t)b[i * 2 + 1]);
        return true;
    }
    float at(double lat, double lon) override {
        double fc = (lon - lonW_) * (N_ - 1), fr = (latS_ + 1 - lat) * (N_ - 1);
        fc = std::max(0.0, std::min(N_ - 1.0, fc)); fr = std::max(0.0, std::min(N_ - 1.0, fr));
        int c0 = std::min(N_ - 2, (int)fc), r0 = std::min(N_ - 2, (int)fr);
        double u = fc - c0, v = fr - r0;
        auto g = [&](int c, int r) { int16_t x = h_[(size_t)r * N_ + c]; return x == -32768 ? NaNf : (float)x; };
        float a = g(c0, r0), b = g(c0 + 1, r0), c = g(c0, r0 + 1), d = g(c0 + 1, r0 + 1);
        if (std::isnan(a) || std::isnan(b) || std::isnan(c) || std::isnan(d)) return u < 0.5 ? (v < 0.5 ? a : c) : (v < 0.5 ? b : d);
        return (float)((a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v);
    }

private:
    int latS_ = 0, lonW_ = 0, N_ = 0;
    std::vector<int16_t> h_;
};

std::mutex rasterMu;
std::list<std::pair<std::string, std::shared_ptr<Raster>>> rasters;   // most recent first

std::shared_ptr<Raster> openRaster(const std::string& path, int latS, int lonW, std::string& err) {
    {
        std::lock_guard<std::mutex> lk(rasterMu);
        for (auto it = rasters.begin(); it != rasters.end(); ++it)
            if (it->first == path) { rasters.splice(rasters.begin(), rasters, it); return rasters.front().second; }
    }
    std::shared_ptr<Raster> r;
    if (path.size() > 3 && path.compare(path.size() - 3, 3, ".gz") == 0) {
        auto h = std::make_shared<Hgt>();
        if (!h->open(path, latS, lonW, err)) return nullptr;
        r = h;
    } else {
        auto g = std::make_shared<GeoTiff>();
        if (!g->open(path, err)) return nullptr;
        r = g;
    }
    std::lock_guard<std::mutex> lk(rasterMu);
    rasters.emplace_front(path, r);
    if (rasters.size() > 8) rasters.pop_back();
    return r;
}
} // namespace

void demCloseFiles() {
    std::lock_guard<std::mutex> lk(rasterMu);
    rasters.clear();
}

double demSampleFile(const std::string& path, double lat, double lon, int latS, int lonW) {
    std::string err;
    auto r = openRaster(path, latS, lonW, err);
    return r ? r->at(lat, lon) : NaNf;
}

bool demFillTile(int src, int z, int x, int y, std::vector<float>& h, std::string& err) {
    h.assign(65536, NaNf);
    if (src <= DEM_TERRARIUM || src >= DEM_COUNT) return true;
    double n = std::pow(2.0, z) * 256;
    const double PI = 3.14159265358979323846;
    std::map<std::pair<int, int>, std::shared_ptr<Raster>> cells;
    std::vector<double> lats(256), lons(256);
    for (int i = 0; i < 256; i++) {
        lons[i] = (x * 256 + i + 0.5) / n * 360 - 180;
        double my = PI * (1 - 2 * (y * 256 + i + 0.5) / n);
        lats[i] = std::atan(std::sinh(my)) * 180 / PI;
    }
    for (int r = 0; r < 256; r++)
        for (int c = 0; c < 256; c++) {
            int la = (int)std::floor(lats[r]), lo = (int)std::floor(lons[c]);
            auto key = std::make_pair(la, lo);
            auto it = cells.find(key);
            if (it == cells.end()) {
                bool noData = false;
                std::shared_ptr<Raster> ras;
                if (!demEnsureCell(src, la, lo, noData, err)) return false;
                if (!noData) {
                    ras = openRaster(demCellPath(src, la, lo), la, lo, err);
                    if (!ras) {   // damaged file: remove it so it is fetched again next time
                        std::error_code ec; fs::remove(u8(demCellPath(src, la, lo)), ec);
                        return false;
                    }
                }
                it = cells.emplace(key, ras).first;
            }
            if (it->second) h[(size_t)r * 256 + c] = it->second->at(lats[r], lons[c]);
        }
    return true;
}

} // namespace ohrp
