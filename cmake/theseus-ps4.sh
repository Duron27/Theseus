#!/bin/bash
# Builds Theseus (the UIX desktop front end) for PlayStation 4 from Linux
# using the OpenOrbis PS4 Toolchain, PacBrew PS4 portlibs, and
# PS4-OpenGNM/vulkan-ps4.
#
#   cmake/theseus-ps4.sh  -> $BUILDS_ROOT/desktop-ps4/eboot.bin
set -eo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [[ -n "$THESEUS_DIR" ]]; then TH="$THESEUS_DIR"
elif [[ -d "$ROOT/theseus/desktop" ]]; then TH="$ROOT"
else TH="$ROOT/Theseus"; fi

CROSS="${CROSS_DIR:-$HOME/cross}"
OO_DIR="${OO_PS4_TOOLCHAIN:-$CROSS/openorbis}"
PORTLIBS="${PS4_PORTLIBS:-$CROSS/ps4-portlibs}"
VK_DIR="${PS4_VULKAN_DIR:-$CROSS/vulkan-ps4}"
JOBS="${JOBS:-$(nproc)}"

export OO_PS4_TOOLCHAIN="$OO_DIR"
export PS4_PORTLIBS="$PORTLIBS"
export PS4_VULKAN_DIR="$VK_DIR"

"$ROOT/cmake/ps4-build-bgfx.sh" "$TH"

rm -f "${BUILDS_ROOT:-$HOME/builds/theseus}/desktop-ps4/eboot.bin"
make -C "$TH/build" desktop-ps4 -j"$JOBS" \
    OO_PS4_TOOLCHAIN="$OO_DIR" \
    PS4_PORTLIBS="$PORTLIBS" \
    PS4_VULKAN_DIR="$VK_DIR" \
    ${PS4_LIBSMB2_DIR:+PS4_LIBSMB2_DIR="$PS4_LIBSMB2_DIR"} \
    ${PS4_XBOXRECOMP_SRC:+PS4_XBOXRECOMP_SRC="$PS4_XBOXRECOMP_SRC"} \
    ${BUILDS_ROOT:+BUILDS_ROOT="$BUILDS_ROOT"}
ls -lh "${BUILDS_ROOT:-$HOME/builds/theseus}/desktop-ps4/eboot.bin"
