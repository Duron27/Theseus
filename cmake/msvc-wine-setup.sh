#!/bin/bash
# The MSVC headers, CRT and Windows SDK for the Windows cross builds, the way
# openmw-mp's CI/wine/build_windows.sh gets them: mstorsjo/msvc-wine at a
# pinned commit, Visual Studio 2022 Build Tools (x64), installed into
#   $1 (default ~/.local/share/msvc-wine/msvc)
# Running it accepts Microsoft's license for the Build Tools.
# Needs python3, msitools (msiextract), git, and Wine for install.sh's wrappers.
set -eo pipefail
DEST="${1:-$HOME/.local/share/msvc-wine/msvc}"
CACHE="$(dirname "$DEST")"
MSVC_WINE_COMMIT=5dd115047b7ddcbb53cbc8b5b14163a20f4334fe

if compgen -G "$DEST/vc/tools/msvc/*" > /dev/null && compgen -G "$DEST/kits/10/include/*" > /dev/null; then
    echo "msvc-wine: already set up in $DEST"
    exit 0
fi
mkdir -p "$CACHE"
rm -rf "$CACHE/msvc-wine"
git init -q "$CACHE/msvc-wine"
git -C "$CACHE/msvc-wine" fetch -q --depth 1 https://github.com/mstorsjo/msvc-wine.git "$MSVC_WINE_COMMIT"
git -C "$CACHE/msvc-wine" checkout -q FETCH_HEAD
echo "msvc-wine: downloading the VS 2022 Build Tools into $DEST (several GB, log in $CACHE/msvc-download.log)"
python3 "$CACHE/msvc-wine/vsdownload.py" --major 17 --architecture x64 --host-arch x64 --accept-license \
    --dest "$DEST" > "$CACHE/msvc-download.log" 2>&1 || { tail -30 "$CACHE/msvc-download.log"; exit 1; }
"$CACHE/msvc-wine/install.sh" "$DEST" >> "$CACHE/msvc-download.log" 2>&1 || { tail -30 "$CACHE/msvc-download.log"; exit 1; }
echo "msvc-wine: done"
