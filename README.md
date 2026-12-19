<img src="resources/data/icon256.png" width="112" align="right" alt="Open Ham Radio Propagation icon">

# Open Ham Radio Propagation (OHRP)

One stand-alone Windows program that shows how an amateur radio signal gets from here to there, three ways:

| Tab | What it answers |
|---|---|
| **Sky wave** | Where does my HF signal come back down after bouncing off the ionosphere, how strong is it, and which band and take-off angle work right now? |
| **Ground wave** | How far does my signal travel along the ground on 160 m to 10 m, or on the AM broadcast band, over real soil, lakes and sea? |
| **Line of sight** | Can two VHF/UHF stations see each other over the terrain, and what area can each one cover? |

OHRP brings together three earlier AD8MP programs (HF Propagation, HF Ground-wave map and Line of Sight) and rewrites them as one native C++ program. You don't install anything, and it doesn't need a web browser, Python or Go.

By David M Peterson, AD8MP.

---

## Download

| File | What it is |
|---|---|
| [`OpenHamRadioPropagation-Windows.zip`](OpenHamRadioPropagation-Windows.zip) | The program, ready to run: `OHRP.exe` plus short notes and licenses. |
| [`OpenHamRadioPropagation-Source.zip`](OpenHamRadioPropagation-Source.zip) | The complete C++ source code with build files, for building it yourself or porting to Linux. |

### Install and run (Windows 10 or 11, 64-bit)

1. Download `OpenHamRadioPropagation-Windows.zip` and unzip it to a folder you can write to, for example `D:\Programs\AD8MP\OHRP`. Avoid `C:\Program Files`, because OHRP keeps its settings beside the program.
2. Double-click `OHRP.exe`.
3. Windows SmartScreen may warn because the program isn't code-signed. Choose **More info**, then **Run anyway**.

That is all: `OHRP.exe` is a single file. It uses only parts of Windows that are already on every PC.

OHRP needs an internet connection for live ionosphere data, soil moisture, terrain and map tiles. Without one, the sky-wave model and the built-in coastlines still work, and anything already downloaded is reused from the cache.

---

## Using the program

Press **F1** at any time for full help on the tab you're on. **F2** opens the sky-wave options, and **Esc** closes windows.

Each tab has **Saved setups** at the top of its sidebar. Type a name and press Save. Later, pick it under Recall and press Load (or double-click it). Typed values are taken when you press Enter, press Tab or click elsewhere.

### Sky wave

1. Enter your call and grid square. Type a target grid under **Aim at** and press Aim, or set the beam azimuth yourself.
2. Pick a time: **Now**, a UTC date and time, the time slider, or Midday, Midnight and Grey-line.
3. Describe the ionosphere. Use solar flux and Kp, press **Fetch live** for today's ionosonde foF2, MUF, flux and Kp, or type your own foF2 and MUF(3000).
4. Pick a band (AM broadcast through 6 m) or type a frequency, and choose a fan of take-off angles, a single ray, or every band at one angle.
5. Click a ray to see each hop: landing distance and grid, reflecting layer and height, absorption, signal in S-units and SNR for your power, antennas, mode (SSB, CW, FT8, AM 10 kHz, AM 6 kHz) and noise.
6. **Find best take-off angle**, **Use lobe** (your dipole's real angle), **Trace MUF & LUF**, and **▶ 24 h** to watch the day go by.

### Ground wave

1. Type your grid square, or click the map to move the station.
2. Pick a band, or **AM broadcast** with a frequency from 530 to 1700 kHz.
3. Set power, feedline loss, both antennas and their heights, ground constants (Auto uses live soil moisture), noise site and mode.
4. The map shows predicted S-meter readings as a heat map, S-unit contour lines, or both. The red dashed line is the **workable edge** for your mode and noise. Move the mouse over the map for a full reading at any point.
5. The chart below compares every band over uniform ground. The table lists the live data that was used.

### Line of sight

1. Enter Station A and Station B as a place name, grid locator or latitude, longitude, or press **Map** and click. You can drag the A and B markers.
2. Enter each antenna's height above ground, the frequency, the k-factor (4/3 is normal) and the **Trees / buildings** height. That height starts at 30 ft and is added on top of the bare-earth terrain between the stations.
3. Press **Check path**. The verdict, the colored path on the map and the terrain profile update.
   - **Green** means clear, with at least 60% of the first Fresnel zone free.
   - **Yellow** means there's line of sight, but the Fresnel zone is partly blocked.
   - **Red** means terrain blocks the path. The red dot marks the worst obstruction.
4. Turn on **coverage shading** to see where each station can see, or be seen. Green is A, yellow is B and blue is both. "Shading counts" can be plain line of sight, or the strict 60%-Fresnel test.

---

## How it calculates

**Sky wave.** A model ionosphere is built along your great-circle path from the real sun position, every 0.5° of arc.
- It has Chapman D, E, F1 and F2 layers, with foF2 from solar flux, your own values, or live ionosondes (KC2G / GIRO).
- Optional effects: the F2 winter anomaly, post-sunset enhancement, Kp storm effects and a sporadic-E cloud.
- Rays are traced step by step (Haselgrove equations, Runge-Kutta 4) and hop off the ground.
- Signal strength adds up spreading loss, D-layer absorption, ground losses and man-made noise after ITU-R P.372.

**Ground wave.**
- Smooth-earth field strength after ITU-R P.368: the Sommerfeld-Norton flat-earth solution near the antenna, then the Bremmer/Fock residue series.
- Millington's method where a path crosses land, lake and sea.
- Norton height gain for each antenna above the surrounding terrain, and Bullington knife-edge loss (ITU-R P.526) for hills.
- Ground constants after ITU-R P.527, estimated from live soil moisture and frost. Natural Earth coastlines and lakes are built in. Terrain comes from AWS Terrain Tiles.

**Line of sight.**
- The terrain profile includes earth curvature (effective radius k × 6371 km) and the first Fresnel zone.
- Every terrain sample along the path is checked. Hills use the highest nearby elevation sample, with the trees/buildings height added, so ridges are not smoothed away. This errs on the conservative side.
- Coverage shading scans 360 to 720 radials from each station with the same test. An automated check confirms the shading and the path check agree point for point.

**Accuracy.**
- The C++ physics was compared with the original programs' JavaScript. Sky-wave rays agree to about 0.1%, and ground-wave field strength agrees to better than 10⁻¹² dB.
- At AM broadcast frequencies the ground-wave results match the standard ITU curves. For 1 kW at 1 MHz and 100 km, OHRP gives about 69 dBµV/m over sea water and 37 over medium ground.

### Limits

- These are models. Your mileage on any transmission may vary.
- **Ground wave tab:** it doesn't include sky wave. At night on 160 m, 80 m and the AM band, sky wave usually dominates beyond about 100 to 150 km.
- **Elevation data:** it's bare earth. Use the Trees / buildings height for clutter. VHF/UHF can still get past hills by diffraction, tropospheric ducting or a repeater.
- **Noise:** real noise varies with the hour, the season and the neighbours' electronics.

---

## Files and settings

| Where | What |
|---|---|
| `settings\` beside `OHRP.exe` | Remembered screen state and saved setups, in `skywave\`, `groundwave\` and `los\`. If that folder can't be written, `%APPDATA%\AD8MP\OHRP\settings` is used. |
| `%APPDATA%\AD8MP\OHRP\cache` | Downloaded map and terrain tiles, reused offline. You can delete it at any time. |

Setups saved by the old HF Propagation program (its `settings\*.json` files) can be copied into `settings\skywave\` and loaded from the Sky wave tab.

---

## Building from source

Unzip `OpenHamRadioPropagation-Source.zip`. You need CMake 3.16 or newer and a C++17 compiler. Everything else is in `third_party/`.

**Windows, Visual Studio 2022**
```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```
The program is `build\Release\OHRP.exe`.

**Windows, MinGW-w64 (or cross-compiling from Linux)**
```
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

**Linux**
```
sudo apt install build-essential cmake libcurl4-openssl-dev libgl1-mesa-dev \
     libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/OHRP
```

`ohrp_tests` checks the propagation code. That covers locators, geometry, ray tracing, MUF, ground-wave field, line-of-sight analysis and coverage.

### Source layout

| Folder | What |
|---|---|
| `src/core` | Propagation physics with no user interface: `skywave`, `groundwave`, `los`, `geo` |
| `src/ui` | The three tabs, slippy-map widget, background downloads, saved setups, help |
| `src/platform` | The only operating-system code: HTTPS (WinHTTP on Windows, libcurl elsewhere), folders, opening links |
| `resources` | Icon, fonts, coastlines, help text, embedded into the program at build time |
| `tests` | Self-checks for the physics |
| `tools/help2txt.py` | Converts the original programs' help pages into `resources/data/help.txt` |

The user interface is Dear ImGui on GLFW and OpenGL 3. To port to another system, you add one `src/platform/platform_*.cpp` file. Linux already builds and runs.

---

## About

This program is theoretical, just as antenna modeling software is theoretical. Your mileage on any transmission may vary. The program was born out of a desire to better understand what was happening when the electrons left my antenna. All I can say is try entering data as best you can, and see if there is any truth in what you see. Being that I really didn't write the program, but only prompted Claude AI with what I was looking for with a few very minor tweaks, I do not make any claims of accuracy, or take claim to any copyright. This is purely open source, and free to the world (you get what you pay for). I hope you enjoy learning as much as I do. God Bless and 73, AD8MP.

Third-party code and data, and the online services used: see [THIRD_PARTY.md](THIRD_PARTY.md).
