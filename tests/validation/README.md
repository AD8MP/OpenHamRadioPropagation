# Validation runs

These files back the numbers in the help section "The Veracity of the OHRP".
They are not part of the normal build.

| File | What it does |
|---|---|
| `groundwave_vs_ntia_lfmf.cpp` | Compares the OHRP ground-wave field strength with NTIA/ITS LFMF (https://github.com/NTIA/LFMF). Build it against the OHRP sources and the LFMF sources. |
| `groundwave_vs_ntia_lfmf.csv` | Results: one row per case (frequency, ground, distance, OHRP dBuV/m, LFMF dBuV/m, difference). |
| `skywave_iri_points.py` | Writes `iri.csv` with foF2, foE and hmF2 from PyIRI 0.1.7 (URSI coefficients) on a world grid: 2 solar flux levels, 4 months, 12 UT hours. |
| `skywave_ionosphere_vs_iri.cpp` | Reads `iri.csv`, computes OHRP foF2, foE and hmF2 at the same points for the URSI-88 maps, CCIR-67 maps and simple formulas, and prints the statistics. Run with the source folder as argument. |
| `skywave_ionosphere_vs_iri.csv` | Results: one row per point. |
| `skywave_ionosphere_vs_iri_summary.txt` | The printed statistics. |
| `fetch_ionosondes.py` | Downloads 30 days of ionosonde readings (prop.kc2g.com) and daily solar flux (NOAA SWPC) and writes `obs.csv` and `flux.csv`. |
| `skywave_vs_ionosondes.cpp` | Compares OHRP foF2 with the measured readings for each model, and tests the live blend by leaving each station out. Run with the source folder as argument. |
| `skywave_vs_ionosondes_results.txt` | Results of the run of 20 Nov - 20 Dec 2026 (12,299 hourly readings, 21 stations). The raw readings are not included; they belong to the ionosonde networks. |
