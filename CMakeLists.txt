# The all-in-one build: the OG Xbox desktop (Theseus) and its emulator
# (xbeloader), with everything they need, from one configure and build.
#
#   cmake -B out                        # Linux: Theseus + xbeloader + Xbox HDD
#   cmake --build out
#   cmake -B out -DTARGET_WINDOWS=ON    # also the Windows .exe files
#   cmake -B out -DBUILD_360=ON         # also xeloader.xex and theseus.xex for the Xbox 360
#   cmake -B out -DTARGET_PS4=ON        # also xbeloader + Theseus for PlayStation 4 (OpenOrbis + vulkan-ps4)
#   cmake -B out -DBUILD_XEMU=OFF       # without xemu (on by default for Linux)
#
# (Not `cmake -B build`: build/ is Theseus's own Makefile.) See ALLINONE.md.
cmake_minimum_required(VERSION 3.20)
project(theseus_allinone NONE)
include(ExternalProject)
include(ProcessorCount)
ProcessorCount(NPROC)
if(NPROC EQUAL 0)
    set(NPROC 4)
endif()

# ── Options ──────────────────────────────────────────────────────────────
option(TARGET_LINUX   "Build xbeloader and Theseus for Linux" ON)
option(TARGET_WINDOWS "Also build xbeloader.exe and theseus.exe for Windows x64 (msvc-wine + clang-cl, mingw-w64)" OFF)
option(BUILD_360      "Also build xeloader.xex and theseus.xex for the Xbox 360 (xsdk toolchain)" OFF)
option(TARGET_PS4     "Also build xbeloader and Theseus for PlayStation 4 (OpenOrbis + PS4-OpenGNM/vulkan-ps4)" OFF)
option(HOMEBREW_STORE "Put the latest Xbox Homebrew Store release in the HDD's Games folder" ON)
option(HOMEBREW_STORE_UPDATE "Download the Homebrew Store again even when it is there" OFF)
option(BUILD_XEMU "Build xemu from source and put it beside Theseus (dist/linux/xemu), for Run Games With: xemu" ON)
set(XEMU_TAG "v0.8.140" CACHE STRING "xemu release tag to build (BUILD_XEMU)")

set(FORKS_OWNER "Duron27" CACHE STRING "GitHub owner of the xbeloader/xboxrecomp/xboxdashboard forks")
option(FORKS_HTTPS "Clone the forks over HTTPS instead of SSH (git@github.com, needs ssh-add)" OFF)
option(FORKS_UPDATE "git pull the cloned forks at every configure" OFF)
set(XBELOADER_BRANCH     "main"       CACHE STRING "xbeloader branch")
set(XBOXRECOMP_BRANCH    "360os-work" CACHE STRING "xboxrecomp branch")
set(XBOXDASHBOARD_BRANCH "360os-work" CACHE STRING "xboxdashboard branch")
set(XENOSWORKS_FORKS_OWNER "Duron27" CACHE STRING
    "GitHub owner of the xsdk and vulkan4xenon forks (BUILD_360); xenosworks for upstream")
set(LOCAL_SOURCES "" CACHE PATH
    "Copy the forks' working trees from this folder (holding xbeloader/, xboxrecomp/, xboxdashboard/) instead of cloning: uncommitted work included")

set(DIST_DIR "${CMAKE_BINARY_DIR}/dist" CACHE PATH "Where the finished programs go (linux/, win64/, xbox360/, ps4/)")
set(XBOX_HDD_DIR "${DIST_DIR}/linux" CACHE PATH
    "The Xbox hard disk folder (C, E, F, G, Games, System). Default: beside Theseus, which is where it looks first")
set(CROSS_DIR "$ENV{HOME}/cross" CACHE PATH "Downloaded cross-compile dependencies (Windows, PlayStation 4)")
set(MSVC_WINE_DIR "$ENV{HOME}/.local/share/msvc-wine/msvc" CACHE PATH "msvc-wine install: MSVC headers, CRT, Windows SDK")
set(XSDK_TOOLCHAIN "$ENV{HOME}/xsdk-gcc" CACHE PATH "powerpc-xsdk-elf toolchain (built when missing, BUILD_360)")
set(XENON_PREFIX "${CMAKE_BINARY_DIR}/xenon-prefix" CACHE PATH
    "Where the Xbox 360 console libraries are installed (BUILD_360: SDL3, SDL2, zlib, libpng, freetype)")
if(DEFINED ENV{OO_PS4_TOOLCHAIN} AND NOT "$ENV{OO_PS4_TOOLCHAIN}" STREQUAL "")
    set(_default_oo_ps4 "$ENV{OO_PS4_TOOLCHAIN}")
else()
    set(_default_oo_ps4 "${CROSS_DIR}/openorbis")
endif()
set(OO_PS4_TOOLCHAIN "${_default_oo_ps4}" CACHE PATH
    "OpenOrbis PS4 Toolchain install (auto-downloaded when missing, TARGET_PS4)")
set(PS4_PORTLIBS "${CROSS_DIR}/ps4-portlibs" CACHE PATH
    "PacBrew PS4 OpenOrbis portlibs (SDL2, SDL2_mixer, libmpv, ffmpeg, curl; auto-downloaded, TARGET_PS4)")
set(PS4_VULKAN_DIR "${CROSS_DIR}/vulkan-ps4" CACHE PATH
    "PS4-OpenGNM/vulkan-ps4 + opengnm + opengnm-psbc + glslang workspace (auto-downloaded and built, TARGET_PS4)")
option(PS4_NATIVE "PS4 xbeloader runs titles natively (flat model, PRX behind a stub eboot) instead of the interpreter" ON)
set(PS4_HOST "" CACHE STRING
    "PS4 address for the ps4_run_* targets (install + launch over GoldHEN/RPI); empty: ps4_cycle.py's default")

# Every program and library the chosen targets need: stops here, with the
# install command, when any is missing.
include(cmake/allinone/check-deps.cmake)

set(SRC  "${CMAKE_BINARY_DIR}/src")
set(TH   "${CMAKE_CURRENT_SOURCE_DIR}")          # this Theseus checkout
set(DIST_LINUX "${DIST_DIR}/linux")
set(DIST_WIN64 "${DIST_DIR}/win64")
set(DIST_360   "${DIST_DIR}/xbox360")
set(DIST_PS4   "${DIST_DIR}/ps4")
set(DOWNLOADS  "${CMAKE_BINARY_DIR}/downloads")
file(MAKE_DIRECTORY "${SRC}" "${DIST_DIR}" "${DOWNLOADS}")

find_package(Git REQUIRED)

# ── Sources ──────────────────────────────────────────────────────────────
# The forks sit side by side in out/src, the layout xbeloader expects
# (../xboxrecomp; the x86 interpreter and JITs are in xbeloader/cpu).
function(get_fork name branch)
    set(dir "${SRC}/${name}")
    if(LOCAL_SOURCES)
        find_program(RSYNC rsync REQUIRED)
        message(STATUS "${name}: copying the working tree from ${LOCAL_SOURCES}/${name}")
        execute_process(COMMAND ${RSYNC} -a --delete
                        --exclude=/.git --exclude=/bin/ --exclude=/build/ --exclude=/build-*/
                        --exclude=/install-*/
                        "${LOCAL_SOURCES}/${name}/" "${dir}/"
                        RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "${name}: copy from ${LOCAL_SOURCES}/${name} failed")
        endif()
        return()
    endif()
    if(FORKS_HTTPS)
        set(url "https://github.com/${FORKS_OWNER}/${name}.git")
    else()
        set(url "git@github.com:${FORKS_OWNER}/${name}.git")
    endif()
    if(NOT EXISTS "${dir}/.git")
        message(STATUS "${name}: cloning ${url} (${branch})")
        execute_process(COMMAND ${GIT_EXECUTABLE} clone --branch ${branch} ${url} "${dir}"
                        RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "${name}: git clone ${url} failed. Over SSH, load your key first "
                    "(ssh-add ~/.ssh/id_rsa), or configure with -DFORKS_HTTPS=ON.")
        endif()
    elseif(FORKS_UPDATE)
        execute_process(COMMAND ${GIT_EXECUTABLE} -C "${dir}" pull --ff-only RESULT_VARIABLE rc)
    endif()
endfunction()

get_fork(xbeloader     ${XBELOADER_BRANCH})
get_fork(xboxrecomp    ${XBOXRECOMP_BRANCH})
get_fork(xboxdashboard ${XBOXDASHBOARD_BRANCH})

# LOCAL_SOURCES: copy the working trees again at every build, not only at
# configure, so an edit there is built by a plain `cmake --build out`.
# rsync keeps the times: ninja recompiles only what changed.
if(LOCAL_SOURCES)
    set(_sync_cmds "")
    foreach(name xbeloader xboxrecomp xboxdashboard)
        list(APPEND _sync_cmds COMMAND ${RSYNC} -a --delete
             --exclude=/.git --exclude=/bin/ --exclude=/build/ --exclude=/build-*/
             --exclude=/install-*/
             "${LOCAL_SOURCES}/${name}/" "${SRC}/${name}/")
    endforeach()
    add_custom_target(local_sources ${_sync_cmds}
        COMMENT "Copying the working trees from ${LOCAL_SOURCES}")
endif()

# Theseus's submodules (bgfx, bx, bimg, projectM), shallow.
foreach(sm bx bimg bgfx projectm)
    if(NOT EXISTS "${TH}/theseus/third-party/${sm}/.git")
        message(STATUS "Theseus: submodule theseus/third-party/${sm}")
        execute_process(COMMAND ${GIT_EXECUTABLE} -C "${TH}" submodule update --init --recursive --depth 1
                                theseus/third-party/${sm}
                        RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "Theseus: git submodule update for ${sm} failed")
        endif()
    endif()
endforeach()

# ── The Xbox hard disk and the Homebrew Store ────────────────────────────
add_custom_target(xbox_hdd ALL
    COMMAND ${CMAKE_COMMAND} -DHDD=${XBOX_HDD_DIR} -P ${TH}/cmake/allinone/make-hdd.cmake
    COMMENT "Xbox HDD folder")
if(HOMEBREW_STORE)
    add_custom_target(homebrew_store ALL
        COMMAND ${CMAKE_COMMAND} -DHDD=${XBOX_HDD_DIR} -DDOWNLOADS=${DOWNLOADS}
                -DUPDATE=${HOMEBREW_STORE_UPDATE} -P ${TH}/cmake/allinone/homebrew-store.cmake
        DEPENDS xbox_hdd
        COMMENT "Xbox Homebrew Store")
endif()

# ── Linux ────────────────────────────────────────────────────────────────
if(TARGET_LINUX)
    # xemu, built from its release tag with its own build.sh, into
    # dist/linux/xemu/ where Theseus looks first. Needs its build packages
    # (Fedora: SDL2 epoxy gtk3 libpcap libsamplerate openssl glib2 pixman
    # libslirp libcurl -devel, meson, ninja). Built once; to rebuild, delete
    # out/src/xemu/dist or change XEMU_TAG.
    if(BUILD_XEMU)
        set(XEMU_SRC "${SRC}/xemu")
        if(NOT EXISTS "${XEMU_SRC}/.git")
            message(STATUS "xemu: cloning ${XEMU_TAG}")
            execute_process(COMMAND ${GIT_EXECUTABLE} clone --depth 1 --branch ${XEMU_TAG}
                                    https://github.com/xemu-project/xemu.git "${XEMU_SRC}"
                            RESULT_VARIABLE rc)
            if(NOT rc EQUAL 0)
                message(FATAL_ERROR "xemu: git clone of ${XEMU_TAG} failed")
            endif()
        else()
            execute_process(COMMAND ${GIT_EXECUTABLE} -C "${XEMU_SRC}" describe --tags --exact-match
                            OUTPUT_VARIABLE _xemu_at OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(NOT _xemu_at STREQUAL XEMU_TAG)
                message(STATUS "xemu: switching ${_xemu_at} -> ${XEMU_TAG}")
                execute_process(COMMAND ${GIT_EXECUTABLE} -C "${XEMU_SRC}" fetch --depth 1 origin tag ${XEMU_TAG})
                execute_process(COMMAND ${GIT_EXECUTABLE} -C "${XEMU_SRC}" checkout -q -f ${XEMU_TAG})
                file(REMOVE_RECURSE "${XEMU_SRC}/dist")
            endif()
        endif()
        # A system glslang (Fedora's static libglslang.a) links without the
        # SPIRV-Tools it needs: always use the copy in xemu's subprojects,
        # its own fallback.
        add_custom_command(OUTPUT "${XEMU_SRC}/dist/xemu"
            COMMAND ${CMAKE_COMMAND} -DXEMU_SRC=${XEMU_SRC} -P ${TH}/cmake/allinone/xemu-patch.cmake
            COMMAND ./build.sh -j${NPROC}
            WORKING_DIRECTORY "${XEMU_SRC}"
            COMMENT "xemu ${XEMU_TAG}" USES_TERMINAL)
        add_custom_target(xemu_linux ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_LINUX}/xemu
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${XEMU_SRC}/dist/xemu ${XEMU_SRC}/dist/LICENSE.txt
                    ${DIST_LINUX}/xemu/
            DEPENDS "${XEMU_SRC}/dist/xemu"
            COMMENT "xemu -> ${DIST_LINUX}/xemu")
    endif()

    # xbeloader writes its programs into its own bin/.
    ExternalProject_Add(xbeloader_linux
        SOURCE_DIR "${SRC}/xbeloader"
        BINARY_DIR "${CMAKE_BINARY_DIR}/build/xbeloader-linux"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel ${NPROC}
        INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_LINUX}
                COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/xbeloader
                        ${SRC}/xbeloader/bin/xbeloader-interp ${DIST_LINUX}/
        BUILD_ALWAYS ON
        USES_TERMINAL_BUILD ON)

    add_custom_target(bgfx_linux
        COMMAND ${CMAKE_COMMAND} -E env JOBS=${NPROC} ${TH}/cmake/allinone/build-bgfx.sh ${TH} linux
        COMMENT "bgfx (Linux)" USES_TERMINAL)
    # Theseus's Makefile builds into out/theseus; the program and what it
    # loads at run time (lib/, Configs/, Data/, Library/) go to dist/linux.
    add_custom_target(theseus_linux ALL
        COMMAND make -C ${TH}/build desktop -j${NPROC} BUILDS_ROOT=${CMAKE_BINARY_DIR}/theseus
        COMMAND ${TH}/cmake/allinone/stage-theseus.sh ${CMAKE_BINARY_DIR}/theseus/desktop ${DIST_LINUX}
        DEPENDS bgfx_linux
        COMMENT "Theseus (Linux)" USES_TERMINAL)
    if(NOT XBOX_HDD_DIR STREQUAL DIST_LINUX)
        add_custom_target(theseus_linux_hdd ALL
            COMMAND ${CMAKE_COMMAND} -DDIST=${DIST_LINUX} -DHDD=${XBOX_HDD_DIR}
                    -P ${TH}/cmake/allinone/theseus-hdd-config.cmake
            DEPENDS theseus_linux xbox_hdd)
    endif()
endif()

# ── Windows x64 ──────────────────────────────────────────────────────────
if(TARGET_WINDOWS)
    add_custom_target(msvc_wine
        COMMAND ${TH}/cmake/msvc-wine-setup.sh ${MSVC_WINE_DIR}
        COMMENT "MSVC headers and SDK (msvc-wine)" USES_TERMINAL)
    add_custom_target(vulkan_win64_deps
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR} MSVC_WINE_DIR=${MSVC_WINE_DIR}
                ${TH}/cmake/windows-vulkan-deps.sh
        DEPENDS msvc_wine
        COMMENT "Vulkan headers + glslang for Windows" USES_TERMINAL)
    ExternalProject_Add(xbeloader_win64
        SOURCE_DIR "${SRC}/xbeloader"
        BINARY_DIR "${CMAKE_BINARY_DIR}/build/xbeloader-win64"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
        CMAKE_GENERATOR Ninja
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
                   -DCMAKE_TOOLCHAIN_FILE=${TH}/cmake/windows-clang-cl.cmake
                   -DMSVC_WINE_DIR=${MSVC_WINE_DIR}
                   -Dglslang_DIR=${CROSS_DIR}/glslang-win64/lib/cmake/glslang
                   -DVulkan_INCLUDE_DIR=${CROSS_DIR}/vulkan-win64/include
                   -DVulkan_LIBRARY=${CROSS_DIR}/vulkan-win64/lib/vulkan-1.lib
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel ${NPROC}
        INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_WIN64}
                COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/xbeloader.exe ${DIST_WIN64}/
        DEPENDS vulkan_win64_deps
        BUILD_ALWAYS ON
        USES_TERMINAL_BUILD ON)
    add_custom_target(theseus_win64 ALL
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR} THESEUS_DIR=${TH}
                BUILDS_ROOT=${CMAKE_BINARY_DIR}/theseus ${TH}/cmake/theseus-windows.sh
        COMMAND ${TH}/cmake/allinone/stage-theseus.sh ${CMAKE_BINARY_DIR}/theseus/desktop-win64 ${DIST_WIN64}
        COMMENT "Theseus (Windows x64)" USES_TERMINAL)
    # Theseus and xbeloader both run make/cmake on the same checkouts;
    # one at a time.
    if(TARGET theseus_linux)
        add_dependencies(theseus_win64 theseus_linux)
    endif()
endif()

# ── Xbox 360 ─────────────────────────────────────────────────────────────
# Everything from source: the xsdk toolchain and SDK, vulkan4xenon, and the
# console libraries (cmake/xenon/), into XENON_PREFIX. Then xeloader.xex and
# theseus.xex go to dist/xbox360.
if(BUILD_360)
    set(XW "${SRC}/xenosworks")
    set(XDEPS "${SRC}/xenon-deps")
    # xsdk and vulkan4xenon come from the forks (they carry the 360 fixes);
    # the rest at the tags openmw-xenon's scripts/fetch.sh pins.
    foreach(spec "https://github.com/${XENOSWORKS_FORKS_OWNER}/xsdk.git|main|${XW}/xsdk"
                 "https://github.com/${XENOSWORKS_FORKS_OWNER}/vulkan4xenon.git|main|${XW}/vulkan4xenon"
                 "https://github.com/xenosworks/SDL-xenon.git|xenon|${XW}/SDL-xenon"
                 "https://github.com/xenosworks/glslang-xenon.git|xenon|${XW}/glslang-xenon"
                 "https://github.com/libsdl-org/sdl2-compat.git|release-2.32.74|${XDEPS}/sdl2-compat"
                 "https://github.com/madler/zlib.git|v1.3.1|${XDEPS}/zlib"
                 "https://github.com/pnggroup/libpng.git|v1.6.44|${XDEPS}/libpng"
                 "https://github.com/freetype/freetype.git|VER-2-13-3|${XDEPS}/freetype")
        string(REPLACE "|" ";" spec "${spec}")
        list(GET spec 0 url)
        list(GET spec 1 branch)
        list(GET spec 2 dir)
        if(NOT EXISTS "${dir}/.git")
            message(STATUS "${url}: cloning (${branch})")
            execute_process(COMMAND ${GIT_EXECUTABLE} clone --branch ${branch} ${url} "${dir}"
                            RESULT_VARIABLE rc)
            if(NOT rc EQUAL 0)
                message(FATAL_ERROR "${url}: clone failed")
            endif()
        endif()
    endforeach()

    # The toolchain (once; about half an hour), then the SDK's library and
    # vulkan4xenon with it.
    set(XENON_GCC_PREFIX "${XSDK_TOOLCHAIN}/bin/powerpc-xsdk-elf-")
    add_custom_target(xsdk_toolchain
        COMMAND ${CMAKE_COMMAND} -E env PREFIX=${XSDK_TOOLCHAIN} JOBS=${NPROC}
                sh -c "test -x '${XENON_GCC_PREFIX}gcc' || bash '${XW}/xsdk/tools/toolchain/build.sh'"
        COMMENT "powerpc-xsdk-elf toolchain (built once, into ${XSDK_TOOLCHAIN})" USES_TERMINAL)
    add_custom_target(xsdk_sdk
        COMMAND make -C ${XW}/xsdk -j${NPROC} TOOLCHAIN=${XENON_GCC_PREFIX} build/libxsdk.a build/host/libxsc.so
        COMMAND make -C ${XW}/vulkan4xenon -j${NPROC} TOOLCHAIN=${XENON_GCC_PREFIX} XSDK=${XW}/xsdk
                build/libvulkan4xenon.a
        DEPENDS xsdk_toolchain
        COMMENT "xsdk's libxsdk.a and vulkan4xenon" USES_TERMINAL)

    # The console libraries, as openmw-xenon's scripts/build-deps.sh builds them.
    set(XENON_CMAKE_ARGS
        -DCMAKE_TOOLCHAIN_FILE=${TH}/cmake/xenon/xenon-toolchain.cmake
        -DXENON_XSDK_DIR=${XW}/xsdk
        -DXENON_PREFIX=${XENON_PREFIX}
        -DXSDK_TOOLCHAIN=${XSDK_TOOLCHAIN}
        -DCMAKE_INSTALL_PREFIX=${XENON_PREFIX}
        -DCMAKE_BUILD_TYPE=RelWithDebInfo
        -DBUILD_SHARED_LIBS=OFF
        -Wno-dev)
    function(xenon_lib name source)
        cmake_parse_arguments(XL "" "" "DEPENDS;ARGS" ${ARGN})
        ExternalProject_Add(xenon_${name}
            SOURCE_DIR "${source}"
            BINARY_DIR "${CMAKE_BINARY_DIR}/build/xenon-${name}"
            DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
            CMAKE_GENERATOR Ninja
            CMAKE_ARGS ${XENON_CMAKE_ARGS} ${XL_ARGS}
            DEPENDS xsdk_sdk ${XL_DEPENDS}
            USES_TERMINAL_BUILD ON)
    endfunction()
    xenon_lib(sdl3 "${XW}/SDL-xenon" ARGS -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF
        -DSDL_TEST_LIBRARY=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_TESTS=OFF)
    xenon_lib(sdl2 "${TH}/cmake/xenon/sdl2compat" DEPENDS xenon_sdl3
        ARGS -DSDL2COMPAT_DIR=${XDEPS}/sdl2-compat)
    xenon_lib(zlib "${TH}/cmake/xenon/zlib" ARGS -DZLIB_DIR=${XDEPS}/zlib)
    xenon_lib(png "${XDEPS}/libpng" DEPENDS xenon_zlib
        ARGS -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF -DPNG_FRAMEWORK=OFF
             -DPNG_HARDWARE_OPTIMIZATIONS=OFF -DSKIP_INSTALL_EXECUTABLES=ON)
    xenon_lib(freetype "${XDEPS}/freetype" DEPENDS xenon_zlib
        ARGS -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_PNG=ON
             -DFT_REQUIRE_ZLIB=ON)
    # glslang-xenon: GLSL to SPIR-V only, as openmw-xenon's renderer builds it.
    # xboxrecomp links its libraries from the build folder.
    set(XENON_GLSLANG_BUILD "${CMAKE_BINARY_DIR}/build/xenon-glslang")
    ExternalProject_Add(xenon_glslang
        SOURCE_DIR "${XW}/glslang-xenon"
        BINARY_DIR "${XENON_GLSLANG_BUILD}"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
        CMAKE_GENERATOR Ninja
        CMAKE_ARGS ${XENON_CMAKE_ARGS} -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DENABLE_GLSLANG_BINARIES=OFF
                   -DGLSLANG_TESTS=OFF -DBUILD_EXTERNAL=OFF -DGLSLANG_ENABLE_INSTALL=OFF
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target glslang glslang-default-resource-limits
        INSTALL_COMMAND ""
        DEPENDS xsdk_sdk
        USES_TERMINAL_BUILD ON)

    ExternalProject_Add(xeloader_360
        SOURCE_DIR "${SRC}/xbeloader"
        BINARY_DIR "${CMAKE_BINARY_DIR}/build/xbeloader-xsdk"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
                   -DCMAKE_TOOLCHAIN_FILE=${TH}/cmake/xenon/xeloader-toolchain.cmake
                   -DXENON_XSDK_DIR=${XW}/xsdk
                   -DXENON_PREFIX=${XENON_PREFIX}
                   -DXSDK_TOOLCHAIN=${XSDK_TOOLCHAIN}
                   -DXENON_V4X_DIR=${XW}/vulkan4xenon
                   -DXBOXRECOMP_SRC=${SRC}/xboxrecomp
                   -DXELOADER_GLSLANG_SRC=${XW}/glslang-xenon
                   -DXELOADER_GLSLANG_LIB=${XENON_GLSLANG_BUILD}/glslang
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel ${NPROC}
        INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_360}
                COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/xbeloader-interp.xex ${DIST_360}/xeloader.xex
        DEPENDS xenon_sdl2 xenon_glslang
        BUILD_ALWAYS ON
        USES_TERMINAL_BUILD ON)

    # Theseus itself: bgfx over vulkan4xenon, then the dashboard (its 360
    # shaders are in Data/shaders/spirv360), packed with its data.
    add_custom_target(theseus_360 ALL
        COMMAND ${CMAKE_COMMAND} -E env XENOSWORKS_DIR=${XW} XSDK_TOOLCHAIN=${XSDK_TOOLCHAIN} JOBS=${NPROC}
                bash ${TH}/cmake/x360-build-bgfx.sh ${TH}
        COMMAND ${CMAKE_COMMAND} -E env XENOSWORKS_DIR=${XW} XENON_PREFIX=${XENON_PREFIX}
                XSDK_TOOLCHAIN=${XSDK_TOOLCHAIN} JOBS=${NPROC}
                bash ${TH}/cmake/x360-build-theseus.sh ${TH}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_360}/theseus
        COMMAND ${CMAKE_COMMAND} -E copy ${TH}/build/x360/theseus.xex ${DIST_360}/theseus/
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${TH}/Configs ${DIST_360}/theseus/Configs
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${TH}/Data ${DIST_360}/theseus/Data
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${TH}/Library ${DIST_360}/theseus/Library
        DEPENDS xenon_sdl2 xenon_png xenon_freetype
        COMMENT "Theseus (Xbox 360)" USES_TERMINAL)
    add_custom_target(xbox360 ALL DEPENDS xeloader_360 theseus_360)
    # Theseus's builds share the bgfx/bx/bimg checkouts; one at a time.
    foreach(_t theseus_linux theseus_win64 theseus_ps4)
        if(TARGET ${_t})
            add_dependencies(theseus_360 ${_t})
        endif()
    endforeach()
endif()

# ── PlayStation 4 ────────────────────────────────────────────────────────
if(TARGET_PS4)
    add_custom_target(ps4_toolchain
        COMMAND ${TH}/cmake/ps4-toolchain-setup.sh ${OO_PS4_TOOLCHAIN} ${PS4_PORTLIBS}
        COMMENT "OpenOrbis PS4 Toolchain + PacBrew PS4 portlibs" USES_TERMINAL)

    add_custom_target(ps4_vulkan_deps
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR}
                OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}
                PS4_PORTLIBS=${PS4_PORTLIBS}
                JOBS=${NPROC}
                ${TH}/cmake/ps4-vulkan-deps.sh ${PS4_VULKAN_DIR}
        DEPENDS ps4_toolchain
        COMMENT "PS4 Vulkan 1.0 stack (PS4-OpenGNM/vulkan-ps4 + opengnm + opengnm-psbc + glslang)" USES_TERMINAL)

    # libsmb2, so games are read off an SMB share on the console.
    set(PS4_LIBSMB2_DIR "${CROSS_DIR}/ps4-libsmb2")
    add_custom_target(ps4_libsmb2
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR}
                OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN} PS4_PORTLIBS=${PS4_PORTLIBS}
                ${TH}/cmake/ps4-libsmb2.sh ${PS4_LIBSMB2_DIR}
        DEPENDS ps4_toolchain
        COMMENT "libsmb2 for PS4 (SMB shares)" USES_TERMINAL)

    # What the package holds. Native: a stub eboot that loads the loader
    # from sce_module/libxbeloader.prx (xbeloader/ps4native). Interpreter:
    # one eboot.
    if(PS4_NATIVE)
        set(_ps4_xbl_stage
            COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/ps4native/eboot.bin ${DIST_PS4}/xbeloader/eboot.bin
            COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_PS4}/xbeloader/sce_module
            COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/ps4native/sce_module/libxbeloader.prx
                    ${DIST_PS4}/xbeloader/sce_module/libxbeloader.prx)
    else()
        set(_ps4_xbl_stage
            COMMAND ${CMAKE_COMMAND} -E copy ${SRC}/xbeloader/bin/eboot.bin ${DIST_PS4}/xbeloader/eboot.bin)
    endif()

    ExternalProject_Add(xbeloader_ps4
        SOURCE_DIR "${SRC}/xbeloader"
        BINARY_DIR "${CMAKE_BINARY_DIR}/build/xbeloader-ps4"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND ""
        CMAKE_GENERATOR Ninja
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
                   -DCMAKE_TOOLCHAIN_FILE=${TH}/cmake/ps4-openorbis.cmake
                   -DOO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}
                   -DPS4_PORTLIBS=${PS4_PORTLIBS}
                   -DPS4_VULKAN_DIR=${PS4_VULKAN_DIR}
                   -Dglslang_DIR=${PS4_VULKAN_DIR}/glslang-ps4/lib/cmake/glslang
                   -DXBELOADER_PS4_NATIVE=${PS4_NATIVE}
                   -DXBOXRECOMP_LIBSMB2_DIR=${PS4_LIBSMB2_DIR}
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel ${NPROC}
        INSTALL_COMMAND ${CMAKE_COMMAND} -E rm -rf ${DIST_PS4}/xbeloader
                COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_PS4}/xbeloader
                ${_ps4_xbl_stage}
                COMMAND ${CMAKE_COMMAND} -E env OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}
                        ${TH}/cmake/ps4-make-pkg.sh
                        ${DIST_PS4}/xbeloader ${DIST_PS4}/xbeloader.pkg
                        "xbeloader" "XBEL00001" "IV0000-XBEL00001_00-XBELOADERPS40000"
                        ${TH}/build/icon.png
        DEPENDS ps4_vulkan_deps ps4_libsmb2
        BUILD_ALWAYS ON
        USES_TERMINAL_BUILD ON)

    # Theseus's package carries the loader: games run in it, not in Theseus
    # (desktop/xbox_embed.cpp). Native: its stub eboot as xbeloader.bin and
    # its module; Theseus switches to the stub to start a game.
    if(PS4_NATIVE)
        set(_ps4_th_loader
            COMMAND ${CMAKE_COMMAND} -E copy ${DIST_PS4}/xbeloader/eboot.bin ${DIST_PS4}/theseus/xbeloader.bin
            COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_PS4}/theseus/sce_module
            COMMAND ${CMAKE_COMMAND} -E copy ${DIST_PS4}/xbeloader/sce_module/libxbeloader.prx
                    ${DIST_PS4}/theseus/sce_module/libxbeloader.prx)
    else()
        set(_ps4_th_loader "")
    endif()

    add_custom_target(theseus_ps4 ALL
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR} THESEUS_DIR=${TH}
                OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}
                PS4_PORTLIBS=${PS4_PORTLIBS}
                PS4_VULKAN_DIR=${PS4_VULKAN_DIR}
                PS4_LIBSMB2_DIR=${PS4_LIBSMB2_DIR}
                PS4_XBOXRECOMP_SRC=${SRC}/xboxrecomp/src
                JOBS=${NPROC}
                BUILDS_ROOT=${CMAKE_BINARY_DIR}/theseus
                ${TH}/cmake/theseus-ps4.sh
        COMMAND ${TH}/cmake/allinone/stage-theseus.sh ${CMAKE_BINARY_DIR}/theseus/desktop-ps4 ${DIST_PS4}/theseus
        ${_ps4_th_loader}
        COMMAND ${CMAKE_COMMAND} -E env OO_PS4_TOOLCHAIN=${OO_PS4_TOOLCHAIN}
                ${TH}/cmake/ps4-make-pkg.sh
                ${DIST_PS4}/theseus ${DIST_PS4}/theseus.pkg
                "Theseus" "THES00001" "IV0000-THES00001_00-THESEUSPS4000000"
                ${TH}/build/icon.png
        DEPENDS ps4_vulkan_deps ps4_libsmb2 xbeloader_ps4
        COMMENT "Theseus (PlayStation 4)" USES_TERMINAL)
    if(TARGET theseus_win64)
        add_dependencies(theseus_ps4 theseus_win64)
    elseif(TARGET theseus_linux)
        add_dependencies(theseus_ps4 theseus_linux)
    endif()

    # Install and launch on the console (GoldHEN BinLoader on, Remote Package
    # Installer installed): cmake --build out --target ps4_run_xbeloader.
    # Not part of the default build.
    if(PS4_HOST)
        set(_ps4_host --host ${PS4_HOST})
    else()
        set(_ps4_host "")
    endif()
    add_custom_target(ps4_run_xbeloader
        COMMAND python3 ${TH}/tools/ps4_cycle.py ${_ps4_host}
                --payloads ${DIST_PS4}/payloads --pkg ${DIST_PS4}/xbeloader.pkg
                --title XBEL00001 --log /data/xbeloader/xbeloader.log --wait 45
                --save-dir ${CMAKE_BINARY_DIR}/ps4-logs
        DEPENDS xbeloader_ps4 ps4_payloads
        COMMENT "Install + launch xbeloader on the PS4" USES_TERMINAL)
    add_custom_target(ps4_run_theseus
        COMMAND python3 ${TH}/tools/ps4_cycle.py ${_ps4_host}
                --payloads ${DIST_PS4}/payloads --pkg ${DIST_PS4}/theseus.pkg
                --title THES00001 --wait 45 --save-dir ${CMAKE_BINARY_DIR}/ps4-logs
        DEPENDS theseus_ps4 ps4_payloads
        COMMENT "Install + launch Theseus on the PS4" USES_TERMINAL)

    # Dev-loop payloads: elfldr.bin (to GoldHEN BinLoader 9090) and the
    # launcher daemon (to elfldr 9021), sent by tools/ps4_cycle.py.
    add_custom_target(ps4_payloads ALL
        COMMAND ${CMAKE_COMMAND} -E env CROSS_DIR=${CROSS_DIR}
                ${TH}/cmake/ps4-payloads.sh ${DIST_PS4}/payloads
        COMMENT "PS4 payloads (elfldr + launcher daemon)" USES_TERMINAL)
endif()

if(TARGET local_sources)
    foreach(t xbeloader_linux theseus_linux xbeloader_win64 theseus_win64 xeloader_360
              xbeloader_ps4 theseus_ps4)
        if(TARGET ${t})
            add_dependencies(${t} local_sources)
        endif()
    endforeach()
endif()

message(STATUS "")
message(STATUS "Programs:   ${DIST_DIR}")
message(STATUS "Xbox HDD:   ${XBOX_HDD_DIR}")
message(STATUS "Targets:    Linux ${TARGET_LINUX}, Windows ${TARGET_WINDOWS}, Xbox 360 ${BUILD_360}, PS4 ${TARGET_PS4}")
