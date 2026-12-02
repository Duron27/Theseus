#!/bin/bash
# Packages a PS4 FSELF (eboot.bin) and optional asset directories into an
# installable fake PKG using the OpenOrbis PS4 Toolchain's create-gp4 and
# PkgTool.Core.
#
#   cmake/ps4-make-pkg.sh <stage_dir> <out_pkg> <title> <title_id> <content_id> [icon.png]
set -eo pipefail

STAGE_DIR="$1"
OUT_PKG="$2"
TITLE="$3"
TITLE_ID="$4"
CONTENT_ID="$5"
ICON_PNG="${6:-}"
VERSION="${PKG_VERSION:-1.00}"

OO_DIR="${OO_PS4_TOOLCHAIN:?OO_PS4_TOOLCHAIN must be set}"
MKGP4="$OO_DIR/bin/linux/create-gp4"
PKGTOOL="$OO_DIR/bin/linux/PkgTool.Core"
SAMPLE="$OO_DIR/samples/hello_world"

export OO_PS4_TOOLCHAIN="$OO_DIR"
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
if [[ -d "$OO_DIR/bin/linux/compat" ]]; then
    export LD_LIBRARY_PATH="$OO_DIR/bin/linux/compat${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

if [[ ! -f "$STAGE_DIR/eboot.bin" ]]; then
    echo "error: $STAGE_DIR/eboot.bin not found" >&2
    exit 1
fi

WORK="$(mktemp -d /tmp/ps4-pkg-XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

cp -a "$STAGE_DIR"/. "$WORK/"
mkdir -p "$WORK/sce_sys/about" "$WORK/sce_module"

cp -f "$SAMPLE/sce_sys/about/right.sprx" "$WORK/sce_sys/about/right.sprx"
cp -f "$SAMPLE/sce_module/libc.prx" "$WORK/sce_module/libc.prx"
cp -f "$SAMPLE/sce_module/libSceFios2.prx" "$WORK/sce_module/libSceFios2.prx"
if [[ -n "$ICON_PNG" && -f "$ICON_PNG" ]]; then
    cp -f "$ICON_PNG" "$WORK/sce_sys/icon0.png"
else
    cp -f "$SAMPLE/sce_sys/icon0.png" "$WORK/sce_sys/icon0.png"
fi

SFO="$WORK/sce_sys/param.sfo"
rm -f "$SFO"
"$PKGTOOL" sfo_new "$SFO"
"$PKGTOOL" sfo_setentry "$SFO" APP_TYPE --type Integer --maxsize 4 --value 1
"$PKGTOOL" sfo_setentry "$SFO" APP_VER --type Utf8 --maxsize 8 --value "$VERSION"
"$PKGTOOL" sfo_setentry "$SFO" ATTRIBUTE --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$SFO" CATEGORY --type Utf8 --maxsize 4 --value 'gd'
"$PKGTOOL" sfo_setentry "$SFO" CONTENT_ID --type Utf8 --maxsize 48 --value "$CONTENT_ID"
"$PKGTOOL" sfo_setentry "$SFO" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$SFO" SYSTEM_VER --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$SFO" TITLE --type Utf8 --maxsize 128 --value "$TITLE"
"$PKGTOOL" sfo_setentry "$SFO" TITLE_ID --type Utf8 --maxsize 12 --value "$TITLE_ID"
"$PKGTOOL" sfo_setentry "$SFO" VERSION --type Utf8 --maxsize 8 --value "$VERSION"

# Generate pkg.gp4 directly (OpenOrbis's create-gp4 splits filenames on spaces
# and hardcodes <rootdir> to sce_sys/sce_module/assets only).
python3 - "$WORK" "$WORK/pkg.gp4" "$CONTENT_ID" <<'PYEOF'
import datetime, os, sys
from xml.sax.saxutils import escape

root, out_gp4, content_id = sys.argv[1], sys.argv[2], sys.argv[3]
skip_ext = (".elf", ".oelf", ".gp4", ".pkg")

files = []
dir_tree = {}

for dirpath, dirnames, filenames in os.walk(root):
    dirnames.sort()
    filenames.sort()
    rel_dir = os.path.relpath(dirpath, root)
    for fn in filenames:
        if fn.endswith(skip_ext):
            continue
        rel = fn if rel_dir == "." else os.path.join(rel_dir, fn).replace("\\", "/")
        files.append(rel)
        if rel_dir != ".":
            cur = dir_tree
            for part in rel_dir.replace("\\", "/").split("/"):
                cur = cur.setdefault(part, {})

def emit_dirs(node, indent):
    lines = []
    for name in sorted(node):
        sub = node[name]
        ename = escape(name, {'"': "&quot;"})
        if sub:
            lines.append(f'{indent}<dir targ_name="{ename}">')
            lines.extend(emit_dirs(sub, indent + "\t"))
            lines.append(f'{indent}</dir>')
        else:
            lines.append(f'{indent}<dir targ_name="{ename}" />')
    return lines

ts = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
lines = [
    '<?xml version="1.0"?>',
    '<psproject xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" fmt="gp4" version="1000">',
    '\t<volume>',
    '\t\t<volume_type>pkg_ps4_app</volume_type>',
    '\t\t<volume_id>PS4VOLUME</volume_id>',
    f'\t\t<volume_ts>{ts}</volume_ts>',
    f'\t\t<package content_id="{escape(content_id)}" passcode="00000000000000000000000000000000"',
    '\t\t\tstorage_type="digital50" app_type="full" />',
    '\t\t<chunk_info chunk_count="1" scenario_count="1">',
    '\t\t\t<chunks>',
    '\t\t\t\t<chunk id="0" layer_no="0" label="Chunk #0" />',
    '\t\t\t</chunks>',
    '\t\t\t<scenarios default_id="0">',
    '\t\t\t\t<scenario id="0" type="sp" initial_chunk_count="1" label="Scenario #0">0</scenario>',
    '\t\t\t</scenarios>',
    '\t\t</chunk_info>',
    '\t</volume>',
    '\t<files img_no="0">',
]
for rel in sorted(files):
    erel = escape(rel, {'"': "&quot;"})
    lines.append(f'\t\t<file targ_path="{erel}" orig_path="{erel}" />')
lines.append('\t</files>')
lines.append('\t<rootdir>')
lines.extend(emit_dirs(dir_tree, '\t\t'))
lines.append('\t</rootdir>')
lines.append('</psproject>')

with open(out_gp4, "w", encoding="utf-8") as f:
    f.write("\n".join(lines) + "\n")
PYEOF

cd "$WORK"
"$PKGTOOL" pkg_build "$WORK/pkg.gp4" "$WORK"

mkdir -p "$(dirname "$OUT_PKG")"
mv -f "$WORK/${CONTENT_ID}.pkg" "$OUT_PKG"
ls -lh "$OUT_PKG"
