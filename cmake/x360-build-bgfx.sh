#!/bin/bash
# Cross-compiles bx, bimg and bgfx (Vulkan renderer over vulkan4xenon) for the
# Xbox 360 with xenosworks' xsdk toolchain (powerpc-xsdk-elf, big-endian).
#
#   cmake/x360-build-bgfx.sh <theseus-allinone>
#
# Output:
#   <th>/theseus/third-party/bgfx/.build/xbox360_xsdk/bin/lib{bx,bimg,bgfx}Release.a
#   <th>/theseus/third-party/bgfx/.build/xbox360_xsdk/include   (bx headers, see below)
#
# bx knows neither the xsdk compiler (no __powerpc__, only __PPC__) nor the
# console, and refuses big endian outright. A copy of bx/include is staged in
# the build folder with platform.h taught BX_PLATFORM_XBOX360 (a POSIX-like
# console: newlib + xsdk's pthreads) and big-endian PowerPC; everything built
# for the 360, Theseus included, takes its bx headers from there. The
# submodules stay clean: renderer_vk.cpp is patched into a staged copy too.
set -eo pipefail

TH="$1"
XW="${XENOSWORKS_DIR:-${OPENMW_XENON:-$HOME/AndroidStudioProjects/openmw-xenon}/sources/xenosworks}"
XSDK_TOOLCHAIN="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}"
JOBS="${JOBS:-$(nproc)}"

BX="$TH/theseus/third-party/bx"
BIMG="$TH/theseus/third-party/bimg"
BGFX="$TH/theseus/third-party/bgfx"
OUT_ROOT="$BGFX/.build/xbox360_xsdk"
OUT_BIN="$OUT_ROOT/bin"
OUT_OBJ="$OUT_ROOT/obj"
OUT_INC="$OUT_ROOT/include"

CXX="$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-g++"
AR="$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-ar"
[[ -x "$CXX" ]] || { echo "x360-build-bgfx: no xsdk g++ at $CXX" >&2; exit 1; }
V4X="$XW/vulkan4xenon"
[[ -f "$V4X/include/vulkan4xenon.h" ]] || { echo "x360-build-bgfx: no vulkan4xenon in $XW" >&2; exit 1; }

mkdir -p "$OUT_BIN" "$OUT_OBJ/bx" "$OUT_OBJ/bimg" "$OUT_OBJ/bgfx" "$OUT_INC"

# ── bx headers, platform.h patched ────────────────────────────────────────
rsync -a --delete "$BX/include/" "$OUT_INC/"
python3 - "$BX/include/bx/platform.h" "$OUT_INC/bx/platform.h" <<'PYEOF'
import sys
src, dst = sys.argv[1], sys.argv[2]
t = open(src, encoding="utf-8").read()

def sub(old, new, count=1):
    global t
    assert old in t, "bx platform.h: anchor not found: " + old[:60]
    t = t.replace(old, new, count)

# The platform flag, off by default like the others.
sub("#define BX_PLATFORM_XBOXONE    0", "#define BX_PLATFORM_XBOXONE    0\n#define BX_PLATFORM_XBOX360    0")
# xsdk's gcc defines __PPC__, not __powerpc__.
sub("#elif defined(_M_PPC)        \\\n ||   defined(__powerpc__)   \\",
    "#elif defined(_M_PPC)        \\\n ||   defined(__PPC__)       \\\n ||   defined(__powerpc__)   \\")
# Detection, ahead of the generic ones.
sub("#elif defined(__ANDROID__)\n// Android compiler defines __linux__",
    "#elif defined(__XSDK__)\n#\tundef  BX_PLATFORM_XBOX360\n#\tdefine BX_PLATFORM_XBOX360 1\n"
    "#elif defined(__ANDROID__)\n// Android compiler defines __linux__")
# newlib.
sub("#\telif defined(_MSC_VER)\n#\t\tundef  BX_CRT_MSVC",
    "#\telif defined(__XSDK__)\n#\t\tundef  BX_CRT_NEWLIB\n#\t\tdefine BX_CRT_NEWLIB 1\n"
    "#\telif defined(_MSC_VER)\n#\t\tundef  BX_CRT_MSVC")
# POSIX-like (pthreads, clock_gettime, stdio files), a console, not "none".
sub("\t||  BX_PLATFORM_VISIONOS   \\\n\t)\n\n///\n#define BX_PLATFORM_NONE",
    "\t||  BX_PLATFORM_VISIONOS   \\\n\t||  BX_PLATFORM_XBOX360    \\\n\t)\n\n///\n#define BX_PLATFORM_NONE")
sub("\t||  BX_PLATFORM_XBOXONE    \\\n\t)\n\n///\n#define BX_PLATFORM_OS_CONSOLE",
    "\t||  BX_PLATFORM_XBOXONE    \\\n\t||  BX_PLATFORM_XBOX360    \\\n\t)\n\n///\n#define BX_PLATFORM_OS_CONSOLE")
sub("#define BX_PLATFORM_OS_CONSOLE  (0 \\\n",
    "#define BX_PLATFORM_OS_CONSOLE  (0 \\\n\t||  BX_PLATFORM_XBOX360        \\\n")
sub("#elif BX_PLATFORM_XBOXONE\n#\tdefine BX_PLATFORM_NAME \"Xbox One\"",
    "#elif BX_PLATFORM_XBOXONE\n#\tdefine BX_PLATFORM_NAME \"Xbox One\"\n"
    "#elif BX_PLATFORM_XBOX360\n#\tdefine BX_PLATFORM_NAME \"Xbox 360\"")
# Big endian is the point here.
sub("static_assert(!BX_CPU_ENDIAN_BIG,", "static_assert(BX_PLATFORM_XBOX360 || !BX_CPU_ENDIAN_BIG,")
open(dst, "w", encoding="utf-8").write(t)
PYEOF
# bx::read<T> of a number: bgfx's and bimg's files (shaders, DDS/KTX) are
# little-endian; on the 360 a number read from one is swapped to the CPU's
# order. Structs read whole are left to their readers.
python3 - "$OUT_INC/bx/inline/readerwriter.inl" <<'PYEOF'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
old = """		static_assert(isTriviallyCopyable<Ty>() );
		return _reader->read(&_value, sizeof(Ty), _err);
	}"""
assert t.count(old) >= 1, "readerwriter.inl: read<Ty> anchor"
new = """		static_assert(isTriviallyCopyable<Ty>() );
#if BX_PLATFORM_XBOX360
		if constexpr ( (isArithmetic<Ty>() || isEnum<Ty>() ) && (sizeof(Ty) == 2 || sizeof(Ty) == 4 || sizeof(Ty) == 8) )
		{
			const int32_t got = _reader->read(&_value, sizeof(Ty), _err);
			uint8_t* b = (uint8_t*)&_value;
			for (uint32_t ii = 0; ii < sizeof(Ty)/2; ++ii) { uint8_t tmp = b[ii]; b[ii] = b[sizeof(Ty)-1-ii]; b[sizeof(Ty)-1-ii] = tmp; }
			return got;
		}
#endif
		return _reader->read(&_value, sizeof(Ty), _err);
	}"""
t = t.replace(old, new, 1)
open(p, "w", encoding="utf-8").write(t)
PYEOF

# bx::write<T> of a number swaps likewise, so bgfx's own write-then-read
# blobs (texture creation) round-trip. bx's loadUnaligned<uint32/64> builds
# the value little-endian while the aligned load is native: on the 360 a
# string hashed from an odd address gets another hash (uniform lookups miss),
# so there the unaligned load is native too.
python3 - "$OUT_INC/bx/inline/readerwriter.inl" "$OUT_INC/bx/inline/bx.inl" <<'PYEOF'
import sys
p, q = sys.argv[1], sys.argv[2]
t = open(p, encoding="utf-8").read()
old = """		static_assert(isTriviallyCopyable<Ty>() );
		return _writer->write(&_value, sizeof(Ty), _err);
	}"""
assert t.count(old) >= 1, "readerwriter.inl: write<Ty> anchor"
t = t.replace(old, """		static_assert(isTriviallyCopyable<Ty>() );
#if BX_PLATFORM_XBOX360
		if constexpr ( (isArithmetic<Ty>() || isEnum<Ty>() ) && (sizeof(Ty) == 2 || sizeof(Ty) == 4 || sizeof(Ty) == 8) )
		{
			uint8_t b[sizeof(Ty)];
			memCopy(b, &_value, sizeof(Ty) );
			for (uint32_t ii = 0; ii < sizeof(Ty)/2; ++ii) { uint8_t tmp = b[ii]; b[ii] = b[sizeof(Ty)-1-ii]; b[sizeof(Ty)-1-ii] = tmp; }
			return _writer->write(b, sizeof(Ty), _err);
		}
#endif
		return _writer->write(&_value, sizeof(Ty), _err);
	}""", 1)
open(p, "w", encoding="utf-8").write(t)
u = open(q, encoding="utf-8").read()
start = u.index("\ttemplate<>\n\tinline uint32_t loadUnaligned(")
mid = u.index("\ttemplate<>\n\tinline uint64_t loadUnaligned(", start)
end = u.index("\ttemplate<typename Ty>", mid)
u = u[:start] + "#if !BX_PLATFORM_XBOX360\n" + u[start:end] + "#endif // !BX_PLATFORM_XBOX360\n\n" + u[end:]
open(q, "w", encoding="utf-8").write(u)
PYEOF

COMMON_FLAGS=(
    -mcpu=cell -fno-pic
    -std=gnu++20
    -O2 -DNDEBUG
    -ffunction-sections -fdata-sections
    -fno-exceptions -fno-rtti
    -D__STDC_LIMIT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_CONSTANT_MACROS
    -Dfseeko64=fseeko -Dftello64=ftello
    -DBX_CONFIG_DEBUG=0
    -DBGFX_CONFIG_RENDERER_VULKAN=1
    -DBGFX_CONFIG_RENDERER_GNM=0
    -DBGFX_CONFIG_RENDERER_AGC=0
    -DBGFX_CONFIG_RENDERER_OPENGL=0
    -DBGFX_CONFIG_RENDERER_OPENGLES=0
    -DBGFX_CONFIG_RENDERER_DIRECT3D11=0
    -DBGFX_CONFIG_RENDERER_DIRECT3D12=0
    -DBGFX_CONFIG_RENDERER_METAL=0
    -DBGFX_CONFIG_RENDERER_NVN=0
    -DBGFX_CONFIG_RENDERER_WEBGPU=0
    -DBGFX_PLATFORM_SUPPORTS_SPIRV=1
    -DBGFX_CONFIG_MULTITHREADED=0
    -I"$XW/xsdk/include"
    -I"$OUT_INC"
    -I"$TH/build/x360-compat"
    -I"$TH/cmake"
    -I"$BX/3rdparty"
    -I"$BIMG/include"
    -I"$BIMG/3rdparty"
    -I"$BIMG/3rdparty/astc-encoder/include"
    -I"$BGFX/include"
    -I"$BGFX/src"
    -I"$BGFX/3rdparty"
    -I"$V4X/include"
    -I"$V4X/third_party/vulkan-headers/include"
    -I"$BGFX/3rdparty/khronos"
    -w
)

run_jobs() {
    local list_file="$1"; shift
    python3 - "$JOBS" "$list_file" "$@" <<'PYEOF'
import concurrent.futures, os, subprocess, sys
jobs, list_file, cmd = int(sys.argv[1]), sys.argv[2], sys.argv[3:]
pairs = []
for line in open(list_file, encoding="utf-8"):
    line = line.strip()
    if line:
        src, obj = line.split("\t", 1)
        if not os.path.exists(obj) or os.path.getmtime(src) > os.path.getmtime(obj):
            pairs.append((src, obj))
def one(p):
    r = subprocess.run(cmd + ["-c", p[0], "-o", p[1]])
    if r.returncode:
        raise RuntimeError(f"compile failed ({r.returncode}): {p[0]}")
with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
    for f in concurrent.futures.as_completed([ex.submit(one, p) for p in pairs]):
        f.result()
PYEOF
}

build_lib() {   # name, output .a, sources...
    local name="$1" lib="$2"; shift 2
    local list="$OUT_OBJ/$name.jobs" objs=()
    : > "$list"
    for src in "$@"; do
        local obj="$OUT_OBJ/$name/$(basename "$src" .cpp).o"
        printf '%s\t%s\n' "$src" "$obj" >> "$list"
        objs+=("$obj")
    done
    run_jobs "$list" "$CXX" "${COMMON_FLAGS[@]}"
    rm -f "$lib"
    "$AR" rcs "$lib" "${objs[@]}"
}

echo "=== bx (Xbox 360) ==="
build_lib bx "$OUT_BIN/libbxRelease.a" "$BX/src/amalgamated.cpp"

echo "=== bimg (Xbox 360) ==="
build_lib bimg "$OUT_BIN/libbimgRelease.a" "$BIMG/src/image.cpp" "$BIMG/src/image_gnf.cpp" \
    "$BIMG"/3rdparty/astc-encoder/source/*.cpp

echo "=== bgfx (Xbox 360, vulkan4xenon) ==="
# BGFX_DEBUG=1: bgfx's traces and warnings (to stdout, which the 360 build
# sends to its log); bgfx takes its debug switch from BX_CONFIG_DEBUG, so it
# is on for bgfx alone. Delete the obj/bgfx folder when switching.
[[ "${BGFX_DEBUG:-0}" = 1 ]] && COMMON_FLAGS+=(-UBX_CONFIG_DEBUG -DBX_CONFIG_DEBUG=1)
# The other renderers compile to the empty creators bgfx.cpp's table names
# (each is off in COMMON_FLAGS). renderer_vk.cpp, staged and patched:
#  1) vulkan4xenon is a static library: bind the loader entry points to it
#     instead of dlopen("libvulkan.so.1").
#  2) The surface is the TV through VK_KHR_display (vkCreateDisplayPlaneSurfaceKHR),
#     as xboxrecomp's nv2a_vk.c makes it on the 360.
#  3) Ask for VK_KHR_display when the instance is made.
PATCHED_VK="$OUT_OBJ/bgfx/renderer_vk_x360.cpp"
python3 - "$BGFX/src/renderer_vk.cpp" "$PATCHED_VK" <<'PYEOF'
import sys
src, dst = sys.argv[1], sys.argv[2]
t = open(src, encoding="utf-8").read()

def sub(old, new):
    global t
    assert old in t, "renderer_vk.cpp: anchor not found: " + old[:70]
    t = t.replace(old, new, 1)

shim = r'''
#if BX_PLATFORM_XBOX360
// vulkan4xenon (static): the loader's few global entry points, and the
// KHR_display surface bgfx doesn't know.
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char*, uint32_t*, VkExtensionProperties*);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t*, VkLayerProperties*);
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceDisplayPropertiesKHR(VkPhysicalDevice, uint32_t*, VkDisplayPropertiesKHR*);
VKAPI_ATTR VkResult VKAPI_CALL vkGetDisplayModePropertiesKHR(VkPhysicalDevice, VkDisplayKHR, uint32_t*, VkDisplayModePropertiesKHR*);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDisplayPlaneSurfaceKHR(VkInstance, const VkDisplaySurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
}
static VkResult x360_EnumerateInstanceVersion(uint32_t* v) { *v = VK_API_VERSION_1_0; return VK_SUCCESS; }

static VkResult x360_createDisplaySurface(VkInstance instance, VkPhysicalDevice phys, const VkAllocationCallbacks* cb, VkSurfaceKHR* out)
{
	uint32_t dc = 1, mc = 1;
	VkDisplayPropertiesKHR dp;
	VkDisplayModePropertiesKHR mp;
	if (::vkGetPhysicalDeviceDisplayPropertiesKHR(phys, &dc, &dp) != VK_SUCCESS || 0 == dc
	||  ::vkGetDisplayModePropertiesKHR(phys, dp.display, &mc, &mp) != VK_SUCCESS || 0 == mc)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	VkDisplaySurfaceCreateInfoKHR dsci = {};
	dsci.sType       = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR;
	dsci.displayMode = mp.displayMode;
	dsci.transform   = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	dsci.alphaMode   = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
	dsci.imageExtent = mp.parameters.visibleRegion;
	return ::vkCreateDisplayPlaneSurfaceKHR(instance, &dsci, cb, out);
}
#endif // BX_PLATFORM_XBOX360
'''
anchor = "namespace bgfx { namespace vk"
sub(anchor, shim + "\n" + anchor)

old_dlopen_head = "\t\t\tm_vulkan1Dll = bx::dlopen(\n"
i = t.find(old_dlopen_head)
assert i >= 0, "dlopen anchor"
end_marker = "VK_IMPORT\n#undef VK_IMPORT_FUNC"
j = t.find(end_marker, i)
assert j >= 0, "VK_IMPORT anchor"
j += len(end_marker)
old = t[i:j]
new = ('''#if BX_PLATFORM_XBOX360
\t\t\tm_vulkan1Dll = NULL;
\t\t\tvkCreateInstance = ::vkCreateInstance;
\t\t\tvkGetInstanceProcAddr = ::vkGetInstanceProcAddr;
\t\t\tvkGetDeviceProcAddr = ::vkGetDeviceProcAddr;
\t\t\tvkEnumerateInstanceExtensionProperties = ::vkEnumerateInstanceExtensionProperties;
\t\t\tvkEnumerateInstanceLayerProperties = ::vkEnumerateInstanceLayerProperties;
\t\t\tvkEnumerateInstanceVersion = x360_EnumerateInstanceVersion;
\t\t\terrorState = ErrorState::LoadedVulkan1;
#else
''' + old + '''
#endif // BX_PLATFORM_XBOX360''')
t = t[:i] + new + t[j:]

old_surf = "#elif BX_PLATFORM_NX\n"
assert old_surf in t, "NX surface anchor"
t = t.replace(old_surf, '''#elif BX_PLATFORM_XBOX360
\t\tresult = x360_createDisplaySurface(instance, s_renderVK->m_physicalDevice, allocatorCb, &m_surface);
\t\tBX_WARN(VK_SUCCESS == result, "vkCreateDisplayPlaneSurfaceKHR failed %d: %s.", result, getName(result) );
''' + old_surf, 1)

# 4) VK_KHR_display on the instance: the TV surface is made through it.
sub("""				const char* enabledExtension[Extension::Count + 1];

				if (!headless)
				{
					enabledExtension[numEnabledExtensions++] = VK_KHR_SURFACE_EXTENSION_NAME;
				}""", """				const char* enabledExtension[Extension::Count + 2];

				if (!headless)
				{
					enabledExtension[numEnabledExtensions++] = VK_KHR_SURFACE_EXTENSION_NAME;
#if BX_PLATFORM_XBOX360
					enabledExtension[numEnabledExtensions++] = "VK_KHR_display";
#endif
				}""")
# 5) Xenos has one queue family, graphics only (no compute): take it. Compute
#    shaders then fail as unsupported, which Theseus doesn't use.
sub("""					constexpr VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;""",
"""#if BX_PLATFORM_XBOX360
					constexpr VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT;
#else
					constexpr VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
#endif""")
# 6) vulkan4xenon is plain Vulkan 1.0 without VK_KHR_maintenance1, which bgfx
#    asks for unconditionally (for its negative-height viewport flip).
sub("""				enabledExtension[numEnabledExtensions++] = VK_KHR_MAINTENANCE1_EXTENSION_NAME;
""", """#if !BX_PLATFORM_XBOX360
				enabledExtension[numEnabledExtensions++] = VK_KHR_MAINTENANCE1_EXTENSION_NAME;
#endif
""")
# 7) Depth: bgfx maps D24/D24S8 to D32_SFLOAT_S8_UINT everywhere; Xenos has
#    D24_UNORM_S8_UINT alone (and D24FS8, which Vulkan doesn't name).
for name in ("D24", "D24S8"):
    row = ("		{ VK_FORMAT_UNDEFINED,                 VK_FORMAT_R32_SFLOAT,               VK_FORMAT_D32_SFLOAT_S8_UINT,  VK_FORMAT_UNDEFINED,                { $_, $_, $_, $_ } }, // %s\n" % name)
    sub(row, "#if BX_PLATFORM_XBOX360\n" + row.replace("VK_FORMAT_D32_SFLOAT_S8_UINT, ", "VK_FORMAT_D24_UNORM_S8_UINT,  ") + "#else\n" + row + "#endif\n")
sub("""			VkFormat depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
""", """#if BX_PLATFORM_XBOX360
			VkFormat depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
#else
			VkFormat depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
#endif
""")
# 8) SPIR-V in a bgfx shader is little-endian words; vulkan4xenon reads them
#    in the CPU's order (its own blit shaders are uint32_t arrays).
sub("""		bx::memCopy(m_code->data, code, shaderSize);
""", """		bx::memCopy(m_code->data, code, shaderSize);
#if BX_PLATFORM_XBOX360
		if (shaderSize >= 4 && 0x03022307 == *(const uint32_t*)m_code->data)
		{
			uint32_t* words = (uint32_t*)m_code->data;
			for (uint32_t ii = 0; ii < shaderSize/4; ++ii) { words[ii] = __builtin_bswap32(words[ii]); }
		}
#endif
""")
# 9) vulkan4xenon binds uniform buffers and combined image samplers only:
#    each shader's texture/sampler pairs are folded into combined samplers
#    (cmake/x360-spirv-combine.h), declared and written as one
#    COMBINED_IMAGE_SAMPLER at the texture's binding.
sub("""namespace bgfx { namespace vk""", """#if BX_PLATFORM_XBOX360
#include "x360-spirv-combine.h"
#endif
namespace bgfx { namespace vk""")
sub("""			for (uint32_t ii = 0; ii < shaderSize/4; ++ii) { words[ii] = __builtin_bswap32(words[ii]); }
		}
#endif
""", """			for (uint32_t ii = 0; ii < shaderSize/4; ++ii) { words[ii] = __builtin_bswap32(words[ii]); }
		}
		{
			std::vector<uint32_t> combined;
			if (x360spv::combineSamplers((const uint32_t*)m_code->data, m_code->size/4, combined) )
			{
				release(m_code);
				m_code = alloc(uint32_t(combined.size()*4) );
				bx::memCopy(m_code->data, combined.data(), m_code->size);
			}
		}
#endif
""")
sub("""					VkDescriptorSetLayoutBinding& textureBinding = m_bindings[bidx];
					textureBinding.stageFlags = shaderStage;
					textureBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					textureBinding.binding = m_bindInfo[ii].binding;
					textureBinding.pImmutableSamplers = NULL;
					textureBinding.descriptorCount = 1;
					bidx++;
""", """					VkDescriptorSetLayoutBinding& textureBinding = m_bindings[bidx];
					textureBinding.stageFlags = shaderStage;
#if BX_PLATFORM_XBOX360
					textureBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					textureBinding.binding = m_bindInfo[ii].binding;
					textureBinding.pImmutableSamplers = NULL;
					textureBinding.descriptorCount = 1;
					bidx++;
					break;
#endif
					textureBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					textureBinding.binding = m_bindInfo[ii].binding;
					textureBinding.pImmutableSamplers = NULL;
					textureBinding.descriptorCount = 1;
					bidx++;
""")
sub("""							wds[wdsCount].descriptorType   = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
							wds[wdsCount].pImageInfo       = &imageInfo[imageCount];
							wds[wdsCount].pBufferInfo      = NULL;
							wds[wdsCount].pTexelBufferView = NULL;
							++wdsCount;
""", """#if BX_PLATFORM_XBOX360
							wds[wdsCount].descriptorType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
							wds[wdsCount].pImageInfo       = &imageInfo[imageCount];
							wds[wdsCount].pBufferInfo      = NULL;
							wds[wdsCount].pTexelBufferView = NULL;
							++wdsCount;
							++imageCount;
							break;
#endif
							wds[wdsCount].descriptorType   = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
							wds[wdsCount].pImageInfo       = &imageInfo[imageCount];
							wds[wdsCount].pBufferInfo      = NULL;
							wds[wdsCount].pTexelBufferView = NULL;
							++wdsCount;
""")
sub("""					{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,          MAX_DESCRIPTOR_SETS * BGFX_CONFIG_MAX_TEXTURE_SAMPLERS },
""", """					{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,          MAX_DESCRIPTOR_SETS * BGFX_CONFIG_MAX_TEXTURE_SAMPLERS },
					{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_DESCRIPTOR_SETS * BGFX_CONFIG_MAX_TEXTURE_SAMPLERS },
""")

open(dst, "w", encoding="utf-8").write(t)
PYEOF

build_lib bgfx "$OUT_BIN/libbgfxRelease.a" \
    "$BGFX/src/bgfx.cpp" \
    "$BGFX/src/renderer_noop.cpp" \
    "$BGFX/src/renderer_agc.cpp" \
    "$BGFX/src/renderer_d3d11.cpp" \
    "$BGFX/src/renderer_d3d12.cpp" \
    "$BGFX/src/renderer_gl.cpp" \
    "$BGFX/src/renderer_gnm.cpp" \
    "$BGFX/src/renderer_nvn.cpp" \
    "$BGFX/src/renderer_webgpu.cpp" \
    "$BGFX/src/debug_renderdoc.cpp" \
    "$PATCHED_VK" \
    "$BGFX/src/shader.cpp" \
    "$BGFX/src/topology.cpp" \
    "$BGFX/src/vertexlayout.cpp"

ls -lh "$OUT_BIN"/lib*Release.a
