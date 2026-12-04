#!/bin/bash
# Compiles Theseus's bgfx shaders for the Xbox 360 into Data/shaders/spirv360,
# with THESEUS_X360 defined: the source's 360 paths avoid what xost (the
# shader compiler under vulkan4xenon) refuses, such as integer bit operations.
# The desktop and PS4 SPIR-V (Data/shaders/spirv, build/Makefile's
# shaders-bgfx-spirv) is left alone.
#
#   cmake/x360-build-shaders.sh <theseus-allinone>
#
# Needs bgfx's shaderc for this host:
#   cd theseus/third-party/bgfx && ../bx/tools/bin/linux/genie --with-tools --gcc=linux-gcc gmake
#   make -C .build/projects/gmake-linux-gcc config=release64 shaderc
set -eo pipefail

TH="$(cd "$1" && pwd)"
T="$TH/theseus"
SHADERC="${SHADERC:-$T/third-party/bgfx/.build/linux64_gcc/bin/shadercRelease}"
SRC="$T/desktop/shaders"
OUT="$TH/Data/shaders/spirv360"
INC="$T/third-party/bgfx/src"
[[ -x "$SHADERC" ]] || { echo "x360-build-shaders: no shaderc at $SHADERC" >&2; exit 1; }
mkdir -p "$OUT"

for sc in "$SRC"/vs_*.sc "$SRC"/fs_*.sc; do
    name="$(basename "$sc" .sc)"
    case "$name" in vs_*) type=v ;; *) type=f ;; esac
    echo "shaderc [spirv360] $name"
    "$SHADERC" -f "$sc" -o "$OUT/$name.bin" --type "$type" --platform windows --profile spirv \
        -i "$INC" --define THESEUS_X360
done
echo "=== Xbox 360 shaders in $OUT ==="
