#!/bin/bash
# bx + bimg + bgfx static libraries for Theseus's desktop build, with the
# submodule's own genie project.
#   build-bgfx.sh <theseus checkout> linux   -> .build/linux64_gcc/bin/libbgfxRelease.a
#   build-bgfx.sh <theseus checkout> mingw   -> .build/win64_mingw-gcc/bin/libbgfxRelease.a
set -eo pipefail
TH="$1"; KIND="$2"; JOBS="${JOBS:-$(nproc)}"
BGFX="$TH/theseus/third-party/bgfx"
cd "$BGFX"
case "$KIND" in
linux)
    [[ -f .build/linux64_gcc/bin/libbgfxRelease.a ]] && { echo "bgfx (linux): up to date"; exit 0; }
    ../bx/tools/bin/linux/genie --gcc=linux-gcc gmake > /dev/null
    make -R -C .build/projects/gmake-linux-gcc config=release64 -j"$JOBS" bx bimg bgfx
    ;;
mingw)
    [[ -f .build/win64_mingw-gcc/bin/libbgfxRelease.a ]] && { echo "bgfx (mingw): up to date"; exit 0; }
    MINGW_ROOT="$(dirname "$(dirname "$(command -v x86_64-w64-mingw32-gcc)")")"
    [[ "$MINGW_ROOT" == */ccache* || "$MINGW_ROOT" == /usr/lib64 ]] && MINGW_ROOT=/usr
    ../bx/tools/bin/linux/genie --gcc=mingw-gcc gmake > /dev/null
    MINGW="$MINGW_ROOT" make -R -C .build/projects/gmake-mingw-gcc config=release64 -j"$JOBS" bx bimg bgfx \
        AR=x86_64-w64-mingw32-ar
    ;;
*) echo "usage: $0 <theseus> linux|mingw" >&2; exit 2 ;;
esac
