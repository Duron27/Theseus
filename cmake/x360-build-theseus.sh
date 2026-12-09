#!/bin/bash
# Builds Theseus for the Xbox 360 (xenosworks xsdk, powerpc-xsdk-elf) into a XEX.
#
#   cmake/x360-build-theseus.sh <theseus-allinone> [srcs-list]
#
# Needs cmake/x360-build-bgfx.sh first (bx/bimg/bgfx + the staged bx headers),
# and the console libraries in XENON_PREFIX (SDL2 over SDL3-xenon, freetype,
# libpng, zlib), which the allinone build (-DBUILD_360=ON) makes.
#
# Output: <th>/build/x360/theseus.elf and theseus.xex
set -eo pipefail

TH="$(cd "$1" && pwd)"
SRCLIST="${2:-$TH/cmake/x360-sources.txt}"
OMX="${OPENMW_XENON:-$HOME/AndroidStudioProjects/openmw-xenon}"
XW="${XENOSWORKS_DIR:-$OMX/sources/xenosworks}"
PFX="${XENON_PREFIX:-$OMX/build/xenon-prefix}"
XSDK_TOOLCHAIN="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}"
JOBS="${JOBS:-$(nproc)}"

T="$TH/theseus"
XSDK="$XW/xsdk"
V4X="$XW/vulkan4xenon"
BGFXOUT="$T/third-party/bgfx/.build/xbox360_xsdk"
OUT="$TH/build/x360"
OBJ="$OUT/obj"
CXX="$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-g++"
OBJDUMP="$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-objdump"

for f in "$CXX" "$XSDK/build/libxsdk.a" "$V4X/build/libvulkan4xenon.a" "$PFX/lib/libSDL2.a" \
         "$BGFXOUT/bin/libbgfxRelease.a" "$SRCLIST"; do
    [[ -e "$f" ]] || { echo "x360-build-theseus: missing $f" >&2; exit 1; }
done
mkdir -p "$OBJ"

CXXFLAGS=(
    -mcpu=cell -fno-pic
    -std=gnu++17 -O2 -DNDEBUG
    -ffunction-sections -fdata-sections
    -fpermissive -fms-extensions
    -D__XSDK__ -DTHESEUS_USE_BGFX=1
    -Dfseeko64=fseeko -Dftello64=ftello
    -I"$XSDK/include"
    -I"$PFX/include" -I"$PFX/include/SDL2" -I"$PFX/include/freetype2"
    -I"$V4X/include"
    -I"$T/desktop" -I"$T/desktop/imgui" -I"$T/shared" -I"$T/engine" -I"$T/render"
    -I"$BGFXOUT/include"
    -I"$T/third-party/bgfx/include" -I"$T/third-party/bimg/include"
    -I"$TH/build/x360-compat"
    -w
)

echo "=== Theseus (Xbox 360): compiling ==="
LIST="$OBJ/jobs.txt"; : > "$LIST"; OBJS=()
while read -r src; do
    [[ -z "$src" || "$src" == \#* ]] && continue
    [[ "$src" == /* ]] || src="$T/$src"
    o="$OBJ/$(echo "${src#$T/}" | sed 's#/#_#g; s#\.cpp$#.o#')"
    printf '%s\t%s\n' "$src" "$o" >> "$LIST"
    OBJS+=("$o")
done < "$SRCLIST"

python3 - "$JOBS" "$LIST" "$OBJ" "$CXX" "${CXXFLAGS[@]}" <<'PYEOF'
import concurrent.futures, os, subprocess, sys
jobs, lst, objdir, cmd = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4:]
pairs = []
for line in open(lst):
    src, obj = line.rstrip("\n").split("\t")
    d = obj[:-2] + ".d"
    stale = not os.path.exists(obj)
    if not stale and os.path.exists(d):
        t = os.path.getmtime(obj)
        deps = open(d).read().replace("\\\n", " ").split(":", 1)[-1].split()
        stale = any(os.path.exists(x) and os.path.getmtime(x) > t for x in deps)
    elif not stale:
        stale = os.path.getmtime(src) > os.path.getmtime(obj)
    if stale:
        pairs.append((src, obj))
failed = []
def one(p):
    r = subprocess.run(cmd + ["-MMD", "-c", p[0], "-o", p[1]], capture_output=True, text=True)
    if r.returncode:
        failed.append(p[0])
        sys.stderr.write(f"--- {p[0]}\n{r.stderr[-4000:]}\n")
with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
    list(ex.map(one, pairs))
print(f"compiled {len(pairs) - len(failed)}/{len(pairs)} (of {sum(1 for _ in open(lst))})")
if failed:
    print("FAILED:\n  " + "\n  ".join(failed))
    sys.exit(1)
PYEOF

echo "=== Theseus (Xbox 360): linking ==="
"$CXX" -mcpu=cell -fno-pic -static -nostdlib -T "$XSDK/src/xsdk.ld" -Wl,--gc-sections \
    -Wl,-Map,"$OUT/theseus.map" \
    "${OBJS[@]}" -o "$OUT/theseus.elf" \
    -Wl,--start-group \
    "$BGFXOUT/bin/libbgfxRelease.a" "$BGFXOUT/bin/libbimgRelease.a" "$BGFXOUT/bin/libbxRelease.a" \
    "$V4X/build/libvulkan4xenon.a" \
    -L"$PFX/lib" -lSDL2 -lSDL3 -lfreetype -lpng -lz \
    -lstdc++ "$XSDK/build/libxsdk.a" -lc -lm -lgcc \
    -Wl,--end-group > "$OUT/link.log" 2>&1 \
    || { head -100 "$OUT/link.log"; echo "link failed, see $OUT/link.log" >&2; exit 1; }
cat "$OUT/link.log"

echo "=== Theseus (Xbox 360): packing XEX ==="
"$OBJDUMP" -d "$OUT/theseus.elf" | python3 "$XSDK/tools/xenia_scan.py" 2>&1 | tail -1 || true
python3 "$XSDK/tools/elf2xex.py" --title-id 0x54485345 --title-name "Theseus" \
    "$OUT/theseus.elf" "$OUT/theseus.xex"
ls -lh "$OUT/theseus.elf" "$OUT/theseus.xex"
