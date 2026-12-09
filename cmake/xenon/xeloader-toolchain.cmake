# The Xbox 360 build of xbeloader-interp (xeloader.xex): xenon-toolchain.cmake
# and the console libraries the allinone build makes (SDL2 over SDL3,
# vulkan4xenon, glslang-xenon), with the runtime in its guest-address-table
# model. The allinone build's own copy of xbeloader's
# cmake/xeloader-toolchain.cmake, without openmw-xenon.
#
#   -DXENON_V4X_DIR=<vulkan4xenon, built> -DXELOADER_GLSLANG_SRC=<glslang-xenon>
#   -DXELOADER_GLSLANG_LIB=<its build>/glslang -DXBOXRECOMP_SRC=<xboxrecomp>
#   (and xenon-toolchain.cmake's XENON_XSDK_DIR, XENON_PREFIX, XSDK_TOOLCHAIN)
include("${CMAKE_CURRENT_LIST_DIR}/xenon-toolchain.cmake")

set(XENON_V4X_DIR "" CACHE PATH "vulkan4xenon checkout, with build/libvulkan4xenon.a made")
set(XBOXRECOMP_SRC "" CACHE PATH "xboxrecomp checkout")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XENON_V4X_DIR XBOXRECOMP_SRC)

set(XELOADER_COMPAT "${XBOXRECOMP_SRC}/src/platform/xsdk_compat")
string(APPEND CMAKE_C_FLAGS_INIT " -I${XELOADER_COMPAT} -include ${XELOADER_COMPAT}/xsdk_compat.h")
string(APPEND CMAKE_CXX_FLAGS_INIT " -I${XELOADER_COMPAT} -include ${XELOADER_COMPAT}/xsdk_compat.h")

set(XBOXRECOMP_GUEST_TABLE ON CACHE BOOL "" FORCE)

set(Vulkan_INCLUDE_DIR "${XENON_V4X_DIR}/third_party/vulkan-headers/include" CACHE PATH "")
set(Vulkan_LIBRARY "${XENON_V4X_DIR}/build/libvulkan4xenon.a" CACHE FILEPATH "")
set(XBOXRECOMP_BUILD_D3D8 OFF CACHE BOOL "" FORCE)   # D3D8-on-GL layer: PC only
