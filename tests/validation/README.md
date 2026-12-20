# Validation runs

These files back the numbers in the help section "The Veracity of the OHRP".
They are not part of the normal build.

| File | What it does |
|---|---|
| `groundwave_vs_ntia_lfmf.cpp` | Compares the OHRP ground-wave field strength with NTIA/ITS LFMF (https://github.com/NTIA/LFMF). Build it against the OHRP sources and the LFMF sources. |
| `groundwave_vs_ntia_lfmf.csv` | Results: one row per case (frequency, ground, distance, OHRP dBuV/m, LFMF dBuV/m, difference). |
| `skywave_iri_points.py` | Writes `iri.csv` with foF2, foE and hmF2 from PyIRI 0.1.7 (URSI coefficients) on a world grid: 2 solar flux levels, 4 months, 12 UT hours. |
| `skywave_ionosphere_vs_iri.cpp` | Reads `iri.csv`, computes the OHRP ionosphere at the same points and prints the statistics. |
| `skywave_ionosphere_vs_iri.csv` | Results: one row per point. |
