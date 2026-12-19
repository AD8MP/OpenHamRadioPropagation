// Splash screen: the OHRP artwork for 5 seconds at start-up; a click or a key closes it sooner.
#include "app.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include "imgui.h"
#include <algorithm>
#include <string>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);

namespace ohrp {
namespace {
constexpr double SHOW_SECONDS = 5.0, FADE_SECONDS = 0.35;
bool g_done = false, g_closing = false;
double g_start = -1, g_closeAt = 0;
unsigned g_tex = 0;
int g_w = 0, g_h = 0;
}

bool splashActive() { return !g_done; }

void drawSplash() {
    if (g_done) return;
    double now = ImGui::GetTime();
    if (g_start < 0) {
        g_start = now;
        size_t n = 0;
        const unsigned char* d = ohrp_embedded("splash.png", &n);
        Image im;
        if (d && decodeImage(std::string((const char*)d, n), im)) { g_tex = ui::createTexture(im.rgba.data(), im.w, im.h, true); g_w = im.w; g_h = im.h; }
    }
    ImGuiIO& io = ImGui::GetIO();
    bool input = ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                 ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_Space);
    if (!g_closing && (input || now - g_start >= SHOW_SECONDS)) { g_closing = true; g_closeAt = now; }
    float alpha = g_closing ? (float)std::max(0.0, 1 - (now - g_closeAt) / FADE_SECONDS) : 1.0f;
    if (alpha <= 0 || !g_tex) { g_done = true; ui::deleteTexture(g_tex); g_tex = 0; return; }

    // A full-window layer on top of everything that also takes the mouse, so the click doesn't reach the map.
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(5, 10, 22, (int)(215 * alpha)));
    ImGui::Begin("##splash", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::InvisibleButton("##splashclick", vp->Size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float side = std::min({vp->Size.x * 0.8f, vp->Size.y * 0.72f, (float)g_w * io.DisplayFramebufferScale.x * 1.2f});
    ImVec2 c(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2 - ImGui::GetFontSize());
    ImVec2 a(c.x - side / 2, c.y - side * g_h / g_w / 2), b(c.x + side / 2, c.y + side * g_h / g_w / 2);
    dl->AddImage(ui::texId(g_tex), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * alpha)));
    ImGui::PushFont(ui::fonts().title);
    const char* t = "Open Ham Radio Propagation";
    ImVec2 ts = ImGui::CalcTextSize(t);
    dl->AddText(ImVec2(c.x - ts.x / 2, b.y + 14), IM_COL32(250, 204, 102, (int)(255 * alpha)), t);
    ImGui::PopFont();
    std::string sub = "AD8MP  -  version " OHRP_VERSION "  -  click to continue";
    ImVec2 ss = ImGui::CalcTextSize(sub.c_str());
    dl->AddText(ImVec2(c.x - ss.x / 2, b.y + 18 + ts.y), IM_COL32(170, 185, 210, (int)(255 * alpha)), sub.c_str());
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

} // namespace ohrp
