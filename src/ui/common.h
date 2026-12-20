// Shared UI helpers: textures, fonts, colours, small widgets, text formatting.
#pragma once
#include "imgui.h"
#include <cstdarg>
#include <cstdint>
#include <string>

namespace ohrp::ui {

// ---- textures (OpenGL, created on the UI thread) ----
unsigned createTexture(const uint8_t* rgba, int w, int h, bool smooth = true);
void updateTexture(unsigned tex, const uint8_t* rgba, int w, int h);
void deleteTexture(unsigned tex);
inline ImTextureID texId(unsigned t) { return (ImTextureID)(intptr_t)t; }

// ---- fonts ----
struct Fonts { ImFont* body = nullptr; ImFont* bold = nullptr; ImFont* small = nullptr; ImFont* title = nullptr; };
Fonts& fonts();
void loadFonts(float scale);
void applyTheme(float scale);

// ---- text ----
std::string fmt(const char* f, ...);
std::string thousands(double v);           // 12,345
inline ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
ImU32 hexColor(const char* hex, int alpha = 255);
ImU32 hsl(double h, double s, double l, int alpha = 255);
ImVec4 toVec4(ImU32 c);

// ---- units: one Imperial / Metric choice for the whole program ----
bool imperial();
void setImperial(bool on);
const char* distUnit();                 // "mi" or "km"
double kmToU(double km);                // km -> display distance
double uToKm(double v);
std::string fmtDist(double km, int decimals = 0);   // "12 mi" / "19 km"
const char* heightUnit();               // "ft" or "m"
double mToH(double m);                  // metres -> display height
double hToM(double v);
std::string fmtHeight(double m);        // "1,234 ft" / "376 m"

// ---- widgets ----
void helpMarker(const char* text);
void sectionTitle(const char* text);
void mutedText(const char* fmt, ...);
void wrappedMuted(const char* text);
void coloredText(ImU32 col, const char* fmt, ...);
bool linkText(const char* label, const char* url);
// Label on the left, widget on the right (fixed label column).
void rowLabel(const char* label, float width = 0);
float labelWidth();
// Number box whose value is taken when you press Enter, Tab or click elsewhere. Returns true then.
bool inputCommit(const char* label, double* v, const char* format = "%g");

// Outlined text drawn on a draw list (readable over maps).
void outlinedText(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* text, ImFont* font = nullptr, float size = 0);
// Text with a translucent background box.
void boxedText(ImDrawList* dl, ImVec2 pos, ImU32 fg, ImU32 bg, const char* text, bool centred = false);

} // namespace ohrp::ui
