#!/bin/bash
# Builds the PS4 payloads the dev loop needs to install and launch a package
# from the PC:
#
#   elfldr.bin            John Törnblom's ELF loader (ps4-payload-dev/elfldr).
#                         Sent once per console boot to GoldHEN's BinLoader
#                         (9090); it then accepts ELF payloads on 9021 and runs
#                         each in its own process.
#   ps4_launcher_daemon.elf  tools/mcp/ps4_launcher_daemon.c: sent to elfldr
#                         (9021), listens on 9099 for LAUNCH/KILL/STATUS.
#
# Both build with the PS4 payload SDK (ps4-payload-dev/sdk), downloaded as its
# release zip. tools/ps4_cycle.py sends them.
#
#   cmake/ps4-payloads.sh <out_dir>
#
# Env:
#   CROSS_DIR            Base cross dir (default ~/cross)
#   PS4_PAYLOAD_SDK      SDK install (default $CROSS_DIR/ps4-payload-sdk;
#                        downloaded when missing)
#   PS4_PAYLOAD_SDK_TAG  SDK release (default v0.9)
#   PS4_ELFLDR_TAG       elfldr tag (default v0.7)
#
# Needs: git, curl, unzip, python3, and an LLVM 15-21 llvm-config
# (Fedora: llvm18-devel gives llvm-config-18) with its clang and lld.
set -eo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?usage: ps4-payloads.sh <out_dir>}"
CROSS="${CROSS_DIR:-$HOME/cross}"
SDK="${PS4_PAYLOAD_SDK:-$CROSS/ps4-payload-sdk}"
SDK_TAG="${PS4_PAYLOAD_SDK_TAG:-v0.9}"
ELFLDR_TAG="${PS4_ELFLDR_TAG:-v0.7}"
ELFLDR_SRC="$CROSS/ps4-elfldr-$ELFLDR_TAG"

step() { echo; echo "=== $*"; }
mkdir -p "$OUT" "$CROSS/dl"

# --- SDK -------------------------------------------------------------------
if [[ ! -x "$SDK/bin/orbis-clang" ]]; then
    zip="$CROSS/dl/ps4-payload-sdk-$SDK_TAG.zip"
    if [[ ! -f "$zip" ]]; then
        step "Downloading ps4-payload-sdk $SDK_TAG"
        curl -fL -o "$zip.part" \
            "https://github.com/ps4-payload-dev/sdk/releases/download/$SDK_TAG/ps4-payload-sdk.zip"
        mv "$zip.part" "$zip"
    fi
    step "Unpacking ps4-payload-sdk -> $SDK"
    tmp="$(mktemp -d "$CROSS/dl/sdk-XXXXXX")"
    unzip -q "$zip" -d "$tmp"          # unzip keeps the tools' execute bits
    rm -rf "$SDK"
    mv "$tmp/ps4-payload-sdk" "$SDK"
    rmdir "$tmp"
fi
export PS4_PAYLOAD_SDK="$SDK"
if ! "$SDK/bin/orbis-llvm-config" --bindir >/dev/null 2>&1; then
    echo "error: no llvm-config 15-21 found (Fedora: dnf install llvm18-devel)" >&2
    exit 1
fi

# elfldr's Makefile embeds its stage ELFs with `xxd -i`; supply one when the
# host has none (vim-common), byte for byte the same C output.
SHIM="$CROSS/dl/shim"
if ! command -v xxd >/dev/null; then
    mkdir -p "$SHIM"
    cat > "$SHIM/xxd" <<'PY'
#!/usr/bin/env python3
# Minimal `xxd -i <file>` for elfldr's build.
import re, sys
args = [a for a in sys.argv[1:] if a != "-i"]
if len(sys.argv) < 3 or "-i" not in sys.argv or len(args) != 1:
    sys.exit("xxd shim: only `xxd -i <file>` is supported")
path = args[0]
data = open(path, "rb").read()
name = re.sub(r"[^0-9A-Za-z_]", "_", path)
if name[0].isdigit():
    name = "__" + name
out = [f"unsigned char {name}[] = {{"]
for i in range(0, len(data), 12):
    chunk = ", ".join(f"0x{b:02x}" for b in data[i:i + 12])
    out.append("  " + chunk + ("," if i + 12 < len(data) else ""))
out.append("};")
out.append(f"unsigned int {name}_len = {len(data)};")
sys.stdout.write("\n".join(out) + "\n")
PY
    chmod +x "$SHIM/xxd"
    export PATH="$SHIM:$PATH"
fi

# --- elfldr ----------------------------------------------------------------
if [[ ! -d "$ELFLDR_SRC/.git" ]]; then
    step "Cloning elfldr $ELFLDR_TAG"
    git clone -q --depth 1 -b "$ELFLDR_TAG" https://github.com/ps4-payload-dev/elfldr.git "$ELFLDR_SRC"
fi
step "Building elfldr.bin"
make -C "$ELFLDR_SRC" -j1
cp -f "$ELFLDR_SRC/elfldr.bin" "$OUT/elfldr.bin"

# --- launcher daemon -------------------------------------------------------
step "Building ps4_launcher_daemon.elf"
"$SDK/bin/orbis-clang" -O2 -Wall -fPIC \
    "$ROOT/tools/mcp/ps4_launcher_daemon.c" \
    -lSceSystemService -lSceUserService \
    -o "$OUT/ps4_launcher_daemon.elf"

ls -la "$OUT/elfldr.bin" "$OUT/ps4_launcher_daemon.elf"
