#!/bin/sh
# stage-theseus.sh <Makefile output folder> <dist folder>
# Copies what Theseus runs with, not its object folders: the program
# (theseus / theseus.exe), its libraries (lib/ or *.dll) and Configs/, Data/,
# Library/.
set -e
SRC="$1"; DST="$2"
mkdir -p "$DST"
for f in "$SRC"/theseus "$SRC"/theseus.exe "$SRC"/eboot.bin "$SRC"/*.dll; do
    [ -f "$f" ] && cp -a "$f" "$DST/"
done
for d in lib Configs Data Library; do
    [ -d "$SRC/$d" ] && { rm -rf "$DST/$d"; cp -a "$SRC/$d" "$DST/$d"; }
done
exit 0
