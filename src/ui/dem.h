// Elevation sources for the terrain calculations, and the "maps" folder
// beside the program where downloaded map tiles and elevation files are kept.
//
//  - Terrain Tiles (default): AWS Open Data Terrarium tiles, fetched per map tile
//    and cached like before.
//  - USGS 3DEP 1 arc-second (~30 m) and 1/3 arc-second (~10 m), US only.
//  - Copernicus GLO-30 (~30 m), worldwide.
//  - SRTM-format 1 arc-second HGT files (AWS Terrain Tiles "skadi" set), worldwide.
//
// The last four are 1 x 1 degree files. They are downloaded into
// maps/elevation/<source>/ when first needed (or in bulk from the Maps window)
// and read from there; web-mercator tiles are built from them on the fly.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ohrp {

const std::string& mapsDir();   // <program folder>/maps (or the user data folder if that is read-only)

enum DemSource { DEM_TERRARIUM = 0, DEM_3DEP30, DEM_3DEP10, DEM_COP30, DEM_SRTM, DEM_COUNT };
struct DemInfo {
    const char* key;        // folder name under maps/elevation
    const char* name;       // shown in menus
    const char* coverage;
    double mbPerCell;       // typical download size of one 1 x 1 degree file
};
const DemInfo& demInfo(int src);
int demSource();
void setDemSource(int src);        // also clears the in-memory elevation caches

std::string demCellUrl(int src, int latS, int lonW);
std::string demCellPath(int src, int latS, int lonW);
enum class CellState { Present, NoData, NotDownloaded };
CellState demCellState(int src, int latS, int lonW);
// Downloads one 1 x 1 degree file if it is not stored yet. Returns false on a
// download error; a place the provider has no file for (sea, outside the US) is
// remembered and returns true with noData set.
bool demEnsureCell(int src, int latS, int lonW, bool& noData, std::string& err,
                   const std::function<bool(uint64_t, uint64_t)>& progress = {});
// Elevation in metres for a 256 x 256 web-mercator tile; NaN where the source has no data.
bool demFillTile(int src, int z, int x, int y, std::vector<float>& h, std::string& err);

// For tests: decode a GeoTIFF / HGT file and sample it.
double demSampleFile(const std::string& path, double lat, double lon, int latS, int lonW);

} // namespace ohrp
