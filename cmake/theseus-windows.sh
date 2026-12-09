#!/bin/bash
# Builds Theseus (the UIX desktop front end) for Windows x64 from Linux.
#
#   cmake/theseus-windows.sh            -> $BUILDS_ROOT/desktop-win64/theseus.exe
#                                          (BUILDS_ROOT defaults to ~/builds/theseus)
#
# Theseus's own Windows build is the mingw-w64 cross target in
# Theseus/build/Makefile (desktop-win64); it has no MSVC path, so this uses
# it, and fetches the prebuilt mingw libraries that target expects (its
# comments list them) into ~/cross, the Makefile's default:
#   SDL2 2.32.10 + SDL2_mixer 2.8.1 mingw devel   (libsdl.org)
#   libmpv dev (shinchiro/mpv-winbuild-cmake)    and curl for mingw (curl.se)
#   bgfx/bx/bimg built with mingw (the submodule's own genie project)
# projectM is cross-built by the Makefile itself. xCloud (libdatachannel,
# fetch-mingw-deps.sh) stays compiled out unless built separately.
# Needs: x86_64-w64-mingw32-gcc/g++ (Fedora: mingw64-gcc-c++), curl, 7z, cmake.
set -eo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The Theseus checkout: THESEUS_DIR, else this repository when the script
# sits in Theseus itself (the allinone branch), else 360_OS/Theseus.
if [[ -n "$THESEUS_DIR" ]]; then TH="$THESEUS_DIR"
elif [[ -d "$ROOT/theseus/desktop" ]]; then TH="$ROOT"
else TH="$ROOT/Theseus"; fi
CROSS="${CROSS_DIR:-$HOME/cross}"
JOBS="$(nproc)"
step() { echo; echo "=== $*"; }

mkdir -p "$CROSS"

step "SDL2 + SDL2_mixer (mingw devel)"
SDLD="$CROSS/sdl2-mingw"
mkdir -p "$SDLD"
if [[ ! -d "$SDLD/SDL2-2.32.10" ]]; then
    curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.tar.gz | tar xz -C "$SDLD"
fi
if [[ ! -d "$SDLD/SDL2_mixer-2.8.1" ]]; then
    curl -fsSL https://github.com/libsdl-org/SDL_mixer/releases/download/release-2.8.1/SDL2_mixer-devel-2.8.1-mingw.tar.gz | tar xz -C "$SDLD"
fi

step "libmpv (mingw dev build)"
MPVD="$CROSS/mpv-mingw"
if [[ ! -f "$MPVD/include/mpv/client.h" ]]; then
    URL=$(curl -fsSL https://api.github.com/repos/shinchiro/mpv-winbuild-cmake/releases/latest \
          | grep -o '"browser_download_url": *"[^"]*mpv-dev-x86_64-[0-9][^"]*\.7z"' | grep -v v3 | head -1 \
          | sed 's/.*"\(https[^"]*\)"/\1/')
    [[ -n "$URL" ]] || { echo "no mpv-dev-x86_64 release found" >&2; exit 1; }
    mkdir -p "$MPVD"
    curl -fsSL -o "$CROSS/mpv-dev.7z" "$URL"
    7z x -y -o"$MPVD" "$CROSS/mpv-dev.7z" > /dev/null
    rm -f "$CROSS/mpv-dev.7z"
fi

step "curl (mingw build)"
CURLD="$CROSS/curl-mingw"
if [[ ! -f "$CURLD/include/curl/curl.h" ]]; then
    rm -rf "$CROSS/curl-unpack"; mkdir -p "$CROSS/curl-unpack"
    curl -fsSL -o "$CROSS/curl.zip" "https://curl.se/windows/latest.cgi?p=win64-mingw.zip"
    7z x -y -o"$CROSS/curl-unpack" "$CROSS/curl.zip" > /dev/null
    rm -rf "$CURLD"; mv "$CROSS"/curl-unpack/curl-* "$CURLD"
    rm -rf "$CROSS/curl-unpack" "$CROSS/curl.zip"
fi

step "bgfx (mingw-gcc release64)"
BGFX="$TH/theseus/third-party/bgfx"
if [[ ! -f "$BGFX/.build/win64_mingw-gcc/bin/libbgfxRelease.a" ]]; then
    MINGW_ROOT="$(dirname "$(dirname "$(command -v x86_64-w64-mingw32-gcc)")")"
    [[ "$MINGW_ROOT" == */ccache* || "$MINGW_ROOT" == /usr/lib64 ]] && MINGW_ROOT=/usr
    (cd "$BGFX" && ../bx/tools/bin/linux/genie --gcc=mingw-gcc gmake > /dev/null &&
     MINGW="$MINGW_ROOT" make -R -C .build/projects/gmake-mingw-gcc config=release64 -j"$JOBS" bx bimg bgfx \
         AR=x86_64-w64-mingw32-ar)
fi

step "Theseus desktop-win64"
# The Makefile looks for libwinpthread-1.dll beside the compiler, which on
# Fedora (and behind ccache) is not where it is.
PTHREAD_DLL="$(x86_64-w64-mingw32-gcc -print-file-name=libwinpthread-1.dll)"
# Fedora's sys-root, then Arch (bin/) and Debian/Ubuntu (lib/).
for d in /usr/x86_64-w64-mingw32/sys-root/mingw/bin /usr/x86_64-w64-mingw32/bin /usr/x86_64-w64-mingw32/lib; do
    [[ -f "$PTHREAD_DLL" ]] && break
    PTHREAD_DLL="$d/libwinpthread-1.dll"
done
[[ -f "$PTHREAD_DLL" ]] || { echo "theseus-windows: no libwinpthread-1.dll from mingw-w64" >&2; exit 1; }
rm -f "${BUILDS_ROOT:-$HOME/builds/theseus}/desktop-win64/theseus.exe"   # (a failed bundling step leaves it half done)
make -C "$TH/build" desktop-win64 -j"$JOBS" WIN64_PTHREAD_DLL="$PTHREAD_DLL" \
    SDL2_MINGW_DIR="$SDLD" MPV_MINGW_DIR="$MPVD" CURL_MINGW_DIR="$CURLD" \
    ${BUILDS_ROOT:+BUILDS_ROOT="$BUILDS_ROOT"}
ls -l "${BUILDS_ROOT:-$HOME/builds/theseus}/desktop-win64/theseus.exe"
