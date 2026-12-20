// Sky wave tab: the HF ionospheric ray tracer (from HFProp by AD8MP).
#include "app.h"
#include "core/skywave.h"
#include "platform/platform.h"
#include "ui/coast.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "ui/tilemap.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

namespace ohrp {
namespace {

using namespace sky;
using ui::fmt;

// =====================================================================
// Live data (prop.kc2g.com ionosondes, NOAA SWPC solar flux and Kp)
// =====================================================================
struct LiveData {
    std::vector<Ionosonde> stations;
    double sfi = -1, kp = -1;
    std::string sfiTime, kpTime;
    std::vector<std::string> errors;
};

static double jnum(const json& v, bool& ok) {
    ok = true;
    if (v.is_number()) { double d = v.get<double>(); if (std::isfinite(d)) return d; }
    if (v.is_string()) {
        try { size_t k; std::string s = v.get<std::string>(); double d = std::stod(s, &k); if (std::isfinite(d)) return d; } catch (...) {}
    }
    ok = false; return 0;
}
static std::string jstr(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return fmt("%g", v.get<double>());
    return "";
}
static std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }

static bool getJson(const std::string& url, json& out, std::string& err) {
    auto r = platform::httpGet(url, 15);
    if (!r.ok()) { err = url + ": " + r.error; return false; }
    out = json::parse(r.body, nullptr, false);
    if (out.is_discarded()) { err = url + ": not valid JSON"; return false; }
    return true;
}

// Newest record of a NOAA SWPC product (array of objects, or array of arrays with a header row).
static bool lastRecord(const json& v, const std::vector<std::string>& keys, double& val, std::string& t) {
    if (!v.is_array() || v.empty()) return false;
    if (v[0].is_array()) {
        int idx = -1, tIdx = -1;
        for (int i = 0; i < (int)v[0].size(); i++) {
            std::string hs = lower(jstr(v[0][i]));
            for (auto& k : keys) if (hs == lower(k) && idx < 0) idx = i;
            if (hs == "time_tag") tIdx = i;
        }
        for (int j = (int)v.size() - 1; j >= 1 && idx >= 0; j--) {
            const json& row = v[j];
            if (!row.is_array() || idx >= (int)row.size()) continue;
            bool ok; double f = jnum(row[idx], ok);
            if (ok) { val = f; t = (tIdx >= 0 && tIdx < (int)row.size()) ? jstr(row[tIdx]) : ""; return true; }
        }
        return false;
    }
    bool found = false; std::string bestT;
    for (auto& e : v) {
        if (!e.is_object()) continue;
        bool ok = false; double f = 0;
        for (auto& k : keys) { if (e.contains(k)) { f = jnum(e[k], ok); if (ok) break; } }
        if (!ok) continue;
        std::string tt = e.contains("time_tag") ? jstr(e["time_tag"]) : "";
        if (!found || tt >= bestT) { found = true; val = f; bestT = tt; }
    }
    t = bestT;
    return found;
}

static TimeMs parseT(const std::string& s0) {
    if (s0.empty()) return 0;
    std::string s = s0;
    auto t = parseIsoUtc(s);
    return t ? *t : 0;
}

static LiveData fetchLiveData() {
    LiveData L;
    std::mutex mu;
    auto addErr = [&](const std::string& e) { std::lock_guard<std::mutex> lk(mu); L.errors.push_back(e); };
    std::thread a([&] {
        json v; std::string err;
        if (!getJson("https://prop.kc2g.com/api/stations.json", v, err)) { addErr(err); return; }
        if (!v.is_array()) { addErr("ionosonde data: unexpected format"); return; }
        std::vector<Ionosonde> out;
        for (auto& m : v) {
            if (!m.is_object() || !m.contains("station") || !m["station"].is_object()) continue;
            const json& st = m["station"];
            bool ok1, ok2;
            double lat = st.contains("latitude") ? jnum(st["latitude"], ok1) : (ok1 = false, 0);
            double lon = st.contains("longitude") ? jnum(st["longitude"], ok2) : (ok2 = false, 0);
            if (!ok1 || !ok2) continue;
            while (lon > 180) lon -= 360; while (lon < -180) lon += 360;
            Ionosonde s;
            s.name = st.contains("name") ? jstr(st["name"]) : ""; s.code = st.contains("code") ? jstr(st["code"]) : "";
            s.lat = lat; s.lon = lon;
            auto num = [&](const char* k, double def) { bool ok; if (!m.contains(k)) return def; double d = jnum(m[k], ok); return ok ? d : def; };
            s.fof2 = num("fof2", 0); s.mufd = num("mufd", 0); s.hmf2 = num("hmf2", 0); s.foe = num("foe", 0); s.cs = num("cs", -1);
            s.t = parseT(m.contains("time") ? jstr(m["time"]) : "");
            out.push_back(s);
        }
        std::lock_guard<std::mutex> lk(mu); L.stations = std::move(out);
    });
    std::thread b([&] {
        json v; std::string err;
        if (!getJson("https://services.swpc.noaa.gov/json/f107_cm_flux.json", v, err)) { addErr(err); return; }
        // the standard daily index is the Penticton local-noon (20 UT) reading
        if (v.is_array()) {
            json noon = json::array();
            for (auto& e : v) if (e.is_object() && e.contains("reporting_schedule") && lower(jstr(e["reporting_schedule"])) == "noon") noon.push_back(e);
            if (!noon.empty()) v = noon;
        }
        double f; std::string t;
        if (lastRecord(v, {"flux"}, f, t)) { std::lock_guard<std::mutex> lk(mu); L.sfi = f; L.sfiTime = t; }
    });
    std::thread c([&] {
        json v; std::string err; double f = -1; std::string t; bool got = false;
        if (getJson("https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json", v, err))
            got = lastRecord(v, {"Kp", "kp_index", "estimated_kp", "kp"}, f, t);
        if (!got) {
            json v2; std::string e2;
            if (getJson("https://services.swpc.noaa.gov/json/planetary_k_index_1m.json", v2, e2))
                got = lastRecord(v2, {"estimated_kp", "kp_index", "Kp", "kp"}, f, t);
            else addErr(e2);
        }
        if (got) { std::lock_guard<std::mutex> lk(mu); L.kp = f; L.kpTime = t; }
    });
    a.join(); b.join(); c.join();
    return L;
}

// =====================================================================
// State (same field names as HFProp's saved setups, so old files load)
// =====================================================================
struct Target { double lat = 0, lon = 0, az = 0, dist = 0; std::string name; };
struct State {
    std::string call = "AD8MP", grid = "EN82nm";
    LatLon tx{42.520833, -82.875};
    double az = 45, f = 14.2, el = 10;
    std::string rayMode = "fan";
    double fanA = 2, fanB = 40, fanS = 2, antH = 35;
    TimeMs time = 0;
    double sfi = 150, kp = 2;
    std::string src = "model";
    double mFoF2 = 8.5; std::string mMUF;
    bool es = false; double foEs = 8, esAt = 900;
    std::string view = "globe";
    double exag = 4;
    bool anim = true, shade = true, sun = true;
    bool hasTarget = false; Target target;
    double pwr = 100, gt = 2.15, gr = 2.15, xloss = 6;
    std::string mode = "ssb", noise = "res", units = "metric";
    bool wa = true, pse = false;
    std::string maps = "ursi";     // ursi / ccir / simple
    bool blend = true;             // live: blend all stations
    std::string station;
    bool mapBig = false, infoBig = false;
    json collapsed = json::array();
};

static const char* BAND_COL[] = {"#d8d8d8", "#ff5d73", "#ff8c42", "#ffc145", "#e8e85a", "#a3e048", "#4cd98a", "#36d1c4", "#4fb3ff", "#7a8cff", "#b67bff", "#ff7ae0"};

static json stateToJson(const State& S) {
    json o;
    o["app"] = "HF Propagation - AD8MP"; o["version"] = 1;
    o["call"] = S.call; o["grid"] = S.grid; o["az"] = S.az; o["f"] = S.f; o["el"] = S.el; o["rayMode"] = S.rayMode;
    o["fanA"] = S.fanA; o["fanB"] = S.fanB; o["fanS"] = S.fanS; o["antH"] = S.antH; o["time"] = S.time;
    o["timeUtc"] = isoUtc(S.time); o["sfi"] = S.sfi; o["kp"] = S.kp; o["src"] = S.src; o["mFoF2"] = S.mFoF2; o["mMUF"] = S.mMUF;
    o["es"] = S.es; o["foEs"] = S.foEs; o["esAt"] = S.esAt; o["view"] = S.view; o["exag"] = S.exag; o["anim"] = S.anim;
    o["shade"] = S.shade; o["sun"] = S.sun;
    if (S.hasTarget) o["target"] = {{"lat", S.target.lat}, {"lon", S.target.lon}, {"az", S.target.az}, {"dist", S.target.dist}, {"name", S.target.name}};
    else o["target"] = nullptr;
    o["pwr"] = S.pwr; o["gt"] = S.gt; o["gr"] = S.gr; o["xloss"] = S.xloss; o["mode"] = S.mode; o["noise"] = S.noise;
    o["units"] = S.units; o["wa"] = S.wa; o["pse"] = S.pse; o["maps"] = S.maps; o["blend"] = S.blend; o["station"] = S.station; o["mapBig"] = S.mapBig;
    o["infoBig"] = S.infoBig; o["collapsed"] = S.collapsed;
    return o;
}
template <class T> static void getIf(const json& d, const char* k, T& v) {
    if (!d.contains(k)) return;
    const json& x = d[k];
    if constexpr (std::is_same_v<T, std::string>) { if (x.is_string()) v = x.get<std::string>(); }
    else if constexpr (std::is_same_v<T, bool>) { if (x.is_boolean()) v = x.get<bool>(); }
    else if constexpr (std::is_same_v<T, TimeMs>) { if (x.is_number()) v = (TimeMs)x.get<double>(); }
    else { if (x.is_number() && std::isfinite(x.get<double>())) v = x.get<double>(); }
}
static void applyJson(State& S, const json& d) {
    if (!d.is_object()) return;
    getIf(d, "call", S.call); getIf(d, "grid", S.grid); getIf(d, "az", S.az); getIf(d, "f", S.f); getIf(d, "el", S.el);
    getIf(d, "rayMode", S.rayMode); getIf(d, "fanA", S.fanA); getIf(d, "fanB", S.fanB); getIf(d, "fanS", S.fanS);
    getIf(d, "antH", S.antH); getIf(d, "time", S.time); getIf(d, "sfi", S.sfi); getIf(d, "kp", S.kp); getIf(d, "src", S.src);
    getIf(d, "mFoF2", S.mFoF2);
    if (d.contains("mMUF")) { if (d["mMUF"].is_string()) S.mMUF = d["mMUF"]; else if (d["mMUF"].is_number()) S.mMUF = fmt("%g", d["mMUF"].get<double>()); else S.mMUF = ""; }
    getIf(d, "es", S.es); getIf(d, "foEs", S.foEs); getIf(d, "esAt", S.esAt); getIf(d, "view", S.view); getIf(d, "exag", S.exag);
    getIf(d, "anim", S.anim); getIf(d, "shade", S.shade); getIf(d, "sun", S.sun);
    if (d.contains("target")) {
        const json& t = d["target"];
        if (t.is_object() && t.contains("lat") && t.contains("lon") && t["lat"].is_number() && t["lon"].is_number()) {
            S.hasTarget = true; S.target.lat = t["lat"]; S.target.lon = t["lon"];
            S.target.az = t.value("az", 0.0); S.target.dist = t.value("dist", 0.0); S.target.name = t.value("name", std::string());
        } else S.hasTarget = false;
    }
    getIf(d, "pwr", S.pwr); getIf(d, "gt", S.gt); getIf(d, "gr", S.gr); getIf(d, "xloss", S.xloss); getIf(d, "mode", S.mode);
    getIf(d, "noise", S.noise); getIf(d, "units", S.units); getIf(d, "wa", S.wa); getIf(d, "pse", S.pse);
    getIf(d, "maps", S.maps); getIf(d, "blend", S.blend);
    if (S.maps != "ccir" && S.maps != "simple") S.maps = "ursi";
    getIf(d, "station", S.station); getIf(d, "mapBig", S.mapBig); getIf(d, "infoBig", S.infoBig);
    if (d.contains("collapsed") && d["collapsed"].is_array()) S.collapsed = d["collapsed"];
    if (auto ll = parseLocation(S.grid)) S.tx = *ll; else { S.grid = "EN82nm"; S.tx = *gridToLL("EN82nm"); }
    S.fanS = std::max(0.25, S.fanS);
    S.exag = clampd(S.exag, 1, 10);
}

// =====================================================================
// Saved setups: JSON files in settings/skywave, last.txt = last saved
// =====================================================================
namespace fs = std::filesystem;
static std::string setupsDir() {
    static std::string d = [] { std::string x = platform::joinPath(settingsDir(), "skywave"); platform::makeDirs(x); return x; }();
    return d;
}
static std::string cleanName(std::string n) {
    auto trim = [](std::string s) { size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); };
    n = trim(n);
    if (n.size() > 5 && lower(n.substr(n.size() - 5)) == ".json") n = n.substr(0, n.size() - 5);
    std::string o;
    for (char c : n) if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')') o += c;
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    while (!o.empty() && (o.front() == ' ' || o.front() == '.')) o.erase(o.begin());
    if (o.size() > 60) o.resize(60);
    if (lower(o) == "last") o = "last setup";
    return o;
}
static std::vector<std::string> listSetups() {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(fs::u8path(setupsDir()), ec)) {
        if (!e.is_regular_file()) continue;
        std::string n = e.path().filename().u8string();
        if (n.size() > 5 && lower(n.substr(n.size() - 5)) == ".json") out.push_back(n.substr(0, n.size() - 5));
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    return out;
}
static std::string setupFile(const std::string& n) { return platform::joinPath(setupsDir(), n + ".json"); }
static std::string lastSetup() {
    std::string s;
    if (platform::readFile(platform::joinPath(setupsDir(), "last.txt"), s)) {
        std::string n = cleanName(s);
        std::error_code ec;
        if (!n.empty() && fs::exists(fs::u8path(setupFile(n)), ec)) return n;
    }
    std::string best; fs::file_time_type bt{};
    for (auto& n : listSetups()) {
        std::error_code ec;
        auto t = fs::last_write_time(fs::u8path(setupFile(n)), ec);
        if (!ec && (best.empty() || t > bt)) { best = n; bt = t; }
    }
    return best;
}

// =====================================================================
// Computation results (built on a worker thread)
// =====================================================================
struct Result {
    std::shared_ptr<Ionosphere> io;
    std::vector<Ray> rays;
    std::vector<ImU32> colors;
    int sel = 0;
    LinkInputs link;
    State S;      // the inputs used
};

class SkyWaveTab : public Tab {
public:
    SkyWaveTab();
    ~SkyWaveTab() override;
    const char* title() const override { return "  Sky wave  "; }
    const char* key() const override { return "skywave"; }
    void draw() override;
    void loadState(const json& j) override;
    json saveState() const override;
    void onKey(int k) override;
    bool animating() const override { return S.anim || playing_ || busy_; }

private:
    State S;
    std::shared_ptr<Result> R;              // latest finished computation
    std::atomic<int> gen_{0};
    bool busy_ = false, needIono_ = true, needRays_ = true;
    std::string msg_;
    // live data
    std::shared_ptr<LiveData> live_;
    std::vector<Ionosonde> stations_;
    int stationIdx_ = 0;
    bool liveBusy_ = false;
    std::string liveTxt_;
    // setups
    std::vector<std::string> setupNames_;
    std::string setupSel_, setupLast_, setupTxt_;
    char setName_[64] = "";
    // inputs being edited
    char gridBuf_[48] = "", targetBuf_[64] = "", callBuf_[24] = "", utcBuf_[32] = "", mufBuf_[16] = "";
    std::string targetTxt_;
    // view
    struct View { double cx = 400, cy = 3000, sc = 0.1, rot = 0, ox = 30, oy = 550, sx = 0.02, sy = 0.5; } V;
    bool autoFit_ = true;
    ImVec2 viewPos_, viewSize_;
    unsigned flatTex_ = 0; int flatTexGen_ = -1;
    unsigned landTex_ = 0, nightTex_ = 0; TimeMs nightFor_ = -1;
    double animT0_ = 0;
    bool playing_ = false; double playNext_ = 0;
    bool optsOpen_ = false, pickerOpen_ = false;
    std::string mufOut_; bool mufBusy_ = false;
    bool rimDrag_ = false; double rimA_ = 0; bool panDrag_ = false; bool viewPressed_ = false; ImVec2 pressAt_;
    ui::TileMap picker_{ui::withTopoMaps({&ui::TILE_OSM, &ui::TILE_TOPO})};
    bool pickerFirst_ = true;
    int resGen_ = 0;

    // helpers
    bool imp() const { return ui::imperial(); }
    const char* UL() const { return imp() ? "mi" : "km"; }
    double toU(double km) const { return imp() ? km * KM_TO_MI : km; }
    double fromU(double v) const { return imp() ? v / KM_TO_MI : v; }
    std::string Lf(double km) const { return ui::thousands(toU(km)) + " " + UL(); }
    std::string fmtKm(double km) const { return Lf(km); }
    LinkInputs link() const;
    IonoInputs ionoInputs(const State& s, const Ionosonde* st) const;
    const Ionosonde* liveStation() const { return stationIdx_ >= 0 && stationIdx_ < (int)stations_.size() ? &stations_[stationIdx_] : nullptr; }

    void update(bool iono, bool rays) { if (iono) needIono_ = true; if (rays || iono) needRays_ = true; }
    void startCompute();
    void syncBuffers();
    bool setTarget(const std::string& s);
    void rebuildStations();
    void fetchLive();
    void preset(const char* kind);
    void bestAngle();
    void refreshSetups(const std::string& sel = "");
    void saveSetup();
    void loadSetup(const std::string& name);
    void deleteSetup();

    void drawSidebar();
    void drawTopBar();
    void drawMainView(ImVec2 size);
    void drawWorldMap(ImVec2 size);
    void drawResults(ImVec2 size);
    void drawOptions();
    void drawPicker();
    void fitView();
    ImVec2 P(double th, double h) const;
    ImVec2 gx(double th, double h) const;
    ImVec2 fxy(double th, double h) const;
    void buildFlatTex();
    void ensureMapTextures();
};

SkyWaveTab::SkyWaveTab() {
    S.time = (nowMs() / 300000) * 300000;
    syncBuffers();
}
SkyWaveTab::~SkyWaveTab() { ui::deleteTexture(flatTex_); ui::deleteTexture(landTex_); ui::deleteTexture(nightTex_); }

void SkyWaveTab::loadState(const json& j) {
    refreshSetups();
    // like HFProp: open with the setup saved last; else the remembered state
    if (!j.empty()) applyJson(S, j);
    else if (!setupLast_.empty()) {
        std::string s;
        if (platform::readFile(setupFile(setupLast_), s)) { auto d = json::parse(s, nullptr, false); if (!d.is_discarded()) applyJson(S, d); }
    }
    if (S.src == "live") fetchLive();
    syncBuffers();
    update(true, true);
}
json SkyWaveTab::saveState() const { return stateToJson(S); }

void SkyWaveTab::onKey(int k) {
    if (k == GLFW_KEY_F2) optsOpen_ = !optsOpen_;
    if (k == GLFW_KEY_ESCAPE) { optsOpen_ = false; pickerOpen_ = false; }
}

void SkyWaveTab::syncBuffers() {
    std::snprintf(gridBuf_, sizeof gridBuf_, "%s", S.grid.c_str());
    std::snprintf(callBuf_, sizeof callBuf_, "%s", S.call.c_str());
    std::snprintf(utcBuf_, sizeof utcBuf_, "%s", isoUtc(S.time).c_str());
    std::snprintf(mufBuf_, sizeof mufBuf_, "%s", S.mMUF.c_str());
    if (S.hasTarget && !targetBuf_[0]) std::snprintf(targetBuf_, sizeof targetBuf_, "%s", S.target.name.c_str());
}

LinkInputs SkyWaveTab::link() const {
    LinkInputs li;
    li.pwrW = S.pwr; li.gtDbi = S.gt; li.grDbi = S.gr; li.xlossDb = S.xloss;
    li.mode = S.mode == "cw" ? Mode::CW : S.mode == "ft8" ? Mode::FT8 : S.mode == "am10" ? Mode::AM10 : S.mode == "am6" ? Mode::AM6 : Mode::SSB;
    li.noise = S.noise == "city" ? Noise::City : S.noise == "rural" ? Noise::Rural : S.noise == "quiet" ? Noise::Quiet : Noise::Residential;
    return li;
}

IonoInputs SkyWaveTab::ionoInputs(const State& s, const Ionosonde* st) const {
    IonoInputs in;
    in.tx = s.tx; in.az = s.az; in.time = s.time; in.sfi = s.sfi; in.kp = s.kp;
    in.src = s.src == "manual" ? FoF2Source::Manual : s.src == "live" ? FoF2Source::Live : FoF2Source::Model;
    in.manualFoF2 = s.mFoF2;
    try { in.manualMUF = s.mMUF.empty() ? 0 : std::stod(s.mMUF); } catch (...) { in.manualMUF = 0; }
    in.live = st;
    in.es = s.es; in.foEs = s.foEs; in.esAtKm = s.esAt;
    in.winterAnomaly = s.wa; in.postSunset = s.pse;
    in.maps = s.maps == "ccir" ? MapModel::CCIR : s.maps == "simple" ? MapModel::Simple : MapModel::URSI;
    in.blend = s.blend;
    if (s.src == "live" && s.blend) in.stations = stations_;
    return in;
}

// Rebuild the ionosphere and trace every ray on a worker thread.
void SkyWaveTab::startCompute() {
    if (!needIono_ && !needRays_) return;
    bool rebuild = needIono_ || !R;
    needIono_ = needRays_ = false;
    int g = ++gen_;
    busy_ = true;
    auto prev = R;
    State s = S;
    std::shared_ptr<Ionosonde> st;
    if (auto* p = liveStation()) st = std::make_shared<Ionosonde>(*p);
    LinkInputs li = link();
    IonoInputs in = ionoInputs(s, st.get());
    runAsync([this, g, rebuild, prev, s, st, li, in] {
        auto res = std::make_shared<Result>();
        res->S = s; res->link = li;
        if (rebuild || !prev) { res->io = std::make_shared<Ionosphere>(); res->io->build(in); }
        else res->io = prev->io;
        // which rays
        struct Spec { double el, f; std::string label; };
        std::vector<Spec> list;
        if (s.rayMode == "single") list.push_back({s.el, s.f, ""});
        else if (s.rayMode == "sweep") for (auto& b : BANDS) list.push_back({s.el, b.mhz, b.name});
        else {
            double a = clampd(std::min(s.fanA, s.fanB), 0.1, 90), b = clampd(std::max(s.fanA, s.fanB), 0.1, 90), stp = std::max(0.25, s.fanS);
            int k = 0;
            for (double e = a; e <= b + 1e-9 && k < 120; e += stp, k++) list.push_back({std::round(e * 1000) / 1000, s.f, ""});
            bool has = false; for (auto& o : list) if (std::fabs(o.el - s.el) < 1e-6) has = true;
            if (!has) list.push_back({s.el, s.f, ""});
            std::sort(list.begin(), list.end(), [](const Spec& p, const Spec& q) { return p.el < q.el; });
        }
        res->rays.resize(list.size());
        // trace in parallel
        std::atomic<size_t> next{0};
        auto work = [&] { for (;;) { size_t i = next++; if (i >= list.size()) return; res->rays[i] = traceRay(*res->io, list[i].el, list[i].f); res->rays[i].label = list[i].label; } };
        unsigned nt = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), (unsigned)list.size()));
        std::vector<std::thread> ts;
        for (unsigned i = 1; i < nt; i++) ts.emplace_back(work);
        work();
        for (auto& t : ts) t.join();
        int n = (int)res->rays.size();
        for (int i = 0; i < n; i++) {
            const Ray& r = res->rays[i];
            ImU32 c;
            if (s.rayMode == "sweep") {
                int k = 0; for (int b = 0; b < (int)BANDS.size(); b++) if (std::fabs(BANDS[b].mhz - r.f) < 1e-6) k = b;
                c = ui::hexColor(BAND_COL[k]);
            } else if (s.rayMode == "single") c = ui::hexColor("#4fc3f7");
            else { double t = n > 1 ? (double)i / (n - 1) : 0; c = ui::hsl(std::round(t * 275), 0.9, 0.62); }
            res->colors.push_back(c);
        }
        if (s.rayMode == "sweep") {
            int b = 0; double bd = 1e9;
            for (int i = 0; i < n; i++) { double d = std::fabs(res->rays[i].f - s.f); if (d < bd) { bd = d; b = i; } }
            res->sel = b;
        } else {
            res->sel = 0;
            for (int i = 0; i < n; i++) if (std::fabs(res->rays[i].el - s.el) < 1e-6) { res->sel = i; break; }
        }
        postToMain([this, g, res] {
            if (g != gen_) return;     // superseded
            R = res; busy_ = false; resGen_++;
            if (autoFit_) fitView();
        });
    });
}

bool SkyWaveTab::setTarget(const std::string& str) {
    auto ll = parseLocation(str);
    if (!ll) { targetTxt_ = "Enter a Maidenhead grid (e.g. JN58, PM95vr) or lat,lon (e.g. -33.9,151.2)"; return false; }
    BearingDist bd = bearingDist(S.tx, *ll);
    S.hasTarget = true;
    S.target = {ll->lat, ll->lon, bd.az, bd.dist, str};
    while (!S.target.name.empty() && S.target.name.back() == ' ') S.target.name.pop_back();
    S.az = std::round(bd.az * 10) / 10;
    targetTxt_.clear();
    return true;
}

static std::string ageTxt(TimeMs t) {
    if (!(t > 0)) return "time unknown";
    long m = std::lround((double)(nowMs() - t) / 60000.0);
    return m < 90 ? fmt("%ld min old", m) : fmt("%.1f h old", m / 60.0);
}

void SkyWaveTab::rebuildStations() {
    stations_.clear();
    if (!live_) return;
    LatLon cp = destPoint(S.tx.lat, S.tx.lon, S.az, 1000);
    TimeMs now = nowMs();
    for (auto s : live_->stations) {
        if (!(s.fof2 > 0.5) || !(s.t > 0) || now - s.t > (TimeMs)(8 * 3600e3)) continue;
        if (s.cs >= 0 && s.cs < 10) continue;
        if (s.name.empty()) s.name = s.code;
        s.distKm = bearingDist(cp, {s.lat, s.lon}).dist;
        stations_.push_back(s);
    }
    std::sort(stations_.begin(), stations_.end(), [](const Ionosonde& a, const Ionosonde& b) { return a.distKm < b.distKm; });
    stationIdx_ = 0;
    if (!S.station.empty())
        for (int k = 0; k < (int)stations_.size(); k++)
            if ((stations_[k].code.empty() ? stations_[k].name : stations_[k].code) == S.station) { stationIdx_ = k; break; }
    if (auto* st = liveStation()) S.station = st->code.empty() ? st->name : st->code;
}

void SkyWaveTab::fetchLive() {
    if (liveBusy_) return;
    liveBusy_ = true;
    liveTxt_ = "Contacting prop.kc2g.com and NOAA SWPC...";
    runAsync([this] {
        auto L = std::make_shared<LiveData>(fetchLiveData());
        postToMain([this, L] {
            liveBusy_ = false;
            live_ = L;
            std::vector<std::string> notes;
            if (L->sfi > 0) { S.sfi = std::round(L->sfi); notes.push_back(fmt("Solar flux %g", S.sfi)); }
            if (L->kp >= 0) { S.kp = std::round(L->kp * 100) / 100; notes.push_back(fmt("Kp %g", S.kp)); }
            S.time = (nowMs() / 60000) * 60000;
            S.src = "live";
            rebuildStations();
            notes.push_back(fmt("%d current ionosondes", (int)stations_.size()));
            if (!L->errors.empty()) {
                std::string e; for (auto& x : L->errors) e += (e.empty() ? "" : "; ") + x;
                notes.push_back("some sources failed: " + e);
            }
            std::string all; for (auto& n : notes) all += (all.empty() ? "" : " - ") + n;
            CivilTime c = toCivil(nowMs());
            liveTxt_ = fmt("Fetched %02d:%02d UTC - %s. Stations are sorted by distance from the first-hop control point (%s along your beam).",
                           c.hour, c.minute, all.c_str(), Lf(1000).c_str());
            if (L->stations.empty() && L->sfi < 0 && L->kp < 0)
                liveTxt_ = "Could not fetch live data. Check your internet connection; the model is still available.";
            syncBuffers();
            markStateDirty();
            update(true, true);
        });
    });
}

void SkyWaveTab::preset(const char* kind) {
    CivilTime c = toCivil(S.time);
    TimeMs day0 = fromCivil(c.year, c.month, c.day);
    auto chiAt = [&](TimeMs t) { return zenith(S.tx.lat, S.tx.lon, sunPos(t)); };
    std::string k = kind;
    TimeMs best = -1; double bv = k == "noon" ? 1e9 : -1e9, prev = chiAt(day0 - 60000);
    for (int m = 0; m <= 1440; m += 2) {
        TimeMs t = day0 + (TimeMs)m * 60000; double ch = chiAt(t);
        if (k == "noon" && ch < bv) { bv = ch; best = t; }
        if (k == "night" && ch > bv) { bv = ch; best = t; }
        if (k == "dawn" && prev > 90 && ch <= 90 && best < 0) best = t;
        if (k == "dusk" && prev < 90 && ch >= 90 && best < 0) best = t;
        prev = ch;
    }
    if (best < 0) { msg_ = "The sun does not rise or set at your station on this date (polar day/night)."; return; }
    S.time = (TimeMs)std::llround(best / 60000.0) * 60000;
    if (k == "noon") msg_ = "Local solar noon at your station: full daytime ionosphere, strong D-layer absorption on the low bands.";
    if (k == "night") msg_ = "Local midnight: D and F1 layers gone, E weak, F2 reduced and higher - low bands open, high bands close.";
    if (k == "dawn") msg_ = "Sunrise at your station: you are on the grey line - D layer not yet formed here, while the terminator path stays low-absorption.";
    if (k == "dusk") msg_ = "Sunset at your station: you are on the grey line - D layer collapsing quickly while F2 is still well ionised.";
    syncBuffers(); markStateDirty(); update(true, true);
}

void SkyWaveTab::bestAngle() {
    if (!S.hasTarget) {
        if (!setTarget(targetBuf_)) { msg_ = "Enter a target in \"Aim at\" first (grid square or lat,lon)."; return; }
    } else S.az = std::round(S.target.az * 10) / 10;
    msg_ = "Searching for the best take-off angle...";
    busy_ = true;
    int g = ++gen_;
    State s = S;
    std::shared_ptr<Ionosonde> st;
    if (auto* p = liveStation()) st = std::make_shared<Ionosonde>(*p);
    IonoInputs in = ionoInputs(s, st.get());
    LinkInputs li = link();
    runAsync([this, g, s, st, in, li] {
        Ionosphere io; io.build(in);
        BestAngle b = sky::bestAngle(io, s.f, s.target.dist);
        postToMain([this, g, b, s, li] {
            if (g == gen_) busy_ = false;
            if (b.found && b.err < 600) {
                S.el = std::round(b.el * 10) / 10;
                Signal sg = signalAt(li, b.L, s.f);
                msg_ = fmt("Best take-off angle for %s at %g MHz: %g deg - %d hop%s, lands %s from you (target %s), about %.0f dB absorption + ground losses. Expected signal there: %s (%.0f dBm, SNR %+.0f dB).",
                           s.target.name.c_str(), s.f, S.el, b.hops, b.hops > 1 ? "s" : "", Lf(b.dist).c_str(), Lf(s.target.dist).c_str(), b.loss,
                           sg.s.c_str(), sg.prx, sg.snr);
            } else
                msg_ = fmt("No take-off angle between 1 and 89 deg brings %g MHz down within %s of %s under these conditions. Try another band or time.",
                           s.f, Lf(600).c_str(), s.target.name.c_str());
            autoFit_ = true; markStateDirty(); update(true, true);
        });
    });
}

void SkyWaveTab::refreshSetups(const std::string& sel) {
    setupNames_ = listSetups();
    setupLast_ = lastSetup();
    setupSel_ = !sel.empty() ? sel : setupLast_;
}
void SkyWaveTab::saveSetup() {
    std::string name = cleanName(setName_);
    if (name.empty()) { setupTxt_ = "Type a name first (letters, digits, spaces, - _ . ( ))."; return; }
    json o = stateToJson(S);
    o["savedUtc"] = isoUtc(nowMs(), true);
    if (!platform::writeFile(setupFile(name), o.dump(2))) { setupTxt_ = "Could not write " + setupFile(name); return; }
    platform::writeFile(platform::joinPath(setupsDir(), "last.txt"), name);
    refreshSetups(name);
    setupTxt_ = "Saved \"" + name + "\" in " + setupsDir();
}
void SkyWaveTab::loadSetup(const std::string& name) {
    if (name.empty()) return;
    std::string s;
    if (!platform::readFile(setupFile(name), s)) { setupTxt_ = "Setup not found."; return; }
    auto d = json::parse(s, nullptr, false);
    if (d.is_discarded()) { setupTxt_ = "That setup file is damaged."; return; }
    State fresh;
    S = fresh;
    S.time = (nowMs() / 300000) * 300000;
    applyJson(S, d);
    targetBuf_[0] = 0; targetTxt_.clear();
    playing_ = false; msg_.clear(); autoFit_ = true;
    syncBuffers();
    if (S.src == "live") fetchLive();     // live data is always refreshed (sets time to now)
    else rebuildStations();
    setupTxt_ = "Loaded \"" + name + "\".";
    markStateDirty();
    update(true, true);
}
void SkyWaveTab::deleteSetup() {
    if (setupSel_.empty()) return;
    std::error_code ec;
    fs::remove(fs::u8path(setupFile(setupSel_)), ec);
    setupTxt_ = "Deleted \"" + setupSel_ + "\".";
    refreshSetups();
}

// =====================================================================
// Main view: globe cross-section or unrolled distance x height
// =====================================================================
ImVec2 SkyWaveTab::gx(double th, double h) const {
    double r = (RE_KM + h * S.exag) * V.sc, a = th * D2R + V.rot;
    return ImVec2((float)(viewPos_.x + V.cx + r * std::sin(a)), (float)(viewPos_.y + V.cy - r * std::cos(a)));
}
ImVec2 SkyWaveTab::fxy(double th, double h) const {
    return ImVec2((float)(viewPos_.x + V.ox + th * D2R * RE_KM * V.sx), (float)(viewPos_.y + V.oy - h * V.sy));
}
ImVec2 SkyWaveTab::P(double th, double h) const { return S.view == "globe" ? gx(th, h) : fxy(th, h); }

void SkyWaveTab::fitView() {
    autoFit_ = true;
    double W = std::max(100.0f, viewSize_.x), H = std::max(100.0f, viewSize_.y);
    double maxTh = 3, maxH = 420;
    if (R) {
        for (auto& r : R->rays) {
            maxTh = std::max(maxTh, r.dist / RE_KM * R2D);
            for (auto& a : r.apexes) maxH = std::max(maxH, a.h);
            if (r.fate == Fate::Space) maxH = std::max(maxH, 700.0);
        }
        if (R->io) maxH = std::max(maxH, (double)R->io->hm[0] + 80);
    }
    V.rot = 0;
    if (S.view == "globe") {
        double k = S.exag;
        if (maxTh > 140) { double Rd = RE_KM + (maxH + 60) * k; V.sc = std::min(W, H) / (2 * Rd * 1.06); V.cx = W / 2; V.cy = H / 2; }
        else {
            double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9, a0 = -std::max(2.0, maxTh * 0.06), a1 = maxTh * 1.04 + 1.5;
            for (double a = a0; a <= a1 + 1e-9; a += (a1 - a0) / 40)
                for (double h : {0.0, maxH * 1.12}) {
                    double r = RE_KM + h * k, x = r * std::sin(a * D2R), y = r * std::cos(a * D2R);
                    x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
                }
            V.sc = std::min(W / (x1 - x0), (H - 20) / (y1 - y0)) * 0.94; V.cx = W / 2 - V.sc * (x0 + x1) / 2; V.cy = H / 2 + V.sc * (y0 + y1) / 2;
        }
    } else {
        double xr = std::max(800.0, maxTh * D2R * RE_KM * 1.05 + 300);
        V.sx = (W - 90) / xr; V.ox = 72; V.sy = (H - 60) / (maxH * 1.12); V.oy = H - 44;
    }
}

static const uint8_t* plasmaLUT() {
    static uint8_t L[256 * 4];
    static bool init = false;
    if (!init) {
        struct Stop { double t; int c[4]; } st[] = {{0, {25, 10, 70, 0}}, {0.08, {60, 25, 130, 70}}, {0.25, {50, 70, 180, 115}}, {0.45, {30, 150, 170, 140}},
                                                    {0.65, {110, 200, 100, 155}}, {0.85, {240, 215, 80, 170}}, {1, {255, 240, 200, 185}}};
        for (int i = 0; i < 256; i++) {
            double t = i / 255.0; int k = 0;
            while (k < 5 && t > st[k + 1].t) k++;
            double u = clampd((t - st[k].t) / (st[k + 1].t - st[k].t), 0, 1);
            for (int c = 0; c < 4; c++) L[i * 4 + c] = (uint8_t)(st[k].c[c] + (st[k + 1].c[c] - st[k].c[c]) * u);
        }
        init = true;
    }
    return L;
}

void SkyWaveTab::buildFlatTex() {
    if (!R || !R->io || flatTexGen_ == resGen_) return;
    flatTexGen_ = resGen_;
    const Ionosphere& io = *R->io;
    const uint8_t* LUT = plasmaLUT();
    double fc = R->S.rayMode == "sweep" ? 0 : R->S.f;
    std::vector<uint8_t> px((size_t)NTH * NH * 4);
    for (int j = 0; j < NH; j++) {
        double h = H1 - j * DH;
        for (int i = 0; i < NTH; i++) {
            double fp = io.fpLookup(i * DTH, h);
            uint8_t* d = &px[((size_t)j * NTH + i) * 4];
            int li = std::min(255, (int)(fp / 16.0 * 255));
            d[0] = LUT[li * 4]; d[1] = LUT[li * 4 + 1]; d[2] = LUT[li * 4 + 2]; d[3] = LUT[li * 4 + 3];
            if (fp < 0.05) d[3] = 0;
            if (fc > 0 && std::fabs(fp - fc) < fc * 0.015 + 0.04) { d[0] = 255; d[1] = 255; d[2] = 255; d[3] = 210; }
        }
    }
    if (!flatTex_) flatTex_ = ui::createTexture(px.data(), NTH, NH);
    else ui::updateTexture(flatTex_, px.data(), NTH, NH);
}

static ImU32 regimeColor(double chi) { return chi < 84 ? ui::hexColor("#f6c85f") : (chi <= 96 ? ui::hexColor("#ff7f50") : ui::hexColor("#2e5aa8")); }

static void dashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float th, float on = 4, float off = 6) {
    float L = std::hypot(b.x - a.x, b.y - a.y);
    for (float s = 0; s < L; s += on + off) {
        float e = std::min(L, s + on);
        dl->AddLine(ImVec2(a.x + (b.x - a.x) * s / L, a.y + (b.y - a.y) * s / L), ImVec2(a.x + (b.x - a.x) * e / L, a.y + (b.y - a.y) * e / L), col, th);
    }
}

struct SunSlice { double th, len, chiMin; };
static SunSlice sunOnSlice(const SunPos& s, const State& S) {
    auto v = [](double la, double lo) { return std::array<double, 3>{std::cos(la * D2R) * std::cos(lo * D2R), std::cos(la * D2R) * std::sin(lo * D2R), std::sin(la * D2R)}; };
    auto sv = v(s.dec, s.lon), u = v(S.tx.lat, S.tx.lon);
    double p = S.tx.lat * D2R, l = S.tx.lon * D2R, az = S.az * D2R;
    double t[3] = {std::cos(az) * (-std::sin(p) * std::cos(l)) - std::sin(az) * std::sin(l),
                   std::cos(az) * (-std::sin(p) * std::sin(l)) + std::sin(az) * std::cos(l), std::cos(az) * std::cos(p)};
    double a = sv[0] * u[0] + sv[1] * u[1] + sv[2] * u[2], b = sv[0] * t[0] + sv[1] * t[1] + sv[2] * t[2], len = std::hypot(a, b);
    return {std::atan2(b, a) * R2D, len, std::acos(std::min(1.0, len)) * R2D};
}

void SkyWaveTab::drawMainView(ImVec2 size) {
    viewPos_ = ImGui::GetCursorScreenPos();
    bool sizeChanged = std::fabs(size.x - viewSize_.x) > 0.5f || std::fabs(size.y - viewSize_.y) > 0.5f;
    viewSize_ = size;
    if (sizeChanged && autoFit_) fitView();
    ImGui::InvisibleButton("##view", size);
    bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = viewPos_, p1(p0.x + size.x, p0.y + size.y);
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilledMultiColor(p0, p1, ui::hexColor("#050914"), ui::hexColor("#050914"), ui::hexColor("#0c1730"), ui::hexColor("#0c1730"));
    {   // stars
        uint32_t seed = 7;
        auto rnd = [&] { seed = (uint32_t)(((uint64_t)seed * 16807) % 2147483647); return seed / 2147483647.0; };
        for (int i = 0; i < 160; i++) {
            int a = (int)((0.2 + rnd() * 0.6) * 255 * 0.55);
            float x = (float)(rnd() * size.x), y = (float)(rnd() * size.y);
            dl->AddRectFilled(ImVec2(p0.x + x, p0.y + y), ImVec2(p0.x + x + 1.2f, p0.y + y + 1.2f), IM_COL32(255, 255, 255, a));
        }
    }
    if (!R || !R->io) {
        dl->AddText(ImVec2(p0.x + 20, p0.y + 20), IM_COL32(200, 210, 230, 255), "Tracing rays...");
        dl->PopClipRect();
        return;
    }
    const Ionosphere& io = *R->io;
    const State& RS = R->S;
    buildFlatTex();
    ImU32 mute = ui::hexColor("#9fb2d1");
    double W = size.x, H = size.y;
    bool globe = S.view == "globe";
    if (globe) {
        double k = S.exag, Rpx = RE_KM * V.sc;
        ImVec2 c((float)(p0.x + V.cx), (float)(p0.y + V.cy));
        // atmosphere glow
        float rg = (float)((RE_KM + 60 * k) * V.sc);
        for (int i = 8; i >= 1; i--) dl->AddCircleFilled(c, (float)(Rpx + (rg - Rpx) * i / 8.0), IM_COL32(80, 160, 255, (int)(90.0 * (1 - i / 9.0) * 0.4)), 256);
        // ionosphere shading: textured annulus
        if (S.shade && flatTex_) {
            dl->PushTextureID(ui::texId(flatTex_));
            double h0 = 55, h1 = 1000;
            float v0 = (float)((H1 - h1) / (H1 - H0)), v1 = (float)((H1 - h0) / (H1 - H0));
            int n = NTH;
            dl->PrimReserve(n * 6, n * 4);
            for (int i = 0; i < n; i++) {
                double a0 = i * DTH, a1 = (i + 1) * DTH;
                float u0 = (float)(i + 0.5) / NTH, u1 = (float)(std::min(i + 1, NTH - 1) + 0.5) / NTH;
                dl->PrimQuadUV(gx(a0, h1), gx(a1, h1), gx(a1, h0), gx(a0, h0), ImVec2(u0, v0), ImVec2(u1, v0), ImVec2(u1, v1), ImVec2(u0, v1), IM_COL32_WHITE);
            }
            dl->PopTextureID();
        }
        // Earth
        dl->AddCircleFilled(c, (float)Rpx, ui::hexColor("#0d2236"), 512);
        dl->AddCircleFilled(ImVec2(c.x, (float)(c.y - Rpx * 0.15)), (float)(Rpx * 0.8), IM_COL32(29, 61, 92, 60), 256);
        // day/night ground ring
        for (int i = 0; i < NTH; i += 2) {
            double a0 = i * DTH, a1 = a0 + 2 * DTH + 0.05;
            dl->PathArcTo(c, (float)(Rpx - 3), (float)((a0 - 90) * D2R + V.rot), (float)((a1 - 90) * D2R + V.rot), 4);
            dl->PathStroke(regimeColor(io.chi[i]), 0, 6);
        }
        // layer guide circles
        for (double h : {100, 200, 300, 400, 600, 800}) {
            float r = (float)((RE_KM + h * k) * V.sc);
            int segs = std::max(64, std::min(2000, (int)(r / 3)));
            for (int s = 0; s < segs; s += 2) {
                double t0 = 2 * PI * s / segs, t1 = 2 * PI * (s + 1) / segs;
                dl->AddLine(ImVec2(c.x + r * (float)std::cos(t0), c.y + r * (float)std::sin(t0)), ImVec2(c.x + r * (float)std::cos(t1), c.y + r * (float)std::sin(t1)), IM_COL32(200, 220, 255, 46));
            }
        }
        // distance ticks
        double kmPerPx = 1 / V.sc; double stepU = 10000;
        for (double v : {500, 1000, 2500, 5000, 10000}) if (fromU(v) / kmPerPx >= 80) { stepU = v; break; }
        double step = fromU(stepU);
        for (double d = step; d < CIRC_KM - step * 0.6; d += step) {
            double a = d / RE_KM * R2D;
            ImVec2 q0 = gx(a, 0), q1 = gx(a, -18 / V.sc / k);
            if (q0.x < p0.x - 50 || q0.x > p1.x + 50 || q0.y < p0.y - 50 || q0.y > p1.y + 50) continue;
            dl->AddLine(q0, q1, mute);
            long v = std::lround(toU(d));
            std::string t = (v % 1000 == 0 ? std::to_string(v / 1000) + "k" : ui::thousands((double)v)) + " " + UL();
            ImVec2 tp = gx(a, -34 / V.sc / k), ts = ImGui::CalcTextSize(t.c_str());
            dl->AddText(ui::fonts().small, ui::fonts().small->FontSize, ImVec2(tp.x - ts.x / 2 * 0.85f, tp.y - 6), mute, t.c_str());
        }
        // layer labels at the station
        IonoPoint P0 = io.at(0);
        struct Lab { const char* n; double h, fo; } labs[] = {{"D", 78, P0.foD}, {"E", 110, P0.foE}, {"F1", 195, P0.foF1}, {"F2", P0.hm, P0.foF2}};
        float lastY = -1e9f;
        for (auto& L : labs) {
            if (L.fo < 0.1) continue;
            ImVec2 q = gx(-16 / ((RE_KM + L.h * k) * V.sc) * R2D, L.h);
            if (q.x < p0.x || q.x > p1.x || q.y < p0.y || q.y > p1.y || std::fabs(q.y - lastY) < 11) continue;
            lastY = q.y;
            ImGui::PushFont(ui::fonts().bold);
            ImVec2 ts = ImGui::CalcTextSize(L.n);
            dl->AddText(ImVec2(q.x - ts.x, q.y - ts.y / 2), IM_COL32(255, 255, 255, 230), L.n);
            ImGui::PopFont();
            std::string t = fmt("%.1f MHz", L.fo);
            ImVec2 t2 = ImGui::CalcTextSize(t.c_str());
            dl->AddText(ui::fonts().small, ui::fonts().small->FontSize, ImVec2(q.x - 22 - t2.x * 0.85f, q.y - 7), IM_COL32(190, 205, 230, 220), t.c_str());
        }
    } else {
        if (S.shade && flatTex_) {
            ImVec2 a = fxy(0, H1), b = fxy(360, H0);
            dl->AddImage(ui::texId(flatTex_), a, b);
            dl->AddImage(ui::texId(flatTex_), ImVec2(a.x - (b.x - a.x), a.y), ImVec2(a.x, b.y));
        }
        float gy = (float)(p0.y + V.oy);
        dl->AddRectFilled(ImVec2(p0.x, gy), p1, ui::hexColor("#0d2236"));
        for (int i = 0; i < NTH; i++) {
            ImVec2 a = fxy(i * DTH, 0), b = fxy((i + 1) * DTH, 0);
            if (b.x < p0.x || a.x > p1.x) continue;
            dl->AddRectFilled(ImVec2(a.x, gy), ImVec2(b.x + 0.6f, gy + 5), regimeColor(io.chi[i]));
        }
        // axes
        double hsU = imp() ? (V.sy * fromU(50) < 22 ? 100 : 50) : (V.sy * 100 < 22 ? 200 : 100);
        for (double hu = hsU; fromU(hu) <= 1000; hu += hsU) {
            ImVec2 q = fxy(0, fromU(hu)); if (q.y < p0.y) break;
            dl->AddLine(ImVec2(p0.x + 62, q.y), ImVec2(p1.x, q.y), IM_COL32(200, 220, 255, 38));
            std::string t = fmt("%g %s", hu, UL()); ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            dl->AddText(ImVec2(p0.x + 58 - ts.x, q.y - ts.y / 2), mute, t.c_str());
        }
        double kmPx = 1 / V.sx, stU = 10000;
        for (double v : {50, 100, 250, 500, 1000, 2500, 5000}) if (fromU(v) / kmPx > 70) { stU = v; break; }
        for (double du = 0; fromU(du) <= CIRC_KM; du += stU) {
            ImVec2 q = fxy(fromU(du) / RE_KM * R2D, 0);
            if (q.x < p0.x + 30 || q.x > p1.x) continue;
            dl->AddLine(ImVec2(q.x, gy + 24), ImVec2(q.x, gy + 28), mute);
            std::string t = ui::thousands(du) + (du == 0 ? "" : std::string(" ") + UL()); ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            dl->AddText(ImVec2(q.x - ts.x / 2, gy + 30), mute, t.c_str());
        }
        IonoPoint P0 = io.at(0);
        struct Lab { const char* n; double h, fo; } labs[] = {{"D", 78, P0.foD}, {"E", 110, P0.foE}, {"F1", 195, P0.foF1}, {"F2", P0.hm, P0.foF2}};
        ImGui::PushFont(ui::fonts().bold);
        for (auto& L : labs) {
            if (L.fo < 0.1) continue;
            ImVec2 q = fxy(0, L.h);
            std::string t = fmt("%s  %.1f MHz", L.n, L.fo);
            dl->AddText(ImVec2(std::max(p0.x + 66, q.x + 6), q.y - 18), IM_COL32(255, 255, 255, 215), t.c_str());
        }
        ImGui::PopFont();
    }
    // ---- the sun ----
    if (S.sun) {
        SunSlice ss = sunOnSlice(io.sun, RS);
        if (ss.len >= 0.02) {
            bool dim = ss.chiMin > 90;
            std::string label;
            double d = std::fabs(ss.th) * D2R * RE_KM;
            if (ss.chiMin > 90) label = "Sun: below the horizon all along this path";
            else label = fmt("Sun: highest %s, %.0f deg up", d < 150 ? "over your station" : (Lf(d) + (ss.th >= 0 ? " ahead" : " behind you")).c_str(), 90 - ss.chiMin);
            auto icon = [&](ImVec2 q) {
                int al = dim ? 128 : 255;
                for (int i = 6; i >= 1; i--) dl->AddCircleFilled(q, 9.0f + 17.0f * i / 6, IM_COL32(255, 210, 80, (int)(al * 0.12 * (7 - i) / 6)));
                dl->AddCircleFilled(q, 9, IM_COL32(255, 216, 74, al));
                for (int kk = 0; kk < 8; kk++) {
                    double a = kk * PI / 4;
                    dl->AddLine(ImVec2(q.x + (float)std::cos(a) * 12, q.y + (float)std::sin(a) * 12), ImVec2(q.x + (float)std::cos(a) * 17, q.y + (float)std::sin(a) * 17), IM_COL32(255, 216, 74, al), 2);
                }
            };
            auto text = [&](ImVec2 q, const std::string& t, char side) {
                ImGui::PushFont(ui::fonts().bold);
                ImVec2 ts = ImGui::CalcTextSize(t.c_str());
                float tx, ty = q.y - ts.y / 2;
                if (side == 'a' || side == 'b') { tx = q.x - ts.x / 2; ty = side == 'a' ? q.y - 38 : q.y + 26; }
                else { tx = side == 'l' ? q.x - 24 - ts.x : q.x + 24; if (tx + ts.x > p1.x - 6) tx = q.x - 24 - ts.x; if (tx < p0.x + 6) tx = q.x + 24; }
                tx = clampd(tx, p0.x + 6, p1.x - ts.x - 6); ty = clampd(ty, p0.y + 4, p1.y - ts.y - 4);
                dl->AddRectFilled(ImVec2(tx - 3, ty - 2), ImVec2(tx + ts.x + 3, ty + ts.y + 2), IM_COL32(5, 9, 20, 153));
                dl->AddText(ImVec2(tx, ty), ui::hexColor("#ffe08a"), t.c_str());
                ImGui::PopFont();
            };
            static const char* ARROWS[] = {"\xe2\x86\x92", "\xe2\x86\x98", "\xe2\x86\x93", "\xe2\x86\x99", "\xe2\x86\x90", "\xe2\x86\x96", "\xe2\x86\x91", "\xe2\x86\x97"};
            if (globe) {
                double a = ss.th * D2R + V.rot, ux = std::sin(a), uy = -std::cos(a);
                ImVec2 g0 = gx(ss.th, 0);
                double rs = (RE_KM + 900 * S.exag) * V.sc + 40;
                double X = V.cx + rs * ux, Y = V.cy + rs * uy;
                // keep inside the view
                double m = 30, mb = m + 40, cx = W / 2, cy = (m + H - mb) / 2, hw = W / 2 - m, hh = (H - mb - m) / 2, dx = X - cx, dy = Y - cy;
                double sx = dx ? hw / std::fabs(dx) : 1e9, sy = dy ? hh / std::fabs(dy) : 1e9, kk = std::min({1.0, sx, sy});
                double x = cx + dx * kk, y = cy + dy * kk;
                bool clipped = kk < 1;
                int ai = (((int)std::lround(std::atan2(Y - y, X - x) / (PI / 4)) % 8) + 8) % 8;
                ImVec2 q((float)(p0.x + x), (float)(p0.y + y));
                dashedLine(dl, g0, q, dim ? IM_COL32(255, 216, 74, 64) : IM_COL32(255, 216, 74, 140), 1.2f);
                if (g0.x > p0.x - 5 && g0.x < p1.x + 5 && g0.y > p0.y - 5 && g0.y < p1.y + 5) {
                    dl->AddCircleFilled(g0, 4, IM_COL32(255, 216, 74, 255)); dl->AddCircle(g0, 4, IM_COL32_WHITE, 0, 1.5f);
                }
                icon(q);
                double ox = x - V.cx, oy = y - V.cy;
                char side = std::fabs(ox) >= std::fabs(oy) * 0.6 ? (ox < 0 ? 'l' : 'r') : (oy < 0 ? 'a' : 'b');
                text(q, (clipped ? std::string(ARROWS[ai]) + " " : "") + label, side);
            } else {
                float y = (float)std::max(p0.y + 30.0, p0.y + V.oy - 1000 * V.sy + 30);
                bool found = false; float bx = 0;
                double cands[3] = {ss.th, ss.th + 360, ss.th - 360};
                std::sort(cands, cands + 3, [](double a, double b) { return std::fabs(a) < std::fabs(b); });
                for (double th : cands) {
                    ImVec2 q = fxy(std::fabs(th * D2R * RE_KM) < 150 ? 0 : th, 0);
                    if (q.x >= p0.x + V.ox - 1 && q.x <= p1.x - 10) { bx = q.x; found = true; break; }
                }
                if (found) {
                    dashedLine(dl, ImVec2(bx, y + 18), ImVec2(bx, (float)(p0.y + V.oy)), dim ? IM_COL32(255, 216, 74, 64) : IM_COL32(255, 216, 74, 140), 1.2f);
                    icon(ImVec2(bx, y)); text(ImVec2(bx, y), label, 'r');
                } else {
                    bool right = ss.th >= 0; float x = right ? p1.x - 30 : (float)(p0.x + V.ox + 30);
                    icon(ImVec2(x, y)); text(ImVec2(x, y), std::string(right ? "\xe2\x86\x92 " : "\xe2\x86\x90 ") + label, right ? 'l' : 'r');
                }
            }
        }
    }
    // ---- rays ----
    const auto& rays = R->rays;
    int SEL = R->sel;
    LinkInputs li = R->link;
    std::vector<int> order;
    for (int i = 0; i < (int)rays.size(); i++) if (i != SEL) order.push_back(i);
    if (SEL < (int)rays.size()) order.push_back(SEL);
    std::vector<ImVec2> pts;
    for (int i : order) {
        const Ray& r = rays[i];
        size_t n = r.pts.size() / 3;
        bool sel = i == SEL;
        ImU32 col = R->colors[i];
        pts.resize(n);
        for (size_t k = 0; k < n; k++) pts[k] = P(r.pts[3 * k], r.pts[3 * k + 1]);
        if (sel && n > 1) dl->AddPolyline(pts.data(), (int)n, IM_COL32(255, 255, 255, 90), 0, 6);
        const size_t CH = 6;
        for (size_t k0 = 0; k0 + 1 < n; k0 += CH) {
            size_t k1 = std::min(n - 1, k0 + CH);
            double loss = r.pts[3 * k0 + 2];
            double al = clampd(1 - loss / 90, 0.10, 1) * (sel ? 1 : 0.85);
            ImVec4 cv = ImGui::ColorConvertU32ToFloat4(col); cv.w = (float)al;
            dl->AddPolyline(&pts[k0], (int)(k1 - k0 + 1), ImGui::ColorConvertFloat4ToU32(cv), 0, sel ? 2.6f : 1.4f);
        }
        for (auto& L : r.landings) dl->AddCircleFilled(P(L.th, 0), sel ? 4.5f : 2.5f, col);
        if (sel && W >= 600) {
            std::vector<ImVec4> occ;
            auto freeBox = [&](float x, float y, float w, float h) {
                for (auto& o : occ) if (x < o.x + o.z && x + w > o.x && y < o.y + o.w && y + h > o.y) return false;
                occ.push_back(ImVec4(x, y, w, h)); return true;
            };
            ImFont* sm = ui::fonts().small;
            for (auto& a : r.apexes) {
                ImVec2 q = P(a.th, a.h);
                dl->AddCircleFilled(q, 3, IM_COL32_WHITE);
                std::string t = a.layer + " " + Lf(a.h);
                ImVec2 ts = sm->CalcTextSizeA(sm->FontSize, 1e9f, 0, t.c_str());
                float w = ts.x + 8;
                if (!freeBox(q.x - w / 2, q.y - 22, w, 15)) continue;
                dl->AddRectFilled(ImVec2(q.x - w / 2, q.y - 22), ImVec2(q.x + w / 2, q.y - 7), IM_COL32(10, 16, 30, 190));
                dl->AddText(sm, sm->FontSize, ImVec2(q.x - ts.x / 2, q.y - 21), ui::hexColor("#ffd166"), t.c_str());
            }
            for (size_t k = 0; k < r.landings.size(); k++) {
                const Landing& L = r.landings[k];
                ImVec2 q = P(L.th, 0);
                std::string t = fmt("%d: %s - %s", (int)k + 1, Lf(L.dist).c_str(), signalAt(li, L, r.f).s.c_str());
                ImVec2 ts = sm->CalcTextSizeA(sm->FontSize, 1e9f, 0, t.c_str());
                float w = ts.x + 8;
                if (!freeBox(q.x - w / 2, q.y + 8, w, 15)) continue;
                dl->AddRectFilled(ImVec2(q.x - w / 2, q.y + 8), ImVec2(q.x + w / 2, q.y + 23), IM_COL32(10, 16, 30, 190));
                dl->AddText(sm, sm->FontSize, ImVec2(q.x - ts.x / 2, q.y + 9), ui::hexColor("#7bd88f"), t.c_str());
            }
            if (n > 0) {
                ImVec2 q = pts[n - 1];
                if (r.fate == Fate::Space) dl->AddText(sm, sm->FontSize, ImVec2(q.x - 30, q.y - 22), ui::hexColor("#ffb454"), "\xe2\x86\x92 into space");
                if (r.fate == Fate::Absorbed) dl->AddText(sm, sm->FontSize, ImVec2(q.x - 25, q.y - 22), ui::hexColor("#ff6b6b"), "absorbed");
            }
        }
    }
    // station mast
    {
        ImVec2 a = P(0, 0), b = P(0, globe ? std::max(25 / (V.sc * S.exag), 5.0) : 25 / V.sy);
        dl->AddLine(a, b, ui::hexColor("#ff6b6b"), 2.5f);
        dl->AddCircleFilled(b, 4, ui::hexColor("#ff6b6b"));
        ImGui::PushFont(ui::fonts().bold);
        dl->AddText(ImVec2(b.x + 7, b.y - 16), IM_COL32_WHITE, S.call.empty() ? "TX" : S.call.c_str());
        ImGui::PopFont();
    }
    // target (only when the beam points at it)
    if (S.hasTarget) {
        double off = std::fabs(std::fmod(S.az - S.target.az + 540, 360.0) - 180);
        if (off <= 0.5) {
            double th = S.target.dist / RE_KM * R2D;
            ImVec2 a = P(th, 0), b = P(th, globe ? std::max(25 / (V.sc * S.exag), 5.0) : 25 / V.sy);
            ImU32 c = ui::hexColor("#ff7ae0");
            dl->AddLine(a, b, c, 2.5f); dl->AddCircle(b, 5, c, 0, 2.5f);
            ImGui::PushFont(ui::fonts().bold); dl->AddText(ImVec2(b.x + 8, b.y - 16), c, S.target.name.c_str()); ImGui::PopFont();
        }
    }
    // animated wave packets
    if (S.anim && !rays.empty()) {
        double maxLen = 0; for (auto& r : rays) maxLen = std::max(maxLen, r.len);
        if (maxLen > 0) {
            double t = ImGui::GetTime();
            double period = std::max(6.0, std::min(14.0, maxLen / 3500)), speed = maxLen / period, s0 = std::fmod(t * speed, maxLen * 1.08);
            for (int i = 0; i < (int)rays.size(); i++) {
                const Ray& r = rays[i];
                if (r.cum.empty() || s0 > r.len) continue;
                const auto& p = r.pts; const auto& cum = r.cum;
                size_t lo = 0, hi = cum.size() - 1;
                while (hi - lo > 1) { size_t m = (lo + hi) >> 1; if (cum[m] < s0) lo = m; else hi = m; }
                double w = cum[hi] > cum[lo] ? (s0 - cum[lo]) / (cum[hi] - cum[lo]) : 0;
                double th = p[3 * lo] + (p[3 * hi] - p[3 * lo]) * w, h = p[3 * lo + 1] + (p[3 * hi + 1] - p[3 * lo + 1]) * w, loss = p[3 * lo + 2];
                double al = clampd(1 - loss / 90, 0.15, 1);
                ImVec4 cv = ImGui::ColorConvertU32ToFloat4(R->colors[i]);
                double trail = std::max(300.0, maxLen * 0.015);
                size_t k = lo; while (k > 0 && cum[k] > s0 - trail) k--;
                std::vector<ImVec2> tr;
                for (size_t q = k; q <= lo; q++) tr.push_back(P(p[3 * q], p[3 * q + 1]));
                ImVec2 X = P(th, h); tr.push_back(X);
                ImVec4 tc = cv; tc.w = (float)(0.5 * al);
                dl->AddPolyline(tr.data(), (int)tr.size(), ImGui::ColorConvertFloat4ToU32(tc), 0, i == SEL ? 4.f : 3.f);
                float rad = i == SEL ? 11.f : 8.f;
                ImVec4 gc = cv; gc.w = (float)(0.35 * al);
                dl->AddCircleFilled(X, rad, ImGui::ColorConvertFloat4ToU32(gc));
                gc.w = (float)(0.8 * al);
                dl->AddCircleFilled(X, rad * 0.55f, ImGui::ColorConvertFloat4ToU32(gc));
                dl->AddCircleFilled(X, rad * 0.25f, IM_COL32(255, 255, 255, (int)(255 * al)));
            }
        }
    }
    // legend (top right)
    {
        float lw = 300, lx = p1.x - lw - 10, ly = p0.y + 10;
        double fc = RS.rayMode == "sweep" ? 0 : RS.f;
        float lh = fc > 0 ? 112 : 94;
        dl->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(10, 16, 30, 200), 6);
        ImFont* sm = ui::fonts().small; float fs = sm->FontSize;
        dl->AddText(sm, fs, ImVec2(lx + 8, ly + 6), IM_COL32(230, 235, 245, 255), "Electron density as plasma frequency fp");
        const uint8_t* LUT = plasmaLUT();
        float bx = lx + 8, bw = lw - 16;
        for (int i = 0; i < 64; i++) {
            int li2 = i * 4; float alpha = 0.55f + 0.45f * LUT[li2 + 3] / 185.0f;
            dl->AddRectFilled(ImVec2(bx + bw * i / 64, ly + 24), ImVec2(bx + bw * (i + 1) / 64 + 0.5f, ly + 34), IM_COL32(LUT[li2], LUT[li2 + 1], LUT[li2 + 2], (int)(255 * alpha)));
        }
        const char* tk[] = {"0", "4", "8", "12", "16 MHz"};
        for (int i = 0; i < 5; i++) {
            ImVec2 ts = sm->CalcTextSizeA(fs, 1e9f, 0, tk[i]);
            float x = bx + bw * i / 4 - (i == 0 ? 0 : i == 4 ? ts.x : ts.x / 2);
            dl->AddText(sm, fs, ImVec2(x, ly + 36), mute, tk[i]);
        }
        float y = ly + 54;
        if (fc > 0) {
            dl->AddRectFilled(ImVec2(lx + 8, y + 3), ImVec2(lx + 18, y + 11), IM_COL32_WHITE);
            dl->AddText(sm, fs, ImVec2(lx + 24, y), IM_COL32(230, 235, 245, 255), fmt("fp = %g MHz (vertical-incidence reflection level)", fc).c_str());
            y += 18;
        }
        float x = lx + 8;
        for (auto& [c, t] : std::vector<std::pair<const char*, const char*>>{{"#f6c85f", "day"}, {"#ff7f50", "grey line"}, {"#2e5aa8", "night (ground)"}}) {
            dl->AddRectFilled(ImVec2(x, y + 3), ImVec2(x + 10, y + 11), ui::hexColor(c));
            dl->AddText(sm, fs, ImVec2(x + 14, y), IM_COL32(230, 235, 245, 255), t);
            x += 14 + sm->CalcTextSizeA(fs, 1e9f, 0, t).x + 12;
        }
        y += 18;
        dl->AddText(sm, fs, ImVec2(lx + 8, y), mute, fmt("Ray fades as absorption builds up. Heights x%g.", S.exag).c_str());
    }
    // hint
    {
        ImFont* sm = ui::fonts().small;
        const char* hint = "Scroll = zoom  -  drag = pan  -  drag the globe's rim left/right = rotate  -  double-click = re-fit  -  click a ray to select it";
        dl->AddText(sm, sm->FontSize, ImVec2(p0.x + 10, p1.y - sm->FontSize - 6), IM_COL32(159, 178, 209, 200), hint);
    }
    if (busy_) {
        const char* t = "Tracing rays...";
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddRectFilled(ImVec2(p0.x + 10, p0.y + 10), ImVec2(p0.x + 22 + ts.x, p0.y + 18 + ts.y), IM_COL32(10, 16, 30, 210), 5);
        dl->AddText(ImVec2(p0.x + 16, p0.y + 14), ui::hexColor("#ffd166"), t);
    }
    dl->PopClipRect();

    // ---- interaction ----
    ImGuiIO& io2 = ImGui::GetIO();
    ImVec2 mp = io2.MousePos;
    auto onRim = [&] { return globe && std::fabs(std::hypot(mp.x - (p0.x + V.cx), mp.y - (p0.y + V.cy)) - RE_KM * V.sc) < 28; };
    auto ptrAng = [&] { return std::atan2(mp.x - (p0.x + V.cx), (p0.y + V.cy) - mp.y); };
    if (hov && onRim() && !panDrag_) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (hov && ImGui::IsMouseClicked(0)) {
        viewPressed_ = true; pressAt_ = mp;
        rimDrag_ = onRim(); rimA_ = ptrAng(); panDrag_ = false;
    }
    if (viewPressed_ && ImGui::IsMouseDown(0)) {
        if (std::fabs(mp.x - pressAt_.x) + std::fabs(mp.y - pressAt_.y) > 2) panDrag_ = true;
        if (panDrag_) {
            if (rimDrag_) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                double a = ptrAng(), d = a - rimA_;
                if (d > PI) d -= 2 * PI; if (d < -PI) d += 2 * PI;
                V.rot += d; rimA_ = a;
            } else if (globe) { V.cx += io2.MouseDelta.x; V.cy += io2.MouseDelta.y; }
            else { V.ox += io2.MouseDelta.x; V.oy += io2.MouseDelta.y; }
            autoFit_ = false;
        }
    }
    if (viewPressed_ && ImGui::IsMouseReleased(0)) {
        if (!panDrag_ && hov) {   // click: select the nearest ray
            int best = -1; double bd = 12;
            for (int i = 0; i < (int)rays.size(); i++) {
                const auto& p = rays[i].pts;
                for (size_t k = 0; k < p.size(); k += 3) {
                    ImVec2 q = P(p[k], p[k + 1]);
                    double d = std::hypot(q.x - mp.x, q.y - mp.y);
                    if (d < bd) { bd = d; best = i; }
                }
            }
            if (best >= 0 && best != R->sel) {
                R->sel = best;
                if (S.rayMode == "fan" || S.rayMode == "single") { S.el = rays[best].el; markStateDirty(); }
            }
        }
        viewPressed_ = false; panDrag_ = false; rimDrag_ = false;
    }
    if (hov && io2.MouseWheel != 0) {
        double f = std::exp(io2.MouseWheel * 120 * 0.0015);
        double mx = mp.x - p0.x, my = mp.y - p0.y;
        if (globe) { V.sc *= f; V.cx = mx - (mx - V.cx) * f; V.cy = my - (my - V.cy) * f; }
        else {
            if (!io2.KeyShift) { V.sx *= f; V.ox = mx - (mx - V.ox) * f; }
            if (!io2.KeyCtrl) { V.sy *= f; V.oy = my - (my - V.oy) * f; }
        }
        autoFit_ = false;
    }
    if (hov && ImGui::IsMouseDoubleClicked(0)) fitView();
}

// =====================================================================
// World map (equirectangular) with terminator, path and landings
// =====================================================================
void SkyWaveTab::ensureMapTextures() {
    if (!landTex_) {
        const int W = 2048, H = 1024;
        std::vector<uint8_t> mask;
        rasterize(land110m(), -180, 180, -90, 90, W, H, 1, mask);
        std::vector<uint8_t> px((size_t)W * H * 4);
        for (size_t i = 0; i < mask.size(); i++) {
            uint8_t* d = &px[i * 4];
            if (mask[i]) { d[0] = 0x4f; d[1] = 0x8a; d[2] = 0x5c; } else { d[0] = 0x1c; d[1] = 0x4f; d[2] = 0x7a; }
            d[3] = 255;
        }
        // light coast outline
        for (int y = 1; y < H - 1; y++)
            for (int x = 1; x < W - 1; x++) {
                size_t i = (size_t)y * W + x;
                if (mask[i] && (!mask[i - 1] || !mask[i + 1] || !mask[i - W] || !mask[i + W])) { px[i * 4] = 0x7f; px[i * 4 + 1] = 0xb4; px[i * 4 + 2] = 0x8a; }
            }
        landTex_ = ui::createTexture(px.data(), W, H);
    }
    if (R && R->io && nightFor_ != R->S.time) {
        nightFor_ = R->S.time;
        const int nw = 240, nh = 120;
        std::vector<uint8_t> px((size_t)nw * nh * 4, 0);
        const SunPos& sun = R->io->sun;
        for (int j = 0; j < nh; j++) {
            double lat = 90 - (j + 0.5) * 180 / nh;
            for (int i = 0; i < nw; i++) {
                double lon = -180 + (i + 0.5) * 360 / nw, chi = zenith(lat, lon, sun);
                uint8_t* d = &px[((size_t)j * nw + i) * 4];
                if (chi > 96) { d[0] = 2; d[1] = 5; d[2] = 20; d[3] = 200; }
                else if (chi > 84) { double u = (chi - 84) / 12; d[0] = 255; d[1] = 120; d[2] = 60; d[3] = (uint8_t)(40 + u * 70); }
            }
        }
        if (!nightTex_) nightTex_ = ui::createTexture(px.data(), nw, nh);
        else ui::updateTexture(nightTex_, px.data(), nw, nh);
    }
}

void SkyWaveTab::drawWorldMap(ImVec2 size) {
    ensureMapTextures();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##worldmap", size);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { S.mapBig = !S.mapBig; markStateDirty(); autoFit_ = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", S.mapBig ? "Double-click to put the map back" : "Double-click to enlarge the world map");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = size.x, h = w / 2;
    if (h > size.y) { h = size.y; w = h * 2; }
    ImVec2 o(p0.x + (size.x - w) / 2, p0.y + (size.y - h) / 2);
    auto mX = [&](double lon) { return (float)(o.x + (lon + 180) / 360 * w); };
    auto mY = [&](double lat) { return (float)(o.y + (90 - lat) / 180 * h); };
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    dl->AddImage(ui::texId(landTex_), o, ImVec2(o.x + w, o.y + h));
    if (nightTex_) dl->AddImage(ui::texId(nightTex_), o, ImVec2(o.x + w, o.y + h));
    for (int lo = -150; lo <= 150; lo += 30) dl->AddLine(ImVec2(mX(lo), o.y), ImVec2(mX(lo), o.y + h), IM_COL32(255, 255, 255, 20));
    for (int la = -60; la <= 60; la += 30) dl->AddLine(ImVec2(o.x, mY(la)), ImVec2(o.x + w, mY(la)), IM_COL32(255, 255, 255, 20));
    if (R && R->io) {
        const SunPos& sun = R->io->sun;
        ImVec2 sp(mX(sun.lon), mY(sun.dec));
        ImU32 sc = ui::hexColor("#ffd166");
        dl->AddCircleFilled(sp, 5, sc);
        for (int k = 0; k < 8; k++) { double a = k * PI / 4; dl->AddLine(ImVec2(sp.x + (float)std::cos(a) * 7, sp.y + (float)std::sin(a) * 7), ImVec2(sp.x + (float)std::cos(a) * 10, sp.y + (float)std::sin(a) * 10), sc); }
        auto gcLine = [&](double d0, double d1, ImU32 col, float wid, bool dash) {
            std::vector<ImVec2> seg; double prev = 1e9;
            auto flush = [&] { if (seg.size() > 1) { if (dash) for (size_t i = 1; i < seg.size(); i += 2) dl->AddLine(seg[i - 1], seg[i], col, wid); else dl->AddPolyline(seg.data(), (int)seg.size(), col, 0, wid); } seg.clear(); };
            for (double d = d0; d <= d1 + 1e-6; d += std::max(20.0, (d1 - d0) / 400)) {
                LatLon p = destPoint(S.tx.lat, S.tx.lon, S.az, d);
                if (prev != 1e9 && std::fabs(p.lon - prev) > 180) flush();
                seg.push_back(ImVec2(mX(p.lon), mY(p.lat))); prev = p.lon;
            }
            flush();
        };
        gcLine(0, CIRC_KM, IM_COL32(255, 255, 255, 46), 1, true);
        for (int i = 0; i < (int)R->rays.size(); i++) {
            if (i == R->sel) continue;
            ImVec4 c = ImGui::ColorConvertU32ToFloat4(R->colors[i]); c.w = 0.7f;
            for (auto& L : R->rays[i].landings) { LatLon p = destPoint(S.tx.lat, S.tx.lon, S.az, L.dist); dl->AddCircleFilled(ImVec2(mX(p.lon), mY(p.lat)), 2, ImGui::ColorConvertFloat4ToU32(c)); }
        }
        if (R->sel < (int)R->rays.size()) {
            const Ray& r = R->rays[R->sel];
            gcLine(0, std::min(r.dist, CIRC_KM), R->colors[R->sel], 2.2f, false);
            ImFont* sm = ui::fonts().small;
            for (size_t k = 0; k < r.landings.size(); k++) {
                LatLon p = destPoint(S.tx.lat, S.tx.lon, S.az, r.landings[k].dist);
                ImVec2 q(mX(p.lon), mY(p.lat));
                dl->AddCircleFilled(q, 4, IM_COL32_WHITE); dl->AddCircleFilled(q, 2.6f, R->colors[R->sel]);
                std::string t = std::to_string(k + 1);
                dl->AddText(sm, sm->FontSize, ImVec2(q.x - 3, q.y - 17), IM_COL32_WHITE, t.c_str());
            }
            // moving dot that follows the animated packet
            if (S.anim && r.len > 0) {
                double maxLen = 0; for (auto& rr : R->rays) maxLen = std::max(maxLen, rr.len);
                double period = std::max(6.0, std::min(14.0, maxLen / 3500)), s0 = std::fmod(ImGui::GetTime() * maxLen / period, maxLen * 1.08);
                if (s0 <= r.len && !r.cum.empty()) {
                    size_t lo = 0, hi = r.cum.size() - 1;
                    while (hi - lo > 1) { size_t m = (lo + hi) >> 1; if (r.cum[m] < s0) lo = m; else hi = m; }
                    double th = r.pts[3 * lo];
                    LatLon p = destPoint(S.tx.lat, S.tx.lon, S.az, th * D2R * RE_KM);
                    ImVec2 q(mX(p.lon), mY(p.lat));
                    dl->AddCircleFilled(q, 8, (R->colors[R->sel] & 0x00FFFFFF) | 0x50000000);
                    dl->AddCircleFilled(q, 3.5f, IM_COL32_WHITE);
                }
            }
        }
    }
    if (S.hasTarget) {
        ImVec2 q(mX(S.target.lon), mY(S.target.lat));
        ImU32 c = ui::hexColor("#ff7ae0");
        dl->AddCircle(q, 6, c, 0, 1.6f); dl->AddLine(ImVec2(q.x - 9, q.y), ImVec2(q.x + 9, q.y), c, 1.6f); dl->AddLine(ImVec2(q.x, q.y - 9), ImVec2(q.x, q.y + 9), c, 1.6f);
    }
    ImVec2 tq(mX(S.tx.lon), mY(S.tx.lat));
    dl->AddCircleFilled(tq, 4.5f, ui::hexColor("#ff6b6b")); dl->AddCircle(tq, 4.5f, IM_COL32_WHITE, 0, 1.5f);
    ImFont* sm = ui::fonts().small;
    std::string leg = fmt("Path az %.0f deg  -  numbers = where the selected ray lands  -  sun = subsolar point  -  orange = grey line  -  dark = night", S.az);
    dl->AddRectFilled(ImVec2(o.x + 4, o.y + h - 18), ImVec2(o.x + w - 4, o.y + h - 3), IM_COL32(10, 16, 30, 180));
    dl->AddText(sm, sm->FontSize * 0.95f, ImVec2(o.x + 8, o.y + h - 17), ui::hexColor("#cfd9ea"), leg.c_str());
    dl->PopClipRect();
}

// =====================================================================
// Results panel
// =====================================================================
static ImU32 qualCol(Quality q) { return q == Quality::Good ? ui::hexColor("#7bd88f") : q == Quality::Weak ? ui::hexColor("#ffc145") : ui::hexColor("#ff6b6b"); }
static const char* qualTxt(Quality q) { return q == Quality::Good ? "solid copy" : q == Quality::Weak ? "weak / marginal" : "below the noise"; }
static ImU32 fateCol(Fate f) {
    switch (f) { case Fate::Ground: return ui::hexColor("#7bd88f"); case Fate::Space: return ui::hexColor("#ffb454");
                 case Fate::Absorbed: return ui::hexColor("#ff6b6b"); case Fate::Around: return ui::hexColor("#b67bff"); default: return ui::hexColor("#cfd9ea"); }
}

void SkyWaveTab::drawResults(ImVec2 size) {
    ImGui::BeginChild("##results", size, ImGuiChildFlags_Borders);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseDoubleClicked(0) && !ImGui::IsAnyItemHovered()) { S.infoBig = !S.infoBig; markStateDirty(); autoFit_ = true; }
    if (!R || !R->io) { ImGui::TextUnformatted("Tracing rays..."); ImGui::EndChild(); return; }
    const Ionosphere& io = *R->io;
    LinkInputs li = R->link;
    if (!msg_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.18f, 0.16f, 0.08f, 1));
        ImGui::BeginChild("##msg", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(msg_.c_str()); ImGui::PopTextWrapPos();
        if (ImGui::SmallButton("Dismiss")) msg_.clear();
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ui::sectionTitle("Ionosphere");
    ui::wrappedMuted(io.calLabel.c_str());
    IonoPoint P0 = io.at(0), cp = io.at(1000 / RE_KM * R2D);
    std::string rg = regime(cp.chi);
    ImGui::Text("At station: foF2 %.2f MHz, hmF2 %s      %s out: foF2 %.2f MHz, %s", P0.foF2, Lf(P0.hm).c_str(), Lf(1000).c_str(), cp.foF2,
                rg == "day" ? "day" : rg == "grey" ? "grey line" : "night");
    if (R->sel < (int)R->rays.size()) {
        const Ray& r = R->rays[R->sel];
        ui::sectionTitle(fmt("Selected ray - %g MHz%s at %g deg take-off", r.f, r.label.empty() ? "" : (" (" + r.label + ")").c_str(), r.el).c_str());
        if (ImGui::BeginTable("##sel", 4, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("k1", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 9);
            ImGui::TableSetupColumn("v1", ImGuiTableColumnFlags_WidthStretch, 1);
            ImGui::TableSetupColumn("k2", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7);
            ImGui::TableSetupColumn("v2", ImGuiTableColumnFlags_WidthStretch, 1);
            auto kv = [](const char* k, const std::string& v, ImU32 col = 0) {
                ImGui::TableNextColumn(); ui::mutedText("%s", k);
                ImGui::TableNextColumn(); if (col) ui::coloredText(col, "%s", v.c_str()); else ImGui::TextUnformatted(v.c_str());
            };
            double secMuf = P0.foF2 / std::sqrt(std::max(0.02, 1 - std::pow(RE_KM * std::cos(r.el * D2R) / (RE_KM + P0.hm), 2)));
            kv("Outcome", fateText(r.fate), fateCol(r.fate)); kv("Hops", std::to_string(r.landings.size()));
            kv("Ground covered", fmtKm(r.dist)); kv("Highest point", Lf(r.maxH));
            kv("Secant-law MUF", fmt("%.1f MHz", secMuf)); kv("Total loss", fmt("%.1f dB (absorption + %g dB/ground hop)", r.loss, GROUND_LOSS));
            if (!r.landings.empty()) {
                int bi = 0; double bp = -1e9;
                for (int k = 0; k < (int)r.landings.size(); k++) { double p = signalAt(li, r.landings[k], r.f).prx; if (p > bp) { bp = p; bi = k; } }
                Signal g = signalAt(li, r.landings[bi], r.f);
                kv("Strongest landing", fmt("%s  %.0f dBm - SNR %+.0f dB - %s", g.s.c_str(), g.prx, g.snr, qualTxt(g.q)), qualCol(g.q));
                double nz = noiseDbm(li, r.f);
                kv("Noise floor", fmt("%.0f dBm (%s) in %g Hz", nz, sUnits(nz).c_str(), modeInfo(li.mode).bw));
            }
            ImGui::EndTable();
        }
        ImGui::BeginDisabled(mufBusy_);
        if (ImGui::Button(fmt("Trace MUF & LUF at %g deg", r.el).c_str())) {
            mufBusy_ = true; mufOut_ = "Tracing...";
            auto iop = R->io; double el = r.el;
            runAsync([this, iop, el] {
                double muf = mufAtAngle(*iop, el), luf = lufAtAngle(*iop, el, muf);
                postToMain([this, el, muf, luf] {
                    mufBusy_ = false;
                    mufOut_ = fmt("At %g deg take-off on this path: highest frequency that still comes back (MUF) about %s; ", el, muf >= 60 ? "> 60 MHz" : fmt("%.2f MHz", muf).c_str());
                    if (luf > 0) mufOut_ += fmt("lowest frequency with 20 dB or less first-hop absorption (LUF) about %.2f MHz. Usable window: %.1f - %.1f MHz.", luf, luf, muf);
                    else mufOut_ += "even near the MUF the first hop loses more than 20 dB to absorption - the path is absorption-limited.";
                });
            });
        }
        ImGui::EndDisabled();
        if (!mufOut_.empty()) { ImGui::SameLine(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(mufOut_.c_str()); ImGui::PopTextWrapPos(); }
        // hop table
        if (ImGui::BeginTable("##hops", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Hop", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Reflected by"); ImGui::TableSetupColumn("Comes down at"); ImGui::TableSetupColumn("Grid / position");
            ImGui::TableSetupColumn("Absorption so far");
            ImGui::TableSetupColumn(fmt("Signal received there (%s, %g W)", modeInfo(li.mode).name, S.pwr).c_str());
            ImGui::TableHeadersRow();
            double prevTh = -1e9;
            for (size_t k = 0; k < r.landings.size(); k++) {
                const Landing& L = r.landings[k];
                std::string refl;
                for (auto& a : r.apexes) if (a.th > prevTh && a.th < L.th) refl += (refl.empty() ? "" : ", ") + a.layer + " @ " + Lf(a.h);
                prevTh = L.th;
                LatLon p = destPoint(S.tx.lat, S.tx.lon, S.az, L.dist);
                Signal g = signalAt(li, L, r.f);
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%d", (int)k + 1);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(refl.empty() ? "-" : refl.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(fmtKm(L.dist).c_str());
                ImGui::TableNextColumn(); ImGui::Text("%s  %.1f, %.1f", llToGrid(p.lat, p.lon).substr(0, 4).c_str(), p.lat, p.lon);
                ImGui::TableNextColumn(); ImGui::Text("%.1f dB", L.loss);
                ImGui::TableNextColumn(); ui::coloredText(qualCol(g.q), "%s", g.s.c_str()); ImGui::SameLine(); ui::mutedText("%.0f dBm - SNR %+.0f dB - %s", g.prx, g.snr, qualTxt(g.q));
            }
            std::string tail;
            for (auto& a : r.apexes) if (a.th > prevTh) tail += (tail.empty() ? "" : ", ") + a.layer + " @ " + Lf(a.h);
            if (r.fate != Fate::Ground && (r.fate == Fate::Space || !tail.empty())) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted("\xe2\x86\x92");
                ImGui::TableNextColumn(); ImGui::TextUnformatted(tail.empty() ? "passes through every layer" : tail.c_str());
                ImGui::TableNextColumn(); ui::coloredText(fateCol(r.fate), "%s", fateText(r.fate));
            }
            if (r.landings.empty() && tail.empty() && r.fate != Fate::Space) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TableNextColumn(); ui::mutedText("Never returns to Earth"); }
            ImGui::EndTable();
        }
    }
    if (R->rays.size() > 1) {
        ui::sectionTitle("All rays (click a row to select it)");
        if (ImGui::BeginTable("##all", 9, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            for (const char* h : {"", "Take-off", "Freq", "1st reflection", "1st landing", "1st landing signal", "Hops", "Outcome", "Loss"}) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            for (int i = 0; i < (int)R->rays.size(); i++) {
                const Ray& x = R->rays[i];
                ImGui::TableNextRow();
                if (i == R->sel) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(60, 90, 140, 120));
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                ImVec2 c = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, 0))) {
                    R->sel = i; if (S.rayMode != "sweep") { S.el = x.el; markStateDirty(); }
                }
                ImGui::PopID();
                float hh = ImGui::GetTextLineHeight();
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(c.x, c.y + hh * 0.2f), ImVec2(c.x + 10, c.y + hh * 0.2f + 10), R->colors[i], 2);
                ImGui::TableNextColumn(); ImGui::Text("%g deg", x.el);
                ImGui::TableNextColumn(); ImGui::Text("%g %s", x.f, x.label.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(x.apexes.empty() ? "-" : (x.apexes[0].layer + " @ " + Lf(x.apexes[0].h)).c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(x.landings.empty() ? "-" : Lf(x.landings[0].dist).c_str());
                ImGui::TableNextColumn();
                if (x.landings.empty()) ImGui::TextUnformatted("-");
                else { Signal g = signalAt(li, x.landings[0], x.f); ui::coloredText(qualCol(g.q), "%s", g.s.c_str()); ImGui::SameLine(); ui::mutedText("SNR %.0f", g.snr); }
                ImGui::TableNextColumn(); ImGui::Text("%d", (int)x.landings.size());
                ImGui::TableNextColumn(); ui::coloredText(fateCol(x.fate), "%s", fateText(x.fate));
                ImGui::TableNextColumn(); ImGui::Text("%.0f dB", x.loss);
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
}

// =====================================================================
// Top bar
// =====================================================================
static std::string pcTime(TimeMs ms) {
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char b[64]; std::strftime(b, sizeof b, "%H:%M", &lt);
    return b;
}
static std::string pcDate(TimeMs ms) {
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char b[64]; std::strftime(b, sizeof b, "%b %d", &lt);
    return b;
}

void SkyWaveTab::drawTopBar() {
    if (!R || !R->io) { ImGui::NewLine(); return; }
    IonoPoint P0 = R->io->at(0);
    double M = 1490 / (P0.hm + 176), muf3000 = P0.foF2 * M;
    std::string rg = regime(P0.chi);
    const char* rgTxt = rg == "day" ? "\xe2\x98\x80 Daylight" : rg == "grey" ? "Grey line (twilight)" : "Night";
    auto chip = [](const std::string& t) {
        ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + ts.x + 14, p.y + ts.y + 6), IM_COL32(28, 40, 64, 255), 10);
        ImGui::SetCursorScreenPos(ImVec2(p.x + 7, p.y + 3));
        ImGui::TextUnformatted(t.c_str());
        ImGui::SameLine(0, 14);
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, p.y));
    };
    chip("UTC " + isoUtc(S.time));
    chip("Local " + pcTime(S.time));
    chip(rgTxt);
    chip(fmt("foF2 %.1f MHz", P0.foF2));
    chip(fmt("MUF(3000) %.1f MHz", muf3000));
    chip(fmt("SFI %g - SSN %ld", S.sfi, std::lround(ssnFromSfi(S.sfi))));
    chip(fmt("Kp %g", S.kp));
    chip(fmt("%g MHz - az %.0f deg", S.f, S.az));
    if (ImGui::Button("Options (F2)")) optsOpen_ = true;
    ImGui::Dummy(ImVec2(0, 2));
}

// =====================================================================
// Options window (F2)
// =====================================================================
void SkyWaveTab::drawOptions() {
    if (!optsOpen_) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30, 0), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Options (sky wave)", &optsOpen_, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ui::mutedText("Changes apply at once.");
        ui::sectionTitle("Ionosphere effects");
        if (ImGui::Checkbox("Sporadic-E cloud", &S.es)) { markStateDirty(); update(true, true); }
        if (S.es) {
            ImGui::SetNextItemWidth(80);
            if (ImGui::InputDouble("foEs MHz", &S.foEs, 0.5, 1, "%.1f")) { S.foEs = clampd(S.foEs, 1, 30); markStateDirty(); update(true, true); }
            double v = toU(S.esAt);
            ImGui::SetNextItemWidth(100);
            if (ImGui::InputDouble(fmt("centred at (%s along the path)", UL()).c_str(), &v, 100, 500, "%.0f")) { S.esAt = clampd(fromU(v), 0, 25000); markStateDirty(); update(true, true); }
        }
        bool simpleF = S.maps == "simple";
        if (!simpleF) ui::wrappedMuted("The two effects below are part of the URSI / CCIR maps already, so these switches only apply when \"Model maps\" is set to the simple formulas.");
        ImGui::BeginDisabled(!simpleF);
        if (ImGui::Checkbox("F2 winter anomaly", &S.wa)) { markStateDirty(); update(true, true); }
        ui::helpMarker("Daytime F2 is denser in local winter than in summer at mid-latitudes.");
        if (R && R->io) {
            double Rr = std::min(ssnFromSfi(S.sfi), 160.0);
            if (S.wa) {
                Winter w = winterFactor(R->io->model, S.tx.lat, Rr);
                long pct = std::lround((w.m - 1) * 100);
                ui::mutedText("On - at your station today the daytime F2 boost is %+ld%% (%s).", pct, w.s > 0.2 ? "winter" : w.s < -0.2 ? "summer" : "near equinox");
            } else ui::mutedText("Off - no seasonal anomaly applied.");
        }
        if (ImGui::Checkbox("Post-sunset enhancement", &S.pse)) { markStateDirty(); update(true, true); }
        ui::helpMarker("F layer lifted and held up for a few hours after sunset; strongest near the magnetic equator (TEP).");
        if (R && R->io) {
            double Rr = std::min(ssnFromSfi(S.sfi), 160.0);
            if (S.pse) {
                PostSunset ps = postSunset(R->io->model, S.tx.lat, S.tx.lon, R->io->sun, Rr);
                if (ps.E > 0.05) ui::mutedText("On - active at your station now: foF2 +%ld%%, layer raised %s.", std::lround((ps.f - 1) * 100), Lf(ps.dh).c_str());
                else ui::mutedText("On - not active at your station at this time (works in the hours after sunset).");
            } else ui::mutedText("Off - normal evening decay.");
        }
        ImGui::EndDisabled();
        ui::sectionTitle("Display");
        if (ImGui::Checkbox("Animate wave packets", &S.anim)) markStateDirty();
        if (ImGui::Checkbox("Plasma-frequency shading", &S.shade)) markStateDirty();
        if (ImGui::Checkbox("Show the sun", &S.sun)) markStateDirty();
        ui::helpMarker("The view is a slice through the Earth along your beam. The sun is drawn in the direction it lies from that slice, above the point on the slice where it is highest.");
    }
    ImGui::End();
}

// =====================================================================
// "Aim at" map picker: world map with the Maidenhead grid
// =====================================================================
void SkyWaveTab::drawPicker() {
    if (!pickerOpen_) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.7f, vp->WorkSize.y * 0.75f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Pick the Aim-at grid square", &pickerOpen_, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ui::mutedText("Scroll to zoom, drag to move. Double-click a square to aim at it (4-character squares; zoom in for 6-character).");
        if (pickerFirst_) { picker_.setView(S.tx.lat, S.tx.lon, 3); pickerFirst_ = false; }
        picker_.draw("##picker", ImVec2(0, 0));
        ImDrawList* dl = picker_.drawList();
        double z = picker_.zoom();
        bool sub = z >= 8;
        // grid lines
        LatLon a = picker_.toLatLon(picker_.origin());
        LatLon b = picker_.toLatLon(ImVec2(picker_.origin().x + picker_.size().x, picker_.origin().y + picker_.size().y));
        double dlon = sub ? 5.0 / 60 : 2, dlat = sub ? 2.5 / 60 : 1;
        if (z < 4.5) { dlon = 20; dlat = 10; }
        double lon0 = std::floor((picker_.centre().lon - 180) / dlon) * dlon;
        ImVec2 o = picker_.origin(), sz = picker_.size();
        for (double lo = lon0; lo <= picker_.centre().lon + 180; lo += dlon) {
            ImVec2 q = picker_.toScreenWrapped(0, lo);
            if (q.x < o.x || q.x > o.x + sz.x) continue;
            bool major = std::fmod(std::fabs(lo + 180), 20) < 1e-6;
            dl->AddLine(ImVec2(q.x, o.y), ImVec2(q.x, o.y + sz.y), major ? IM_COL32(200, 30, 30, 160) : IM_COL32(30, 60, 160, 110), major ? 1.5f : 1);
        }
        for (double la = std::floor(std::min(a.lat, b.lat) / dlat) * dlat; la <= std::max(a.lat, b.lat); la += dlat) {
            ImVec2 q = picker_.toScreen(la, 0);
            bool major = std::fmod(std::fabs(la + 90), 10) < 1e-6;
            dl->AddLine(ImVec2(o.x, q.y), ImVec2(o.x + sz.x, q.y), major ? IM_COL32(200, 30, 30, 160) : IM_COL32(30, 60, 160, 110), major ? 1.5f : 1);
        }
        if (picker_.hovered) {
            std::string g = llToGrid(picker_.hoverLL.lat, picker_.hoverLL.lon);
            g = z < 4.5 ? g.substr(0, 2) : sub ? g : g.substr(0, 4);
            ImGui::SetTooltip("%s", g.c_str());
        }
        ImVec2 st = picker_.toScreenWrapped(S.tx.lat, S.tx.lon);
        dl->AddCircleFilled(st, 5, ui::hexColor("#ff6b6b")); dl->AddCircle(st, 5, IM_COL32_WHITE, 0, 1.5f);
        if (S.hasTarget) { ImVec2 t = picker_.toScreenWrapped(S.target.lat, S.target.lon); dl->AddCircle(t, 7, ui::hexColor("#ff7ae0"), 0, 2); }
        picker_.end();
        if (picker_.doubleClicked) {
            std::string g = llToGrid(picker_.clickLL.lat, picker_.clickLL.lon);
            g = z < 4.5 ? g.substr(0, 4) : sub ? g : g.substr(0, 4);
            std::snprintf(targetBuf_, sizeof targetBuf_, "%s", g.c_str());
            if (setTarget(g)) { autoFit_ = true; markStateDirty(); update(true, true); }
            pickerOpen_ = false;
        }
    }
    ImGui::End();
}

// =====================================================================
// Sidebar
// =====================================================================
static bool header(const char* t) {
    ImGui::PushFont(ui::fonts().bold);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.80f, 0.40f, 1));
    bool open = ImGui::CollapsingHeader(t, ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    return open;
}

void SkyWaveTab::drawSidebar() {
    float lw = ui::labelWidth();
    float fw = ImGui::GetContentRegionAvail().x - lw;
    bool all = false, rays = false;

    if (header("Saved setups")) {
        ui::rowLabel("Save as");
        ImGui::SetNextItemWidth(fw - 70);
        ImGui::InputTextWithHint("##setname", "name, e.g. 15m to Europe", setName_, sizeof setName_);
        ImGui::SameLine();
        if (ImGui::Button("Save")) saveSetup();
        ui::rowLabel("Recall");
        ImGui::SetNextItemWidth(fw - 110);
        std::string prev = setupNames_.empty() ? "(no saved setups yet)" : (setupSel_ + (setupSel_ == setupLast_ ? "  - last saved" : ""));
        if (ImGui::BeginCombo("##setlist", prev.c_str())) {
            for (auto& n : setupNames_) {
                std::string lab = n + (n == setupLast_ ? "   - last saved" : "");
                if (ImGui::Selectable(lab.c_str(), n == setupSel_)) setupSel_ = n;
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { setupSel_ = n; loadSetup(n); }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Load")) loadSetup(setupSel_);
        ImGui::SameLine();
        if (ImGui::Button("Del")) ImGui::OpenPopup("Delete setup?");
        if (ImGui::BeginPopupModal("Delete setup?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Delete the saved setup \"%s\"?", setupSel_.c_str());
            if (ImGui::Button("Delete", ImVec2(100, 0))) { deleteSetup(); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!setupTxt_.empty()) ui::wrappedMuted(setupTxt_.c_str());
    }

    if (header("Station")) {
        ui::rowLabel("Call"); ImGui::SetNextItemWidth(fw);
        if (ImGui::InputText("##call", callBuf_, sizeof callBuf_)) { S.call = callBuf_; markStateDirty(); }
        ui::rowLabel("Grid / QTH"); ImGui::SetNextItemWidth(fw);
        if (ImGui::InputText("##grid", gridBuf_, sizeof gridBuf_, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
            if (auto ll = parseLocation(gridBuf_)) {
                S.grid = gridBuf_; S.tx = *ll;
                if (S.hasTarget) setTarget(S.target.name);
                if (live_) rebuildStations();
                autoFit_ = true; all = true;
            } else std::snprintf(gridBuf_, sizeof gridBuf_, "%s", S.grid.c_str());
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Maidenhead grid (4, 6 or 8 characters) or lat,lon");
        ui::mutedText("%.3f, %.3f (%s)", S.tx.lat, S.tx.lon, llToGrid(S.tx.lat, S.tx.lon).c_str());
        ui::rowLabel("Beam az");
        float azf = (float)S.az;
        ImGui::SetNextItemWidth(fw - 80);
        if (ImGui::SliderFloat("##azR", &azf, 0, 359, "%.0f deg")) { S.az = std::round(azf); autoFit_ = true; all = true; }
        ImGui::SameLine(); ImGui::SetNextItemWidth(72);
        double az = S.az;
        if (ui::inputCommit("##az", &az, "%.1f")) { S.az = std::fmod(std::fmod(az, 360) + 360, 360); autoFit_ = true; all = true; }
        ui::rowLabel("Aim at");
        ImGui::SetNextItemWidth(fw - 100);
        bool enter = ImGui::InputTextWithHint("##target", "grid (JN58) or lat,lon", targetBuf_, sizeof targetBuf_, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SameLine();
        if (ImGui::Button("Map")) { pickerOpen_ = true; pickerFirst_ = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick the Aim-at grid square on a world map (double-click a square)");
        ImGui::SameLine();
        if (ImGui::Button("Aim") || enter) { if (setTarget(targetBuf_)) { autoFit_ = true; all = true; } }
        if (!targetTxt_.empty()) ui::wrappedMuted(targetTxt_.c_str());
        else if (S.hasTarget) ui::mutedText("Target %s: bearing %.1f deg, distance %s", S.target.name.c_str(), S.target.az, fmtKm(S.target.dist).c_str());
    }

    if (header("Signal")) {
        ui::rowLabel("Band"); ImGui::SetNextItemWidth(fw);
        int bi = -1;
        for (int i = 0; i < (int)BANDS.size(); i++) if (std::fabs(BANDS[i].mhz - S.f) < 1e-6) bi = i;
        std::string bl = bi >= 0 ? fmt("%s - %g MHz", BANDS[bi].name, BANDS[bi].mhz) : "Custom";
        if (ImGui::BeginCombo("##band", bl.c_str())) {
            for (int i = 0; i < (int)BANDS.size(); i++)
                if (ImGui::Selectable(fmt("%s - %g MHz", BANDS[i].name, BANDS[i].mhz).c_str(), i == bi)) { S.f = BANDS[i].mhz; rays = true; }
            ImGui::EndCombo();
        }
        ui::rowLabel("Freq MHz"); ImGui::SetNextItemWidth(110);
        double f = S.f;
        if (ui::inputCommit("##freq", &f, "%.3f") && f >= 0.3 && f <= 150) { S.f = f; rays = true; }
        ImGui::SameLine();
        if (S.f < 2) ui::mutedText("%.0f kHz, wavelength %.0f m", S.f * 1000, 299.792458 / S.f);
        else ui::mutedText("wavelength %.1f m", 299.792458 / S.f);
        if (S.f >= 0.53 && S.f <= 1.71) { ImGui::PushFont(ui::fonts().small); ui::wrappedMuted("AM broadcast band: daytime D-layer absorption is very high, so sky wave mostly works at night."); ImGui::PopFont(); }
        ui::rowLabel("Take-off");
        float elf = (float)S.el;
        ImGui::SetNextItemWidth(fw - 80);
        auto elSet = [&](double v) {
            v = clampd(v, 0.1, 90); if (!(v > 0)) return;
            S.el = v; markStateDirty();
            if (S.rayMode == "fan" && R) {
                for (int i = 0; i < (int)R->rays.size(); i++) if (std::fabs(R->rays[i].el - v) < 1e-6) { R->sel = i; return; }
            }
            rays = true;
        };
        if (ImGui::SliderFloat("##elR", &elf, 0.5f, 90, "%.1f deg")) elSet(std::round(elf * 2) / 2);
        ImGui::SameLine(); ImGui::SetNextItemWidth(72);
        double el = S.el;
        if (ui::inputCommit("##el", &el, "%.1f")) elSet(el);
        ui::rowLabel("Rays"); ImGui::SetNextItemWidth(fw);
        const char* modes[] = {"Fan of take-off angles", "Single ray", "Every band at this angle"};
        const char* keys[] = {"fan", "single", "sweep"};
        int mi = S.rayMode == "single" ? 1 : S.rayMode == "sweep" ? 2 : 0;
        if (ImGui::Combo("##rays", &mi, modes, 3)) { S.rayMode = keys[mi]; autoFit_ = true; rays = true; }
        if (S.rayMode == "fan") {
            ui::rowLabel("Fan");
            float w3 = (fw - 70) / 3;
            ImGui::SetNextItemWidth(w3); if (ui::inputCommit("##fanA", &S.fanA, "%.1f")) { autoFit_ = true; rays = true; }
            ImGui::SameLine(); ImGui::TextUnformatted("to"); ImGui::SameLine();
            ImGui::SetNextItemWidth(w3); if (ui::inputCommit("##fanB", &S.fanB, "%.1f")) { autoFit_ = true; rays = true; }
            ImGui::SameLine(); ImGui::TextUnformatted("step"); ImGui::SameLine();
            ImGui::SetNextItemWidth(w3); if (ui::inputCommit("##fanS", &S.fanS, "%.2f")) { S.fanS = std::max(0.25, S.fanS); autoFit_ = true; rays = true; }
        }
        ui::rowLabel("Antenna"); ImGui::SetNextItemWidth(70);
        {   // stored in feet; shown in the chosen units
            double hv = imp() ? S.antH : S.antH * 0.3048;
            if (ImGui::InputDouble("##antH", &hv, 0, 0, imp() ? "%.0f" : "%.1f")) { S.antH = std::max(1.0, imp() ? hv : hv / 0.3048); markStateDirty(); }
        }
        ImGui::SameLine(); ImGui::TextUnformatted(imp() ? "ft high dipole" : "m high dipole"); ImGui::SameLine();
        if (ImGui::Button("Use lobe")) {
            S.el = dipoleLobeDeg(S.antH, S.f);
            double lam = 299.792458 / S.f, hm = S.antH * 0.3048;
            msg_ = fmt("A horizontal dipole %s (%.2f wavelengths) high on %g MHz has its main lobe at %g deg above the horizon (flat ground).", ui::fmtHeight(hm).c_str(), hm / lam, S.f, S.el);
            rays = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Set take-off angle to the main lobe of a horizontal dipole at this height");
        if (ImGui::Button("Find best take-off angle to reach the \"Aim at\" target", ImVec2(-1, 0))) bestAngle();
    }

    if (header("Signal strength at the far end")) {
        ui::rowLabel("TX power"); ImGui::SetNextItemWidth(90);
        if (ImGui::InputDouble("##pwr", &S.pwr, 0, 0, "%g")) { S.pwr = std::max(0.01, S.pwr); markStateDirty(); if (R) R->link = link(); }
        ImGui::SameLine(); ImGui::Text("W"); ImGui::SameLine(); ui::mutedText("= %.1f dBm", 10 * std::log10(std::max(S.pwr, 0.001) * 1000));
        ui::rowLabel("TX ant"); ImGui::SetNextItemWidth(60);
        if (ImGui::InputDouble("##gt", &S.gt, 0, 0, "%g")) { markStateDirty(); if (R) R->link = link(); }
        ImGui::SameLine(); ImGui::Text("dBi   RX ant"); ImGui::SameLine(); ImGui::SetNextItemWidth(60);
        if (ImGui::InputDouble("##gr", &S.gr, 0, 0, "%g")) { markStateDirty(); if (R) R->link = link(); }
        ImGui::SameLine(); ImGui::Text("dBi");
        ui::rowLabel("Other loss"); ImGui::SetNextItemWidth(60);
        if (ImGui::InputDouble("##xloss", &S.xloss, 0, 0, "%g")) { S.xloss = std::max(0.0, S.xloss); markStateDirty(); if (R) R->link = link(); }
        ImGui::SameLine(); ImGui::Text("dB"); ImGui::SameLine(); ui::mutedText("feedline, polarization, fading");
        ui::rowLabel("Mode"); ImGui::SetNextItemWidth(fw);
        {
            const char* lab[] = {"SSB voice (2.7 kHz)", "CW (500 Hz)", "FT8 (2.5 kHz ref.)", "AM (10 kHz)", "AM (6 kHz)"};
            const char* k[] = {"ssb", "cw", "ft8", "am10", "am6"};
            int i = S.mode == "cw" ? 1 : S.mode == "ft8" ? 2 : S.mode == "am10" ? 3 : S.mode == "am6" ? 4 : 0;
            if (ImGui::Combo("##mode", &i, lab, 5)) { S.mode = k[i]; markStateDirty(); if (R) R->link = link(); }
        }
        ui::rowLabel("RX noise"); ImGui::SetNextItemWidth(fw);
        {
            const char* lab[] = {"City", "Residential", "Rural", "Quiet rural"}; const char* k[] = {"city", "res", "rural", "quiet"};
            int i = S.noise == "city" ? 0 : S.noise == "rural" ? 2 : S.noise == "quiet" ? 3 : 1;
            if (ImGui::Combo("##noise", &i, lab, 4)) { S.noise = k[i]; markStateDirty(); if (R) R->link = link(); }
        }
        ui::wrappedMuted("Received level = power + antenna gains - free-space spreading over the real ray path - ionospheric absorption - ground-reflection losses - other loss. Noise from ITU-R P.372 man-made + galactic noise.");
    }

    if (header("Time & sun (day / grey line / night)")) {
        ui::rowLabel("UTC"); ImGui::SetNextItemWidth(fw - 60);
        if (ImGui::InputText("##utc", utcBuf_, sizeof utcBuf_, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
            if (auto t = parseIsoUtc(utcBuf_)) { S.time = *t; all = true; }
            else std::snprintf(utcBuf_, sizeof utcBuf_, "%s", isoUtc(S.time).c_str());
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("YYYY-MM-DD HH:MM, in UTC");
        ImGui::SameLine();
        if (ImGui::Button("Now")) { S.time = (nowMs() / 60000) * 60000; all = true; }
        ui::rowLabel("UTC time");
        CivilTime c = toCivil(S.time);
        int mins = c.hour * 60 + c.minute;
        ImGui::SetNextItemWidth(fw - 70);
        if (ImGui::SliderInt("##tR", &mins, 0, 1435, fmt("%02d:%02d", mins / 60, mins % 60).c_str())) {
            mins = mins / 5 * 5;
            S.time = fromCivil(c.year, c.month, c.day) + (TimeMs)mins * 60000; all = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(playing_ ? "Stop" : "Play 24h", ImVec2(64, 0))) { playing_ = !playing_; playNext_ = 0; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Animate through 24 hours (10 minutes a step)");
        // local time: this PC's clock, and sun time at the station
        SunPos sp = sunPos(S.time);
        double st = 12 + (std::fmod(std::fmod(S.tx.lon - sp.lon, 360) + 540, 360) - 180) / 15;
        st = std::fmod(std::fmod(st, 24) + 24, 24);
        int sm = (int)std::lround(st * 60) % 1440;
        ui::rowLabel("Local");
        ImGui::Text("%s on this PC, %s - sun time at station %02d:%02d", pcTime(S.time).c_str(), pcDate(S.time).c_str(), sm / 60, sm % 60);
        float bw = (ImGui::GetContentRegionAvail().x - 8) / 2;
        if (ImGui::Button("Midday at station", ImVec2(bw, 0))) preset("noon");
        ImGui::SameLine(); if (ImGui::Button("Dusk grey line", ImVec2(bw, 0))) preset("dusk");
        if (ImGui::Button("Midnight at station", ImVec2(bw, 0))) preset("night");
        ImGui::SameLine(); if (ImGui::Button("Dawn grey line", ImVec2(bw, 0))) preset("dawn");
        if (R && R->io) {
            IonoPoint P0 = R->io->at(0);
            double muf3000 = P0.foF2 * 1490 / (P0.hm + 176);
            std::string rg = regime(P0.chi);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.10f, 0.14f, 0.22f, 1));
            ImGui::BeginChild("##cond", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
            ImGui::PushFont(ui::fonts().bold); ImGui::Text("%s:", S.call.empty() ? "Station" : S.call.c_str()); ImGui::PopFont();
            ImGui::SameLine(); ImGui::Text("%s - solar zenith %.1f deg", rg == "day" ? "Daylight" : rg == "grey" ? "Grey line (twilight)" : "Night", P0.chi);
            ImGui::Text("foE %.2f%s - foF2 %.2f MHz - hmF2 %s", P0.foE, P0.foF1 > 0 ? fmt(" - foF1 %.2f", P0.foF1).c_str() : "", P0.foF2, Lf(P0.hm).c_str());
            ImGui::Text("MUF(3000)F2 about %.1f MHz - D-layer %s", muf3000, P0.foD > 0.15 ? "present (absorbing)" : "absent");
            if (R->io->fieldUsed && !R->io->fH300.empty())
            {
                ImGui::Text("Magnetic field (IGRF-14, 300 km): dip %.1f deg", R->io->dip300[0]);
                ImGui::Text("Gyrofrequency %.2f MHz", R->io->fH300[0]);
                ImGui::Text("x-wave foF2 about %.2f MHz (foF2 + fH/2)", P0.foF2 + R->io->fH300[0] / 2);
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
    }

    if (header("Ionosphere")) {
        ui::rowLabel("Solar flux");
        int sfi = (int)S.sfi;
        ImGui::SetNextItemWidth(fw);
        if (ImGui::SliderInt("##sfi", &sfi, 60, 300)) { S.sfi = sfi; all = true; }
        ui::mutedText("about sunspot number %ld", std::lround(ssnFromSfi(S.sfi)));
        ui::rowLabel("Kp index");
        float kp = (float)S.kp;
        ImGui::SetNextItemWidth(fw);
        if (ImGui::SliderFloat("##kp", &kp, 0, 9, "%.2f")) { S.kp = std::round(kp * 3) / 3; S.kp = std::round(S.kp * 100) / 100; all = true; }
        ui::rowLabel("Model maps"); ImGui::SetNextItemWidth(fw);
        {
            const char* ms[] = {"URSI-88 (as IRI)", "CCIR-67 (as ITU-R P.1239)", "Simple formulas (older OHRP)"};
            int mi = S.maps == "ccir" ? 1 : S.maps == "simple" ? 2 : 0;
            if (ImGui::Combo("##maps", &mi, ms, 3)) { S.maps = mi == 1 ? "ccir" : mi == 2 ? "simple" : "ursi"; all = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the monthly-median foF2 and M(3000)F2 come from. URSI-88 and CCIR-67 are the international\nnumerical maps used by IRI, ITU-R P.1239 and VOACAP. The simple formulas are OHRP's older own formulas.\nSee Help > The Veracity of the OHRP for how each compares.");
        }
        ui::rowLabel("foF2 from"); ImGui::SetNextItemWidth(fw);
        const char* srcs[] = {"Model (sun position + solar flux)", "My foF2 / MUF values", "Live ionosonde (internet)"};
        int si = S.src == "manual" ? 1 : S.src == "live" ? 2 : 0;
        if (ImGui::Combo("##src", &si, srcs, 3)) {
            S.src = si == 1 ? "manual" : si == 2 ? "live" : "model";
            if (S.src == "live" && !live_) fetchLive();
            all = true;
        }
        if (S.src == "manual") {
            ui::rowLabel("foF2 MHz"); ImGui::SetNextItemWidth(80);
            if (ui::inputCommit("##mfof2", &S.mFoF2, "%.1f")) all = true;
            ImGui::SameLine(); ui::mutedText("measured at your station");
            ui::rowLabel("MUF(3000)"); ImGui::SetNextItemWidth(80);
            if (ImGui::InputText("##mmuf", mufBuf_, sizeof mufBuf_, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) { S.mMUF = mufBuf_; all = true; }
            ImGui::SameLine(); ui::mutedText("MHz - blank = model height");
        }
        if (S.src == "live") {
            ImGui::BeginDisabled(liveBusy_);
            if (ImGui::Button("Fetch live foF2, MUF, solar flux & Kp", ImVec2(-1, 0))) fetchLive();
            ImGui::EndDisabled();
            if (ImGui::Checkbox("Blend all stations near the path", &S.blend)) all = true;
            ui::helpMarker("On: every current ionosonde reading corrects the model around that station, fading out with distance\n(optimal interpolation, see Help). Off: only the station chosen below, applied to the whole path.");
            if (S.blend && R && R->io && R->io->blendCount > 0)
                ui::mutedText("%d stations blended - nearest is %s from the path.", R->io->blendCount, Lf(R->io->blendNearestKm).c_str());
            ImGui::BeginDisabled(S.blend);
            ui::rowLabel("Ionosonde"); ImGui::SetNextItemWidth(fw);
            auto lab = [&](const Ionosonde& s) {
                return fmt("%s - %s - foF2 %.1f%s - %s", s.name.c_str(), Lf(s.distKm).c_str(), s.fof2, s.mufd > 0 ? fmt(" - MUF %.1f", s.mufd).c_str() : "", ageTxt(s.t).c_str());
            };
            if (ImGui::BeginCombo("##station", liveStation() ? lab(*liveStation()).c_str() : "(none)")) {
                for (int i = 0; i < (int)stations_.size(); i++)
                    if (ImGui::Selectable(lab(stations_[i]).c_str(), i == stationIdx_)) {
                        stationIdx_ = i; S.station = stations_[i].code.empty() ? stations_[i].name : stations_[i].code; all = true;
                    }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (!liveTxt_.empty()) ui::wrappedMuted(liveTxt_.c_str());
        }
        std::string eff;
        if (S.es) eff += fmt("Sporadic-E (%g MHz)", S.foEs);
        if (S.wa && S.maps == "simple") eff += std::string(eff.empty() ? "" : ", ") + "F2 winter anomaly";
        if (S.pse && S.maps == "simple") eff += std::string(eff.empty() ? "" : ", ") + "post-sunset enhancement";
        ui::mutedText("Effects on: %s - change in Options (F2).", eff.empty() ? "none" : eff.c_str());
    }

    if (header("Display")) {
        ui::rowLabel("Units"); ImGui::SetNextItemWidth(fw);
        int u = imp() ? 1 : 0; const char* us[] = {"Metric (km, m)", "Imperial (mi, ft)"};
        if (ImGui::Combo("##units", &u, us, 2)) { ui::setImperial(u == 1); markStateDirty(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The same choice as the Units menu at the top: it changes the whole program");
        ui::rowLabel("View"); ImGui::SetNextItemWidth(fw);
        int v = S.view == "flat" ? 1 : 0; const char* vs[] = {"Globe cross-section", "Unrolled: distance x height"};
        if (ImGui::Combo("##view", &v, vs, 2)) { S.view = v ? "flat" : "globe"; markStateDirty(); fitView(); }
        ui::rowLabel("Height x");
        float ex = (float)S.exag; ImGui::SetNextItemWidth(fw);
        if (ImGui::SliderFloat("##exag", &ex, 1, 10, "%.1fx")) { S.exag = std::round(ex * 2) / 2; markStateDirty(); fitView(); }
        std::string dsp;
        if (S.anim) dsp += "animation";
        if (S.shade) dsp += std::string(dsp.empty() ? "" : ", ") + "shading";
        if (S.sun) dsp += std::string(dsp.empty() ? "" : ", ") + "sun";
        ui::mutedText("Showing: %s - change in Options (F2).", dsp.empty() ? "rays only" : dsp.c_str());
        if (ImGui::Button("Re-fit view", ImVec2(-1, 0))) fitView();
    }
    ImGui::Spacing();
    ui::wrappedMuted("Physics: 2-D Haselgrove ray tracing (RK4) through a Chapman-layer D/E/F1/F2 ionosphere that varies with the real sun position along the great-circle path. foF2 and M(3000)F2 from the URSI-88 or CCIR-67 numerical maps (as in IRI and ITU-R P.1239) with modip from the IGRF-14 magnetic field, or from OHRP's simple formulas. Refractive index n^2 = 1 - fp^2/f^2 (ordinary wave), collisional (D/E) absorption with the longitudinal gyrofrequency, ground reflection and Earth curvature. Rays stop after one trip around the world, on escape to space, or when absorbed. Live data: ionosondes via prop.kc2g.com (GIRO), blended into the maps by optimal interpolation; solar flux and Kp from NOAA SWPC.");

    if (all) { syncBuffers(); markStateDirty(); update(true, true); }
    else if (rays) { markStateDirty(); update(false, true); }
}

// =====================================================================
// Layout
// =====================================================================
void SkyWaveTab::draw() {
    // 24-hour playback
    if (playing_ && ImGui::GetTime() >= playNext_ && !busy_) {
        S.time += 10 * 60000; syncBuffers(); update(true, true); playNext_ = ImGui::GetTime() + 0.09;
    }
    startCompute();
    float sideW = ImGui::GetFontSize() * 25;
    ImGui::BeginChild("##side", ImVec2(sideW, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    drawSidebar();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##mainarea", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    drawTopBar();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float bottomH = std::max(160.0f, avail.y * 0.36f);
    float mainH = avail.y - bottomH - ImGui::GetStyle().ItemSpacing.y;
    float mapW = std::min(avail.x * 0.42f, bottomH * 2);
    // the three panels can trade places (double-click the map or the results)
    if (S.infoBig) {
        drawResults(ImVec2(avail.x, mainH));
        drawWorldMap(ImVec2(mapW, bottomH));
        ImGui::SameLine();
        drawMainView(ImVec2(avail.x - mapW - ImGui::GetStyle().ItemSpacing.x, bottomH));
    } else if (S.mapBig) {
        drawWorldMap(ImVec2(avail.x, mainH));
        drawMainView(ImVec2(mapW, bottomH));
        ImGui::SameLine();
        drawResults(ImVec2(0, bottomH));
    } else {
        drawMainView(ImVec2(avail.x, mainH));
        drawWorldMap(ImVec2(mapW, bottomH));
        ImGui::SameLine();
        drawResults(ImVec2(0, bottomH));
    }
    ImGui::EndChild();
    drawOptions();
    drawPicker();
}

} // namespace

std::unique_ptr<Tab> makeSkyWaveTab() { return std::make_unique<SkyWaveTab>(); }

} // namespace ohrp
