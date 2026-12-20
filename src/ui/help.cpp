// Help and About windows. The help text comes from the three original
// programs (converted by tools/help2txt.py into resources/data/help.txt).
#include "app.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "imgui.h"
#include <sstream>
#include <string>
#include <vector>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);

namespace ohrp {
namespace {

struct Page { std::string program, title; std::vector<std::string> lines; };

std::vector<Page>& pages() {
    static std::vector<Page> P;
    if (P.empty()) {
        size_t n = 0;
        const unsigned char* d = ohrp_embedded("help.txt", &n);
        std::istringstream in(std::string((const char*)d, d ? n : 0));
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("@@ ", 0) == 0) {
                size_t bar = line.find(" | ");
                P.push_back({line.substr(3, bar - 3), bar == std::string::npos ? "" : line.substr(bar + 3), {}});
            } else if (!P.empty() && !line.empty()) P.back().lines.push_back(line);
        }
    }
    return P;
}

bool g_helpOpen = false, g_aboutOpen = false, g_scrollTop = false;
int g_page = 0;

struct Run { std::string t; bool bold = false; std::string url; };

std::vector<Run> parseInline(const std::string& s) {
    std::vector<Run> out;
    bool bold = false;
    std::string cur;
    auto push = [&](std::string url = "") { if (!cur.empty()) out.push_back({cur, bold, url}); cur.clear(); };
    for (size_t i = 0; i < s.size();) {
        if (s.compare(i, 2, "**") == 0) { push(); bold = !bold; i += 2; continue; }
        if (s[i] == '[') {
            size_t close = s.find("](", i), end = close == std::string::npos ? close : s.find(')', close);
            if (close != std::string::npos && end != std::string::npos) {
                push();
                cur = s.substr(i + 1, close - i - 1);
                push(s.substr(close + 2, end - close - 2));
                i = end + 1;
                continue;
            }
        }
        cur += s[i++];
    }
    push();
    return out;
}

// Word-wrapped text with bold runs and links.
void richText(const std::string& s, ImU32 col = 0) {
    float left = ImGui::GetCursorPosX();
    float right = left + ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 0.6f;
    float x = left;
    bool first = true;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3));
    if (col) ImGui::PushStyleColor(ImGuiCol_Text, ui::toVec4(col));
    for (const Run& r : parseInline(s)) {
        ImFont* f = r.bold ? ui::fonts().bold : ui::fonts().body;
        size_t i = 0;
        while (i < r.t.size()) {
            size_t j = r.t.find(' ', i);
            j = j == std::string::npos ? r.t.size() : j + 1;
            std::string word = r.t.substr(i, j - i);
            i = j;
            std::string trimmed = word;
            while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
            float w = f->CalcTextSizeA(f->FontSize, 1e9f, 0, word.c_str()).x;
            float wt = f->CalcTextSizeA(f->FontSize, 1e9f, 0, trimmed.c_str()).x;
            if (!first && x + wt > right) { first = true; x = left; }
            if (first) { if (trimmed.empty()) continue; ImGui::SetCursorPosX(left); }
            else ImGui::SameLine(0, 0);
            ImGui::PushFont(f);
            if (!r.url.empty()) ui::linkText(word.c_str(), r.url.c_str());
            else ImGui::TextUnformatted(word.c_str());
            ImGui::PopFont();
            x += w;
            first = false;
        }
    }
    if (col) ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

std::vector<std::string> cells(const std::string& line) {
    std::vector<std::string> c;
    size_t start = line.find('|');
    if (line.rfind("|!", 0) == 0) start = 1;
    std::string body = line.substr(start + 1);
    std::stringstream ss(body);
    std::string part;
    while (std::getline(ss, part, '|')) {
        size_t a = part.find_first_not_of(' '), b = part.find_last_not_of(' ');
        c.push_back(a == std::string::npos ? "" : part.substr(a, b - a + 1));
    }
    while (!c.empty() && c.back().empty()) c.pop_back();
    return c;
}

void drawPage(const Page& p) {
    const ImU32 accent = IM_COL32(255, 200, 90, 255), mutedCol = IM_COL32(175, 185, 200, 255);
    ImGui::PushFont(ui::fonts().title);
    ImGui::TextUnformatted((p.program + "  -  " + p.title).c_str());
    ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();
    const auto& L = p.lines;
    for (size_t i = 0; i < L.size(); i++) {
        const std::string& s = L[i];
        if (s.rfind("## ", 0) == 0) {
            if (i == 0 && s.size() > 3) { /* section title already shown */ ImGui::PushFont(ui::fonts().bold); ui::coloredText(accent, "%s", s.substr(3).c_str()); ImGui::PopFont(); ImGui::Spacing(); continue; }
            ImGui::Spacing(); ImGui::PushFont(ui::fonts().title); ui::coloredText(accent, "%s", s.substr(3).c_str()); ImGui::PopFont();
        } else if (s.rfind("### ", 0) == 0) {
            ImGui::Spacing(); ImGui::PushFont(ui::fonts().bold); ui::coloredText(accent, "%s", s.substr(4).c_str()); ImGui::PopFont();
        } else if (s.rfind("- ", 0) == 0) {
            ImGui::Indent(8);
            ImGui::TextUnformatted("\xE2\x80\xA2"); ImGui::SameLine();
            ImGui::BeginGroup(); richText(s.substr(2)); ImGui::EndGroup();
            ImGui::Unindent(8);
        } else if (s.size() > 2 && std::isdigit((unsigned char)s[0]) && s.find(". ") != std::string::npos && s.find(". ") < 4) {
            size_t k = s.find(". ");
            ImGui::Indent(8);
            ImGui::TextUnformatted(s.substr(0, k + 1).c_str()); ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 1.6f);
            ImGui::BeginGroup(); richText(s.substr(k + 2)); ImGui::EndGroup();
            ImGui::Unindent(8);
        } else if (s.rfind("=: ", 0) == 0) {
            ImGui::Spacing(); ImGui::PushFont(ui::fonts().bold); ImGui::TextWrapped("%s", s.substr(3).c_str()); ImGui::PopFont();
        } else if (s.rfind(":: ", 0) == 0) {
            ImGui::Indent(18); richText(s.substr(3), mutedCol); ImGui::Unindent(18);
        } else if (s[0] == '|') {
            size_t j = i;
            while (j < L.size() && !L[j].empty() && L[j][0] == '|') j++;
            size_t ncol = 0;
            for (size_t k = i; k < j; k++) ncol = std::max(ncol, cells(L[k]).size());
            if (ncol > 0 && ImGui::BeginTable(("##t" + std::to_string(i)).c_str(), (int)ncol, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                for (size_t k = i; k < j; k++) {
                    bool head = L[k].rfind("|!", 0) == 0;
                    auto c = cells(L[k]);
                    ImGui::TableNextRow();
                    for (size_t q = 0; q < ncol; q++) {
                        ImGui::TableNextColumn();
                        if (q < c.size()) { if (head) { ImGui::PushFont(ui::fonts().bold); ImGui::TextWrapped("%s", c[q].c_str()); ImGui::PopFont(); } else richText(c[q]); }
                    }
                }
                ImGui::EndTable();
            }
            i = j - 1;
        } else {
            ImGui::Spacing(); richText(s);
        }
    }
}

const char* ABOUT_TEXT =
    "This program is theoretical, just as antenna modeling software is theoretical. Your mileage on any transmission may vary. "
    "The program was born out of a desire to better understand what was happening when the electrons left my antenna. All I can say "
    "is try entering data as best you can, and see if there is any truth in what you see. Being that I really didn't write the program, "
    "but only prompted Claude AI with what I was looking for with a few very minor tweaks, I do not make any claims of accuracy, or take "
    "claim to any copyright. This is purely open source, and free to the world (you get what you pay for). I hope you enjoy learning as "
    "much as I do. God Bless and 73, AD8MP.";

} // namespace

void openHelp(const std::string& section) {
    auto& P = pages();
    const char* prog = section == "groundwave" ? "Ground wave" : section == "los" ? "Line of sight" : section == "maps" ? "Topographical Maps" : "Sky wave";
    // keep the current page if it already belongs to this tab
    if (!(g_helpOpen && g_page < (int)P.size() && P[g_page].program == prog))
        for (int i = 0; i < (int)P.size(); i++) if (P[i].program == prog) { g_page = i; break; }
    g_helpOpen = true;
    g_scrollTop = true;
    ImGui::SetWindowFocus("Help###ohrphelp");
}
void openAbout() { g_aboutOpen = true; }

void drawHelpWindow() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    if (g_helpOpen) {
        ImGui::SetNextWindowSize(ImVec2(std::min(vp->WorkSize.x * 0.9f, ImGui::GetFontSize() * 70), vp->WorkSize.y * 0.85f), ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y / 2), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin("Help - Open Ham Radio Propagation###ohrphelp", &g_helpOpen, ImGuiWindowFlags_NoCollapse)) {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape)) g_helpOpen = false;
            auto& P = pages();
            ImGui::BeginChild("##helpnav", ImVec2(ImGui::GetFontSize() * 14, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
            std::string prog;
            for (int i = 0; i < (int)P.size(); i++) {
                if (P[i].program != prog) {
                    prog = P[i].program;
                    ImGui::Spacing();
                    ImGui::PushFont(ui::fonts().bold); ui::coloredText(IM_COL32(255, 200, 90, 255), "%s", prog.c_str()); ImGui::PopFont();
                }
                ImGui::Indent(10);
                if (ImGui::Selectable((P[i].title + "##p" + std::to_string(i)).c_str(), g_page == i)) { g_page = i; g_scrollTop = true; }
                ImGui::Unindent(10);
            }
            ImGui::Spacing(); ImGui::Separator();
            ui::wrappedMuted("Keys: F1 help, F2 sky-wave options, Esc closes.");
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##helpbody", ImVec2(0, 0), ImGuiChildFlags_None);
            if (g_scrollTop) { ImGui::SetScrollY(0); g_scrollTop = false; }
            if (g_page >= 0 && g_page < (int)P.size()) drawPage(P[g_page]);
            ImGui::EndChild();
        }
        ImGui::End();
    }
    if (g_aboutOpen) {
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, 0), ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y / 2), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin("About###ohrpabout", &g_aboutOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
            if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) g_aboutOpen = false;
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
            ImGui::PushFont(ui::fonts().title);
            ui::coloredText(IM_COL32(255, 200, 90, 255), "Open Ham Radio Propagation");
            ImGui::PopFont();
            ui::mutedText("Version %s  -  AD8MP", OHRP_VERSION);
            ImGui::Spacing();
            ImGui::TextWrapped("Sky wave, ground wave and line-of-sight propagation in one program. It brings together "
                               "AD8MP's HF Propagation (sky wave), HF Ground-wave map and Line of Sight, rewritten in C++.");
            ImGui::Spacing();
            ImGui::TextWrapped("%s", ABOUT_TEXT);
            ImGui::Spacing();
            ui::linkText("github.com/AD8MP/OpenHamRadioPropagation", "https://github.com/AD8MP/OpenHamRadioPropagation");
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::PushFont(ui::fonts().small);
            ui::wrappedMuted("Built with Dear ImGui (MIT), GLFW (zlib), stb_image (public domain / MIT), nlohmann/json (MIT) and DejaVu fonts. "
                             "Coastlines from Natural Earth (public domain). Online data: KC2G / GIRO ionosondes, NOAA SWPC, Open-Meteo, "
                             "AWS Terrain Tiles, OpenStreetMap, OpenTopoMap and Esri map tiles.");
            ImGui::PopFont();
            ImGui::PopTextWrapPos();
        }
        ImGui::End();
    }
}

} // namespace ohrp
