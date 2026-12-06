#!/bin/bash
# Clones and builds the PS4 Vulkan 1.0 stack (PS4-OpenGNM/vulkan-ps4 +
# opengnm + opengnm-psbc + Vulkan-Headers + SPIRV-Headers) and KhronosGroup
# glslang for PlayStation 4 (OpenOrbis toolchain).
#
#   cmake/ps4-vulkan-deps.sh <PS4_VK_DIR>
#
# Env:
#   OO_PS4_TOOLCHAIN   OpenOrbis PS4 Toolchain root (required)
#   PS4_PORTLIBS       PacBrew PS4 portlibs prefix (required for glslang toolchain)
#   CROSS_DIR          Base cross dir (default ~/cross)
#   JOBS               Parallel jobs (default nproc)
#   PS4_FORKS_OWNER    GitHub owner of the opengnm, opengnm-psbc and vulkan-ps4
#                      forks (default Duron27; PS4-OpenGNM for upstream)
#   PS4_FORKS_BRANCH   Their branch (default ps4-work). The driver's ps4-work
#                      needs the matching opengnm-psbc API (vertex_attribs,
#                      address32_hi): the three must come from the same set.
set -eo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CROSS="${CROSS_DIR:-$HOME/cross}"
OO_DIR="${OO_PS4_TOOLCHAIN:-$CROSS/openorbis}"
PORTLIBS="${PS4_PORTLIBS:-$CROSS/ps4-portlibs}"
VK_DIR="${1:-$CROSS/vulkan-ps4}"
JOBS="${JOBS:-$(nproc)}"
FORKS_OWNER="${PS4_FORKS_OWNER:-Duron27}"
FORKS_BRANCH="${PS4_FORKS_BRANCH:-ps4-work}"
GLSLANG_TAG=16.2.0

export OO_PS4_TOOLCHAIN="$OO_DIR"
export PS4_PORTLIBS="$PORTLIBS"

step() { echo; echo "=== $*"; }

mkdir -p "$VK_DIR"

clone_repo() {
    local url="$1" dir="$2" branch="${3:-}"
    if [[ ! -d "$dir/.git" ]]; then
        step "Cloning $url ${branch:+($branch) }-> $dir"
        git clone --depth 1 ${branch:+-b "$branch"} "$url" "$dir"
    fi
}

# Sibling layout expected by PS4-OpenGNM/vulkan-ps4/Makefile.orbis:
#   $VK_DIR/{opengnm,opengnm-psbc,vulkan-ps4,Vulkan-Headers,SPIRV-Headers}
clone_repo "https://github.com/KhronosGroup/Vulkan-Headers.git" "$VK_DIR/Vulkan-Headers"
clone_repo "https://github.com/KhronosGroup/SPIRV-Headers.git"  "$VK_DIR/SPIRV-Headers"
if [[ "$FORKS_OWNER" == "PS4-OpenGNM" && -z "${PS4_FORKS_BRANCH:-}" ]]; then
    FORKS_BRANCH=""   # upstream: default branches
fi
clone_repo "https://github.com/$FORKS_OWNER/opengnm.git"      "$VK_DIR/opengnm"      "$FORKS_BRANCH"
clone_repo "https://github.com/$FORKS_OWNER/opengnm-psbc.git" "$VK_DIR/opengnm-psbc" "$FORKS_BRANCH"
clone_repo "https://github.com/$FORKS_OWNER/vulkan-ps4.git"   "$VK_DIR/vulkan-ps4"   "$FORKS_BRANCH"

# 1. opengnm (Orbis firmware backend -> libopengnm.a)
# Its `lib` rule recompiles every file each time (and a new .a relinks the
# loader), so it runs only when a source or header is newer than the library.
if [[ ! -f "$VK_DIR/opengnm/libopengnm.a" ]] || \
   [[ -n "$(find "$VK_DIR/opengnm/src" "$VK_DIR/opengnm/include" \( -name '*.c' -o -name '*.h' \) \
            -newer "$VK_DIR/opengnm/libopengnm.a" -print -quit)" ]]; then
    step "Building opengnm (Orbis)"
    [[ -f "$VK_DIR/opengnm/config.mak" ]] || cp "$VK_DIR/opengnm/config.orbis.mak" "$VK_DIR/opengnm/config.mak"
    make -C "$VK_DIR/opengnm" -j"$JOBS" CC=clang AR=llvm-ar LD=ld.lld lib
fi

# 2. opengnm-psbc (SPIR-V -> GCN runtime compiler -> libpsbc.orbis.a)
if [[ ! -f "$VK_DIR/opengnm-psbc/libpsbc.orbis.a" ]]; then
    step "Building opengnm-psbc (Orbis)"
    (
        cd "$VK_DIR/opengnm-psbc"
        # Generate Mesa headers/tables omitted from opengnm-psbc's Makefile GENERATED list.
        [[ -s src/util/format/u_format_gen.h ]] || \
            python3 src/util/format/u_format_table.py src/util/format/u_format.yaml --enums > src/util/format/u_format_gen.h
        [[ -s src/util/format/u_format_pack.h ]] || \
            python3 src/util/format/u_format_table.py src/util/format/u_format.yaml --header > src/util/format/u_format_pack.h
        [[ -s src/util/format/u_format_table.c ]] || \
            python3 src/util/format/u_format_table.py src/util/format/u_format.yaml > src/util/format/u_format_table.c
        [[ -s src/util/format_srgb.c ]] || \
            python3 src/util/format_srgb.py > src/util/format_srgb.c
        [[ -s src/util/shader_stats.h ]] || \
            python3 src/util/process_shader_stats.py src/util/shader_stats.rnc src/util/shader_stats.xml > src/util/shader_stats.h
        [[ -s src/compiler/builtin_types.h ]] || \
            python3 src/compiler/builtin_types_h.py src/compiler/builtin_types.h
        [[ -s src/compiler/builtin_types.c ]] || \
            python3 src/compiler/builtin_types_c.py src/compiler/builtin_types.c
        [[ -s src/amd/common/gfx10_format_table.c ]] || \
            python3 src/amd/common/gfx10_format_table.py src/util/format/u_format.yaml \
                src/amd/registers/gfx10-rsrc.json src/amd/registers/gfx11-rsrc.json > src/amd/common/gfx10_format_table.c
        [[ -s src/amd/common/amd_cp_packets_gfx11.h ]] || \
            python3 src/amd/packets/parse_cp_pm4_table_data_json.py \
                src/amd/packets/cp_pm4_table_data_gfx11.json src/amd/packets/pm4_it_opcodes_gfx11.h \
                src/amd/packets/cp_pm4_table_data_gfx12.json src/amd/packets/pm4_it_opcodes_gfx12.h \
                gfx11 packets_h > src/amd/common/amd_cp_packets_gfx11.h
        [[ -s src/amd/common/amd_cp_packets_gfx12.h ]] || \
            python3 src/amd/packets/parse_cp_pm4_table_data_json.py \
                src/amd/packets/cp_pm4_table_data_gfx11.json src/amd/packets/pm4_it_opcodes_gfx11.h \
                src/amd/packets/cp_pm4_table_data_gfx12.json src/amd/packets/pm4_it_opcodes_gfx12.h \
                gfx12 packets_h > src/amd/common/amd_cp_packets_gfx12.h
        [[ -s src/vulkan/util/vk_enum_defines.h ]] || \
            python3 src/vulkan/util/gen_enum_to_str.py --xml ../Vulkan-Headers/registry/vk.xml \
                --out-c src/vulkan/util/vk_enum_to_str.c \
                --out-h src/vulkan/util/vk_enum_to_str.h \
                --out-d src/vulkan/util/vk_enum_defines.h --beta false
        [[ -s src/vulkan/util/vk_struct_type_cast.h ]] || \
            python3 src/vulkan/util/vk_struct_type_cast_gen.py --xml ../Vulkan-Headers/registry/vk.xml \
                --out src/vulkan/util/vk_struct_type_cast.h --beta false
        # Clang 19+ rejects passing const struct radv_compiler_info** where * is expected.
        sed -i 's/radv_get_inst_pref_size(&device->compiler_info/radv_get_inst_pref_size(device->compiler_info/g' \
            src/amd/vulkan/radv_shader.c
    )
    make -C "$VK_DIR/opengnm-psbc" -f Makefile.orbis -j"$JOBS"
else
    # Already set up: still run the incremental make so source changes build.
    make -C "$VK_DIR/opengnm-psbc" -f Makefile.orbis -j"$JOBS"
fi

# 3. vulkan-ps4 (Vulkan 1.0 ICD -> libvulkan_ps4.a + mesa_stubs.orbis.o)
# Patch vulkan-ps4 so its internal allocations (PM4 command buffers, compiled
# shaders, fetch shaders, embedded clear PS) come from GPU-accessible WB_ONION
# direct memory rather than OpenOrbis musl CPU-only malloc heap (which triggers
# GPU CPF/SQ Unmapped Page Protection Faults on real PS4 hardware).
python3 - "$VK_DIR/vulkan-ps4/src/vk_ps4_entry.c" "$VK_DIR/vulkan-ps4/src/vk_ps4_device.c" <<'PYEOF'
import sys

entry_path, dev_path = sys.argv[1], sys.argv[2]

with open(entry_path, "r", encoding="utf-8") as f:
    txt = f.read()

MARKER = "VK_PS4_ORBIS_ONION_POOL"
if MARKER not in txt:
    old_alloc = '''void *vk_ps4_alloc(const VkAllocationCallbacks *alloc, size_t size, size_t alignment) {
    if (alloc && alloc->pfnAllocation) {
        return alloc->pfnAllocation(alloc->pUserData, size, alignment, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
    }
    /* Default: aligned alloc */
#if defined(_MSC_VER)
    if (alignment <= sizeof(void *)) {
        return malloc(size);
    }
    return _aligned_malloc(size, alignment);
#elif defined(__ORBIS__) || defined(__PS4__)
    /* PS4 FreeBSD-based kernel doesn't expose posix_memalign.
     * Always over-allocate and align manually, storing the raw
     * pointer immediately before the aligned address so vk_ps4_free
     * can recover it. This ensures a consistent free path regardless
     * of alignment size. */
    if (alignment < sizeof(void *)) {
        alignment = sizeof(void *);
    }
    void *raw = malloc(size + alignment + sizeof(void *));
    if (!raw) return NULL;
    uintptr_t addr = ((uintptr_t)raw + sizeof(void *) + alignment - 1) & ~(uintptr_t)(alignment - 1);
    ((void **)addr)[-1] = raw;
    return (void *)addr;
#else
    if (alignment <= sizeof(void *)) {
        return malloc(size);
    }
    void *ptr = NULL;
    if (posix_memalign(&ptr, alignment, size) != 0) {
        return NULL;
    }
    return ptr;
#endif
}

void *vk_ps4_alloc_zero(const VkAllocationCallbacks *alloc, size_t size, size_t alignment) {
    void *ptr = vk_ps4_alloc(alloc, size, alignment);
    if (ptr) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void vk_ps4_free(const VkAllocationCallbacks *alloc, void *ptr) {
    if (!ptr) {
        return;
    }
    if (alloc && alloc->pfnFree) {
        alloc->pfnFree(alloc->pUserData, ptr);
        return;
    }
#if defined(_MSC_VER)
    _aligned_free(ptr);
#elif defined(__ORBIS__) || defined(__PS4__)
    /* Recover the original malloc pointer stored before the aligned address. */
    free(((void **)ptr)[-1]);
#else
    free(ptr);
#endif
}'''

    new_alloc = '''#if defined(__ORBIS__) || defined(__PS4__)
#include <pthread.h>
#define VK_PS4_ORBIS_ONION_POOL 1
#define VK_PS4_ONION_POOL_BYTES (64ULL * 1024ULL * 1024ULL)

typedef struct VkPs4OnionBlock {
    size_t size; /* total block bytes including header & padding */
    int used;
    struct VkPs4OnionBlock *prev;
    struct VkPs4OnionBlock *next;
} VkPs4OnionBlock;

static pthread_mutex_t g_onion_mtx = PTHREAD_MUTEX_INITIALIZER;
static GnmDirectMemory g_onion_mem;
static uint8_t *g_onion_base = NULL;
static size_t g_onion_size = 0;
static VkPs4OnionBlock *g_onion_head = NULL;

static void vk_ps4_onion_init_locked(void) {
    if (g_onion_base) return;
    GnmError err = sceGnmDirectMemoryAllocate(
        &g_onion_mem, VK_PS4_ONION_POOL_BYTES, 64 * 1024,
        0 /* WB_ONION */, GNM_PROT_CPU_GPU_RW
    );
    if (err != GNM_ERROR_OK || !g_onion_mem.mapped) {
        vk_ps4_log("onion_pool: DirectMemoryAllocate FAILED: %d", (int)err);
        return;
    }
    g_onion_base = (uint8_t *)g_onion_mem.mapped;
    g_onion_size = (size_t)g_onion_mem.size;
    g_onion_head = (VkPs4OnionBlock *)g_onion_base;
    g_onion_head->size = g_onion_size;
    g_onion_head->used = 0;
    g_onion_head->prev = NULL;
    g_onion_head->next = NULL;
    vk_ps4_log("onion_pool: allocated %llu bytes at %p",
               (unsigned long long)g_onion_size, (void *)g_onion_base);
}

static void *vk_ps4_onion_alloc(size_t size, size_t alignment) {
    if (size == 0) size = 1;
    if (alignment < 256) alignment = 256;
    if ((alignment & (alignment - 1)) != 0) {
        size_t a = 256;
        while (a < alignment) a <<= 1;
        alignment = a;
    }
    pthread_mutex_lock(&g_onion_mtx);
    vk_ps4_onion_init_locked();
    if (!g_onion_head) {
        pthread_mutex_unlock(&g_onion_mtx);
        return NULL;
    }
    for (VkPs4OnionBlock *b = g_onion_head; b; b = b->next) {
        if (b->used) continue;
        uintptr_t blk_start = (uintptr_t)b;
        uintptr_t payload = (blk_start + sizeof(VkPs4OnionBlock) + sizeof(void *) + alignment - 1)
                            & ~(uintptr_t)(alignment - 1);
        size_t needed = (size_t)((payload - blk_start) + size);
        needed = (needed + 255u) & ~(size_t)255u;
        if (b->size < needed) continue;
        size_t rem = b->size - needed;
        if (rem >= 512) {
            VkPs4OnionBlock *nb = (VkPs4OnionBlock *)((uint8_t *)b + needed);
            nb->size = rem;
            nb->used = 0;
            nb->prev = b;
            nb->next = b->next;
            if (nb->next) nb->next->prev = nb;
            b->next = nb;
            b->size = needed;
        }
        b->used = 1;
        ((VkPs4OnionBlock **)payload)[-1] = b;
        pthread_mutex_unlock(&g_onion_mtx);
        return (void *)payload;
    }
    pthread_mutex_unlock(&g_onion_mtx);
    vk_ps4_log("onion_pool: OOM for size=%zu align=%zu", size, alignment);
    return NULL;
}

static int vk_ps4_onion_free(void *ptr) {
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t base = (uintptr_t)g_onion_base;
    if (!base || p < base || p >= base + g_onion_size) return 0;
    pthread_mutex_lock(&g_onion_mtx);
    VkPs4OnionBlock *b = ((VkPs4OnionBlock **)ptr)[-1];
    b->used = 0;
    if (b->next && !b->next->used) {
        VkPs4OnionBlock *n = b->next;
        b->size += n->size;
        b->next = n->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && !b->prev->used) {
        VkPs4OnionBlock *pr = b->prev;
        pr->size += b->size;
        pr->next = b->next;
        if (pr->next) pr->next->prev = pr;
    }
    pthread_mutex_unlock(&g_onion_mtx);
    return 1;
}
#endif

void *vk_ps4_alloc(const VkAllocationCallbacks *alloc, size_t size, size_t alignment) {
#if defined(__ORBIS__) || defined(__PS4__)
    (void)alloc;
    void *gpu_ptr = vk_ps4_onion_alloc(size, alignment);
    if (gpu_ptr) return gpu_ptr;
    if (alignment < sizeof(void *)) alignment = sizeof(void *);
    void *raw = malloc(size + alignment + sizeof(void *));
    if (!raw) return NULL;
    uintptr_t addr = ((uintptr_t)raw + sizeof(void *) + alignment - 1) & ~(uintptr_t)(alignment - 1);
    ((void **)addr)[-1] = raw;
    return (void *)addr;
#else
    if (alloc && alloc->pfnAllocation) {
        return alloc->pfnAllocation(alloc->pUserData, size, alignment, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
    }
#if defined(_MSC_VER)
    if (alignment <= sizeof(void *)) {
        return malloc(size);
    }
    return _aligned_malloc(size, alignment);
#else
    if (alignment <= sizeof(void *)) {
        return malloc(size);
    }
    void *ptr = NULL;
    if (posix_memalign(&ptr, alignment, size) != 0) {
        return NULL;
    }
    return ptr;
#endif
#endif
}

void *vk_ps4_alloc_zero(const VkAllocationCallbacks *alloc, size_t size, size_t alignment) {
    void *ptr = vk_ps4_alloc(alloc, size, alignment);
    if (ptr) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void vk_ps4_free(const VkAllocationCallbacks *alloc, void *ptr) {
    if (!ptr) {
        return;
    }
#if defined(__ORBIS__) || defined(__PS4__)
    (void)alloc;
    if (vk_ps4_onion_free(ptr)) return;
    free(((void **)ptr)[-1]);
#else
    if (alloc && alloc->pfnFree) {
        alloc->pfnFree(alloc->pUserData, ptr);
        return;
    }
#if defined(_MSC_VER)
    _aligned_free(ptr);
#else
    free(ptr);
#endif
#endif
}'''
    assert old_alloc in txt, "vk_ps4_alloc anchor not found in vk_ps4_entry.c"
    txt = txt.replace(old_alloc, new_alloc, 1)
    with open(entry_path, "w", encoding="utf-8") as f:
        f.write(txt)
    print(f"Patched Onion GPU allocator in {entry_path}")

with open(dev_path, "r", encoding="utf-8") as f:
    dtxt = f.read()
dnew = dtxt.replace(
    "dev->clear_ps_binary = malloc(g_clear_ps_binary_size);",
    "dev->clear_ps_binary = vk_ps4_alloc(NULL, g_clear_ps_binary_size, 256);",
).replace(
    "free(dev->clear_ps_binary);",
    "vk_ps4_free(NULL, dev->clear_ps_binary);",
)
if dnew != dtxt:
    with open(dev_path, "w", encoding="utf-8") as f:
        f.write(dnew)
    print(f"Patched clear_ps_binary GPU allocation in {dev_path}")
PYEOF

# Always run make: it is incremental, and skipping it when the .a existed left
# source changes out of the build.
step "Building vulkan-ps4 (Orbis)"
make -C "$VK_DIR/vulkan-ps4" -f Makefile.orbis -j"$JOBS" libvulkan_ps4.a src/mesa_stubs.orbis.o

# 4. glslang (cross-built static for PS4, without SPIRV-Tools optimizer)
GLSLANG_PREFIX="$VK_DIR/glslang-ps4"
if [[ ! -f "$GLSLANG_PREFIX/lib/libglslang.a" ]]; then
    step "Building glslang $GLSLANG_TAG (Orbis)"
    mkdir -p "$VK_DIR/src"
    if [[ ! -d "$VK_DIR/src/glslang-$GLSLANG_TAG" ]]; then
        curl -fsSL "https://github.com/KhronosGroup/glslang/archive/refs/tags/$GLSLANG_TAG.tar.gz" \
            | tar xz -C "$VK_DIR/src"
    fi
    cmake -S "$VK_DIR/src/glslang-$GLSLANG_TAG" -B "$VK_DIR/src/glslang-build-ps4" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/ps4-openorbis.cmake" \
        -DOO_PS4_TOOLCHAIN="$OO_DIR" \
        -DPS4_PORTLIBS="$PORTLIBS" \
        -DCMAKE_INSTALL_PREFIX="$GLSLANG_PREFIX" \
        -DENABLE_OPT=OFF \
        -DGLSLANG_TESTS=OFF \
        -DGLSLANG_ENABLE_INSTALL=ON \
        -DENABLE_GLSLANG_BINARIES=OFF \
        -DBUILD_SHARED_LIBS=OFF \
        -DENABLE_HLSL=OFF
    cmake --build "$VK_DIR/src/glslang-build-ps4" -j"$JOBS"
    cmake --install "$VK_DIR/src/glslang-build-ps4"
else
    echo "glslang (Orbis): up to date"
fi

echo "PS4 Vulkan stack ready in $VK_DIR"
