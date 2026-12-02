#!/bin/bash
# The Windows NV2A Vulkan back end's dependencies, into ~/cross (CROSS_DIR):
#   vulkan-win64/  the Vulkan headers (from this Linux host's /usr/include) and
#                  vulkan-1.lib, an import library for vulkan-1.dll made from them
#   glslang-win64/ glslang (KhronosGroup, tag below) built with clang-cl, /MT,
#                  without the SPIRV-Tools optimizer
# Then cmake/build-windows.sh xbeloader picks them up.
set -eo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CROSS="${CROSS_DIR:-$HOME/cross}"
GLSLANG_TAG=16.2.0
mkdir -p "$CROSS/src" "$CROSS/vulkan-win64/lib" "$CROSS/vulkan-win64/include"

cp -r /usr/include/vulkan /usr/include/vk_video "$CROSS/vulkan-win64/include/"
{ echo "LIBRARY vulkan-1.dll"; echo "EXPORTS"
  grep -ohE 'VKAPI_ATTR [A-Za-z0-9_]+ VKAPI_CALL vk[A-Za-z0-9]+' \
      /usr/include/vulkan/vulkan_core.h /usr/include/vulkan/vulkan_win32.h | awk '{print "    "$4}' | sort -u
} > "$CROSS/vulkan-win64/vulkan-1.def"
llvm-dlltool -m i386:x86-64 -d "$CROSS/vulkan-win64/vulkan-1.def" -l "$CROSS/vulkan-win64/lib/vulkan-1.lib"

if [[ ! -f "$CROSS/glslang-win64/lib/glslang.lib" ]]; then
    cd "$CROSS/src"
    [[ -d glslang-$GLSLANG_TAG ]] || curl -fsSL "https://github.com/KhronosGroup/glslang/archive/refs/tags/$GLSLANG_TAG.tar.gz" | tar xz
    cmake -S "glslang-$GLSLANG_TAG" -B glslang-build-win64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/windows-clang-cl.cmake" -DCMAKE_INSTALL_PREFIX="$CROSS/glslang-win64" \
        -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=ON -DENABLE_GLSLANG_BINARIES=OFF \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_HLSL=OFF
    cmake --build glslang-build-win64 -j"$(nproc)"
    cmake --install glslang-build-win64
fi
echo "Vulkan deps in $CROSS/vulkan-win64 and $CROSS/glslang-win64"
