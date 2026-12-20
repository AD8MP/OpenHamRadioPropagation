Open Ham Radio Propagation (OHRP) - AD8MP - Linux
=================================================

Sky wave, ground wave and line of sight propagation in one program.

Run:   ./OHRP   (64-bit x86 Linux with a desktop; glibc 2.34 or newer, e.g.
       Ubuntu 22.04+, Linux Mint 21+, Debian 12+, Fedora 35+, RHEL/Rocky 9+).
       Unpack it into a folder you can write to, e.g. ~/Programs/OHRP;
       settings and saved setups are stored in a "settings" folder beside it.
       If the file manager will not start it, run:  chmod +x OHRP

Menu:  ./install-menu-entry.sh adds OHRP to your applications menu
       (it points at this folder; run it again if you move the folder).

Needs: OpenGL (any desktop has it) and libcurl 4 for internet data. If the
       program says libcurl was not found, install it:
         Ubuntu / Mint / Debian:  sudo apt install libcurl4   (or libcurl4t64)
         Fedora / RHEL:           sudo dnf install libcurl

Keys:  F1 help for the current tab, F2 sky-wave options, Esc closes windows.

Needs an internet connection for live ionosphere data, soil moisture,
terrain and map tiles (cached in ~/.config/ohrp).

Source code, write-up and new versions: https://github.com/AD8MP/OpenHamRadioPropagation

This program is theoretical, just as antenna modeling software is
theoretical. Your mileage on any transmission may vary. 73, AD8MP.
