# Cross-compile for PlayStation 4 (Orbis OS) from Linux with the OpenOrbis PS4
# Toolchain (clang + lld against OpenOrbis headers, musl/libc++, and firmware
# stubs) plus PacBrew PS4 portlibs and PS4-OpenGNM/vulkan-ps4.
#
#   cmake -S <src> -B <build> -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/ps4-openorbis.cmake \
#     -DOO_PS4_TOOLCHAIN=/path/to/openorbis \
#     -DPS4_PORTLIBS=/path/to/ps4-portlibs
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(PS4 TRUE)
set(ORBIS TRUE)

if(NOT OO_PS4_TOOLCHAIN)
    if(DEFINED ENV{OO_PS4_TOOLCHAIN} AND NOT "$ENV{OO_PS4_TOOLCHAIN}" STREQUAL "")
        set(OO_PS4_TOOLCHAIN "$ENV{OO_PS4_TOOLCHAIN}")
    else()
        set(OO_PS4_TOOLCHAIN "$ENV{HOME}/cross/openorbis")
    endif()
endif()
set(OO_PS4_TOOLCHAIN "${OO_PS4_TOOLCHAIN}" CACHE PATH "OpenOrbis PS4 Toolchain root (holds link.x, include/, lib/, bin/)")

if(NOT PS4_PORTLIBS)
    if(DEFINED ENV{PS4_PORTLIBS} AND NOT "$ENV{PS4_PORTLIBS}" STREQUAL "")
        set(PS4_PORTLIBS "$ENV{PS4_PORTLIBS}")
    else()
        set(PS4_PORTLIBS "$ENV{HOME}/cross/ps4-portlibs")
    endif()
endif()
set(PS4_PORTLIBS "${PS4_PORTLIBS}" CACHE PATH "PacBrew PS4 OpenOrbis portlibs prefix (include/, lib/)")

list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES OO_PS4_TOOLCHAIN PS4_PORTLIBS)

if(NOT EXISTS "${OO_PS4_TOOLCHAIN}/link.x")
    message(FATAL_ERROR "OpenOrbis PS4 Toolchain not found at ${OO_PS4_TOOLCHAIN} (missing link.x). "
        "Run cmake/ps4-toolchain-setup.sh or set OO_PS4_TOOLCHAIN.")
endif()

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# OpenOrbis provides pthreads directly in libc.a + libkernel.so (no separate libpthread).
set(CMAKE_THREAD_LIBS_INIT "" CACHE STRING "" FORCE)
set(CMAKE_HAVE_THREADS_LIBRARY 1 CACHE INTERNAL "" FORCE)
set(CMAKE_USE_PTHREADS_INIT 1 CACHE INTERNAL "" FORCE)
set(THREADS_PREFER_PTHREAD_FLAG OFF CACHE BOOL "" FORCE)
set(CMAKE_HAVE_LIBC_PTHREAD 1 CACHE INTERNAL "" FORCE)

set(CMAKE_C_COMPILER   clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_AR           llvm-ar CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB       llvm-ranlib CACHE FILEPATH "" FORCE)
set(CMAKE_LINKER       ld.lld CACHE FILEPATH "" FORCE)

set(_ps4_common "--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -DORBIS -D__ORBIS__ -D__PS4__ -DPS4 -D__OPENORBIS__ -D__BSD_VISIBLE -D_BSD_SOURCE -DSOL_IP=0 -isysroot ${OO_PS4_TOOLCHAIN} -isystem ${OO_PS4_TOOLCHAIN}/include -isystem ${OO_PS4_TOOLCHAIN}/include/orbis -I${PS4_PORTLIBS}/include")
set(CMAKE_C_FLAGS_INIT   "${_ps4_common}")
set(CMAKE_CXX_FLAGS_INIT "${_ps4_common} -stdlib=libc++ -isystem ${OO_PS4_TOOLCHAIN}/include/c++/v1")

# Link via clang/clang++ driving ld.lld with OpenOrbis's linker script and CRT.
# Order: crt1.o ... user objects & archives ... system libs ... crtn.o.
set(_ps4_link "-fuse-ld=lld -nostdlib -Wl,-melf_x86_64 -Wl,-pie -Wl,--script=${OO_PS4_TOOLCHAIN}/link.x -Wl,--eh-frame-hdr -Wl,-z,max-page-size=0x4000 -Wl,--gc-sections -Wl,--dynamic-linker,/libexec/ld-elf.so.1 -L${PS4_PORTLIBS}/lib -L${OO_PS4_TOOLCHAIN}/lib")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_ps4_link} ${OO_PS4_TOOLCHAIN}/lib/crt1.o")
set(CMAKE_C_STANDARD_LIBRARIES "-lc -lkernel -lSceLibcInternal -lclang_rt.builtins-x86_64 ${OO_PS4_TOOLCHAIN}/lib/crtn.o" CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD_LIBRARIES "-lc++ -lc++abi -lunwind -lc -lkernel -lSceLibcInternal -lclang_rt.builtins-x86_64 ${OO_PS4_TOOLCHAIN}/lib/crtn.o" CACHE STRING "" FORCE)

# Keep host pkg-config from leaking Linux paths; point strictly at PS4 portlibs.
set(ENV{PKG_CONFIG_LIBDIR} "${PS4_PORTLIBS}/lib/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")

set(CMAKE_FIND_ROOT_PATH "${PS4_PORTLIBS}" "${OO_PS4_TOOLCHAIN}")
set(CMAKE_PREFIX_PATH "${PS4_PORTLIBS}" "${OO_PS4_TOOLCHAIN}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Default OpenOrbis packaging tools.
set(PS4_CREATE_FSELF "${OO_PS4_TOOLCHAIN}/bin/linux/create-fself" CACHE FILEPATH "")
set(PS4_CREATE_GP4   "${OO_PS4_TOOLCHAIN}/bin/linux/create-gp4"   CACHE FILEPATH "")
set(PS4_PKGTOOL      "${OO_PS4_TOOLCHAIN}/bin/linux/PkgTool.Core" CACHE FILEPATH "")

# Convert an OpenOrbis ELF target into eboot.bin (FSELF).
function(ps4_add_fself target)
    cmake_parse_arguments(ARG "" "OUT_DIR;PAID" "" ${ARGN})
    if(NOT ARG_OUT_DIR)
        set(ARG_OUT_DIR "$<TARGET_FILE_DIR:${target}>")
    endif()
    if(NOT ARG_PAID)
        set(ARG_PAID "0x3800000000000011")
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env "OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}"
            ${PS4_CREATE_FSELF}
            "-in=$<TARGET_FILE:${target}>"
            "-out=$<TARGET_FILE:${target}>.oelf"
            "-eboot=${ARG_OUT_DIR}/eboot.bin"
            --paid ${ARG_PAID}
        COMMENT "Creating PS4 FSELF (eboot.bin) for ${target}"
        VERBATIM)
endfunction()
