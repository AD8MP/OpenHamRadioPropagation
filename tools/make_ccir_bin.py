#!/usr/bin/env python3
"""Pack the CCIR and URSI foF2 / M(3000)F2 coefficient files into ccir.bin.

Usage: make_ccir_bin.py <dir with CCIR/ccirNN.asc and URSI/ursiNN.asc> <out ccir.bin>

The .asc files are the ones distributed with IRI (and PyIRI): Fortran format
(1X,4E15.8). ccirNN.asc (NN = month + 10) holds foF2 F2(13,76,2) then
M(3000)F2 FM3(9,49,2), column-major; ursiNN.asc holds foF2 F2(13,76,2).
Output: little-endian float32, for each month 1..12:
  CCIR foF2 1976 values, CCIR M3000 882 values, URSI foF2 1976 values.
"""
import struct, sys, os

def read_asc(path):
    vals = []
    with open(path) as f:
        for line in f:
            line = line.rstrip('\n')
            for k in range(4):
                s = line[1 + 15 * k: 1 + 15 * (k + 1)]
                if s.strip():
                    vals.append(float(s))
    return vals

src, out = sys.argv[1], sys.argv[2]
data = []
for m in range(1, 13):
    c = read_asc(os.path.join(src, 'CCIR', 'ccir%d.asc' % (m + 10)))
    u = read_asc(os.path.join(src, 'URSI', 'ursi%d.asc' % (m + 10)))
    assert len(c) >= 2858 and len(u) >= 1976, (m, len(c), len(u))
    data += c[:2858] + u[:1976]
with open(out, 'wb') as f:
    f.write(struct.pack('<%df' % len(data), *data))
print(len(data), 'values')
