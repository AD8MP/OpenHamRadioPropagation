<img src="resources/data/splash.png" width="160" align="right" alt="Open Propagation">

# Open Ham Radio Propagation

Open Ham Radio Propagation (OHRP) is a free amateur radio propagation program for Windows. It shows how your signal gets from here to there in three ways, each on its own tab:

- **Sky wave**: where your HF signal comes back down after the ionosphere, and how strong it is.
- **Ground wave**: how far your signal travels along the ground, on 160 m to 10 m or the AM broadcast band.
- **Line of sight**: whether two VHF/UHF stations can see each other over the terrain, and what area each one covers.

## Download and run

There are ready-to-run versions for Windows and Linux. Nothing needs to be installed.

### Windows

You need 64-bit Windows 10 or 11.

1. Download **[OpenHamRadioPropagation-Windows.zip](https://github.com/AD8MP/OpenHamRadioPropagation/raw/main/OpenHamRadioPropagation-Windows.zip)** (also listed in the files above).
2. Unzip it into a folder of your own, such as `D:\Programs\AD8MP\OHRP` or `Documents\OHRP`. Don't use `Program Files`, because the program keeps its settings beside itself.
3. Run `OHRP.exe`. It is a single file, with no DLLs to keep beside it.

The program is not signed, so Windows may show "Windows protected your PC" the first time. Choose **More info > Run anyway** if you trust the download.

### Linux

You need 64-bit (x86-64) Linux with a desktop and glibc 2.34 or newer: Ubuntu 22.04 or later, Linux Mint 21 or later, Debian 12 or later, Fedora 35 or later, or RHEL / Rocky / Alma 9 or later.

1. Download **[OpenHamRadioPropagation-Linux.tar.gz](https://github.com/AD8MP/OpenHamRadioPropagation/raw/main/OpenHamRadioPropagation-Linux.tar.gz)** (also listed in the files above).
2. Unpack it into a folder of your own, for example `tar -xzf OpenHamRadioPropagation-Linux.tar.gz -C ~/Programs`.
3. Run `./OHRP` in that folder. To add it to your applications menu, run `./install-menu-entry.sh`.

Internet data uses the system's libcurl, which almost every desktop already has. If the program says libcurl was not found, install it with `sudo apt install libcurl4` (Ubuntu, Mint, Debian) or `sudo dnf install libcurl` (Fedora, RHEL).

Press **F1** in the program for the full help on the tab you're on.

### Updating

Close OHRP and replace `OHRP.exe` (Linux: `OHRP`) with the new one. Your settings and saved setups (in the `settings` folder) and downloaded maps (in the `maps` folder) are not touched.

## What it does

**Sky wave**
- Rays are traced step by step through a D, E, F1 and F2 ionosphere that follows the real sun along your great-circle path: day, grey line and night.
- foF2 and M(3000)F2 come from the international URSI-88 or CCIR-67 maps (the same coefficients as the IRI and ITU-R P.1239), with the earth's magnetic field from IGRF-14. OHRP's older simple formulas are still a choice.
- Live mode blends the readings of every current ionosonde (KC2G / GIRO) into the maps, with solar flux and Kp from NOAA. Or type in your own foF2 and MUF.
- The magnetic field also sets the absorption (ordinary wave) and shows the dip, gyrofrequency and extraordinary-wave foF2.
- Choose a fan of take-off angles, one ray, or every band from AM broadcast to 6 m. Tools find the best take-off angle to a target grid, your dipole's real lobe angle, and the MUF and LUF.
- Each hop shows its landing, the layer that reflected it, absorption, and the signal in S-units and SNR. Modes are SSB, CW, FT8, AM 10 kHz and AM 6 kHz.
- Globe and unrolled views, a world map with the terminator, sporadic-E, and a 24-hour playback.

**Ground wave**
- Predicted S-meter readings on a map around your station, as a heat map, S-unit contour lines or both, with the workable edge for your mode and noise.
- Uses real ground: live soil moisture and frost, built-in coastlines and lakes, and terrain for antenna height gain and hill loss.
- Covers 160 m to 10 m, plus AM broadcast from 530 to 1700 kHz, with a chart comparing every band.

**Line of sight**
- A terrain profile with earth curvature and the first Fresnel zone, a green / yellow / red verdict, and the worst obstruction.
- Coverage shading for what each station can see, with A and B shading switched on or off separately.
- Errs on the safe side: every terrain sample is checked, ridge tops are kept, and a trees/buildings height (starting at 30 ft) is added between the stations.
- Find places by name, grid square or latitude and longitude, or click the map and drag the markers.

**Maps and elevation** (the **Maps** button)
- Topographical maps on every tab: USGS Topo (US), Toporama (Canada), MapTiler Outdoor, Thunderforest Outdoors and Esri World Topographic. MapTiler and Thunderforest need a free account key; the help explains how to sign up.
- Choose the elevation data for the calculations: Terrain Tiles (default), USGS 3DEP 30 m or 10 m, Copernicus GLO-30 or SRTM.
- Download an area (Lower 48, Alaska, Hawaii, Canada, US + Canada, or a box you draw) for offline use, where the provider allows it. Everything goes in the `maps` folder beside the program, and the Maps window shows what is stored and deletes it.

**All tabs**
- One Imperial (miles, feet) or Metric (km, metres) choice at the top of the window for every distance and height.
- Saved setups.
- Settings are remembered between runs.
- Built-in help with every calculation and its sources.

The calculations were checked against AD8MP's earlier programs, which OHRP replaces, and against other models and measurements. Against 12,299 hourly foF2 readings from 21 ionosondes (Nov-Dec 2026), the URSI-88 maps were within 20% for 67% of readings, and the live blend for 80% (92% where another ionosonde was within 1,000 km). Ground-wave field strength agrees with the NTIA/ITS LF/MF model to 0.16 dB on average. The help section **The Veracity of the OHRP** gives every result and source, and the test files are in `tests/validation`.

## Change the program

The source is C++17, using Dear ImGui with GLFW and OpenGL 3. Get it with **Code > Download ZIP** above, from **[OpenHamRadioPropagation-Source.zip](https://github.com/AD8MP/OpenHamRadioPropagation/raw/main/OpenHamRadioPropagation-Source.zip)**, or with:

```
git clone https://github.com/AD8MP/OpenHamRadioPropagation.git
```

You need CMake 3.16 or newer and a C++17 compiler. Everything else is in `third_party`.

**Visual Studio 2022**
```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

**MinGW-w64** (`winget install BrechtSanders.WinLibs.POSIX.UCRT`, or cross-compiling from Linux)
```
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

**Linux** (it builds and runs there too)
```
sudo apt install build-essential cmake libcurl4-openssl-dev libgl1-mesa-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
tools/package-linux.sh build .
```
libcurl is loaded when the program runs, so only its header is needed to build. The C++ runtime is built into the program, and it is built to need nothing newer than glibc 2.34.

`ohrp_tests` checks the propagation math.

| Folder or file | What it holds |
|---|---|
| `OpenHamRadioPropagation-Windows.zip` | The ready-to-run program for Windows |
| `OpenHamRadioPropagation-Linux.tar.gz` | The ready-to-run program for Linux (x86-64) |
| `OpenHamRadioPropagation-Source.zip` | All the source in one download |
| `src/core` | The propagation math, with no user interface: `skywave`, `groundwave`, `los`, `geo` |
| `src/ui` | The three tabs, the map, the Maps window and offline downloads, elevation files, saved setups, help and the splash screen |
| `src/platform` | The only Windows- or Linux-specific code: internet downloads, folders, opening links |
| `resources` | Icon, splash picture, fonts, coastlines and the help text, all built into the program |
| `tests` | Checks for the math |
| `third_party` | Dear ImGui, GLFW, stb_image and nlohmann/json |
| [`Version history.md`](Version%20history.md) | What changed in each version |
| [`THIRD_PARTY.md`](THIRD_PARTY.md) | Outside code and data, and the online services used |

## Your data and privacy

Your settings and saved setups stay in the `settings` folder beside the program. Map and terrain tiles you look at are cached in `%APPDATA%\AD8MP\OHRP\cache`, and you can delete that at any time. Areas you download for offline use, and elevation files, are in the `maps` folder beside the program; delete them from the **Maps** window.

The program goes online only for these:
- live ionosphere and solar data (prop.kc2g.com, NOAA SWPC),
- soil moisture and place-name searches (Open-Meteo),
- terrain (AWS Terrain Tiles, and USGS 3DEP, Copernicus GLO-30 or SRTM files if you choose them),
- map tiles (OpenTopoMap, OpenStreetMap, Esri, USGS, Natural Resources Canada, and MapTiler or Thunderforest with your own key).

It sends only the map area or the place you typed.

## About

This program is theoretical, just as antenna modeling software is theoretical. Your mileage on any transmission may vary. The program was born out of a desire to better understand what was happening when the electrons left my antenna. All I can say is try entering data as best you can, and see if there is any truth in what you see. Being that I really didn't write the program, but only prompted Claude AI with what I was looking for with a few very minor tweaks, I do not make any claims of accuracy, or take claim to any copyright. This is purely open source, and free to the world (you get what you pay for). I hope you enjoy learning as much as I do. God Bless and 73, AD8MP.

## License

GNU General Public License v3.0. See [LICENSE](LICENSE). Copyright (C) 2026 AD8MP.

Coastlines: Natural Earth (public domain). Fonts: DejaVu. Libraries: Dear ImGui (MIT), GLFW (zlib), stb_image (public domain), nlohmann/json (MIT).

Created by AD8MP with assistance from Claude.
