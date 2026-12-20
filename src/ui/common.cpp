#include <unordered_map>
#include "ui/common.h"
#include "platform/platform.h"
#include <GLFW/glfw3.h>
#include <cmath>
#include <cstdio>
#include <vector>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace ohrp::ui {

unsigned createTexture(const uint8_t* rgba, int w, int h, bool smooth) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return t;
}
void updateTexture(unsigned tex, const uint8_t* rgba, int w, int h) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}
void deleteTexture(unsigned tex) { GLuint t = tex; if (t) glDeleteTextures(1, &t); }

Fonts& fonts() { static Fonts f; return f; }

void loadFonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    static ImVector<ImWchar> ranges;
    if (ranges.empty()) {
        ImFontGlyphRangesBuilder b;
        b.AddRanges(io.Fonts->GetGlyphRangesDefault());       // Basic Latin + Latin-1
        static const ImWchar extra[] = {0x0100, 0x017F, 0x0391, 0x03C9, 0x2000, 0x206F, 0x2070, 0x209F, 0x2190, 0x21FF,
                                        0x2200, 0x22FF, 0x2300, 0x23FF, 0x25A0, 0x25FF, 0x2600, 0x26FF, 0x2700, 0x27BF, 0};
        b.AddRanges(extra);
        b.BuildRanges(&ranges);
    }
    size_t nReg = 0, nBold = 0;
    const unsigned char* reg = ohrp_embedded("DejaVuSans.ttf", &nReg);
    const unsigned char* bold = ohrp_embedded("DejaVuSans-Bold.ttf", &nBold);
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;   // embedded data lives for the whole run
    cfg.OversampleH = 2;
    Fonts& f = fonts();
    if (reg && bold) {
        f.body = io.Fonts->AddFontFromMemoryTTF((void*)reg, (int)nReg, 15.0f * scale, &cfg, ranges.Data);
        f.bold = io.Fonts->AddFontFromMemoryTTF((void*)bold, (int)nBold, 15.0f * scale, &cfg, ranges.Data);
        f.small = io.Fonts->AddFontFromMemoryTTF((void*)reg, (int)nReg, 12.5f * scale, &cfg, ranges.Data);
        f.title = io.Fonts->AddFontFromMemoryTTF((void*)bold, (int)nBold, 19.0f * scale, &cfg, ranges.Data);
    } else {
        f.body = f.bold = f.small = f.title = io.Fonts->AddFontDefault();
    }
}

void applyTheme(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 6; s.FrameRounding = 4; s.GrabRounding = 4; s.TabRounding = 5; s.ChildRounding = 5;
    s.PopupRounding = 5; s.ScrollbarRounding = 6;
    s.FramePadding = ImVec2(7, 4); s.ItemSpacing = ImVec2(8, 6); s.WindowPadding = ImVec2(10, 10);
    s.WindowBorderSize = 0; s.FrameBorderSize = 0;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.067f, 0.090f, 0.137f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0.082f, 0.110f, 0.165f, 1);
    c[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.12f, 0.18f, 0.98f);
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.17f, 0.25f, 1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.24f, 0.35f, 1);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.30f, 0.43f, 1);
    c[ImGuiCol_Button] = ImVec4(0.17f, 0.27f, 0.43f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.23f, 0.37f, 0.58f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.45f, 0.70f, 1);
    c[ImGuiCol_Header] = ImVec4(0.17f, 0.27f, 0.43f, 0.8f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.23f, 0.37f, 0.58f, 0.9f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.28f, 0.45f, 0.70f, 1);
    c[ImGuiCol_Tab] = ImVec4(0.12f, 0.17f, 0.27f, 1);
    c[ImGuiCol_TabHovered] = ImVec4(0.25f, 0.40f, 0.62f, 1);
    c[ImGuiCol_TabSelected] = ImVec4(0.20f, 0.33f, 0.53f, 1);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.14f, 0.22f, 1);
    c[ImGuiCol_SliderGrab] = ImVec4(0.98f, 0.78f, 0.30f, 1);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.85f, 0.45f, 1);
    c[ImGuiCol_CheckMark] = ImVec4(0.98f, 0.78f, 0.30f, 1);
    c[ImGuiCol_Text] = ImVec4(0.90f, 0.93f, 0.97f, 1);
    c[ImGuiCol_TextDisabled] = ImVec4(0.58f, 0.65f, 0.76f, 1);
    c[ImGuiCol_Separator] = ImVec4(0.25f, 0.31f, 0.42f, 1);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.12f, 0.17f, 0.27f, 1);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
    s.ScaleAllSizes(scale);
}

std::string fmt(const char* f, ...) {
    char buf[1024];
    va_list ap; va_start(ap, f);
    int n = std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n < (int)sizeof buf) return std::string(buf, n < 0 ? 0 : (size_t)n);
    std::vector<char> big((size_t)n + 1);
    va_start(ap, f); std::vsnprintf(big.data(), big.size(), f, ap); va_end(ap);
    return std::string(big.data(), (size_t)n);
}

std::string thousands(double v) {
    long long n = std::llround(v);
    bool neg = n < 0; if (neg) n = -n;
    std::string s = std::to_string(n), o;
    int c = 0;
    for (int i = (int)s.size() - 1; i >= 0; i--) { o.insert(o.begin(), s[i]); if (++c % 3 == 0 && i > 0) o.insert(o.begin(), ','); }
    return neg ? "-" + o : o;
}

ImU32 hexColor(const char* hex, int a) {
    unsigned v = 0; std::sscanf(hex + (hex[0] == '#'), "%x", &v);
    return IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, a);
}
ImU32 hsl(double h, double s, double l, int a) {
    h = std::fmod(h, 360) / 360;
    auto f = [&](double t) {
        double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
        if (t < 0) t += 1; if (t > 1) t -= 1;
        if (t < 1.0 / 6) return p + (q - p) * 6 * t;
        if (t < 0.5) return q;
        if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
        return p;
    };
    return IM_COL32((int)(f(h + 1.0 / 3) * 255), (int)(f(h) * 255), (int)(f(h - 1.0 / 3) * 255), a);
}
ImVec4 toVec4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

void helpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
void sectionTitle(const char* text) {
    ImGui::Spacing();
    ImGui::PushFont(fonts().bold);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.80f, 0.40f, 1));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Separator();
}
void mutedText(const char* f, ...) {
    va_list ap; va_start(ap, f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrappedV(f, ap);
    ImGui::PopStyleColor();
    va_end(ap);
}
void wrappedMuted(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
void coloredText(ImU32 col, const char* f, ...) {
    va_list ap; va_start(ap, f);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextV(f, ap);
    ImGui::PopStyleColor();
    va_end(ap);
}
bool linkText(const char* label, const char* url) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.72f, 1, 1));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    bool hov = ImGui::IsItemHovered();
    if (hov) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y), b, IM_COL32(115, 184, 255, 255));
        ImGui::SetTooltip("%s", url);
    }
    if (hov && ImGui::IsMouseClicked(0)) { platform::openUrl(url); return true; }
    return false;
}
bool inputCommit(const char* label, double* v, const char* format) {
    static std::unordered_map<ImGuiID, double> pending;   // value being typed, per field
    ImGuiID id = ImGui::GetID(label);
    auto it = pending.find(id);
    double tmp = it != pending.end() ? it->second : *v;
    ImGui::InputDouble(label, &tmp, 0, 0, format);
    bool active = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) { pending.erase(id); *v = tmp; return true; }
    if (active) pending[id] = tmp; else pending.erase(id);
    return false;
}
float labelWidth() { return ImGui::GetFontSize() * 7.2f; }
void rowLabel(const char* label, float width) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(width > 0 ? width : labelWidth());
}

void outlinedText(ImDrawList* dl, ImVec2 p, ImU32 col, const char* text, ImFont* font, float size) {
    if (!font) font = ImGui::GetFont();
    if (size <= 0) size = ImGui::GetFontSize();
    ImU32 o = IM_COL32(0, 0, 0, 200);
    for (int dx = -1; dx <= 1; dx++)
        for (int dy = -1; dy <= 1; dy++)
            if (dx || dy) dl->AddText(font, size, ImVec2(p.x + dx, p.y + dy), o, text);
    dl->AddText(font, size, p, col, text);
}
void boxedText(ImDrawList* dl, ImVec2 p, ImU32 fg, ImU32 bg, const char* text, bool centred) {
    ImVec2 sz = ImGui::CalcTextSize(text);
    if (centred) p.x -= sz.x / 2;
    dl->AddRectFilled(ImVec2(p.x - 4, p.y - 1), ImVec2(p.x + sz.x + 4, p.y + sz.y + 1), bg, 3);
    dl->AddText(p, fg, text);
}

// ---- units ----
static bool g_imperial = true;
bool imperial() { return g_imperial; }
void setImperial(bool on) { g_imperial = on; }
const char* distUnit() { return g_imperial ? "mi" : "km"; }
double kmToU(double km) { return g_imperial ? km / 1.609344 : km; }
double uToKm(double v) { return g_imperial ? v * 1.609344 : v; }
std::string fmtDist(double km, int decimals) {
    double v = kmToU(km);
    if (decimals <= 0) return thousands(v) + " " + distUnit();
    return fmt("%.*f %s", decimals, v, distUnit());
}
const char* heightUnit() { return g_imperial ? "ft" : "m"; }
double mToH(double m) { return g_imperial ? m / 0.3048 : m; }
double hToM(double v) { return g_imperial ? v * 0.3048 : v; }
std::string fmtHeight(double m) { return thousands(mToH(m)) + " " + heightUnit(); }

} // namespace ohrp::ui
