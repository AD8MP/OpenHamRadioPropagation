#!/bin/sh
# Builds OpenHamRadioPropagation-Linux.tar.gz from a Release build.
# Usage: tools/package-linux.sh <build dir> <output folder>
set -e
B="$1"; O="$2"; S="$(cd "$(dirname "$0")/.." && pwd)"
T="$(mktemp -d)"; D="$T/OpenHamRadioPropagation"
mkdir -p "$D"
cp "$B/OHRP" "$D/OHRP" && strip "$D/OHRP" && chmod 755 "$D/OHRP"
cp "$S/resources/linux/README.txt" "$D/README.txt"
cp "$S/resources/linux/install-menu-entry.sh" "$D/" && chmod 755 "$D/install-menu-entry.sh"
cp "$S/resources/data/icon256.png" "$D/ohrp.png"
cp "$S/LICENSE" "$D/LICENSE.txt"
cp "$S/THIRD_PARTY.md" "$D/THIRD_PARTY.md"
cp "$S/resources/fonts/"*LICENSE* "$D/DejaVu-LICENSE.txt" 2>/dev/null || true
tar -C "$T" -czf "$O/OpenHamRadioPropagation-Linux.tar.gz" --owner=0 --group=0 OpenHamRadioPropagation
rm -rf "$T"
echo "$O/OpenHamRadioPropagation-Linux.tar.gz"
