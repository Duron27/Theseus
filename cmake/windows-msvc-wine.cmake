# Cross-compile for Windows x64 from Linux with the real MSVC compiler running
# under Wine (msvc-wine, https://github.com/mstorsjo/msvc-wine) -- the setup
# openmw-mp's CI/wine/build_windows.sh uses.
#
#   cmake -S <src> -B <build> -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-msvc-wine.cmake
#
# MSVC_WINE_DIR: the msvc-wine install (the folder holding bin/x64/cl);
# default ~/.local/share/msvc-wine/msvc, or $MSVC_WINE_DIR.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT MSVC_WINE_DIR)
    if(DEFINED ENV{MSVC_WINE_DIR})
        set(MSVC_WINE_DIR "$ENV{MSVC_WINE_DIR}")
    else()
        set(MSVC_WINE_DIR "$ENV{HOME}/.local/share/msvc-wine/msvc")
    endif()
endif()
set(MSVC_WINE_DIR "${MSVC_WINE_DIR}" CACHE PATH "msvc-wine install (holds bin/x64/cl)")
if(NOT EXISTS "${MSVC_WINE_DIR}/bin/x64/cl")
    message(FATAL_ERROR "No msvc-wine at ${MSVC_WINE_DIR} (bin/x64/cl). Install it with msvc-wine's "
        "vsdownload.py + install.sh (see openmw-mp CI/wine/build_windows.sh), or set MSVC_WINE_DIR.")
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MSVC_WINE_DIR)

set(CMAKE_C_COMPILER   "${MSVC_WINE_DIR}/bin/x64/cl")
set(CMAKE_CXX_COMPILER "${MSVC_WINE_DIR}/bin/x64/cl")
set(CMAKE_RC_COMPILER  "${MSVC_WINE_DIR}/bin/x64/rc")
set(CMAKE_MT           "${MSVC_WINE_DIR}/bin/x64/mt")
set(CMAKE_LINKER       "${MSVC_WINE_DIR}/bin/x64/link")
set(CMAKE_AR           "${MSVC_WINE_DIR}/bin/x64/lib")

# Find libraries and headers only in the target environment.
# The host's pkg-config would hand Linux include paths (libslirp...) to the
# Windows compiler.
set(ENV{PKG_CONFIG_LIBDIR} "/nonexistent-windows-pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
