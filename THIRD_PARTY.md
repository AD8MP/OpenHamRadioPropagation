# Third-party components

All are built into `OHRP.exe`; nothing needs to be installed separately.

| Component | Version | License | Where |
|---|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.91.9 | MIT | `third_party/imgui` (`imconfig.h` sets 32-bit draw indices) |
| [GLFW](https://www.glfw.org/) | 3.4 | zlib | `third_party/glfw` |
| [stb_image](https://github.com/nothings/stb) | 2.30+ | Public domain / MIT | `third_party/stb_image.h` |
| [nlohmann/json](https://github.com/nlohmann/json) | 3.11.3 | MIT | `third_party/json.hpp` |
| [DejaVu fonts](https://dejavu-fonts.github.io/) | 2.37 | Bitstream Vera / public domain | `resources/data/DejaVuSans*.ttf`, license in `resources/fonts` |
| [Natural Earth](https://www.naturalearthdata.com/) land and lakes, 1:110m and 1:50m | 5.1 | Public domain | `resources/data/*.geojson` |

Online data used while running (nothing is sent except the map area and locations you enter):

- Ionosonde foF2 / MUF: [prop.kc2g.com](https://prop.kc2g.com/) (GIRO data)
- Solar flux and Kp: [NOAA SWPC](https://www.swpc.noaa.gov/)
- Soil moisture, soil temperature, snow depth, place-name search: [Open-Meteo](https://open-meteo.com/)
- Terrain elevation: [AWS Terrain Tiles](https://registry.opendata.aws/terrain-tiles/) (SRTM, USGS 3DEP and others)
- Map tiles: OpenTopoMap (CC-BY-SA), OpenStreetMap contributors, Esri World Street Map
