// Background work: a small thread pool, a main-thread completion queue,
// cached map/terrain tile downloads.
#pragma once
#include "platform/platform.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ohrp {

// Runs work on a background thread; done() later runs on the UI thread (in pump()).
void runAsync(std::function<void()> work);
void postToMain(std::function<void()> fn);
void pumpMain();                         // call once per frame on the UI thread
void shutdownWorkers();
int pendingBackground();                 // jobs queued or running

// Download with an on-disk cache (maxAgeDays <= 0 disables caching). Blocking; call from workers.
platform::HttpResult cachedGet(const std::string& url, const std::string& cacheKey, int maxAgeDays);

// ---- Terrarium elevation tiles (AWS Open Data, metres = R*256 + G + B/256 - 32768) ----
struct ElevTile { int z = 0, x = 0, y = 0; std::vector<float> h; };  // 256x256, sea floor clamped to 0
// Blocking (worker threads). Downloads missing tiles in parallel. Returns false on failure.
bool elevationTiles(int z, const std::vector<std::pair<int, int>>& xy, std::vector<std::shared_ptr<const ElevTile>>& out, std::string& err,
                    std::function<void(int, int)> progress = {});

// Bilinear-interpolated elevation sampler over a set of tiles at one zoom.
class ElevationSampler {
public:
    // Fetches the tiles needed to sample every point at zoom z. Blocking.
    bool load(int z, const std::vector<double>& lats, const std::vector<double>& lons, std::string& err,
              std::function<void(int, int)> progress = {});
    bool loadBox(int z, double w, double e, double s, double n, std::string& err);
    double at(double lat, double lon) const;           // 0 where no tile
    double maxAt(double lat, double lon) const;        // highest of the 4 surrounding samples (conservative for obstacles)
    int zoom() const { return z_; }
private:
    int z_ = 0;
    std::vector<std::shared_ptr<const ElevTile>> tiles_;
    int gx0_ = 0, gy0_ = 0, gw_ = 0, gh_ = 0;       // dense index over the loaded tiles
    std::vector<const ElevTile*> grid_;
    bool finish(const std::vector<std::pair<int, int>>& list);
    const ElevTile* find(int tx, int ty) const;
};

double lonToX(double lon, int z);   // web-mercator pixel coordinates at zoom z (256 px tiles)
double latToY(double lat, int z);

// Decoded RGBA image (for map tiles)
struct Image { int w = 0, h = 0; std::vector<uint8_t> rgba; };
bool decodeImage(const std::string& bytes, Image& out);

} // namespace ohrp
