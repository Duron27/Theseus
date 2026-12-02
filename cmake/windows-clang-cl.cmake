# Cross-compile for Windows x64 from Linux with clang-cl + lld-link (native
# Linux binaries, no Wine at build time) against the MSVC headers, CRT and
# Windows SDK from a msvc-wine install -- the same SDK windows-msvc-wine.cmake
# uses. clang-cl accepts the GNU C extensions (__atomic_*, __attribute__)
# the runtime uses, which cl.exe rejects.
#
#   cmake -S <src> -B <build> -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-clang-cl.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT MSVC_WINE_DIR)
    if(DEFINED ENV{MSVC_WINE_DIR})
        set(MSVC_WINE_DIR "$ENV{MSVC_WINE_DIR}")
    else()
        set(MSVC_WINE_DIR "$ENV{HOME}/.local/share/msvc-wine/msvc")
    endif()
endif()
set(MSVC_WINE_DIR "${MSVC_WINE_DIR}" CACHE PATH "msvc-wine install (holds vc/ and kits/)")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MSVC_WINE_DIR)
file(GLOB _msvc_vers LIST_DIRECTORIES true "${MSVC_WINE_DIR}/vc/tools/msvc/*")
file(GLOB _sdk_vers LIST_DIRECTORIES true "${MSVC_WINE_DIR}/kits/10/include/*")
if(NOT _msvc_vers OR NOT _sdk_vers)
    message(FATAL_ERROR "No MSVC/SDK under ${MSVC_WINE_DIR} (vc/tools/msvc/*, kits/10/include/*): "
        "install msvc-wine or set MSVC_WINE_DIR")
endif()
list(SORT _msvc_vers)
list(SORT _sdk_vers)
list(GET _msvc_vers -1 _vc)
list(GET _sdk_vers -1 _sdkinc)
get_filename_component(_sdkver "${_sdkinc}" NAME)
set(_sdk "${MSVC_WINE_DIR}/kits/10")

set(CMAKE_C_COMPILER   clang-cl)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_LINKER       lld-link)
set(CMAKE_AR           llvm-lib)
set(CMAKE_RC_COMPILER  llvm-rc)
set(CMAKE_MT           llvm-mt)

set(_inc "/imsvc\"${_vc}/include\" /imsvc\"${_sdk}/include/${_sdkver}/ucrt\" /imsvc\"${_sdk}/include/${_sdkver}/um\" /imsvc\"${_sdk}/include/${_sdkver}/shared\"")
set(CMAKE_C_FLAGS_INIT   "--target=x86_64-pc-windows-msvc -fms-compatibility ${_inc}")
set(CMAKE_CXX_FLAGS_INIT "--target=x86_64-pc-windows-msvc -fms-compatibility ${_inc}")
set(_lib "/libpath:\"${_vc}/lib/x64\" /libpath:\"${_sdk}/lib/${_sdkver}/ucrt/x64\" /libpath:\"${_sdk}/lib/${_sdkver}/um/x64\"")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "${_lib}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_lib}")

# The host's pkg-config would hand Linux include paths (libslirp...) to the
# Windows compiler.
set(ENV{PKG_CONFIG_LIBDIR} "/nonexistent-windows-pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")

# The static C/C++ runtime (/MT): no MSVC runtime DLLs to ship, and it
# matches the cross-built glslang (~/cross/glslang-win64).
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
