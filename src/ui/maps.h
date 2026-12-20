// The Maps window: map account keys, elevation source, offline downloads and
// the contents of the maps folder.
#pragma once
namespace ohrp::ui {
void initMaps();          // read settings/maps.json (call once at start)
void openMaps();
void drawMapsWindow();
bool mapsBusy();          // downloading or counting files
} // namespace ohrp::ui
