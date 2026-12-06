#!/bin/bash
# libsmb2 (github.com/sahlberg/libsmb2, LGPL-2.1) for the PS4, so Theseus and
# xbeloader read games straight off an SMB share (xboxrecomp
# src/platform/host_smb.c): there is no desktop on the console to mount one.
#
#   cmake/ps4-libsmb2.sh <install prefix>
# Env: CROSS_DIR, OO_PS4_TOOLCHAIN, PS4_PORTLIBS. Rebuilt only when the pinned
# commit or the patch changes.
set -eo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="$1"
CROSS="${CROSS_DIR:-$HOME/cross}"
SRC="$CROSS/src/libsmb2"
REV=e839cf013fdb4ddd592cb6f911ed088029bd66bb
PATCH="$ROOT/cmake/patches/libsmb2-ps4.patch"
STAMP="$PREFIX/.built-$REV-$(sha1sum "$PATCH" | cut -c1-12)"

[[ -f "$STAMP" && -f "$PREFIX/lib/libsmb2.a" ]] && exit 0

if [[ ! -d "$SRC/.git" ]]; then
    mkdir -p "$(dirname "$SRC")"
    git clone -q https://github.com/sahlberg/libsmb2.git "$SRC"
fi
git -C "$SRC" fetch -q origin "$REV" 2>/dev/null || git -C "$SRC" fetch -q origin
git -C "$SRC" checkout -q -f "$REV"
# Its PS4 branch sets CMAKE_C_FLAGS outright (PacBrew's wrapper adds the PS4
# flags itself), dropping our toolchain's; and it calls glibc's __bswap_NN.
git -C "$SRC" apply "$PATCH"

rm -rf "$SRC/build-ps4" "$PREFIX"
cmake -S "$SRC" -B "$SRC/build-ps4" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/ps4-openorbis.cmake" \
    -DOO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-$CROSS/openorbis}" \
    -DPS4_PORTLIBS="${PS4_PORTLIBS:-$CROSS/ps4-portlibs}" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DENABLE_EXAMPLES=OFF -DENABLE_UTILS=OFF -DENABLE_LIBKRB5=OFF -DENABLE_GSSAPI=OFF \
    -DENABLE_LIBDCERPC=OFF -DENABLE_LIBQUIC=OFF -DENABLE_RDMA=OFF -DBUILD_TESTING=OFF \
    -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$SRC/build-ps4"
cmake --install "$SRC/build-ps4"
touch "$STAMP"
