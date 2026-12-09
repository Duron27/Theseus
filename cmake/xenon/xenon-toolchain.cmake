# The Xbox 360: xsdk's toolchain, plus the console libraries the allinone build
# puts in XENON_PREFIX (SDL3, SDL2 over it, zlib, libpng, freetype), which
# find_package, find_library and pkg-config search after the toolchain's own
# sysroot. Replaces openmw-xenon's cmake/xenon-toolchain.cmake.
#
#   -DCMAKE_TOOLCHAIN_FILE=cmake/xenon/xenon-toolchain.cmake
#   -DXENON_XSDK_DIR=<xsdk checkout, built> -DXENON_PREFIX=<prefix> -DXSDK_TOOLCHAIN=<~/xsdk-gcc>
set(XENON_XSDK_DIR "" CACHE PATH "xenosworks xsdk checkout, with build/libxsdk.a made")
set(XENON_PREFIX "" CACHE PATH "Where the console libraries are installed")
# try_compile projects read this file again, without the cache.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XENON_XSDK_DIR XENON_PREFIX)
if(NOT EXISTS "${XENON_XSDK_DIR}/cmake/xsdk.cmake")
    message(FATAL_ERROR "XENON_XSDK_DIR (${XENON_XSDK_DIR}) is not an xsdk checkout")
endif()
include("${XENON_XSDK_DIR}/cmake/xsdk.cmake")

list(APPEND CMAKE_FIND_ROOT_PATH "${XENON_PREFIX}")
# The Generic system has no prefixes to search under the root; the prefix itself is one.
list(APPEND CMAKE_PREFIX_PATH "${XENON_PREFIX}")
set(ENV{PKG_CONFIG_LIBDIR} "${XENON_PREFIX}/lib/pkgconfig:${XENON_PREFIX}/share/pkgconfig:${XSDK_TOOLCHAIN}/powerpc-xsdk-elf/lib/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "")
set(CMAKE_LINK_LIBRARY_USING_WHOLE_ARCHIVE "LINKER:--whole-archive" "<LINK_ITEM>" "LINKER:--no-whole-archive")
set(CMAKE_LINK_LIBRARY_USING_WHOLE_ARCHIVE_SUPPORTED TRUE)
# Libraries named bare (-lz from freetype's config) are found in the prefix.
string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " -L${XENON_PREFIX}/lib")
# Each function and object in its own section; the link drops what nothing reaches.
string(APPEND CMAKE_C_FLAGS_INIT " -ffunction-sections -fdata-sections")
string(APPEND CMAKE_CXX_FLAGS_INIT " -ffunction-sections -fdata-sections")
string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " -Wl,--gc-sections")
