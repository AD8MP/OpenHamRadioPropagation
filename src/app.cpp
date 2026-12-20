#include "app.h"
#include "imgui.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "ui/maps.h"
#include "core/ionomap.h"
#include <GLFW/glfw3.h>
#include <atomic>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);

namespace ohrp {

static std::atomic<bool> g_dirty{false};
void markStateDirty() { g_dirty = true; }

const std::string& settingsDir() {
    static std::string dir = [] {
        std::string d = platform::joinPath(platform::exeDir(), "settings");
        std::string probe = platform::joinPath(d, ".write-test");
        if (platform::makeDirs(d) && platform::writeFile(probe, "ok")) {
            std::remove(probe.c_str());
            return d;
        }
        d = platform::joinPath(platform::userDataDir(), "settings");
        platform::makeDirs(d);
        return d;
    }();
    return dir;
}

static std::string statePath() { return platform::joinPath(settingsDir(), "ohrp-state.json"); }

App::App() {
    {   // standard ionosphere maps and the magnetic field model
        size_t n = 0;
        if (const unsigned char* d = ohrp_embedded("ccir.bin", &n)) iono::loadCcir(d, n);
        if (const unsigned char* d = ohrp_embedded("igrf14coeffs.txt", &n)) iono::loadIgrf((const char*)d, n);
    }
    ui::initMaps();
    tabs_.push_back(makeSkyWaveTab());
    tabs_.push_back(makeGroundWaveTab());
    tabs_.push_back(makeLosTab());
    std::string s;
    json st;
    if (platform::readFile(statePath(), s)) {
        st = json::parse(s, nullptr, false);
        if (st.is_discarded()) st = json::object();
    }
    // one Imperial / Metric choice for the whole program (older files: take it from Line of sight)
    if (st.contains("units") && st["units"].is_string()) ui::setImperial(st["units"].get<std::string>() != "metric");
    else if (st.contains("los") && st["los"].is_object()) ui::setImperial(st["los"].value("units", std::string("ft")) != "m");
    for (auto& t : tabs_) {
        if (st.contains(t->key())) {
            try { t->loadState(st[t->key()]); } catch (...) {}
        } else t->loadState(json::object());
    }
    if (st.contains("tab") && st["tab"].is_number_integer()) requested_ = std::max(0, std::min((int)tabs_.size() - 1, st["tab"].get<int>()));
}

void App::saveNow() {
    json st;
    st["app"] = "Open Ham Radio Propagation";
    st["version"] = OHRP_VERSION;
    st["tab"] = current_;
    st["units"] = ui::imperial() ? "imperial" : "metric";
    for (auto& t : tabs_) st[t->key()] = t->saveState();
    platform::writeFile(statePath(), st.dump(2));
    g_dirty = false;
    lastSave_ = ImGui::GetTime();
}
void App::maybeSave() {
    if (g_dirty && ImGui::GetTime() - lastSave_ > 3) saveNow();
}

bool App::wantsRedraw() const { return splashActive() || ui::mapsBusy() || tabs_[current_]->animating(); }

void App::onKey(int key, int mods) {
    (void)mods;
    if (key == GLFW_KEY_F1) openHelp(tabs_[current_]->key());
    else tabs_[current_]->onKey(key);
}

void App::frame() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 4));
    ImGui::Begin("OHRP", nullptr, fl);
    ImGui::PopStyleVar();

    // title + tabs on one line
    ImGui::PushFont(ui::fonts().title);
    ImGui::TextColored(ImVec4(0.98f, 0.80f, 0.40f, 1), "Open Ham Radio Propagation");
    ImGui::PopFont();
    ImGui::SameLine();
    ui::mutedText("  AD8MP");
    float right = ImGui::GetContentRegionMax().x;
    ImGui::SameLine(right - ImGui::GetFontSize() * 23.0f);
    {
        int u = ui::imperial() ? 0 : 1;
        const char* un[] = {"Imperial (mi, ft)", "Metric (km, m)"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.3f);
        if (ImGui::Combo("##units", &u, un, 2)) { ui::setImperial(u == 0); markStateDirty(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Distances and heights everywhere in the program");
    }
    ImGui::SameLine();
    if (ImGui::Button("Maps")) ui::openMaps();
    ImGui::SameLine();
    if (ImGui::Button("? Help (F1)")) openHelp(tabs_[current_]->key());
    ImGui::SameLine();
    if (ImGui::Button("About")) openAbout();

    if (ImGui::BeginTabBar("tabs", ImGuiTabBarFlags_None)) {
        for (int i = 0; i < (int)tabs_.size(); i++) {
            ImGuiTabItemFlags f = (requested_ == i) ? ImGuiTabItemFlags_SetSelected : 0;
            ImGui::PushFont(ui::fonts().bold);
            bool open = ImGui::BeginTabItem(tabs_[i]->title(), nullptr, f);
            ImGui::PopFont();
            if (open) {
                if (current_ != i) { current_ = i; markStateDirty(); }
                ImGui::BeginChild("tabbody", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                tabs_[i]->draw();
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        }
        requested_ = -1;
        ImGui::EndTabBar();
    }
    ImGui::End();
    ui::drawMapsWindow();
    drawHelpWindow();
    drawSplash();
    maybeSave();
}

} // namespace ohrp
