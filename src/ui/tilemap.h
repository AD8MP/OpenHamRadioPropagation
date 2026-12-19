// Slippy map widget drawn with Dear ImGui: downloads map tiles in the
// background, pans with the mouse, zooms with the wheel, and gives callers
// a projection for drawing their own overlays.
#pragma once
#include "core/geo.h"
#include "imgui.h"
#include <string>
#include <vector>

namespace ohrp::ui {

struct TileSource {
    const char* name;
    const char* url;        // {z} {x} {y}, {s} = subdomain a/b/c
    int maxZoom;
    const char* attribution;
};
extern const TileSource TILE_TOPO, TILE_OSM, TILE_ESRI;

class TileMap {
public:
    explicit TileMap(std::vector<const TileSource*> sources) : sources_(std::move(sources)) {}

    // Draws the map filling 'size' (0 = remaining space). Returns true while hovered.
    bool draw(const char* id, ImVec2 size);
    // Call after draw() to finish (controls, attribution). Overlays go in between.
    void end();

    ImDrawList* drawList() const { return dl_; }
    ImVec2 toScreen(double lat, double lon) const;
    ImVec2 toScreenWrapped(double lat, double lon) const;  // nearest copy of the world to the view centre
    LatLon toLatLon(ImVec2 screen) const;
    double metresPerPixel(double lat) const;
    ImVec2 origin() const { return p0_; }
    ImVec2 size() const { return sz_; }
    double zoom() const { return zoom_; }

    void setView(double lat, double lon, double zoom);
    void fitBounds(double s, double w, double n, double e, double padFrac = 0.1);
    LatLon centre() const;

    // Interaction results for this frame
    bool clicked = false;          // left click without dragging
    bool doubleClicked = false;
    bool hovered = false;
    LatLon clickLL, hoverLL;
    bool dragEnabled = true;       // let callers drag their own markers
    bool dragging() const { return dragging_; }
    bool showLayerPicker = true;
    int sourceIndex = 0;

    // Overlay helpers
    void polyline(const std::vector<LatLon>& pts, ImU32 col, float thick, bool dashed = false);
    void circleMetres(const LatLon& c, double radiusM, ImU32 col, float thick, bool dashed = false);
    // Image whose rows are evenly spaced in web-mercator between the bounds.
    void image(unsigned tex, double s, double w, double n, double e, float alpha = 1.0f);

private:
    std::vector<const TileSource*> sources_;
    double zoom_ = 4, cx_ = 0.5, cy_ = 0.5;   // centre in normalised mercator [0,1]
    ImVec2 p0_, sz_;
    ImDrawList* dl_ = nullptr;
    bool dragging_ = false, pressed_ = false;
    ImVec2 pressPos_;
    double worldPx() const;
    void drawTiles();
};

double mercY(double lat);       // normalised 0..1 (0 = north)
double mercLat(double y);

} // namespace ohrp::ui
