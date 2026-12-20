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
| CCIR (1967) and URSI (1988) foF2 / M(3000)F2 coefficients, as distributed with the [IRI](https://irimodel.org) and [PyIRI](https://github.com/victoriyaforsythe/PyIRI) 0.1.7 | - | PyIRI: MIT | `resources/data/ccir.bin` (packed by `tools/make_ccir_bin.py`) |
| [IGRF-14](https://www.ncei.noaa.gov/products/international-geomagnetic-reference-field) coefficients (IAGA) | 14 | Freely available | `resources/data/igrf14coeffs.txt` |

Online data used while running (nothing is sent except the map area and locations you enter):

- Ionosonde foF2 / MUF: [prop.kc2g.com](https://prop.kc2g.com/) (GIRO data)
- Solar flux and Kp: [NOAA SWPC](https://www.swpc.noaa.gov/)
- Soil moisture, soil temperature, snow depth, place-name search: [Open-Meteo](https://open-meteo.com/)
- Terrain elevation: [AWS Terrain Tiles](https://registry.opendata.aws/terrain-tiles/) (SRTM, USGS 3DEP and others)
- Map tiles: OpenTopoMap (CC-BY-SA), OpenStreetMap contributors, Esri World Street Map and World Topographic Map (view only), [USGS The National Map](https://www.usgs.gov/programs/national-geospatial-program/national-map) USGS Topo (public domain), [Natural Resources Canada](https://natural-resources.canada.ca/) Toporama (Open Government Licence - Canada), [MapTiler](https://www.maptiler.com/) Outdoor and [Thunderforest](https://www.thunderforest.com/) Outdoors (with the user's own free key)
- Elevation files (optional): [USGS 3DEP](https://www.usgs.gov/3d-elevation-program) 1 and 1/3 arc-second (public domain), [Copernicus DEM GLO-30](https://registry.opendata.aws/copernicus-dem/) (© DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018, provided under COPERNICUS by the European Union and ESA), SRTM HGT files from [AWS Terrain Tiles](https://registry.opendata.aws/terrain-tiles/)
