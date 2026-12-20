#include "ui/tilemap.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "ui/dem.h"
#include <cmath>
#include <map>
#include <memory>
#include <tuple>

namespace ohrp::ui {

const TileSource TILE_TOPO{"Topographic", "https://{s}.tile.opentopomap.org/{z}/{x}/{y}.png", 17,
                           "Map data (c) OpenStreetMap contributors, SRTM | Map style (c) OpenTopoMap (CC-BY-SA)", "topo"};
const TileSource TILE_OSM{"Street (OSM)", "https://tile.openstreetmap.org/{z}/{x}/{y}.png", 19, "(c) OpenStreetMap contributors", "osm"};
const TileSource TILE_ESRI{"Street (Esri)", "https://server.arcgisonline.com/ArcGIS/rest/services/World_Street_Map/MapServer/tile/{z}/{y}/{x}", 18,
                           "Tiles (c) Esri - Esri, HERE, Garmin, (c) OpenStreetMap contributors", "esri"};
const TileSource TILE_USGS{"USGS Topo (US)", "https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/{z}/{y}/{x}", 16,
                           "USGS The National Map", "usgs-topo", 0, true, "United States"};
const TileSource TILE_TOPORAMA{"Toporama (Canada)",
                               "https://maps.geogratis.gc.ca/wms/toporama_en?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=WMS-Toporama&STYLES=&SRS=EPSG:3857&BBOX={bbox}&WIDTH=256&HEIGHT=256&FORMAT=image/png",
                               17, "Toporama (c) Natural Resources Canada, Open Government Licence - Canada", "nrcan-toporama", 0, true, "Canada"};
const TileSource TILE_MAPTILER{"MapTiler Outdoor", "https://api.maptiler.com/maps/outdoor-v2/256/{z}/{x}/{y}.png?key={k}", 19,
                               "(c) MapTiler (c) OpenStreetMap contributors", "maptiler-outdoor", 1};
const TileSource TILE_THUNDER{"Thunderforest Outdoors", "https://tile.thunderforest.com/outdoors/{z}/{x}/{y}.png?apikey={k}", 19,
                              "Maps (c) Thunderforest, Data (c) OpenStreetMap contributors", "thunderforest-outdoors", 2};
const TileSource TILE_ESRITOPO{"Esri World Topographic", "https://server.arcgisonline.com/ArcGIS/rest/services/World_Topo_Map/MapServer/tile/{z}/{y}/{x}", 19,
                               "Sources: Esri, HERE, Garmin, FAO, NOAA, USGS, (c) OpenStreetMap contributors, GIS User Community", "esri-topo"};

std::vector<const TileSource*> withTopoMaps(std::vector<const TileSource*> v) {
    for (const TileSource* s : {&TILE_USGS, &TILE_TOPORAMA, &TILE_MAPTILER, &TILE_THUNDER, &TILE_ESRITOPO}) v.push_back(s);
    return v;
}
const std::vector<const TileSource*>& allTileSources() {
    static std::vector<const TileSource*> v = withTopoMaps({&TILE_OSM, &TILE_TOPO, &TILE_ESRI});
    return v;
}

double mercY(double lat) {
    double s = std::sin(clampd(lat, -85.05, 85.05) * D2R);
    return 0.5 - std::log((1 + s) / (1 - s)) / (4 * PI);
}
double mercLat(double y) { return R2D * (2 * std::atan(std::exp((0.5 - y) * 2 * PI)) - PI / 2); }

namespace {
enum class TState { Idle, Loading, Ready, Failed };
struct Tile {
    TState state = TState::Idle;
    unsigned tex = 0;
    int lastUsed = 0;
    double failedAt = 0;
};
using Key = std::tuple<const TileSource*, int, int, int>;
std::map<Key, std::shared_ptr<Tile>>& tiles() { static std::map<Key, std::shared_ptr<Tile>> m; return m; }
int frameNo = 0;
int loadingCount = 0;

} // namespace

std::string tileUrl(const TileSource* s, int z, int x, int y) {
    std::string u = s->url;
    auto rep = [&](const std::string& k, const std::string& v) { size_t p; while ((p = u.find(k)) != std::string::npos) u.replace(p, k.size(), v); };
    rep("{z}", std::to_string(z)); rep("{x}", std::to_string(x)); rep("{y}", std::to_string(y));
    rep("{s}", std::string(1, "abc"[(x + y) % 3]));
    if (s->account) rep("{k}", mapAccountKey(s->account));
    if (u.find("{bbox}") != std::string::npos) {
        const double R = 20037508.342789244, t = 2 * R / std::pow(2.0, z);
        rep("{bbox}", fmt("%.3f,%.3f,%.3f,%.3f", -R + x * t, R - (y + 1) * t, -R + (x + 1) * t, R - y * t));
    }
    return u;
}
void resetFailedTiles() {
    for (auto& kv : tiles()) if (kv.second->state == TState::Failed) kv.second->state = TState::Idle;
}
std::string offlineTilePath(const TileSource* s, int z, int x, int y) {
    return platform::joinPath(mapsDir(), std::string("tiles/") + s->key + "/" + std::to_string(z) + "/" + std::to_string(x) + "/" + std::to_string(y) + ".img");
}

namespace {
std::string cacheKey(const TileSource* s, int z, int x, int y) {
    return std::string("tiles/") + s->key + "/" + std::to_string(z) + "/" + std::to_string(x) + "/" + std::to_string(y) + ".img";
}

Tile* getTile(const TileSource* s, int z, int x, int y, bool request) {
    auto& m = tiles();
    Key k{s, z, x, y};
    auto it = m.find(k);
    if (it == m.end()) {
        if (!request) return nullptr;
        it = m.emplace(k, std::make_shared<Tile>()).first;
    }
    Tile* t = it->second.get();
    t->lastUsed = frameNo;
    if (request && (t->state == TState::Idle || (t->state == TState::Failed && ImGui::GetTime() - t->failedAt > 30)) && loadingCount < 12) {
        t->state = TState::Loading;
        loadingCount++;
        std::shared_ptr<Tile> sp = it->second;
        if (s->account && mapAccountKey(s->account).empty()) { t->state = TState::Failed; t->failedAt = ImGui::GetTime(); loadingCount--; return t; }
        std::string url = tileUrl(s, z, x, y), key = cacheKey(s, z, x, y), off = offlineTilePath(s, z, x, y);
        runAsync([sp, url, key, off] {
            platform::HttpResult r;
            if (platform::readFile(off, r.body) && !r.body.empty()) r.status = 200;   // downloaded for offline use
            else r = cachedGet(url, key, 30);
            auto img = std::make_shared<Image>();
            bool ok = r.ok() && decodeImage(r.body, *img);
            postToMain([sp, img, ok] {
                loadingCount--;
                if (ok) { sp->tex = createTexture(img->rgba.data(), img->w, img->h); sp->state = TState::Ready; }
                else { sp->state = TState::Failed; sp->failedAt = ImGui::GetTime(); }
            });
        });
    }
    return t;
}

void evict() {
    auto& m = tiles();
    if (m.size() < 500) return;
    for (auto it = m.begin(); it != m.end();) {
        Tile* t = it->second.get();
        if (frameNo - t->lastUsed > 300 && t->state != TState::Loading) {
            deleteTexture(t->tex);
            it = m.erase(it);
        } else ++it;
    }
}
} // namespace

double TileMap::worldPx() const { return 256.0 * std::pow(2.0, zoom_); }

ImVec2 TileMap::toScreen(double lat, double lon) const {
    double W = worldPx();
    double wx = (lon + 180) / 360, wy = mercY(lat);
    return ImVec2((float)(p0_.x + sz_.x / 2 + (wx - cx_) * W), (float)(p0_.y + sz_.y / 2 + (wy - cy_) * W));
}
ImVec2 TileMap::toScreenWrapped(double lat, double lon) const {
    double wx = (lon + 180) / 360;
    while (wx - cx_ > 0.5) wx -= 1;
    while (wx - cx_ < -0.5) wx += 1;
    return toScreen(lat, wx * 360 - 180);
}
LatLon TileMap::toLatLon(ImVec2 s) const {
    double W = worldPx();
    double wx = cx_ + (s.x - p0_.x - sz_.x / 2) / W, wy = cy_ + (s.y - p0_.y - sz_.y / 2) / W;
    double lon = wx * 360 - 180;
    lon = std::fmod(std::fmod(lon + 180, 360) + 360, 360) - 180;
    return {mercLat(wy), lon};
}
double TileMap::metresPerPixel(double lat) const { return 40075016.686 * std::cos(lat * D2R) / worldPx(); }
LatLon TileMap::centre() const { return {mercLat(cy_), cx_ * 360 - 180}; }

void TileMap::setView(double lat, double lon, double z) {
    cx_ = (lon + 180) / 360; cy_ = mercY(lat); zoom_ = clampd(z, 1, 18);
}
void TileMap::fitBounds(double s, double w, double n, double e, double pad) {
    double x0 = (w + 180) / 360, x1 = (e + 180) / 360, y0 = mercY(n), y1 = mercY(s);
    cx_ = (x0 + x1) / 2; cy_ = (y0 + y1) / 2;
    double dx = std::max(1e-9, (x1 - x0) * (1 + 2 * pad)), dy = std::max(1e-9, (y1 - y0) * (1 + 2 * pad));
    float W = sz_.x > 10 ? sz_.x : 800, H = sz_.y > 10 ? sz_.y : 500;
    double z = std::log2(std::min(W / (dx * 256), H / (dy * 256)));
    zoom_ = clampd(std::floor(z * 4) / 4, 1, sources_[sourceIndex]->maxZoom);
}

void TileMap::drawTiles() {
    const TileSource* src = sources_[sourceIndex];
    int zi = (int)std::floor(zoom_ + 0.25);
    zi = std::max(1, std::min(zi, src->maxZoom));
    double scale = std::pow(2.0, zoom_ - zi);   // screen px per tile px
    double W = worldPx(), tpx = 256 * scale;
    int n = 1 << zi;
    double left = cx_ * W - sz_.x / 2, top = cy_ * W - sz_.y / 2;   // world px at the top-left
    int tx0 = (int)std::floor(left / tpx), tx1 = (int)std::floor((left + sz_.x) / tpx);
    int ty0 = std::max(0, (int)std::floor(top / tpx)), ty1 = std::min(n - 1, (int)std::floor((top + sz_.y) / tpx));
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++) {
            int wx = ((tx % n) + n) % n;
            ImVec2 a((float)(p0_.x + tx * tpx - left), (float)(p0_.y + ty * tpx - top));
            ImVec2 b((float)(a.x + tpx), (float)(a.y + tpx));
            Tile* t = getTile(src, zi, wx, ty, true);
            if (t && t->state == TState::Ready) { dl_->AddImage(texId(t->tex), a, b); continue; }
            // fall back to a loaded ancestor tile, scaled up
            bool drawn = false;
            for (int up = 1; up <= 6 && zi - up >= 0 && !drawn; up++) {
                int az = zi - up, f = 1 << up;
                int ax = wx >> up, ay = ty >> up;
                Tile* p = getTile(src, az, ax, ay, false);
                if (p && p->state == TState::Ready) {
                    float u0 = (float)(wx - ax * f) / f, v0 = (float)(ty - ay * f) / f, du = 1.0f / f;
                    dl_->AddImage(texId(p->tex), a, b, ImVec2(u0, v0), ImVec2(u0 + du, v0 + du));
                    drawn = true;
                }
            }
            if (!drawn) dl_->AddRectFilled(a, b, IM_COL32(222, 226, 230, 255));
        }
}

bool TileMap::draw(const char* id, ImVec2 size) {
    frameNo = ImGui::GetFrameCount();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0) size.x = avail.x;
    if (size.y <= 0) size.y = avail.y;
    size.x = std::max(size.x, 50.0f); size.y = std::max(size.y, 50.0f);
    p0_ = ImGui::GetCursorScreenPos(); sz_ = size;
    ImGui::SetNextItemAllowOverlap();   // buttons drawn over the map win the mouse
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    hovered = ImGui::IsItemHovered();
    clicked = doubleClicked = false;
    dl_ = ImGui::GetWindowDrawList();
    dl_->PushClipRect(p0_, ImVec2(p0_.x + sz_.x, p0_.y + sz_.y), true);
    dl_->AddRectFilled(p0_, ImVec2(p0_.x + sz_.x, p0_.y + sz_.y), IM_COL32(170, 211, 223, 255));

    ImGuiIO& io = ImGui::GetIO();
    if (hovered) {
        hoverLL = toLatLon(io.MousePos);
        if (io.MouseWheel != 0) {
            LatLon before = toLatLon(io.MousePos);
            zoom_ = clampd(zoom_ + io.MouseWheel * 0.5, 1, sources_[sourceIndex]->maxZoom);
            // keep the point under the mouse fixed
            double W = worldPx();
            double wx = (before.lon + 180) / 360, wy = mercY(before.lat);
            double cxw = cx_ + (io.MousePos.x - p0_.x - sz_.x / 2) / W;
            while (wx - cxw > 0.5) wx -= 1; while (wx - cxw < -0.5) wx += 1;
            cx_ = wx - (io.MousePos.x - p0_.x - sz_.x / 2) / W;
            cy_ = wy - (io.MousePos.y - p0_.y - sz_.y / 2) / W;
        }
        if (ImGui::IsMouseClicked(0)) { pressed_ = true; pressPos_ = io.MousePos; dragging_ = false; }
        if (ImGui::IsMouseDoubleClicked(0)) { doubleClicked = true; clickLL = hoverLL; }
    }
    if (pressed_ && ImGui::IsMouseDown(0)) {
        ImVec2 d(io.MousePos.x - pressPos_.x, io.MousePos.y - pressPos_.y);
        if (!dragging_ && (std::fabs(d.x) + std::fabs(d.y)) > 4) dragging_ = true;
        if (dragging_ && dragEnabled) {
            double W = worldPx();
            cx_ -= io.MouseDelta.x / W; cy_ -= io.MouseDelta.y / W;
        }
    }
    if (pressed_ && ImGui::IsMouseReleased(0)) {
        if (!dragging_ && hovered) { clicked = true; clickLL = toLatLon(io.MousePos); }
        pressed_ = false; dragging_ = false;
    }
    cx_ = cx_ - std::floor(cx_);
    double half = sz_.y / 2 / worldPx();
    cy_ = clampd(cy_, std::min(0.5, half), std::max(0.5, 1 - half));

    drawTiles();
    evict();
    return hovered;
}

void TileMap::end() {
    const TileSource* src = sources_[sourceIndex];
    ImFont* sm = fonts().small;
    float fs = sm->FontSize;
    ImVec2 asz = sm->CalcTextSizeA(fs, 1e9f, 0, src->attribution);
    ImVec2 ap(p0_.x + sz_.x - asz.x - 6, p0_.y + sz_.y - asz.y - 3);
    dl_->AddRectFilled(ImVec2(ap.x - 4, ap.y - 1), ImVec2(p0_.x + sz_.x, p0_.y + sz_.y), IM_COL32(255, 255, 255, 190));
    dl_->AddText(sm, fs, ap, IM_COL32(40, 40, 40, 255), src->attribution);
    // scale bar
    {
        LatLon c = centre();
        double mpp = metresPerPixel(c.lat);
        double target = 110 * mpp;   // metres the bar may cover
        // choose a round length in the chosen units: miles / feet, or km / m
        double unitM = imperial() ? (target >= 1609.344 * 0.5 ? 1609.344 : 0.3048) : (target >= 1000 ? 1000 : 1);
        const char* un = imperial() ? (unitM > 1 ? "mi" : "ft") : (unitM > 1 ? "km" : "m");
        double tU = target / unitM;
        double nice = std::pow(10, std::floor(std::log10(tU)));
        double bestU = nice;
        for (double m : {1.0, 2.0, 5.0, 10.0}) if (nice * m <= tU) bestU = nice * m;
        double best = bestU * unitM;
        float px = (float)(best / mpp);
        ImVec2 sb(p0_.x + 10, p0_.y + sz_.y - 26);
        dl_->AddRectFilled(ImVec2(sb.x - 3, sb.y - 14), ImVec2(sb.x + px + 50, sb.y + 6), IM_COL32(255, 255, 255, 170), 3);
        dl_->AddLine(sb, ImVec2(sb.x + px, sb.y), IM_COL32(30, 30, 30, 255), 2);
        dl_->AddLine(ImVec2(sb.x, sb.y - 5), sb, IM_COL32(30, 30, 30, 255), 2);
        dl_->AddLine(ImVec2(sb.x + px, sb.y - 5), ImVec2(sb.x + px, sb.y), IM_COL32(30, 30, 30, 255), 2);
        std::string t = fmt("%g %s", bestU, un);
        dl_->AddText(sm, fs, ImVec2(sb.x + 2, sb.y - 14), IM_COL32(30, 30, 30, 255), t.c_str());
    }
    if (src->account && mapAccountKey(src->account).empty()) {
        std::string m = fmt("%s needs a free account key. Press Maps at the top of the window and paste your key.", src->name);
        boxedText(dl_, ImVec2(p0_.x + sz_.x / 2, p0_.y + sz_.y / 2), IM_COL32(20, 20, 20, 255), IM_COL32(255, 220, 120, 235), m.c_str(), true);
    }
    dl_->PopClipRect();
    // zoom buttons and layer picker (top right)
    ImVec2 keep = ImGui::GetCursorScreenPos();
    float bw = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(p0_.x + 8, p0_.y + 8));
    ImGui::PushID(this);
    if (ImGui::Button("+", ImVec2(bw, bw))) zoom_ = std::min<double>(zoom_ + 1, src->maxZoom);
    ImGui::SetCursorScreenPos(ImVec2(p0_.x + 8, p0_.y + 10 + bw));
    if (ImGui::Button("-", ImVec2(bw, bw))) zoom_ = std::max(1.0, zoom_ - 1);
    if (showLayerPicker && sources_.size() > 1) {
        float w = ImGui::GetFontSize() * 12;
        ImGui::SetCursorScreenPos(ImVec2(p0_.x + sz_.x - w - 8, p0_.y + 8));
        ImGui::SetNextItemWidth(w);
        if (ImGui::BeginCombo("##layer", sources_[sourceIndex]->name)) {
            for (int i = 0; i < (int)sources_.size(); i++)
                if (ImGui::Selectable(sources_[i]->name, i == sourceIndex)) { sourceIndex = i; zoom_ = std::min<double>(zoom_, sources_[i]->maxZoom); }
            ImGui::EndCombo();
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(keep);
}

void TileMap::polyline(const std::vector<LatLon>& pts, ImU32 col, float thick, bool dashed) {
    if (pts.size() < 2) return;
    std::vector<ImVec2> s; s.reserve(pts.size());
    double ref = cx_;
    for (auto& p : pts) {
        double wx = (p.lon + 180) / 360;
        while (wx - ref > 0.5) wx -= 1; while (wx - ref < -0.5) wx += 1;
        ref = wx;   // keep consecutive points continuous across the date line
        s.push_back(toScreen(p.lat, wx * 360 - 180));
    }
    if (!dashed) { dl_->AddPolyline(s.data(), (int)s.size(), col, 0, thick); return; }
    float on = 6, off = 6, acc = 0; bool draw = true;
    for (size_t i = 1; i < s.size(); i++) {
        ImVec2 a = s[i - 1], b = s[i];
        float L = std::hypot(b.x - a.x, b.y - a.y), pos = 0;
        while (pos < L) {
            float seg = std::min((draw ? on : off) - acc, L - pos);
            ImVec2 p1(a.x + (b.x - a.x) * pos / L, a.y + (b.y - a.y) * pos / L);
            ImVec2 p2(a.x + (b.x - a.x) * (pos + seg) / L, a.y + (b.y - a.y) * (pos + seg) / L);
            if (draw) dl_->AddLine(p1, p2, col, thick);
            pos += seg; acc += seg;
            if (acc >= (draw ? on : off) - 1e-3f) { acc = 0; draw = !draw; }
        }
    }
}

void TileMap::circleMetres(const LatLon& c, double r, ImU32 col, float thick, bool dashed) {
    std::vector<LatLon> pts;
    for (int i = 0; i <= 96; i++) {
        double brg = i * 360.0 / 96, d = r / 1000.0;
        pts.push_back(destPoint(c.lat, c.lon, brg, d));
    }
    polyline(pts, col, thick, dashed);
}

void TileMap::image(unsigned tex, double s, double w, double n, double e, float alpha) {
    ImVec2 a = toScreenWrapped(n, w);
    double W = worldPx();
    ImVec2 b(a.x + (float)((e - w) / 360 * W), a.y + (float)((mercY(s) - mercY(n)) * W));
    dl_->AddImage(texId(tex), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(alpha * 255)));
}

} // namespace ohrp::ui
