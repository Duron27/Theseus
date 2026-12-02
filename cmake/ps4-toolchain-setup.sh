#!/bin/bash
# Downloads the OpenOrbis PS4 Toolchain (Linux release) and PacBrew PS4
# OpenOrbis portlibs (SDL2, SDL2_mixer, libmpv, ffmpeg, opus, libcurl, etc.)
# into local directories without needing root or Arch pacman.
#
#   cmake/ps4-toolchain-setup.sh <OO_PS4_TOOLCHAIN> <PS4_PORTLIBS>
set -eo pipefail

OO_DIR="${1:-${OO_PS4_TOOLCHAIN:-$HOME/cross/openorbis}}"
PORTLIBS_DIR="${2:-${PS4_PORTLIBS:-$HOME/cross/ps4-portlibs}}"

OO_VERSION="v0.5.4"
OO_TARBALL="toolchain-llvm-18.tar.gz"
OO_URL="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/${OO_VERSION}/${OO_TARBALL}"
PACBREW_BASE="https://pacman.mydedibox.fr/pacbrew/packages"

step() { echo; echo "=== $*"; }

# ── 1. OpenOrbis PS4 Toolchain ───────────────────────────────────────────
if [[ ! -f "$OO_DIR/link.x" || ! -x "$OO_DIR/bin/linux/create-fself" ]]; then
    step "OpenOrbis PS4 Toolchain ($OO_VERSION) -> $OO_DIR"
    mkdir -p "$OO_DIR"
    TMP_TAR="$(mktemp /tmp/openorbis-XXXXXX.tar.gz)"
    trap 'rm -f "$TMP_TAR"' EXIT
    curl -fsSL -o "$TMP_TAR" "$OO_URL"
    # The release archive may wrap files in a top-level OpenOrbis/ folder or
    # extract directly; normalize so link.x sits at $OO_DIR/link.x.
    TMP_EX="$(mktemp -d /tmp/openorbis-ex-XXXXXX)"
    trap 'rm -rf "$TMP_TAR" "$TMP_EX"' EXIT
    tar -xzf "$TMP_TAR" -C "$TMP_EX"
    LINK_X="$(find "$TMP_EX" -maxdepth 3 -name link.x -print -quit)"
    if [[ -z "$LINK_X" ]]; then
        echo "error: link.x not found inside $OO_TARBALL" >&2
        exit 1
    fi
    SRC_ROOT="$(dirname "$LINK_X")"
    cp -a "$SRC_ROOT"/. "$OO_DIR/"
    chmod +x "$OO_DIR"/bin/linux/* 2>/dev/null || true
    rm -rf "$TMP_TAR" "$TMP_EX"
    trap - EXIT
else
    echo "OpenOrbis PS4 Toolchain: already set up in $OO_DIR"
fi

# ── 1b. Fix musl vs FreeBSD/Orbis libkernel pthread ABI sizes ────────────
# OpenOrbis links pthread_* dynamically to PS4 libkernel.sprx (FreeBSD libthr
# ABI where attr/spinlock handles are 8-byte pointers and pthread_once_t is
# 16 bytes {int state; pthread_mutex_t mutex;}), but ships stock 4-byte musl
# typedefs in bits/alltypes.h, causing 4-byte stack buffer overflows on calls
# like pthread_mutexattr_init().
python3 - "$OO_DIR/include/bits/alltypes.h" "$OO_DIR/include/pthread.h" <<'PYEOF'
import sys

alltypes_path, pthread_path = sys.argv[1], sys.argv[2]

with open(alltypes_path, "r", encoding="utf-8") as f:
    at = f.read()

at_new = at
repls = [
    ("typedef int pthread_once_t;",
     "typedef struct { int __state; void *__mutex; } pthread_once_t;"),
    ("typedef int pthread_spinlock_t;",
     "typedef void *pthread_spinlock_t;"),
    ("typedef struct { unsigned __attr; } pthread_mutexattr_t;",
     "typedef struct { void *__attr; } pthread_mutexattr_t;"),
    ("typedef struct { unsigned __attr; } pthread_condattr_t;",
     "typedef struct { void *__attr; } pthread_condattr_t;"),
    ("typedef struct { unsigned __attr; } pthread_barrierattr_t;",
     "typedef struct { void *__attr; } pthread_barrierattr_t;"),
]
for old, new in repls:
    at_new = at_new.replace(old, new)

if at_new != at:
    with open(alltypes_path, "w", encoding="utf-8") as f:
        f.write(at_new)
    print(f"Patched Orbis libkernel pthread ABI types in {alltypes_path}")

with open(pthread_path, "r", encoding="utf-8") as f:
    pt = f.read()

pt_new = pt.replace("#define PTHREAD_ONCE_INIT 0\n", "#define PTHREAD_ONCE_INIT { 0, 0 }\n")
if pt_new != pt:
    with open(pthread_path, "w", encoding="utf-8") as f:
        f.write(pt_new)
    print(f"Patched PTHREAD_ONCE_INIT in {pthread_path}")
PYEOF

# ── 2. PacBrew PS4 OpenOrbis portlibs ────────────────────────────────────
# Extract the static libraries and headers directly from PacBrew's pacman
# repository (resolving transitive dependencies from pacbrew.db).
MARKER="$PORTLIBS_DIR/.ps4-portlibs-ready"
if [[ ! -f "$MARKER" ]]; then
    step "PacBrew PS4 OpenOrbis portlibs -> $PORTLIBS_DIR"
    mkdir -p "$PORTLIBS_DIR"
    python3 - "$PACBREW_BASE" "$PORTLIBS_DIR" <<'PYEOF'
import io
import os
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

base_url = sys.argv[1].rstrip("/")
dest_dir = sys.argv[2]

WANTED = [
    "ps4-openorbis-sdl2",
    "ps4-openorbis-sdl2_mixer",
    "ps4-openorbis-libmpv",
    "ps4-openorbis-ffmpeg",
    "ps4-openorbis-libopus",
    "ps4-openorbis-libcurl",
    "ps4-openorbis-mbedtls",
]

print(f"Fetching {base_url}/pacbrew.db ...")
with urllib.request.urlopen(f"{base_url}/pacbrew.db") as resp:
    db_bytes = resp.read()

pkgs = {}
with tarfile.open(fileobj=io.BytesIO(db_bytes), mode="r:*") as tf:
    for m in tf.getmembers():
        if not m.name.endswith("/desc"):
            continue
        txt = tf.extractfile(m).read().decode("utf-8", errors="replace")
        d = {}
        key = None
        for line in txt.splitlines():
            if line.startswith("%") and line.endswith("%"):
                key = line[1:-1]
                d[key] = []
            elif key and line.strip():
                d[key].append(line.strip())
        name = d.get("NAME", [""])[0]
        if name:
            pkgs[name] = {
                "filename": d.get("FILENAME", [""])[0],
                "depends": [dep.split(">")[0].split("<")[0].split("=")[0] for dep in d.get("DEPENDS", [])],
            }

# Resolve transitive dependencies (skip base toolchain packages since we use
# official OpenOrbis-PS4-Toolchain v0.5.4).
SKIP = {
    "ps4-openorbis-clang",
    "ps4-openorbis-headers",
    "ps4-openorbis-libcxx",
    "ps4-openorbis-musl",
    "ps4-openorbis-vars",
    "ps4-openorbis-pkg-config",
    "ps4-openorbis-create-fself",
    "ps4-openorbis-create-gp4",
    "ps4-openorbis-pkgtools",
    "ps4-openorbis-readoelf",
    "ps4-openorbis-orbis-lib-gen",
}

resolved = []
seen = set()
queue = list(WANTED)
while queue:
    p = queue.pop(0)
    if p in seen or p in SKIP:
        continue
    if p not in pkgs:
        print(f"warning: package {p} not found in pacbrew.db", file=sys.stderr)
        continue
    seen.add(p)
    resolved.append(p)
    for dep in pkgs[p]["depends"]:
        if dep.startswith("ps4-openorbis-") and dep not in seen and dep not in SKIP:
            queue.append(dep)

with tempfile.TemporaryDirectory(prefix="pacbrew-ps4-") as tmp:
    for p in sorted(resolved):
        fn = pkgs[p]["filename"]
        url = f"{base_url}/{fn}"
        arc = os.path.join(tmp, fn)
        print(f"  downloading {fn}")
        urllib.request.urlretrieve(url, arc)
        ex = os.path.join(tmp, "ex_" + p)
        os.makedirs(ex, exist_ok=True)
        subprocess.check_call(["tar", "-xf", arc, "-C", ex])
        # PacBrew packages unpack under opt/pacbrew/ps4/openorbis/usr/
        src_usr = os.path.join(ex, "opt", "pacbrew", "ps4", "openorbis", "usr")
        if os.path.isdir(src_usr):
            subprocess.check_call(["cp", "-a", f"{src_usr}/.", dest_dir])
        else:
            print(f"warning: unexpected layout in {fn}", file=sys.stderr)

# Rewrite prefix= in .pc files and *-config scripts so paths resolve against dest_dir.
for sub in ("lib/pkgconfig", "bin"):
    d = os.path.join(dest_dir, sub)
    if not os.path.isdir(d):
        continue
    for fn in os.listdir(d):
        if sub == "lib/pkgconfig" and not fn.endswith(".pc"):
            continue
        if sub == "bin" and not fn.endswith("-config"):
            continue
        path = os.path.join(d, fn)
        if not os.path.isfile(path):
            continue
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            txt = f.read()
        if "/opt/pacbrew/ps4/openorbis/usr" in txt:
            txt = txt.replace("/opt/pacbrew/ps4/openorbis/usr", dest_dir)
            with open(path, "w", encoding="utf-8") as f:
                f.write(txt)
PYEOF
    touch "$MARKER"
else
    echo "PacBrew PS4 portlibs: already set up in $PORTLIBS_DIR"
fi

# ── 3. OpenSSL 1.1 runtime for PkgTool.Core (.NET Core 3.1) ──────────────
# Modern distros (Fedora 36+, Ubuntu 22.04+, Debian 12+) ship only OpenSSL 3;
# OpenOrbis's bundled PkgTool.Core requires libssl.so.1.1 / libcrypto.so.1.1.
COMPAT_DIR="$OO_DIR/bin/linux/compat"
if ! ldconfig -p 2>/dev/null | grep -q 'libssl\.so\.1\.1' \
   && [[ ! -f "$COMPAT_DIR/libssl.so.1.1" || ! -f "$COMPAT_DIR/libcrypto.so.1.1" ]]; then
    step "OpenSSL 1.1.1w runtime libs for PkgTool.Core -> $COMPAT_DIR"
    OPENSSL_VER="1.1.1w"
    OPENSSL_URL="https://github.com/openssl/openssl/releases/download/OpenSSL_1_1_1w/openssl-${OPENSSL_VER}.tar.gz"
    TMP_SSL="$(mktemp -d /tmp/openssl11-XXXXXX)"
    trap 'rm -rf "$TMP_SSL"' EXIT
    curl -fsSL "$OPENSSL_URL" | tar -xz -C "$TMP_SSL"
    (
        cd "$TMP_SSL/openssl-${OPENSSL_VER}"
        ./config shared no-tests > /dev/null
        make -j"$(nproc)" build_libs > /dev/null
    )
    mkdir -p "$COMPAT_DIR"
    cp -a "$TMP_SSL/openssl-${OPENSSL_VER}"/libssl.so* "$TMP_SSL/openssl-${OPENSSL_VER}"/libcrypto.so* "$COMPAT_DIR/"
    rm -rf "$TMP_SSL"
    trap - EXIT
fi

echo "PS4 toolchain ready: $OO_DIR (portlibs: $PORTLIBS_DIR)"
