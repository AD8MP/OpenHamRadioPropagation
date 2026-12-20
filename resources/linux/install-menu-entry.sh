#!/bin/sh
# Adds Open Ham Radio Propagation to the desktop's applications menu.
DIR="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$HOME/.local/share/applications"
cat > "$HOME/.local/share/applications/ohrp.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Open Ham Radio Propagation
Comment=Sky wave, ground wave and line of sight propagation (AD8MP)
Exec="$DIR/OHRP"
Path=$DIR
Icon=$DIR/ohrp.png
Terminal=false
Categories=HamRadio;Science;Education;
EOT
chmod +x "$DIR/OHRP"
echo "Added to the applications menu: Open Ham Radio Propagation"
