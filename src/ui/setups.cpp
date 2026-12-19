#include "ui/setups.h"
#include "app.h"
#include "core/geo.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace ohrp::ui {
namespace fs = std::filesystem;

static std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
static std::string cleanName(const std::string& in) {
    std::string o;
    for (char c : in) if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')') o += c;
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    while (!o.empty() && (o.front() == ' ' || o.front() == '.')) o.erase(o.begin());
    if (o.size() > 60) o.resize(60);
    return o;
}

std::string SetupStore::dir() {
    std::string d = platform::joinPath(settingsDir(), folder_);
    platform::makeDirs(d);
    return d;
}
void SetupStore::refresh(const std::string& sel) {
    names_.clear();
    std::error_code ec;
    for (auto& e : fs::directory_iterator(fs::u8path(dir()), ec)) {
        if (!e.is_regular_file()) continue;
        std::string n = e.path().filename().u8string();
        if (n.size() > 5 && lower(n.substr(n.size() - 5)) == ".json") names_.push_back(n.substr(0, n.size() - 5));
    }
    std::sort(names_.begin(), names_.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    if (!sel.empty()) sel_ = sel;
    if (std::find(names_.begin(), names_.end(), sel_) == names_.end()) sel_ = names_.empty() ? "" : names_[0];
    listed_ = true;
}

void SetupStore::draw(const std::function<nlohmann::json()>& get, const std::function<void(const nlohmann::json&)>& set) {
    if (!listed_) refresh();
    ImGui::PushID(this);
    float lw = labelWidth() * 0.8f;
    float avail = ImGui::GetContentRegionAvail().x;
    rowLabel("Save as", lw);
    ImGui::SetNextItemWidth(avail - lw - ImGui::CalcTextSize("Save").x - ImGui::GetStyle().FramePadding.x * 2 - ImGui::GetStyle().ItemSpacing.x);
    bool enter = ImGui::InputTextWithHint("##name", hint_.c_str(), name_, sizeof name_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save") || enter) {
        std::string n = cleanName(name_);
        if (n.empty()) msg_ = "Type a name first (letters, digits, spaces, - _ . ( )).";
        else {
            nlohmann::json o = get();
            o["savedUtc"] = isoUtc(nowMs(), true);
            std::string path = platform::joinPath(dir(), n + ".json");
            if (platform::writeFile(path, o.dump(2))) { refresh(n); msg_ = "Saved \"" + n + "\"."; }
            else msg_ = "Could not write " + path;
        }
    }
    rowLabel("Recall", lw);
    float bw = ImGui::CalcTextSize("Load").x + ImGui::CalcTextSize("Del").x + ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x * 2;
    ImGui::SetNextItemWidth(avail - lw - bw);
    auto load = [&](const std::string& n) {
        std::string s;
        if (!platform::readFile(platform::joinPath(dir(), n + ".json"), s)) { msg_ = "Setup not found."; return; }
        auto j = nlohmann::json::parse(s, nullptr, false);
        if (j.is_discarded() || !j.is_object()) { msg_ = "That setup file is damaged."; return; }
        set(j);
        msg_ = "Loaded \"" + n + "\".";
        std::snprintf(name_, sizeof name_, "%s", n.c_str());
        markStateDirty();
    };
    if (ImGui::BeginCombo("##list", names_.empty() ? "(no saved setups yet)" : sel_.c_str())) {
        refresh();
        for (auto& n : names_) {
            if (ImGui::Selectable(n.c_str(), n == sel_)) sel_ = n;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { sel_ = n; load(n); }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(sel_.empty());
    if (ImGui::Button("Load")) load(sel_);
    ImGui::SameLine();
    if (ImGui::Button("Del")) ImGui::OpenPopup("Delete setup?");
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal("Delete setup?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Delete the saved setup \"%s\"?", sel_.c_str());
        if (ImGui::Button("Delete", ImVec2(100, 0))) {
            std::error_code ec;
            fs::remove(fs::u8path(platform::joinPath(dir(), sel_ + ".json")), ec);
            msg_ = "Deleted \"" + sel_ + "\".";
            refresh();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!msg_.empty()) wrappedMuted(msg_.c_str());
    ImGui::PopID();
}

} // namespace ohrp::ui
