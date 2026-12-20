#include "ui/fetch.h"
#include "ui/dem.h"
#include "stb_image.h"
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace ohrp {

namespace {
struct Pool {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::function<void()>> jobs;
    std::vector<std::thread> threads;
    bool stop = false;
    std::atomic<int> active{0};
    std::mutex mainMu;
    std::vector<std::function<void()>> mainQ;
    void start() {
        unsigned n = std::max(4u, std::min(12u, std::thread::hardware_concurrency() + 2));
        for (unsigned i = 0; i < n; i++)
            threads.emplace_back([this] {
                for (;;) {
                    std::function<void()> job;
                    {
                        std::unique_lock<std::mutex> lk(mu);
                        cv.wait(lk, [this] { return stop || !jobs.empty(); });
                        if (stop) return;
                        job = std::move(jobs.front()); jobs.pop_front();
                        active++;
                    }
                    try { job(); } catch (...) {}
                    active--;
                }
            });
    }
};
Pool& pool() {
    static Pool* p = [] { auto* q = new Pool; q->start(); return q; }();
    return *p;
}
} // namespace

void runAsync(std::function<void()> work) {
    Pool& p = pool();
    { std::lock_guard<std::mutex> lk(p.mu); p.jobs.push_back(std::move(work)); }
    p.cv.notify_one();
}
void postToMain(std::function<void()> fn) {
    Pool& p = pool();
    std::lock_guard<std::mutex> lk(p.mainMu);
    p.mainQ.push_back(std::move(fn));
}
void pumpMain() {
    Pool& p = pool();
    std::vector<std::function<void()>> q;
    { std::lock_guard<std::mutex> lk(p.mainMu); q.swap(p.mainQ); }
    for (auto& f : q) f();
}
int pendingBackground() {
    Pool& p = pool();
    std::lock_guard<std::mutex> lk(p.mu);
    return (int)p.jobs.size() + p.active.load();
}
void shutdownWorkers() {
    Pool& p = pool();
    { std::lock_guard<std::mutex> lk(p.mu); p.stop = true; p.jobs.clear(); }
    p.cv.notify_all();
    // Workers may be blocked in a download; let the process exit without joining them.
    for (auto& t : p.threads) t.detach();
}

static std::string cacheDir() {
    static std::string d = platform::joinPath(platform::userDataDir(), "cache");
    return d;
}

platform::HttpResult cachedGet(const std::string& url, const std::string& key, int maxAgeDays) {
    namespace fs = std::filesystem;
    std::string path;
    if (maxAgeDays > 0 && !key.empty()) {
        path = platform::joinPath(cacheDir(), key);
        std::error_code ec;
        auto t = fs::last_write_time(fs::path(path), ec);
        if (!ec) {
            auto age = fs::file_time_type::clock::now() - t;
            if (age < std::chrono::hours(24 * maxAgeDays)) {
                platform::HttpResult r;
                if (platform::readFile(path, r.body) && !r.body.empty()) { r.status = 200; return r; }
            }
        }
    }
    platform::HttpResult r = platform::httpGet(url);
    if (r.ok() && !path.empty()) platform::writeFile(path, r.body);
    if (!r.ok() && !path.empty()) {   // offline: an old cached copy beats nothing
        platform::HttpResult old;
        if (platform::readFile(path, old.body) && !old.body.empty()) { old.status = 200; return old; }
    }
    return r;
}

bool decodeImage(const std::string& bytes, Image& out) {
    int w, h, n;
    unsigned char* px = stbi_load_from_memory((const unsigned char*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4);
    if (!px) return false;
    out.w = w; out.h = h;
    out.rgba.assign(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    return true;
}

// ---- elevation tiles ----
namespace {
std::mutex elevMu;
std::map<std::tuple<int, int, int, int>, std::weak_ptr<const ElevTile>> elevCache;
std::vector<std::shared_ptr<const ElevTile>> elevKeep;   // recently used, kept alive

std::shared_ptr<const ElevTile> fetchElev(int z, int x, int y, std::string& err) {
    int n = 1 << z;
    int wx = ((x % n) + n) % n;
    // The chosen elevation files are used for detailed tiles (zoom 11+, ~60 m and finer).
    // Coarser tiles come from Terrain Tiles, so a wide ground-wave area does not pull gigabytes of files.
    int src = z >= 11 ? demSource() : (int)DEM_TERRARIUM;
    auto key = std::make_tuple(src, z, wx, y);
    {
        std::lock_guard<std::mutex> lk(elevMu);
        auto it = elevCache.find(key);
        if (it != elevCache.end()) if (auto sp = it->second.lock()) return sp;
    }
    std::vector<float> dem;
    bool gaps = true;
    if (src != DEM_TERRARIUM) {
        if (!demFillTile(src, z, wx, y, dem, err)) return nullptr;
        gaps = false;
        for (float v : dem) if (std::isnan(v)) { gaps = true; break; }
        if (!gaps) {
            auto t = std::make_shared<ElevTile>();
            t->z = z; t->x = wx; t->y = y; t->h.resize(65536);
            for (int i = 0; i < 65536; i++) t->h[i] = std::max(0.0f, dem[i]);
            std::lock_guard<std::mutex> lk(elevMu);
            elevCache[key] = t;
            elevKeep.push_back(t);
            if (elevKeep.size() > 600) elevKeep.erase(elevKeep.begin(), elevKeep.begin() + 200);
            return t;
        }
    }
    std::string zxy = std::to_string(z) + "/" + std::to_string(wx) + "/" + std::to_string(y);
    auto r = cachedGet("https://s3.amazonaws.com/elevation-tiles-prod/terrarium/" + zxy + ".png", "terrarium/" + zxy + ".png", 365);
    if (!r.ok()) { err = "Could not download elevation data (" + r.error + ") - check your internet connection."; return nullptr; }
    Image img;
    if (!decodeImage(r.body, img) || img.w != 256 || img.h != 256) { err = "Elevation tile " + zxy + " could not be read."; return nullptr; }
    auto t = std::make_shared<ElevTile>();
    t->z = z; t->x = wx; t->y = y; t->h.resize(65536);
    for (int i = 0; i < 65536; i++) {
        const uint8_t* p = &img.rgba[(size_t)i * 4];
        t->h[i] = (float)std::max(0.0, p[0] * 256.0 + p[1] + p[2] / 256.0 - 32768);   // sea surface = 0
        if (!dem.empty() && !std::isnan(dem[i])) t->h[i] = std::max(0.0f, dem[i]);     // chosen source where it has data
    }
    std::lock_guard<std::mutex> lk(elevMu);
    elevCache[key] = t;
    elevKeep.push_back(t);
    if (elevKeep.size() > 600) elevKeep.erase(elevKeep.begin(), elevKeep.begin() + 200);
    return t;
}
} // namespace

void clearElevationCache() {
    std::lock_guard<std::mutex> lk(elevMu);
    elevCache.clear();
    elevKeep.clear();
}

bool elevationTiles(int z, const std::vector<std::pair<int, int>>& xy, std::vector<std::shared_ptr<const ElevTile>>& out, std::string& err,
                    std::function<void(int, int)> progress) {
    out.assign(xy.size(), nullptr);
    std::atomic<size_t> next{0};
    std::atomic<int> done{0};
    std::mutex emu;
    std::string firstErr;
    auto worker = [&] {
        for (;;) {
            size_t i = next++;
            if (i >= xy.size()) return;
            std::string e;
            out[i] = fetchElev(z, xy[i].first, xy[i].second, e);
            if (!out[i]) { std::lock_guard<std::mutex> lk(emu); if (firstErr.empty()) firstErr = e; }
            int d = ++done;
            if (progress) progress(d, (int)xy.size());
        }
    };
    int nt = (int)std::min<size_t>(8, xy.size());
    std::vector<std::thread> ts;
    for (int i = 0; i < nt; i++) ts.emplace_back(worker);
    for (auto& t : ts) t.join();
    if (!firstErr.empty()) { err = firstErr; return false; }
    return true;
}

double lonToX(double lon, int z) { return (lon + 180) / 360 * 256 * std::pow(2.0, z); }
double latToY(double lat, int z) {
    double s = std::sin(std::max(-85.0, std::min(85.0, lat)) * 3.14159265358979323846 / 180);
    return (0.5 - std::log((1 + s) / (1 - s)) / (4 * 3.14159265358979323846)) * 256 * std::pow(2.0, z);
}

bool ElevationSampler::load(int z, const std::vector<double>& lats, const std::vector<double>& lons, std::string& err,
                            std::function<void(int, int)> progress) {
    z_ = z;
    std::map<std::pair<int, int>, bool> need;
    for (size_t i = 0; i < lats.size(); i++) {
        double X = lonToX(lons[i], z) - 0.5, Y = latToY(lats[i], z) - 0.5;
        for (int dx = 0; dx <= 1; dx++)
            for (int dy = 0; dy <= 1; dy++) need[{(int)std::floor((X + dx) / 256), (int)std::floor((Y + dy) / 256)}] = true;
    }
    std::vector<std::pair<int, int>> list;
    for (auto& kv : need) list.push_back(kv.first);
    bool ok = elevationTiles(z, list, tiles_, err, progress);
    finish(list);
    return ok;
}

bool ElevationSampler::finish(const std::vector<std::pair<int, int>>& list) {
    grid_.clear(); gw_ = gh_ = 0;
    if (list.empty()) return false;
    int x0 = list[0].first, x1 = x0, y0 = list[0].second, y1 = y0;
    for (auto& p : list) { x0 = std::min(x0, p.first); x1 = std::max(x1, p.first); y0 = std::min(y0, p.second); y1 = std::max(y1, p.second); }
    gx0_ = x0; gy0_ = y0; gw_ = x1 - x0 + 1; gh_ = y1 - y0 + 1;
    grid_.assign((size_t)gw_ * gh_, nullptr);
    for (size_t i = 0; i < list.size(); i++)
        grid_[(size_t)(list[i].second - y0) * gw_ + (list[i].first - x0)] = tiles_[i].get();
    return true;
}

bool ElevationSampler::loadBox(int z, double w, double e, double s, double n, std::string& err) {
    z_ = z;
    int x0 = (int)std::floor(lonToX(w, z) / 256), x1 = (int)std::floor(lonToX(e, z) / 256);
    int y0 = (int)std::floor(latToY(n, z) / 256), y1 = (int)std::floor(latToY(s, z) / 256);
    std::vector<std::pair<int, int>> list;
    for (int ty = y0; ty <= y1; ty++) for (int tx = x0; tx <= x1; tx++) list.push_back({tx, ty});
    bool ok = elevationTiles(z, list, tiles_, err);
    finish(list);
    return ok;
}

const ElevTile* ElevationSampler::find(int tx, int ty) const {
    int i = tx - gx0_, j = ty - gy0_;
    if (i < 0 || j < 0 || i >= gw_ || j >= gh_) return nullptr;
    return grid_[(size_t)j * gw_ + i];
}

double ElevationSampler::at(double lat, double lon) const {
    double X = lonToX(lon, z_) - 0.5, Y = latToY(lat, z_) - 0.5;
    int i = (int)std::floor(X), j = (int)std::floor(Y);
    double fx = X - i, fy = Y - j;
    auto P = [&](int a, int b) -> double {
        int tx = (int)std::floor(a / 256.0), ty = (int)std::floor(b / 256.0);
        const ElevTile* t = find(tx, ty);
        return t ? t->h[(size_t)(b - ty * 256) * 256 + (a - tx * 256)] : 0.0;
    };
    return P(i, j) * (1 - fx) * (1 - fy) + P(i + 1, j) * fx * (1 - fy) + P(i, j + 1) * (1 - fx) * fy + P(i + 1, j + 1) * fx * fy;
}
double ElevationSampler::maxAt(double lat, double lon) const {
    double X = lonToX(lon, z_) - 0.5, Y = latToY(lat, z_) - 0.5;
    int i = (int)std::floor(X), j = (int)std::floor(Y);
    auto P = [&](int a, int b) -> double {
        int tx = (int)std::floor(a / 256.0), ty = (int)std::floor(b / 256.0);
        const ElevTile* t = find(tx, ty);
        return t ? t->h[(size_t)(b - ty * 256) * 256 + (a - tx * 256)] : 0.0;
    };
    return std::max(std::max(P(i, j), P(i + 1, j)), std::max(P(i, j + 1), P(i + 1, j + 1)));
}

} // namespace ohrp
