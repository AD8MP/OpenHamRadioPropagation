// Line of sight tab: terrain-aware VHF/UHF path planner (from LineofSight by AD8MP).
#include "app.h"
#include "core/los.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "ui/setups.h"
#include "ui/tilemap.h"
#include "imgui.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

namespace ohrp {
namespace {

using ui::fmt;
using namespace los;
constexpr double FT = 0.3048;

static std::string urlEncode(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else o += fmt("%%%02X", c);
    }
    return o;
}

struct Station { bool set = false; LatLon p; std::string label, query; };

struct Coverage {
    unsigned tex = 0; int W = 0, H = 0;
    double s = 0, w = 0, n = 0, e = 0, rA = 0, rB = 0;
    std::vector<uint8_t> mask;   // per pixel: bit 0 = A sees, bit 1 = B sees
};

class LosTab : public Tab {
public:
    LosTab() : map_(ui::withTopoMaps({&ui::TILE_TOPO, &ui::TILE_OSM})) { map_.setView(39.5, -98.35, 4); }
    ~LosTab() override { ui::deleteTexture(cov_.tex); }
    const char* title() const override { return "  Line of sight  "; }
    const char* key() const override { return "los"; }
    void draw() override;
    void loadState(const json& j) override;
    json saveState() const override;
    bool animating() const override { return busy_ || covBusy_; }

private:
    char locA_[128] = "39.7392, -104.9903", locB_[128] = "40.0150, -105.2705";
    double hA_ = 30, hB_ = 30, freq_ = 146.52, kf_ = 4.0 / 3, cover_ = 30;   // heights and cover in display units
    int covMode_ = 0;   // 0: bare line of sight, 1: also 60% of the first Fresnel zone clear (strict)
    bool feet_ = true;
    bool covOn_ = false, covHi_ = false, showA_ = true, showB_ = true;
    int covRange_ = 0;   // 0 auto, else km
    int opacity_ = 40;
    int mapLayer_ = 0;
    Station st_[2];
    std::shared_ptr<PathResult> res_;
    std::string err_, covMsg_;
    bool busy_ = false, covBusy_ = false;
    std::atomic<int> gen_{0}, covGen_{0};
    Coverage cov_;
    ui::TileMap map_;
    ui::SetupStore setups_{"los", "name, e.g. Home to repeater"};
    int picking_ = -1, dragging_ = -1;
    bool fitPending_ = false, firstRun_ = true;

    double unit() const { return feet_ ? FT : 1; }
    // Follow the program-wide Imperial / Metric choice: convert the typed heights when it changes.
    void syncUnits() {
        bool nf = ui::imperial();
        if (nf == feet_) return;
        double f = nf ? 1 / FT : FT;
        hA_ = std::round(hA_ * f * 10) / 10; hB_ = std::round(hB_ * f * 10) / 10; cover_ = std::round(cover_ * f * 10) / 10;
        feet_ = nf;
        if (cov_.W > 0) covMsg_ = "Coverage radius A " + fmtD(cov_.rA) + ", B " + fmtD(cov_.rB) + ". Receiving antenna assumed at the other station's height.";
        markStateDirty();
    }
    void paintCoverage();
    std::string fmtH(double m) const { return feet_ ? ui::thousands(m / FT) + " ft" : ui::thousands(m) + " m"; }
    static std::string fmtD(double m) { return ui::fmtDist(m / 1000, 1); }
    void run();
    void coverage();
    void drawControls();
    void drawMap(ImVec2 size);
    void drawProfile(ImVec2 size);
    void setFromMap(int k, const LatLon& p);
};

void LosTab::loadState(const json& j) {
    if (j.is_object()) {
        auto str = [&](const char* k, char* buf, size_t n) { if (j.contains(k) && j[k].is_string()) std::snprintf(buf, n, "%s", j[k].get<std::string>().c_str()); };
        str("locA", locA_, sizeof locA_); str("locB", locB_, sizeof locB_);
        hA_ = j.value("hA", hA_); hB_ = j.value("hB", hB_); freq_ = j.value("freq", freq_); kf_ = j.value("kf", kf_);
        feet_ = j.value("units", std::string("ft")) == "ft";
        cover_ = j.contains("coverH") ? std::max(0.0, j.value("coverH", 30.0)) : (j.value("units", std::string("ft")) == "ft" ? 30.0 : 9.1); covMode_ = j.value("covTest", std::string("los")) == "fresnel" ? 1 : 0; covOn_ = j.value("covOn", covOn_); showA_ = j.value("covA", true); showB_ = j.value("covB", true); covHi_ = j.value("covDetail", std::string("n")) == "h";
        covRange_ = j.value("covRange", 0); opacity_ = j.value("op", opacity_);
        map_.sourceIndex = std::max(0, std::min(6, j.value("layer", 0)));
    }
}
json LosTab::saveState() const {
    return {{"locA", locA_}, {"locB", locB_}, {"hA", hA_}, {"hB", hB_}, {"units", feet_ ? "ft" : "m"}, {"freq", freq_}, {"kf", kf_},
            {"coverH", cover_}, {"covTest", covMode_ ? "fresnel" : "los"}, {"covOn", covOn_}, {"covA", showA_}, {"covB", showB_}, {"covRange", covRange_}, {"covDetail", covHi_ ? "h" : "n"}, {"op", opacity_}, {"layer", map_.sourceIndex}};
}

// Resolve both stations (lat/lon, grid or a place name), fetch terrain, analyse.
void LosTab::run() {
    err_.clear();
    busy_ = true;
    int g = ++gen_;
    std::string qa = locA_, qb = locB_;
    Station sa = st_[0], sb = st_[1];
    double hA = hA_ * unit(), hB = hB_ * unit(), f = (freq_ > 0 ? freq_ : 146.52) * 1e6, k = kf_, cover = std::max(0.0, cover_) * unit();
    runAsync([this, g, qa, qb, sa, sb, hA, hB, f, k, cover] {
        auto resolve = [](const std::string& v0, Station st, char which, std::string& err) -> Station {
            std::string v = v0;
            while (!v.empty() && std::isspace((unsigned char)v.back())) v.pop_back();
            while (!v.empty() && std::isspace((unsigned char)v.front())) v.erase(v.begin());
            if (v.empty()) { err = fmt("Enter a location for station %c.", which); return st; }
            if (auto ll = parseLatLon(v)) { st.set = true; st.p = *ll; st.label.clear(); st.query.clear(); return st; }
            if (auto gl = gridToLL(v)) { st.set = true; st.p = *gl; st.label = "grid centre"; st.query.clear(); return st; }
            if (st.set && st.query == v) return st;
            auto r = platform::httpGet("https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" + urlEncode(v));
            if (!r.ok()) { err = fmt("Station %c: place search failed (%s).", which, r.error.c_str()); return st; }
            auto j = json::parse(r.body, nullptr, false);
            if (j.is_discarded() || !j.contains("results") || !j["results"].is_array() || j["results"].empty()) {
                err = fmt("Station %c: couldn't find \"%s\". Try a grid locator or lat, lon.", which, v.c_str()); return st;
            }
            const json& p = j["results"][0];
            st.set = true; st.p = {p.value("latitude", 0.0), p.value("longitude", 0.0)}; st.query = v;
            std::string lab;
            for (const char* key : {"name", "admin1", "country_code"}) if (p.contains(key) && p[key].is_string()) lab += (lab.empty() ? "" : ", ") + p[key].get<std::string>();
            st.label = lab;
            return st;
        };
        std::string err;
        Station A = resolve(qa, sa, 'A', err);
        Station B = err.empty() ? resolve(qb, sb, 'B', err) : sb;
        std::shared_ptr<PathResult> res;
        if (err.empty()) {
            double D = distM(A.p, B.p);
            if (D < 10) err = "The two stations are at the same spot.";
            else {
                double midLat = (A.p.lat + B.p.lat) / 2;
                int z = zoomFor(midLat, D, 12);
                double px = 40075016 * std::cos(midLat * D2R) / std::pow(2, z) / 256;   // terrain pixel (m)
                auto pts = profilePoints(A.p, B.p, profileCount(D, px));
                std::vector<double> lats, lons;
                for (auto& p : pts) { lats.push_back(p.lat); lons.push_back(p.lon); }
                ElevationSampler es;
                if (!es.load(z, lats, lons, err)) {}
                else {
                    std::vector<double> el(pts.size());
                    // stations: interpolated ground; in between: highest nearby sample, so narrow ridges are not smoothed away
                    for (size_t i = 0; i < pts.size(); i++)
                        el[i] = (i == 0 || i + 1 == pts.size()) ? es.at(pts[i].lat, pts[i].lon) : es.maxAt(pts[i].lat, pts[i].lon);
                    res = std::make_shared<PathResult>(analyse(A.p, B.p, pts, el, hA, hB, f, k, cover));
                }
            }
        }
        postToMain([this, g, A, B, err, res] {
            if (g != gen_) return;
            busy_ = false;
            st_[0] = A; st_[1] = B;
            if (!err.empty()) { err_ = err; return; }
            res_ = res;
            fitPending_ = true;
            markStateDirty();
            coverage();
        });
    });
}

// Colour the coverage mask for the stations switched on. The overlap colour is
// used only when both A and B are shown.
void LosTab::paintCoverage() {
    ui::deleteTexture(cov_.tex); cov_.tex = 0;
    if (cov_.W <= 0 || cov_.mask.size() != (size_t)cov_.W * cov_.H) return;
    std::vector<uint8_t> px((size_t)cov_.W * cov_.H * 4, 0);
    int on = (showA_ ? 1 : 0) | (showB_ ? 2 : 0);
    for (size_t i = 0; i < cov_.mask.size(); i++) {
        int m = cov_.mask[i] & on;
        if (!m) continue;
        uint8_t* d = &px[i * 4];
        if (m == 3) { d[0] = 59; d[1] = 130; d[2] = 246; } else if (m == 1) { d[0] = 34; d[1] = 197; d[2] = 94; } else { d[0] = 250; d[1] = 204; d[2] = 21; }
        d[3] = 255;
    }
    cov_.tex = ui::createTexture(px.data(), cov_.W, cov_.H, false);
}

// Viewshed shading around both stations.
void LosTab::coverage() {
    int g = ++covGen_;
    if (!covOn_ || !res_) { covMsg_.clear(); covBusy_ = false; cov_.W = 0; return; }
    covBusy_ = true;
    covMsg_ = "Scanning terrain...";
    auto r = res_;
    bool hi = covHi_;
    int rangeKm = covRange_;
    double fres = covMode_ == 1 ? 0.6 : 0, cover = std::max(0.0, cover_) * unit();
    runAsync([this, g, r, hi, rangeKm, fres, cover] {
        double Re = r->k * R_M;
        const auto& rows = r->rows;
        double gA = rows.front().el, gB = rows.back().el, low = 1e9;
        for (auto& q : rows) low = std::min(low, q.el);
        auto rng = [&](double gg, double h, double hrx) { return rangeKm > 0 ? rangeKm * 1000.0 : autoRange(gg, h, hrx, low, Re); };
        double rA = rng(gA, r->hA, r->hB), rB = rng(gB, r->hB, r->hA);
        std::string err;
        auto scan = [&](const LatLon& p, double ground, double hAnt, double hRx, double range, char which, Viewshed& out) {
            ViewshedGrid vg = viewshedGrid(p, range, hi);
            auto pts = viewshedPoints(p, vg);
            std::vector<double> lats(pts.size()), lons(pts.size());
            for (size_t i = 0; i < pts.size(); i++) { lats[i] = pts[i].lat; lons[i] = pts[i].lon; }
            ElevationSampler es;
            bool ok = es.load(vg.z, lats, lons, err, [this, g, which](int d, int t) {
                postToMain([this, g, which, d, t] { if (g == covGen_) covMsg_ = fmt("Downloading terrain around %c: %d/%d tiles...", which, d, t); });
            });
            if (!ok) return false;
            std::vector<double> el(pts.size());
            std::vector<double> elMax(pts.size());
            for (size_t i = 0; i < pts.size(); i++) { el[i] = es.at(pts[i].lat, pts[i].lon); elMax[i] = es.maxAt(pts[i].lat, pts[i].lon); }
            out = viewshed(p, vg, el, elMax, ground, hAnt, hRx, Re, r->fHz, fres, cover);
            return true;
        };
        Viewshed vA, vB;
        auto cov = std::make_shared<Coverage>();
        bool ok = scan(r->a, gA, r->hA, r->hB, rA, 'A', vA) && scan(r->b, gB, r->hB, r->hA, rB, 'B', vB);
        if (ok) {
            double s = 90, n = -90, w = 180, e = -180;
            for (const Viewshed* v : {&vA, &vB}) {
                double dl = v->range / R_M * R2D, dn = dl / std::cos(v->p.lat * D2R);
                s = std::min(s, v->p.lat - dl); n = std::max(n, v->p.lat + dl); w = std::min(w, v->p.lon - dn); e = std::max(e, v->p.lon + dn);
            }
            double ys = ui::mercY(s), yn = ui::mercY(n);   // normalised mercator, 0 = north
            int W = hi ? 1200 : 800;
            int H = std::max(50, std::min(1400, (int)std::lround(W * (ys - yn) / ((e - w) / 360))));
            cov->W = W; cov->H = H; cov->s = s; cov->n = n; cov->w = w; cov->e = e; cov->rA = rA; cov->rB = rB;
            cov->mask.assign((size_t)W * H, 0);
            for (int y = 0; y < H; y++) {
                double lat = ui::mercLat(yn + (y + 0.5) / H * (ys - yn));
                for (int x = 0; x < W; x++) {
                    LatLon q{lat, w + (x + 0.5) / W * (e - w)};
                    cov->mask[(size_t)y * W + x] = (vA.seen(q) ? 1 : 0) | (vB.seen(q) ? 2 : 0);
                }
            }
        }
        postToMain([this, g, ok, err, cov] {
            if (g != covGen_) return;
            covBusy_ = false;
            if (!ok) { covMsg_ = "Coverage: " + err; return; }
            ui::deleteTexture(cov_.tex);
            cov_ = *cov;
            cov_.tex = 0;
            paintCoverage();
            covMsg_ = "Coverage radius A " + fmtD(cov_.rA) + ", B " + fmtD(cov_.rB) + ". Receiving antenna assumed at the other station's height.";
        });
    });
}

void LosTab::setFromMap(int k, const LatLon& p) {
    char* buf = k == 0 ? locA_ : locB_;
    std::snprintf(buf, 128, "%.5f, %.5f", p.lat, p.lon);
    st_[k].set = true; st_[k].p = p; st_[k].label.clear(); st_[k].query.clear();
    markStateDirty();
}

void LosTab::drawControls() {
    float lw = ui::labelWidth();
    float fw = ImGui::GetContentRegionAvail().x;
    bool rerun = false;
    ui::sectionTitle("Saved setups");
    setups_.draw([this] { return saveState(); }, [this](const json& j) {
        loadState(j);
        st_[0] = Station(); st_[1] = Station();
        fitPending_ = true;
        run();
    });
    for (int k = 0; k < 2; k++) {
        ui::sectionTitle(k == 0 ? "Station A - your location" : "Station B - destination");
        ImGui::PushID(k);
        ImGui::SetNextItemWidth(fw - 60);
        if (ImGui::InputTextWithHint("##loc", "Place, grid locator, or lat, lon", k == 0 ? locA_ : locB_, 128, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) rerun = true;
        ImGui::SameLine();
        bool on = picking_ == k;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.45f, 0.1f, 1));
        if (ImGui::Button("Map", ImVec2(52, 0))) picking_ = on ? -1 : k;
        if (on) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Press, then click the map to place station %c", 'A' + k);
        if (st_[k].set)
            ui::mutedText("%.5f, %.5f - %s%s%s", st_[k].p.lat, st_[k].p.lon, llToGrid(st_[k].p.lat, st_[k].p.lon).c_str(),
                          st_[k].label.empty() ? "" : " - ", st_[k].label.c_str());
        ui::rowLabel("Antenna height", lw * 1.25f);
        ImGui::SetNextItemWidth(90);
        double& h = k == 0 ? hA_ : hB_;
        if (ui::inputCommit("##h", &h, "%.1f")) rerun = true;
        ImGui::SameLine(); ImGui::TextUnformatted(feet_ ? "ft above ground" : "m above ground");
        ImGui::PopID();
    }
    ui::sectionTitle("Radio");
    ui::rowLabel("Units");
    int u = feet_ ? 0 : 1;
    bool uc = ImGui::RadioButton("feet, miles", &u, 0);
    ImGui::SameLine();
    uc |= ImGui::RadioButton("meters, km", &u, 1);
    if (uc) { ui::setImperial(u == 0); syncUnits(); markStateDirty(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The same choice as the Units menu at the top: it changes the whole program");
    ui::rowLabel("Frequency"); ImGui::SetNextItemWidth(100);
    if (ui::inputCommit("##freq", &freq_, "%.3f")) rerun = true;
    ImGui::SameLine(); ImGui::TextUnformatted("MHz"); ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    struct B { const char* n; double f; } bands[] = {{"10 m", 28.4}, {"6 m", 50.125}, {"2 m", 146.52}, {"1.25 m", 223.5}, {"70 cm", 446.0}, {"33 cm", 927.5}, {"23 cm", 1294.5}};
    if (ImGui::BeginCombo("##band", "band", ImGuiComboFlags_None)) {
        for (auto& b : bands) if (ImGui::Selectable(fmt("%s (%g MHz)", b.n, b.f).c_str())) { freq_ = b.f; rerun = true; }
        ImGui::EndCombo();
    }
    ui::rowLabel("k-factor"); ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    const char* kl[] = {"4/3 standard radio", "1.0 optical/geometric", "2/3 sub-refractive"};
    double kv[] = {4.0 / 3, 1.0, 2.0 / 3};
    int ki = std::fabs(kf_ - 1) < 1e-6 ? 1 : std::fabs(kf_ - 2.0 / 3) < 1e-6 ? 2 : 0;
    if (ImGui::Combo("##kf", &ki, kl, 3)) { kf_ = kv[ki]; rerun = true; }
    ui::helpMarker("How much the atmosphere bends the radio beam. Leave it at 4/3 for normal conditions; 1.0 is a purely geometric path; 2/3 tests poor conditions.");
    ui::rowLabel("Trees / buildings");
    ImGui::SetNextItemWidth(100);
    { double c = cover_; if (ui::inputCommit("##cover", &c, "%.0f")) { cover_ = std::max(0.0, c); rerun = true; } }
    ImGui::SameLine(); ImGui::TextUnformatted(feet_ ? "ft" : "m");
    ui::helpMarker("Height of trees or buildings added on top of the terrain between the stations (not at the stations). "
                   "The elevation data is bare ground, so set this to the usual tree or roof height along your paths to be conservative. 0 = bare terrain.");

    ui::sectionTitle("Line-of-sight coverage shading");
    if (ImGui::Checkbox("Shade what each station can see", &covOn_)) { markStateDirty(); coverage(); }
    ui::rowLabel("Coverage range", lw * 1.25f); ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    const char* rl[] = {"Auto (radio horizon)", "25 km", "50 km", "100 km", "150 km"};
    if (feet_) { rl[1] = "16 mi"; rl[2] = "31 mi"; rl[3] = "62 mi"; rl[4] = "93 mi"; }
    int rv[] = {0, 25, 50, 100, 150};
    int ri = 0; for (int i = 0; i < 5; i++) if (rv[i] == covRange_) ri = i;
    if (ImGui::Combo("##rng", &ri, rl, 5)) { covRange_ = rv[ri]; markStateDirty(); coverage(); }
    ui::rowLabel("Shading counts", lw * 1.25f); ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    { const char* ml[] = {"Line of sight", "60% Fresnel clear (strict)"};
      if (ImGui::Combo("##covmode", &covMode_, ml, 2)) { markStateDirty(); coverage(); } }
    ui::helpMarker("Line of sight: shade every place the terrain (plus trees/buildings) does not block (green and yellow paths). "
                   "60% Fresnel clear: shade only places where the beam also clears 60% of the first Fresnel zone over the ground, the test for a green path. "
                   "With low antennas over flat ground almost nothing passes the strict test beyond a few km, even though signals usually get through with some extra loss.");
    ui::rowLabel("Detail"); ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    int di = covHi_ ? 1 : 0; const char* dl[] = {"Normal", "High (slower)"};
    if (ImGui::Combo("##det", &di, dl, 2)) { covHi_ = di == 1; markStateDirty(); coverage(); }
    ui::rowLabel("Opacity"); ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::SliderInt("##op", &opacity_, 0, 100, "%d%%")) markStateDirty();
    {
        ImDrawList* d = ImGui::GetWindowDrawList();
        auto sw = [&](ImU32 c, const char* t) {
            ImVec2 p = ImGui::GetCursorScreenPos(); float s = ImGui::GetTextLineHeight(), fh = ImGui::GetFrameHeight();
            float cy = p.y + fh / 2, h = (s - 6) / 2;
            d->AddRectFilled(ImVec2(p.x, cy - h), ImVec2(p.x + s - 6, cy + h), c, 2);
            ImGui::Dummy(ImVec2(s - 4, fh)); ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(t); ImGui::SameLine(0, 14);
        };
        bool ch = false;
        ch |= ImGui::Checkbox("##showA", &showA_); ImGui::SameLine(); sw(IM_COL32(34, 197, 94, 255), "A sees");
        ch |= ImGui::Checkbox("##showB", &showB_); ImGui::SameLine(); sw(IM_COL32(250, 204, 21, 255), "B sees");
        if (showA_ && showB_) sw(IM_COL32(59, 130, 246, 255), "Both see");
        ImGui::NewLine();
        ui::helpMarker("Untick A or B to hide that station's shading. The blue overlap is shown only while both are ticked.");
        if (ch) { markStateDirty(); paintCoverage(); }
    }
    if (!covMsg_.empty()) ui::wrappedMuted(covMsg_.c_str());
    ImGui::Spacing();
    ImGui::BeginDisabled(busy_);
    ImGui::PushFont(ui::fonts().bold);
    if (ImGui::Button(busy_ ? "Checking..." : "Check path", ImVec2(-1, ImGui::GetFrameHeight() * 1.4f))) rerun = true;
    ImGui::PopFont();
    ImGui::EndDisabled();
    if (!err_.empty()) ui::coloredText(IM_COL32(255, 110, 110, 255), "%s", err_.c_str());
    if (rerun && !busy_) { markStateDirty(); run(); }

    // verdict + figures
    if (res_) {
        const PathResult& r = *res_;
        Verdict v = r.verdict();
        ImU32 col = v == Verdict::Clear ? IM_COL32(31, 168, 113, 255) : v == Verdict::Fresnel ? IM_COL32(224, 162, 27, 255) : IM_COL32(224, 72, 72, 255);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, col);
        ImGui::BeginChild("##verdict", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(15, 15, 15, 255));
        ImGui::PushFont(ui::fonts().title);
        ImGui::TextWrapped("%s", v == Verdict::Clear ? "Stations can see each other" : v == Verdict::Fresnel ? "Line of sight, but Fresnel zone obstructed" : "No line of sight - terrain blocks the path");
        ImGui::PopFont();
        const Row& w = r.rows[r.worst];
        if (v == Verdict::Blocked) ImGui::TextWrapped("Highest obstruction %s above the beam, %s from A", fmtH(-r.minClr).c_str(), fmtD(w.d1).c_str());
        else if (v == Verdict::Fresnel) ImGui::TextWrapped("Only %ld%% of the first Fresnel zone is clear at %s from A; expect some extra loss", std::lround(std::max(0.0, r.minRatio) * 100), fmtD(w.d1).c_str());
        else ImGui::TextWrapped("Minimum clearance %s (%ld%% of the first Fresnel zone)", fmtH(r.minClr).c_str(), std::lround(r.minRatio * 100));
        ImGui::PopStyleColor();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        double hiT = -1e9; for (auto& q : r.rows) hiT = std::max(hiT, q.el);
        double hzA = r.horizon(r.hA + 0.01), hzB = r.horizon(r.hB + 0.01);
        if (ImGui::BeginTable("##stats", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            auto row = [](const char* k, const std::string& v) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ui::mutedText("%s", k); ImGui::TableNextColumn(); ImGui::TextUnformatted(v.c_str()); };
            row("Path distance", fmtD(r.D));
            row("Bearing A -> B", fmt("%.1f deg", bearingDeg(r.a, r.b)));
            row("Bearing B -> A", fmt("%.1f deg", bearingDeg(r.b, r.a)));
            row("Ground elevation A", fmtH(r.rows.front().el));
            row("Ground elevation B", fmtH(r.rows.back().el));
            row("Antenna A above sea level", fmtH(r.rows.front().el + r.hA));
            row("Antenna B above sea level", fmtH(r.rows.back().el + r.hB));
            row("Highest terrain on path", fmtH(hiT));
            row("Smooth-earth radio horizon sum", fmtD(hzA + hzB));
            row("Minimum clearance", fmtH(r.minClr));
            row("First Fresnel radius at midpoint", fmtH(r.rows[r.rows.size() / 2].fr));
            row("Free-space path loss", fmt("%.1f dB", r.fspl));
            row("Est. obstruction loss (knife-edge)", fmt("%.1f dB", r.Jv));
            row("Grid A -> B", llToGrid(r.a.lat, r.a.lon) + " -> " + llToGrid(r.b.lat, r.b.lon));
            ImGui::EndTable();
        }
    }
    ImGui::Spacing();
    ui::wrappedMuted("Green / yellow / red: clear with at least 60% of the first Fresnel zone free / line of sight but Fresnel zone partly blocked / terrain blocks the path. Dashed circles on the map are each station's radio horizon over smooth earth. Coverage shading shows ground where an antenna at the other station's height would have a clear line of sight to that station (or, with the strict setting, 60% of the first Fresnel zone clear). Terrain is sampled at its highest nearby point and any tree/building height is added, so the shading errs on the conservative side. Buildings and trees are not in the elevation model, and VHF/UHF can still get past hills by diffraction, tropo or repeaters.");
    ImGui::Spacing();
    ui::wrappedMuted("Elevation: Terrain Tiles on AWS Open Data (SRTM, USGS 3DEP and others). Place search: Open-Meteo geocoding.");
}

void LosTab::drawMap(ImVec2 size) {
    map_.dragEnabled = dragging_ < 0;
    map_.draw("##losmap", size);
    if (fitPending_ && res_) {
        double s = 90, n = -90, w = 180, e = -180;
        for (auto& q : res_->rows) { s = std::min(s, q.p.lat); n = std::max(n, q.p.lat); w = std::min(w, q.p.lon); e = std::max(e, q.p.lon); }
        map_.fitBounds(s, w, n, e, 0.15);
        fitPending_ = false;
    }
    ImDrawList* dl = map_.drawList();
    if (covOn_ && cov_.tex && cov_.W > 0) map_.image(cov_.tex, cov_.s, cov_.w, cov_.n, cov_.e, opacity_ / 100.0f);
    if (res_) {
        const PathResult& r = *res_;
        std::vector<LatLon> line;
        for (auto& q : r.rows) line.push_back(q.p);
        map_.polyline(line, IM_COL32(11, 20, 16, 190), 9);
        auto segCol = [](const Row& x) { return x.clr < 0 ? IM_COL32(224, 72, 72, 230) : x.clr < 0.6 * x.fr ? IM_COL32(224, 162, 27, 230) : IM_COL32(31, 168, 113, 230); };
        std::vector<LatLon> seg{line[0]};
        ImU32 cur = segCol(r.rows[0]);
        for (size_t i = 1; i < r.rows.size(); i++) {
            ImU32 c = segCol(r.rows[i]);
            seg.push_back(line[i]);
            if (c != cur) { map_.polyline(seg, cur, 5); seg = {line[i]}; cur = c; }
        }
        map_.polyline(seg, cur, 5);
        map_.circleMetres(r.a, r.horizon(r.hA + 0.01), IM_COL32(47, 111, 228, 255), 2.5f, true);
        map_.circleMetres(r.b, r.horizon(r.hB + 0.01), IM_COL32(201, 63, 208, 255), 2.5f, true);
        if (!r.blocked.empty()) {
            const Row& w = r.rows[r.worst];
            ImVec2 q = map_.toScreenWrapped(w.p.lat, w.p.lon);
            dl->AddCircleFilled(q, 8, IM_COL32(224, 72, 72, 255)); dl->AddCircle(q, 8, IM_COL32_WHITE, 0, 2);
            if (std::hypot(ImGui::GetIO().MousePos.x - q.x, ImGui::GetIO().MousePos.y - q.y) < 9)
                ImGui::SetTooltip("Worst obstruction: %s terrain, %s above beam", fmtH(w.el).c_str(), fmtH(-w.clr).c_str());
        }
    }
    // station markers (drag to move)
    ImGuiIO& io = ImGui::GetIO();
    for (int k = 0; k < 2; k++) {
        if (!st_[k].set) continue;
        ImVec2 q = map_.toScreenWrapped(st_[k].p.lat, st_[k].p.lon);
        ImU32 c = k == 0 ? IM_COL32(47, 111, 228, 255) : IM_COL32(201, 63, 208, 255);
        dl->AddCircleFilled(q, 11, c); dl->AddCircle(q, 11, IM_COL32_WHITE, 0, 2);
        const char* t = k == 0 ? "A" : "B";
        ImGui::PushFont(ui::fonts().bold);
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(q.x - ts.x / 2, q.y - ts.y / 2), IM_COL32_WHITE, t);
        ImGui::PopFont();
        bool near = std::hypot(io.MousePos.x - q.x, io.MousePos.y - q.y) < 12;
        if (near && map_.hovered && dragging_ < 0) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); if (ImGui::IsMouseClicked(0)) dragging_ = k; }
    }
    if (dragging_ >= 0) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        LatLon p = map_.toLatLon(io.MousePos);
        setFromMap(dragging_, p);
        if (ImGui::IsMouseReleased(0)) { dragging_ = -1; if (st_[0].set && st_[1].set) run(); }
    }
    if (picking_ >= 0) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
        ImVec2 o = map_.origin();
        ui::boxedText(dl, ImVec2(o.x + 50, o.y + 10), IM_COL32(20, 20, 20, 255), IM_COL32(255, 220, 120, 230), fmt("Click the map to place station %c", 'A' + picking_).c_str());
        if (map_.clicked) { setFromMap(picking_, map_.clickLL); picking_ = -1; if (st_[0].set && st_[1].set) run(); }
    }
    if (covOn_ && cov_.tex) {
        ImVec2 o = map_.origin(), sz = map_.size();
        ImVec2 p(o.x + 10, o.y + sz.y - 60);
        std::vector<std::pair<ImU32, const char*>> items;
        if (showA_) items.push_back({IM_COL32(34, 197, 94, 255), "A sees"});
        if (showB_) items.push_back({IM_COL32(250, 204, 21, 255), "B sees"});
        if (showA_ && showB_) items.push_back({IM_COL32(59, 130, 246, 255), "Both"});
        float lw2 = 8;
        for (auto& it : items) lw2 += 20 + ImGui::CalcTextSize(it.second).x + 10;
        if (!items.empty()) dl->AddRectFilled(p, ImVec2(p.x + lw2, p.y + 24), IM_COL32(255, 255, 255, 220), 4);
        float x = p.x + 8;
        for (auto [c, t] : items) {
            dl->AddRectFilled(ImVec2(x, p.y + 7), ImVec2(x + 12, p.y + 17), c, 2);
            dl->AddText(ImVec2(x + 16, p.y + 4), IM_COL32(30, 30, 30, 255), t);
            x += 20 + ImGui::CalcTextSize(t).x + 10;
        }
    }
    map_.end();
}

void LosTab::drawProfile(ImVec2 size) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##profile", size);
    ImDrawList* x = ImGui::GetWindowDrawList();
    float W = size.x, H = size.y;
    x->AddRectFilled(p0, ImVec2(p0.x + W, p0.y + H), IM_COL32(20, 27, 40, 255), 6);
    if (!res_) {
        x->AddText(ImVec2(p0.x + 16, p0.y + H / 2 - 8), IM_COL32(160, 175, 200, 255), "Set both stations and press \"Check path\" to see the terrain profile.");
        return;
    }
    const PathResult& r = *res_;
    const auto& rows = r.rows;
    float pl = W < 520 ? 44.f : 62.f, pr = 14, pt = 26, pb = 28;
    double lo = 1e9, hi = -1e9;
    for (auto& q : rows) { lo = std::min({lo, q.el, q.g}); hi = std::max({hi, q.g, q.los + q.fr}); }
    lo -= 10;
    double span = hi - lo; if (span <= 0) span = 1;
    hi += span * 0.06;
    auto X = [&](double d) { return (float)(p0.x + pl + (W - pl - pr) * d / r.D); };
    auto Y = [&](double h) { return (float)(p0.y + pt + (H - pt - pb) * (1 - (h - lo) / (hi - lo))); };
    double cv2 = feet_ ? 1 / FT : 1;
    ImU32 mute = IM_COL32(150, 165, 190, 255), line = IM_COL32(60, 72, 95, 255);
    auto nice = [](double s) { double p = std::pow(10, std::floor(std::log10(s))); for (double m : {1, 2, 5, 10}) if (s / (m * p) <= 5) return m * p; return 10 * p; };
    double st = nice((hi - lo) * cv2);
    for (double v = std::ceil(lo * cv2 / st) * st; v <= hi * cv2; v += st) {
        float yy = Y(v / cv2);
        x->AddLine(ImVec2(p0.x + pl, yy), ImVec2(p0.x + W - pr, yy), line);
        std::string t = ui::thousands(v) + (feet_ ? " ft" : " m");
        ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        x->AddText(ImVec2(p0.x + pl - 6 - ts.x, yy - ts.y / 2), mute, t.c_str());
    }
    double mi = feet_ ? 1609.344 : 1000, dst = nice(r.D / mi);
    for (double v = 0; v <= r.D / mi + 1e-9; v += dst) {
        std::string t = fmt("%g %s", v, feet_ ? "mi" : "km");
        ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        x->AddText(ImVec2(X(v * mi) - ts.x / 2, p0.y + H - 22), mute, t.c_str());
    }
    // Fresnel zone (as thin quads between upper and lower edges)
    for (size_t i = 1; i < rows.size(); i++) {
        const Row &a = rows[i - 1], &b = rows[i];
        x->AddQuadFilled(ImVec2(X(a.d1), Y(a.los + a.fr)), ImVec2(X(b.d1), Y(b.los + b.fr)), ImVec2(X(b.d1), Y(b.los - b.fr)), ImVec2(X(a.d1), Y(a.los - a.fr)), IM_COL32(47, 111, 228, 40));
    }
    // terrain with earth bulge: vertical gradient columns
    for (size_t i = 1; i < rows.size(); i++) {
        const Row &a = rows[i - 1], &b = rows[i];
        ImVec2 ta(X(a.d1), Y(a.g)), tb(X(b.d1), Y(b.g));
        float base = Y(lo);
        ImVec2 ga(ta.x, Y(a.g - a.cover)), gb(tb.x, Y(b.g - b.cover));
        if (a.cover > 0 || b.cover > 0) x->AddQuadFilled(ta, tb, gb, ga, IM_COL32(52, 140, 72, 200));   // trees / buildings
        x->AddQuadFilled(ga, gb, ImVec2(tb.x, base), ImVec2(ta.x, base), IM_COL32(110, 109, 66, 255));
        x->AddLine(ga, gb, IM_COL32(138, 109, 71, 255), 2);
    }
    for (auto& q : rows) if (q.clr < 0) x->AddCircleFilled(ImVec2(X(q.d1), Y(q.g)), 2.2f, IM_COL32(224, 72, 72, 255));
    Verdict v = r.verdict();
    ImU32 sc = v == Verdict::Blocked ? IM_COL32(224, 72, 72, 255) : v == Verdict::Clear ? IM_COL32(31, 168, 113, 255) : IM_COL32(224, 162, 27, 255);
    x->AddLine(ImVec2(X(0), Y(rows.front().los)), ImVec2(X(r.D), Y(rows.back().los)), sc, 2.5f);
    for (int k = 0; k < 2; k++) {
        const Row& q = k == 0 ? rows.front() : rows.back();
        ImU32 c = k == 0 ? IM_COL32(47, 111, 228, 255) : IM_COL32(201, 63, 208, 255);
        x->AddLine(ImVec2(X(q.d1), Y(q.g)), ImVec2(X(q.d1), Y(q.los)), c, 3);
        x->AddCircleFilled(ImVec2(X(q.d1), Y(q.los)), 5, c);
        ImGui::PushFont(ui::fonts().bold);
        const char* t = k == 0 ? "A" : "B";
        x->AddText(ImVec2(X(q.d1) + (k ? -16 : 8), Y(q.los) - 20), c, t);
        ImGui::PopFont();
    }
    std::string cap = fmt("Terrain profile with earth curvature (k=%.2f) - shaded: first Fresnel zone at %.2f MHz", r.k, r.fHz / 1e6);
    x->AddText(ImVec2(p0.x + pl, p0.y + 6), mute, cap.c_str());
    // hover readout
    if (ImGui::IsItemHovered()) {
        float mx = ImGui::GetIO().MousePos.x;
        double d = (mx - p0.x - pl) / (W - pl - pr) * r.D;
        if (d >= 0 && d <= r.D) {
            int i = (int)std::lround(d / r.D * (rows.size() - 1));
            const Row& q = rows[i];
            x->AddLine(ImVec2(X(q.d1), p0.y + pt), ImVec2(X(q.d1), p0.y + H - pb), IM_COL32(255, 255, 255, 80));
            ImGui::SetTooltip("%s from A\nTerrain %s\nBeam %s, clearance %s\nFresnel radius %s", fmtD(q.d1).c_str(), fmtH(q.el).c_str(), fmtH(q.los).c_str(), fmtH(q.clr).c_str(), fmtH(q.fr).c_str());
        }
    }
}

void LosTab::draw() {
    syncUnits();
    if (firstRun_) { firstRun_ = false; run(); }
    float sideW = ImGui::GetFontSize() * 24;
    ImGui::BeginChild("##losside", ImVec2(sideW, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    drawControls();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##losmain", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float profH = std::max(170.0f, avail.y * 0.32f);
    drawMap(ImVec2(avail.x, avail.y - profH - ImGui::GetStyle().ItemSpacing.y));
    drawProfile(ImVec2(avail.x, profH));
    ImGui::EndChild();
}

} // namespace

std::unique_ptr<Tab> makeLosTab() { return std::make_unique<LosTab>(); }

} // namespace ohrp
