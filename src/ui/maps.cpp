// "Maps" window: account keys for MapTiler and Thunderforest, the elevation
// source used by the calculations, downloading areas for offline use into the
// maps folder beside the program, and deleting what is stored there.
#include "app.h"
#include "imgui.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "ui/dem.h"
#include "ui/fetch.h"
#include "ui/tilemap.h"
#include <atomic>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

namespace ohrp {

void clearElevationCache();   // fetch.cpp
void demCloseFiles();         // dem.cpp

namespace ui {
namespace fs = std::filesystem;

namespace {
fs::path u8(const std::string& s) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

struct Box { double s, w, n, e; };
struct Preset { const char* name; std::vector<Box> boxes; };
const std::vector<Preset>& presets() {
    static const std::vector<Preset> P = {
        {"Box drawn on the map", {}},
        {"Lower 48 states", {{24.4, -125.0, 49.5, -66.9}}},
        {"Alaska", {{51.2, -179.9, 71.5, -129.9}}},
        {"Hawaii", {{18.8, -160.4, 22.3, -154.7}}},
        {"Canada", {{41.6, -141.1, 83.2, -52.6}}},
        {"US + Canada", {{24.4, -125.0, 49.5, -66.9}, {51.2, -179.9, 71.5, -129.9}, {18.8, -160.4, 22.3, -154.7}, {41.6, -141.1, 83.2, -52.6}}},
    };
    return P;
}

struct Target { const char* label; const TileSource* tiles; int dem; };
const std::vector<Target>& targets() {
    static const std::vector<Target> T = {
        {"USGS Topo map (US)", &TILE_USGS, -1},
        {"Toporama map (Canada)", &TILE_TOPORAMA, -1},
        {"Elevation: USGS 3DEP 30 m (US)", nullptr, DEM_3DEP30},
        {"Elevation: USGS 3DEP 10 m (US)", nullptr, DEM_3DEP10},
        {"Elevation: Copernicus GLO-30 (world)", nullptr, DEM_COP30},
        {"Elevation: SRTM 30 m (world)", nullptr, DEM_SRTM},
    };
    return T;
}

constexpr double TILE_KB = 20;            // typical topo map tile
constexpr uint64_t SMALL_AREA_TILES = 250000;   // zoom 14-15 only below this

struct Stored { std::string label, path; uint64_t files = 0, bytes = 0; };

struct State {
    std::mutex mu;
    std::string keys[3];
    bool open = false, loaded = false;
    int dem = DEM_TERRARIUM;
    int target = 0, preset = 1, maxZoom = 13;
    Box drawn{0, 0, 0, 0};
    bool haveDrawn = false, drawing = false, drawMode = false;
    LatLon dragA{};
    char keyBuf[3][128] = {};
    // download job
    std::atomic<bool> running{false}, cancel{false};
    std::atomic<uint64_t> done{0}, total{0}, failed{0}, bytes{0}, skipped{0};
    std::string status;
    // stored list
    std::vector<Stored> stored;
    std::atomic<bool> scanning{false};
    bool scanned = false;
    std::string confirmPath, confirmLabel;
    TileMap* map = nullptr;
};
State& S() { static State s; return s; }

std::string settingsPath() { return platform::joinPath(settingsDir(), "maps.json"); }

void save() {
    State& s = S();
    json j;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        j["maptilerKey"] = s.keys[1];
        j["thunderforestKey"] = s.keys[2];
    }
    j["elevation"] = demInfo(s.dem).key;
    j["download"] = {{"what", s.target}, {"region", s.preset}, {"maxZoom", s.maxZoom}};
    if (s.haveDrawn) j["download"]["box"] = {s.drawn.s, s.drawn.w, s.drawn.n, s.drawn.e};
    platform::writeFile(settingsPath(), j.dump(2));
}

std::string sizeText(double b) {
    if (b >= 1e12) return fmt("%.1f TB", b / 1e12);
    if (b >= 1e9) return fmt("%.1f GB", b / 1e9);
    if (b >= 1e6) return fmt("%.0f MB", b / 1e6);
    return fmt("%.0f KB", b / 1e3);
}

std::vector<Box> regionBoxes() {
    State& s = S();
    if (s.preset == 0) return s.haveDrawn ? std::vector<Box>{s.drawn} : std::vector<Box>{};
    return presets()[s.preset].boxes;
}

int tx(double lon, int z) { return std::max(0, std::min((1 << z) - 1, (int)std::floor((lon + 180) / 360 * (1 << z)))); }
int ty(double lat, int z) { return std::max(0, std::min((1 << z) - 1, (int)std::floor(mercY(lat) * (1 << z)))); }

uint64_t tileCount(const std::vector<Box>& boxes, int maxZ) {
    uint64_t n = 0;
    for (auto& b : boxes)
        for (int z = 0; z <= maxZ; z++) n += (uint64_t)(tx(b.e, z) - tx(b.w, z) + 1) * (uint64_t)(ty(b.s, z) - ty(b.n, z) + 1);
    return n;
}
std::vector<std::pair<int, int>> cells(const std::vector<Box>& boxes) {
    std::set<std::pair<int, int>> c;
    for (auto& b : boxes)
        for (int la = (int)std::floor(b.s); la < (int)std::ceil(b.n); la++)
            for (int lo = (int)std::floor(b.w); lo < (int)std::ceil(b.e); lo++) c.insert({la, lo});
    return {c.begin(), c.end()};
}

void setStatus(const std::string& m) { std::lock_guard<std::mutex> lk(S().mu); S().status = m; }

void rescan() {
    State& s = S();
    if (s.scanning.exchange(true)) return;
    std::thread([] {
        std::vector<Stored> out;
        auto scan = [&](const std::string& label, const std::string& p, bool tiles) {
            Stored st{label, p};
            std::error_code ec;
            if (!fs::is_directory(u8(p), ec)) return;
            for (auto it = fs::recursive_directory_iterator(u8(p), ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                auto ext = it->path().extension().string();
                if (ext == ".none" || ext == ".part") continue;
                st.files++;
                st.bytes += it->file_size(ec);
            }
            (void)tiles;
            out.push_back(st);
        };
        for (const TileSource* t : allTileSources())
            scan(std::string("Map: ") + t->name, platform::joinPath(mapsDir(), std::string("tiles/") + t->key), true);
        for (int d = 1; d < DEM_COUNT; d++)
            scan(std::string("Elevation: ") + demInfo(d).name, platform::joinPath(platform::joinPath(mapsDir(), "elevation"), demInfo(d).key), false);
        postToMain([out] { S().stored = out; S().scanning = false; S().scanned = true; });
    }).detach();
}

void startDownload() {
    State& s = S();
    if (s.running) return;
    const Target t = targets()[s.target];
    std::vector<Box> boxes = regionBoxes();
    if (boxes.empty()) { setStatus("Draw a box on the map first."); return; }
    int maxZ = s.maxZoom;
    if (t.tiles && maxZ > 13 && tileCount(boxes, maxZ) > SMALL_AREA_TILES) maxZ = 13;
    s.cancel = false; s.done = 0; s.failed = 0; s.bytes = 0; s.skipped = 0;
    s.total = t.tiles ? tileCount(boxes, maxZ) : cells(boxes).size();
    s.running = true;
    setStatus("Starting...");
    std::thread([t, boxes, maxZ] {
        State& s = S();
        std::string err;
        if (t.tiles) {
            // walk every tile, box by box and zoom by zoom; 4 polite connections
            std::mutex gm;
            size_t bi = 0; int z = 0, x = 0, y = 0; bool started = false, finished = false;
            auto next = [&](int& oz, int& ox, int& oy) {
                std::lock_guard<std::mutex> lk(gm);
                if (finished) return false;
                if (!started) { started = true; z = 0; x = tx(boxes[0].w, 0); y = ty(boxes[0].n, 0); }
                else if (++x > tx(boxes[bi].e, z)) {
                    x = tx(boxes[bi].w, z);
                    if (++y > ty(boxes[bi].s, z)) {
                        if (++z > maxZ) { z = 0; if (++bi >= boxes.size()) { finished = true; return false; } }
                        x = tx(boxes[bi].w, z); y = ty(boxes[bi].n, z);
                    }
                }
                oz = z; ox = x; oy = y;
                return true;
            };
            std::atomic<int> fails{0};
            auto work = [&] {
                int a, b, c;
                while (!s.cancel && next(a, b, c)) {
                    std::string path = offlineTilePath(t.tiles, a, b, c);
                    std::error_code ec;
                    if (fs::exists(u8(path), ec)) { s.skipped++; s.done++; continue; }
                    auto r = platform::httpGet(tileUrl(t.tiles, a, b, c), 30);
                    if (!r.ok()) r = platform::httpGet(tileUrl(t.tiles, a, b, c), 30);   // one retry
                    const auto* p = (const unsigned char*)r.body.data();
                    bool img = r.ok() && r.body.size() > 8 && ((p[0] == 0x89 && p[1] == 'P') || (p[0] == 0xFF && p[1] == 0xD8));
                    if (img && platform::writeFile(path, r.body)) { s.bytes += r.body.size(); fails = 0; }
                    else { s.failed++; if (++fails > 60) { setStatus("Stopped: the map server is not answering (" + (r.error.empty() ? std::string("not an image") : r.error) + ")."); s.cancel = true; } }
                    s.done++;
                }
            };
            std::vector<std::thread> ws;
            for (int i = 0; i < 4; i++) ws.emplace_back(work);
            for (auto& w : ws) w.join();
        } else {
            auto list = cells(boxes);
            std::atomic<size_t> idx{0};
            std::mutex em;
            auto work = [&] {
                for (;;) {
                    size_t i = idx++;
                    if (i >= list.size() || s.cancel) return;
                    bool noData = false;
                    std::string e;
                    uint64_t last = 0;
                    if (demCellState(t.dem, list[i].first, list[i].second) != CellState::NotDownloaded) s.skipped++;
                    bool ok = demEnsureCell(t.dem, list[i].first, list[i].second, noData, e, [&](uint64_t got, uint64_t) {
                        s.bytes += got - last; last = got; return !s.cancel.load(); });
                    if (!ok) { s.failed++; std::lock_guard<std::mutex> lk(em); if (err.empty()) err = e; }
                    s.done++;
                }
            };
            std::vector<std::thread> ws;
            for (int i = 0; i < 2; i++) ws.emplace_back(work);
            for (auto& w : ws) w.join();
        }
        std::string msg;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            msg = s.status;
        }
        if (s.cancel && msg.rfind("Stopped", 0) != 0) msg = "Cancelled. What was downloaded is kept; press Download again to carry on.";
        else if (!s.cancel) msg = fmt("Finished: %s new, %s already stored, %s failed.", thousands((double)(s.done - s.skipped - s.failed)).c_str(),
                                      thousands((double)s.skipped).c_str(), thousands((double)s.failed).c_str()) + (err.empty() ? "" : " " + err);
        setStatus(msg);
        postToMain([] { S().running = false; rescan(); });
    }).detach();
}

void loadOnce() {
    State& s = S();
    if (s.loaded) return;
    s.loaded = true;
    std::string txt;
    if (platform::readFile(settingsPath(), txt)) {
        json j = json::parse(txt, nullptr, false);
        if (j.is_object()) {
            s.keys[1] = j.value("maptilerKey", std::string());
            s.keys[2] = j.value("thunderforestKey", std::string());
            std::string e = j.value("elevation", std::string());
            for (int d = 0; d < DEM_COUNT; d++) if (e == demInfo(d).key) s.dem = d;
            if (j.contains("download") && j["download"].is_object()) {
                auto& d = j["download"];
                s.target = std::max(0, std::min((int)targets().size() - 1, d.value("what", 0)));
                s.preset = std::max(0, std::min((int)presets().size() - 1, d.value("region", 1)));
                s.maxZoom = std::max(1, std::min(15, d.value("maxZoom", 13)));
                if (d.contains("box") && d["box"].is_array() && d["box"].size() == 4) {
                    s.drawn = {d["box"][0].get<double>(), d["box"][1].get<double>(), d["box"][2].get<double>(), d["box"][3].get<double>()};
                    s.haveDrawn = true;
                }
            }
        }
    }
    for (int i = 1; i < 3; i++) std::snprintf(s.keyBuf[i], sizeof s.keyBuf[i], "%s", s.keys[i].c_str());
    setDemSource(s.dem);
}

void keyRow(int i, const char* label, const char* url, const char* site) {
    State& s = S();
    rowLabel(label, ImGui::GetFontSize() * 9);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
    ImGui::InputText((std::string("##key") + std::to_string(i)).c_str(), s.keyBuf[i], sizeof s.keyBuf[i]);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        std::string k = s.keyBuf[i];
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        while (!k.empty() && (k.front() == ' ' || k.front() == '\t')) k.erase(k.begin());
        { std::lock_guard<std::mutex> lk(s.mu); s.keys[i] = k; }
        save();
        resetFailedTiles();
    }
    ImGui::SameLine();
    linkText(site, url);
}
} // namespace

std::string mapAccountKey(int account) {
    if (account < 1 || account > 2) return {};
    loadOnce();
    std::lock_guard<std::mutex> lk(S().mu);
    return S().keys[account];
}

void initMaps() { loadOnce(); }
void openMaps() { loadOnce(); S().open = true; if (!S().scanned) rescan(); }
bool mapsBusy() { return S().running || S().scanning; }

void drawMapsWindow() {
    State& s = S();
    if (!s.open) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(vp->WorkSize.x * 0.92f, ImGui::GetFontSize() * 62), vp->WorkSize.y * 0.9f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y / 2), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin("Maps and elevation###ohrpmaps", &s.open, ImGuiWindowFlags_NoCollapse)) { ImGui::End(); return; }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) s.open = false;
    if (ImGui::Button("? Help on topographical maps")) openHelp("maps");

    sectionTitle("Map styles");
    wrappedMuted("Pick a map style from the menu at the top right of any map. USGS Topo covers the US and Toporama covers Canada; "
                 "MapTiler Outdoor, Thunderforest Outdoors and Esri World Topographic cover the world.");

    sectionTitle("Account keys (free sign-up)");
    keyRow(1, "MapTiler key", "https://cloud.maptiler.com/account/keys/", "Get a MapTiler key");
    keyRow(2, "Thunderforest key", "https://manage.thunderforest.com/", "Get a Thunderforest key");
    wrappedMuted("Paste the key and press Tab or Enter. It is saved in settings\\maps.json beside the program.");

    sectionTitle("Elevation used by the calculations");
    rowLabel("Elevation data", ImGui::GetFontSize() * 9);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
    if (ImGui::BeginCombo("##dem", demInfo(s.dem).name)) {
        for (int d = 0; d < DEM_COUNT; d++)
            if (ImGui::Selectable(fmt("%s - %s", demInfo(d).name, demInfo(d).coverage).c_str(), d == s.dem)) { s.dem = d; setDemSource(d); save(); }
        ImGui::EndCombo();
    }
    if (s.dem == DEM_TERRARIUM)
        wrappedMuted("Terrain Tiles are fetched a small piece at a time as needed and need no download.");
    else
        wrappedMuted(fmt("Used for detailed terrain: Line of sight paths and coverage, and ground wave near the station. Wider areas still use Terrain Tiles. "
                         "Each 1 x 1 degree square is about %.0f MB and is downloaded into the maps folder the first time it is needed, "
                         "so the first check in a new area can take a while. Places this source does not cover fall back to Terrain Tiles. "
                         "Press Check path or Calculate again after changing this.", demInfo(s.dem).mbPerCell).c_str());

    sectionTitle("Download an area for offline use");
    float lw = ImGui::GetFontSize() * 9;
    rowLabel("What", lw); ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
    ImGui::BeginDisabled(s.running);
    if (ImGui::BeginCombo("##what", targets()[s.target].label)) {
        for (int i = 0; i < (int)targets().size(); i++) if (ImGui::Selectable(targets()[i].label, i == s.target)) { s.target = i; save(); }
        ImGui::EndCombo();
    }
    rowLabel("Region", lw); ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
    if (ImGui::BeginCombo("##region", presets()[s.preset].name)) {
        for (int i = 0; i < (int)presets().size(); i++) if (ImGui::Selectable(presets()[i].name, i == s.preset)) { s.preset = i; save(); }
        ImGui::EndCombo();
    }
    if (s.preset == 0) {
        ImGui::SameLine();
        if (ImGui::Button(s.drawMode ? "Drag on the map..." : "Draw box")) s.drawMode = !s.drawMode;
    }
    const Target& t = targets()[s.target];
    std::vector<Box> boxes = regionBoxes();
    if (t.tiles) {
        rowLabel("Most detail", lw); ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::SliderInt("##mz", &s.maxZoom, 6, 15, "zoom %d")) save();
        ImGui::SameLine();
        ui::mutedText(s.maxZoom <= 10 ? "region" : s.maxZoom <= 13 ? "towns and roads" : "streets");
    }
    ImGui::EndDisabled();
    std::string est;
    bool tooBig = false;
    if (boxes.empty()) est = "Choose a region, or press Draw box and drag a box on the map below.";
    else if (t.tiles) {
        uint64_t n = tileCount(boxes, s.maxZoom);
        tooBig = s.maxZoom > 13 && n > SMALL_AREA_TILES;
        est = fmt("About %s tiles, roughly %s (less over sea).", thousands((double)n).c_str(), sizeText(n * TILE_KB * 1000).c_str());
        if (tooBig) est += fmt(" Zoom 14 and 15 are only for small areas (under %s tiles); this area would be fetched to zoom 13.", thousands((double)SMALL_AREA_TILES).c_str());
    } else {
        size_t n = cells(boxes).size();
        est = fmt("%s %s of 1 x 1 degree, up to %s. Squares that are all sea, or outside the source's coverage, have no file and take no space.",
                  thousands((double)n).c_str(), n == 1 ? "square" : "squares", sizeText(n * demInfo(t.dem).mbPerCell * 1e6).c_str());
    }
    wrappedMuted(est.c_str());
    if (!s.running) {
        ImGui::BeginDisabled(boxes.empty());
        if (ImGui::Button("Download", ImVec2(ImGui::GetFontSize() * 9, 0))) startDownload();
        ImGui::EndDisabled();
    } else {
        if (ImGui::Button("Cancel", ImVec2(ImGui::GetFontSize() * 9, 0))) s.cancel = true;
        ImGui::SameLine();
        double f = s.total ? (double)s.done / s.total : 0;
        ImGui::ProgressBar((float)f, ImVec2(ImGui::GetFontSize() * 22, 0),
                           fmt("%s / %s  (%s)", thousands((double)s.done).c_str(), thousands((double)s.total).c_str(), sizeText((double)s.bytes).c_str()).c_str());
    }
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.status.empty() && !s.running) wrappedMuted(s.status.c_str());
    }

    // region map
    static TileMap mm(std::vector<const TileSource*>{&TILE_OSM, &TILE_USGS, &TILE_TOPO});
    static int fitted = -2;
    if (fitted != s.preset && !regionBoxes().empty() && mm.size().x > 60) {
        double bs = 90, bw = 180, bn = -90, be = -180;
        for (auto& b : regionBoxes()) { bs = std::min(bs, b.s); bw = std::min(bw, b.w); bn = std::max(bn, b.n); be = std::max(be, b.e); }
        mm.fitBounds(bs, bw, bn, be, 0.08);
        fitted = s.preset;
    } else if (fitted == -2) { mm.setView(50, -100, 2.5); fitted = -3; }
    mm.dragEnabled = !s.drawMode;
    mm.draw("##mapsmap", ImVec2(0, std::max(220.0f, ImGui::GetContentRegionAvail().y * 0.45f)));
    if (s.drawMode && mm.hovered && ImGui::IsMouseClicked(0)) { s.drawing = true; s.dragA = mm.hoverLL; }
    if (s.drawing) {
        LatLon b = mm.toLatLon(ImGui::GetIO().MousePos);
        s.drawn = {std::min(s.dragA.lat, b.lat), std::min(s.dragA.lon, b.lon), std::max(s.dragA.lat, b.lat), std::max(s.dragA.lon, b.lon)};
        s.haveDrawn = true;
        if (ImGui::IsMouseReleased(0)) { s.drawing = false; s.drawMode = false; save(); }
    }
    for (auto& b : regionBoxes()) {
        std::vector<LatLon> r{{b.n, b.w}, {b.n, b.e}, {b.s, b.e}, {b.s, b.w}, {b.n, b.w}};
        mm.polyline(r, IM_COL32(220, 40, 40, 230), 2.5f);
    }
    if (s.drawMode) boxedText(mm.drawList(), ImVec2(mm.origin().x + mm.size().x / 2, mm.origin().y + 10), IM_COL32(20, 20, 20, 255),
                              IM_COL32(255, 220, 120, 235), "Drag a box over the area to download", true);
    mm.end();

    sectionTitle("Stored in the maps folder");
    ui::wrappedMuted(mapsDir().c_str());
    if (ImGui::Button(s.scanning ? "Counting..." : "Refresh list")) rescan();
    uint64_t totalB = 0;
    bool askDelete = false;
    if (ImGui::BeginTable("##stored", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("What"); ImGui::TableSetupColumn("Files"); ImGui::TableSetupColumn("Size"); ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        int row = 0;
        for (auto& st : s.stored) {
            totalB += st.bytes;
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(st.label.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(thousands((double)st.files).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(sizeText((double)st.bytes).c_str());
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(s.running);
            if (ImGui::SmallButton(fmt("Delete##d%d", row).c_str())) { s.confirmPath = st.path; s.confirmLabel = st.label; askDelete = true; }
            ImGui::EndDisabled();
            row++;
        }
        ImGui::EndTable();
    }
    if (s.scanned && s.stored.empty()) mutedText("Nothing stored yet.");
    else if (!s.stored.empty()) {
        mutedText("Total %s", sizeText((double)totalB).c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(s.running);
        if (ImGui::SmallButton("Delete everything")) { s.confirmPath = mapsDir(); s.confirmLabel = "everything in the maps folder"; askDelete = true; }
        ImGui::EndDisabled();
    }
    if (askDelete) ImGui::OpenPopup("Delete?##maps");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Delete?##maps", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Delete %s?", s.confirmLabel.c_str());
        mutedText("Maps and elevation are downloaded again when needed.");
        if (ImGui::Button("Delete", ImVec2(120, 0))) {
            std::string p = s.confirmPath;
            demCloseFiles();
            clearElevationCache();
            s.scanning = true;
            std::thread([p] {
                std::error_code ec;
                if (p == mapsDir()) {
                    for (auto& e : fs::directory_iterator(u8(p), ec)) fs::remove_all(e.path(), ec);
                } else fs::remove_all(u8(p), ec);
                postToMain([] { S().scanning = false; rescan(); });
            }).detach();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

} // namespace ui
} // namespace ohrp
