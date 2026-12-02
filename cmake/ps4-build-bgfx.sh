#!/bin/bash
# Cross-compiles bx, bimg, and bgfx (Vulkan renderer over PS4-OpenGNM/vulkan-ps4)
# for PlayStation 4 using the OpenOrbis PS4 Toolchain.
#
# Output:
#   <theseus>/theseus/third-party/bgfx/.build/ps4_orbis/bin/lib{bx,bimg,bgfx}Release.a
#
# Keeps the bx/bimg/bgfx git submodules clean by staging a patched copy of
# renderer_vk.cpp in the build object directory.
set -eo pipefail

TH="$1"
OO_DIR="${OO_PS4_TOOLCHAIN:?OO_PS4_TOOLCHAIN must be set}"
VK_DIR="${PS4_VULKAN_DIR:?PS4_VULKAN_DIR must be set}"
JOBS="${JOBS:-$(nproc)}"

BX="$TH/theseus/third-party/bx"
BIMG="$TH/theseus/third-party/bimg"
BGFX="$TH/theseus/third-party/bgfx"
OUT_ROOT="$BGFX/.build/ps4_orbis"
OUT_BIN="$OUT_ROOT/bin"
OUT_OBJ="$OUT_ROOT/obj"

if [[ -f "$OUT_BIN/libbxRelease.a" && -f "$OUT_BIN/libbimgRelease.a" && -f "$OUT_BIN/libbgfxRelease.a" ]]; then
    echo "bgfx (ps4): up to date"
    exit 0
fi

mkdir -p "$OUT_BIN" "$OUT_OBJ/bx" "$OUT_OBJ/bimg" "$OUT_OBJ/bgfx"

CXX="${CXX:-clang++}"
AR="${AR:-llvm-ar}"

COMMON_FLAGS=(
    --target=x86_64-pc-freebsd12-elf
    -march=btver2
    -std=c++20
    -O2 -DNDEBUG
    -fPIC -funwind-tables
    -fno-exceptions -fno-rtti
    -DORBIS -D__ORBIS__ -D__PS4__ -DPS4 -D__OPENORBIS__
    -D__BSD_VISIBLE -D_BSD_SOURCE
    -DBX_CONFIG_DEBUG=0
    -DBGFX_CONFIG_RENDERER_VULKAN=1
    -DBGFX_CONFIG_RENDERER_GNM=0
    -DBGFX_PLATFORM_SUPPORTS_PSSL=0
    -DBGFX_PLATFORM_SUPPORTS_SPIRV=1
    -DBGFX_CONFIG_RENDERER_AGC=0
    -DBGFX_CONFIG_RENDERER_OPENGL=0
    -DBGFX_CONFIG_RENDERER_OPENGLES=0
    -DBGFX_CONFIG_RENDERER_DIRECT3D11=0
    -DBGFX_CONFIG_RENDERER_DIRECT3D12=0
    -DBGFX_CONFIG_RENDERER_METAL=0
    -DBGFX_CONFIG_RENDERER_NVN=0
    -DBGFX_CONFIG_RENDERER_WEBGPU=0
    -DBGFX_CONFIG_MULTITHREADED=1
    -isysroot "$OO_DIR"
    -stdlib=libc++
    -isystem "$OO_DIR/include/c++/v1"
    -isystem "$OO_DIR/include"
    -isystem "$OO_DIR/include/orbis"
    -I"$BX/include"
    -I"$BX/3rdparty"
    -I"$BIMG/include"
    -I"$BIMG/3rdparty"
    -I"$BIMG/3rdparty/astc-encoder/include"
    -I"$BGFX/include"
    -I"$BGFX/src"
    -I"$BGFX/3rdparty"
    -I"$VK_DIR/Vulkan-Headers/include"
    -I"$BGFX/3rdparty/khronos"
    -Wno-everything
)

# Helper: run parallel compile jobs cleanly.
run_jobs() {
    local list_file="$1"; shift
    python3 - "$JOBS" "$list_file" "$@" <<'PYEOF'
import concurrent.futures, os, subprocess, sys
jobs = int(sys.argv[1])
list_file = sys.argv[2]
cmd = sys.argv[3:]
pairs = []
with open(list_file, "r", encoding="utf-8") as f:
    for line in f:
        line = line.strip()
        if line:
            src, obj = line.split("\t", 1)
            if not os.path.exists(obj) or os.path.getmtime(src) > os.path.getmtime(obj):
                pairs.append((src, obj))

def compile_one(pair):
    src, obj = pair
    r = subprocess.run(cmd + ["-c", src, "-o", obj])
    if r.returncode != 0:
        raise RuntimeError(f"compile failed ({r.returncode}): {src}")

with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
    futs = [ex.submit(compile_one, p) for p in pairs]
    for f in concurrent.futures.as_completed(futs):
        f.result()
PYEOF
}

echo "=== Building bx (PS4 OpenOrbis) ==="
BX_LIST="$OUT_OBJ/bx.jobs"
: > "$BX_LIST"
printf '%s\t%s\n' "$BX/src/amalgamated.cpp" "$OUT_OBJ/bx/amalgamated.o" >> "$BX_LIST"
run_jobs "$BX_LIST" "$CXX" "${COMMON_FLAGS[@]}"
rm -f "$OUT_BIN/libbxRelease.a"
"$AR" rcs "$OUT_BIN/libbxRelease.a" "$OUT_OBJ/bx/amalgamated.o"

echo "=== Building bimg (PS4 OpenOrbis) ==="
BIMG_LIST="$OUT_OBJ/bimg.jobs"
: > "$BIMG_LIST"
BIMG_OBJS=()
for src in "$BIMG"/src/image.cpp "$BIMG"/src/image_gnf.cpp "$BIMG"/3rdparty/astc-encoder/source/*.cpp; do
    base="$(basename "$src" .cpp)"
    obj="$OUT_OBJ/bimg/${base}.o"
    printf '%s\t%s\n' "$src" "$obj" >> "$BIMG_LIST"
    BIMG_OBJS+=("$obj")
done
run_jobs "$BIMG_LIST" "$CXX" "${COMMON_FLAGS[@]}"
rm -f "$OUT_BIN/libbimgRelease.a"
"$AR" rcs "$OUT_BIN/libbimgRelease.a" "${BIMG_OBJS[@]}"

echo "=== Building bgfx (PS4 OpenOrbis + vulkan-ps4) ==="
# Stage a patched copy of renderer_vk.cpp so the bgfx git submodule stays clean:
#   1) Bind VK_IMPORT statically against libvulkan_ps4.a instead of dlopen("libvulkan.so.1"),
#      wrapping vkGetInstanceProcAddr to supply minimal WSI surface stubs for VideoOut.
#   2) In SwapChainVK::createSurface(), return VK_NULL_HANDLE on BX_PLATFORM_PS4 because
#      vulkan-ps4's vkCreateSwapchainKHR opens GnmVideoOut directly.
PATCHED_VK="$OUT_OBJ/bgfx/renderer_vk_ps4.cpp"
python3 - "$BGFX/src/renderer_vk.cpp" "$PATCHED_VK" <<'PYEOF'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
with open(src_path, "r", encoding="utf-8") as f:
    txt = f.read()

# 1. Inject PS4 static Vulkan bootstrap & WSI surface shim right before bgfx::vk namespace.
shim = r'''
#if BX_PLATFORM_PS4
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char*, uint32_t*, VkExtensionProperties*);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t*, VkLayerProperties*);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t*);
}
static VKAPI_ATTR VkResult VKAPI_CALL ps4_GetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32* pSupported) {
    if (pSupported) *pSupported = VK_TRUE;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL ps4_GetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* caps) {
    if (!caps) return VK_ERROR_INITIALIZATION_FAILED;
    caps->minImageCount = 2;
    caps->maxImageCount = 3;
    caps->currentExtent = { 1920, 1080 };
    caps->minImageExtent = { 640, 480 };
    caps->maxImageExtent = { 1920, 1080 };
    caps->maxImageArrayLayers = 1;
    caps->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    caps->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                              | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                              | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL ps4_GetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t* pCount, VkSurfaceFormatKHR* pFormats) {
    static const VkSurfaceFormatKHR fmts[] = {
        { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    };
    if (!pFormats) { *pCount = 2; return VK_SUCCESS; }
    uint32_t n = *pCount < 2 ? *pCount : 2;
    for (uint32_t i = 0; i < n; ++i) pFormats[i] = fmts[i];
    *pCount = n;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL ps4_GetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice, VkSurfaceKHR, uint32_t* pCount, VkPresentModeKHR* pModes) {
    if (!pModes) { *pCount = 1; return VK_SUCCESS; }
    if (*pCount >= 1) pModes[0] = VK_PRESENT_MODE_FIFO_KHR;
    *pCount = *pCount >= 1 ? 1 : 0;
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL ps4_DestroySurfaceKHR(
    VkInstance, VkSurfaceKHR, const VkAllocationCallbacks*) {}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ps4_GetInstanceProcAddr(
    VkInstance inst, const char* name) {
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceSurfaceSupportKHR"))
        return (PFN_vkVoidFunction)ps4_GetPhysicalDeviceSurfaceSupportKHR;
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"))
        return (PFN_vkVoidFunction)ps4_GetPhysicalDeviceSurfaceCapabilitiesKHR;
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceSurfaceFormatsKHR"))
        return (PFN_vkVoidFunction)ps4_GetPhysicalDeviceSurfaceFormatsKHR;
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceSurfacePresentModesKHR"))
        return (PFN_vkVoidFunction)ps4_GetPhysicalDeviceSurfacePresentModesKHR;
    if (0 == bx::strCmp(name, "vkDestroySurfaceKHR"))
        return (PFN_vkVoidFunction)ps4_DestroySurfaceKHR;
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceProperties2KHR"))
        return ::vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceProperties2");
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceFeatures2KHR"))
        return ::vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceFeatures2");
    if (0 == bx::strCmp(name, "vkGetPhysicalDeviceMemoryProperties2KHR"))
        return ::vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceMemoryProperties2");
    return ::vkGetInstanceProcAddr(inst, name);
}
#endif // BX_PLATFORM_PS4
'''

anchor1 = "namespace bgfx { namespace vk"
assert anchor1 in txt, "anchor1 not found in renderer_vk.cpp"
txt = txt.replace(anchor1, shim + "\n" + anchor1, 1)

# 2. Bypass bx::dlopen on BX_PLATFORM_PS4 and bind static vulkan-ps4 entrypoints directly.
old_dlopen = '''\t\t\tm_vulkan1Dll = bx::dlopen(
#if BX_PLATFORM_WINDOWS
\t\t\t\t"vulkan-1.dll"
#elif BX_PLATFORM_ANDROID
\t\t\t\t"libvulkan.so"
#elif BX_PLATFORM_OSX
\t\t\t\t"libMoltenVK.dylib"
#else
\t\t\t\t"libvulkan.so.1"
#endif // BX_PLATFORM_*
\t\t\t\t);

\t\t\tif (NULL == m_vulkan1Dll)
\t\t\t{
\t\t\t\tBX_TRACE("Init error: Failed to load vulkan dynamic library.");
\t\t\t\tgoto error;
\t\t\t}

\t\t\terrorState = ErrorState::LoadedVulkan1;

\t\t\tBX_TRACE("Shared library functions:");

#define VK_IMPORT_FUNC(_optional, _func)                                 \\
\t_func = (PFN_##_func)bx::dlsym(m_vulkan1Dll, #_func);                \\
\tBX_TRACE("\\t%16p %s" #_func, _func, _optional ? "[opt]" : "     ");  \\
\timported &= _optional || NULL != _func
VK_IMPORT
#undef VK_IMPORT_FUNC'''

new_dlopen = '''#if BX_PLATFORM_PS4
\t\t\tm_vulkan1Dll = NULL;
\t\t\tvkCreateInstance = ::vkCreateInstance;
\t\t\tvkGetInstanceProcAddr = ps4_GetInstanceProcAddr;
\t\t\tvkGetDeviceProcAddr = ::vkGetDeviceProcAddr;
\t\t\tvkEnumerateInstanceExtensionProperties = ::vkEnumerateInstanceExtensionProperties;
\t\t\tvkEnumerateInstanceLayerProperties = ::vkEnumerateInstanceLayerProperties;
\t\t\tvkEnumerateInstanceVersion = ::vkEnumerateInstanceVersion;
\t\t\terrorState = ErrorState::LoadedVulkan1;
#else
''' + old_dlopen + '''
#endif // BX_PLATFORM_PS4'''

assert old_dlopen in txt, "old_dlopen not found in renderer_vk.cpp"
txt = txt.replace(old_dlopen, new_dlopen, 1)

# 3. Surface creation on BX_PLATFORM_PS4 (VideoOut swapchain via VK_NULL_HANDLE).
old_surf = '''#elif BX_PLATFORM_NX
\t\tif (NULL != vkCreateViSurfaceNN)
\t\t{
\t\t\tVkViSurfaceCreateInfoNN sci;
\t\t\tsci.sType  = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN;
\t\t\tsci.pNext  = NULL;
\t\t\tsci.flags  = 0;
\t\t\tsci.window = m_nwh;
\t\t\tresult = vkCreateViSurfaceNN(instance, &sci, allocatorCb, &m_surface);
\t\t\tBX_WARN(VK_SUCCESS == result, "vkCreateViSurfaceNN failed %d: %s.", result, getName(result) );
\t\t}
#else'''

new_surf = old_surf[:-5] + '''#elif BX_PLATFORM_PS4
\t\tm_surface = VK_NULL_HANDLE;
\t\tresult = VK_SUCCESS;
#else'''

assert old_surf in txt, "old_surf not found in renderer_vk.cpp"
txt = txt.replace(old_surf, new_surf, 1)

with open(dst_path, "w", encoding="utf-8") as f:
    f.write(txt)
PYEOF

BGFX_SRCS=(
    "$BGFX/src/bgfx.cpp"
    "$BGFX/src/debug_renderdoc.cpp"
    "$BGFX/src/dxgi.cpp"
    "$BGFX/src/glcontext_egl.cpp"
    "$BGFX/src/glcontext_wgl.cpp"
    "$BGFX/src/glcontext_html5.cpp"
    "$BGFX/src/nvapi.cpp"
    "$BGFX/src/renderer_agc.cpp"
    "$BGFX/src/renderer_d3d11.cpp"
    "$BGFX/src/renderer_d3d12.cpp"
    "$BGFX/src/renderer_gl.cpp"
    "$BGFX/src/renderer_gnm.cpp"
    "$BGFX/src/renderer_mtl.cpp"
    "$BGFX/src/renderer_noop.cpp"
    "$BGFX/src/renderer_nvn.cpp"
    "$PATCHED_VK"
    "$BGFX/src/renderer_webgpu.cpp"
    "$BGFX/src/shader.cpp"
    "$BGFX/src/topology.cpp"
    "$BGFX/src/vertexlayout.cpp"
)

BGFX_LIST="$OUT_OBJ/bgfx.jobs"
: > "$BGFX_LIST"
BGFX_OBJS=()
for src in "${BGFX_SRCS[@]}"; do
    base="$(basename "$src" .cpp)"
    obj="$OUT_OBJ/bgfx/${base}.o"
    printf '%s\t%s\n' "$src" "$obj" >> "$BGFX_LIST"
    BGFX_OBJS+=("$obj")
done
run_jobs "$BGFX_LIST" "$CXX" "${COMMON_FLAGS[@]}"
rm -f "$OUT_BIN/libbgfxRelease.a"
"$AR" rcs "$OUT_BIN/libbgfxRelease.a" "${BGFX_OBJS[@]}"

ls -lh "$OUT_BIN"/lib*Release.a
