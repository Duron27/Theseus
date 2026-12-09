# Looks for every program and library the chosen targets need, at configure
# time, and stops with one list of what's missing and the command that
# installs it (Arch, Fedora, Debian/Ubuntu), instead of failing halfway
# through a build.
#
# Each requirement: KIND|NAME|ARCH|FEDORA|DEBIAN, where KIND is
#   prog    a program on PATH
#   pkg     a pkg-config module
#   cmake   a CMake package (its <name>Config.cmake)
#   header  a C header on the default include path
#   python  a Python 3 module
# and the last three are the packages that provide it (space separated).

find_package(PkgConfig QUIET)

set(_deps_missing "")
set(_deps_arch "")
set(_deps_fedora "")
set(_deps_debian "")

function(_dep_check spec what)
    string(REPLACE "|" ";" spec "${spec}")
    list(GET spec 0 kind)
    list(GET spec 1 name)
    list(GET spec 2 arch)
    list(GET spec 3 fedora)
    list(GET spec 4 debian)
    string(MAKE_C_IDENTIFIER "${kind}_${name}" id)
    set(found FALSE)
    if(kind STREQUAL "prog")
        find_program(_dep_${id} ${name})
        if(_dep_${id})
            set(found TRUE)
        endif()
    elseif(kind STREQUAL "pkg")
        if(PKG_CONFIG_FOUND)
            execute_process(COMMAND ${PKG_CONFIG_EXECUTABLE} --exists ${name} RESULT_VARIABLE rc)
            if(rc EQUAL 0)
                set(found TRUE)
            endif()
        endif()
    elseif(kind STREQUAL "cmake")
        # Its config file only: loading it would need a language enabled,
        # and this project enables none.
        string(TOLOWER "${name}" lname)
        find_file(_dep_${id} NAMES ${name}Config.cmake ${lname}-config.cmake
                  PATH_SUFFIXES lib/cmake/${name} lib64/cmake/${name} share/${name}/cmake)
        if(_dep_${id})
            set(found TRUE)
        endif()
    elseif(kind STREQUAL "header")
        find_path(_dep_${id} ${name})
        if(_dep_${id})
            set(found TRUE)
        endif()
    elseif(kind STREQUAL "python")
        execute_process(COMMAND python3 -c "import ${name}" RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
        if(rc EQUAL 0)
            set(found TRUE)
        endif()
    endif()
    if(NOT found)
        set(_deps_missing "${_deps_missing}\n  ${what}: ${name} (${kind})" PARENT_SCOPE)
        foreach(d arch fedora debian)
            string(REPLACE " " ";" pk "${${d}}")
            set(l ${_deps_${d}})
            list(APPEND l ${pk})
            list(REMOVE_DUPLICATES l)
            set(_deps_${d} "${l}" PARENT_SCOPE)
        endforeach()
    endif()
endfunction()

macro(dep_require what)
    foreach(spec ${ARGN})
        _dep_check("${spec}" "${what}")
    endforeach()
endmacro()

# ── Always ───────────────────────────────────────────────────────────────
dep_require("build"
    "prog|git|git|git|git"
    "prog|make|make|make|make"
    "prog|pkg-config|pkgconf|pkgconf-pkg-config|pkg-config"
    "prog|python3|python|python3|python3"
    "prog|curl|curl|curl|curl")

# ── Linux: Theseus, xbeloader, xemu ──────────────────────────────────────
if(TARGET_LINUX)
    dep_require("Linux (Theseus, xbeloader)"
        "prog|c++|gcc|gcc-c++|g++"
        "pkg|sdl2|sdl2|SDL2-devel|libsdl2-dev"
        "pkg|SDL2_mixer|sdl2_mixer|SDL2_mixer-devel|libsdl2-mixer-dev"
        "pkg|mpv|mpv|mpv-libs-devel|libmpv-dev"
        "pkg|libcurl|curl|libcurl-devel|libcurl4-openssl-dev"
        "pkg|libavcodec|ffmpeg|ffmpeg-devel|libavcodec-dev"
        "pkg|libavutil|ffmpeg|ffmpeg-devel|libavutil-dev"
        "pkg|libswscale|ffmpeg|ffmpeg-devel|libswscale-dev"
        "pkg|opus|opus|opus-devel|libopus-dev"
        "pkg|openssl|openssl|openssl-devel|libssl-dev"
        "pkg|epoxy|libepoxy|libepoxy-devel|libepoxy-dev"
        "pkg|slirp|libslirp|libslirp-devel|libslirp-dev"
        "pkg|vulkan|vulkan-icd-loader|vulkan-loader-devel|libvulkan-dev"
        "header|vulkan/vulkan.h|vulkan-headers|vulkan-headers|libvulkan-dev"
        "cmake|glslang|glslang|glslang-devel|glslang-dev"
        "pkg|SPIRV-Tools|spirv-tools|spirv-tools-devel|spirv-tools"
        "prog|rsync|rsync|rsync|rsync")
    if(BUILD_XEMU)
        dep_require("Linux (xemu)"
            "prog|meson|meson|meson|meson"
            "prog|ninja|ninja|ninja-build|ninja-build"
            "pkg|gtk+-3.0|gtk3|gtk3-devel|libgtk-3-dev"
            "pkg|glib-2.0|glib2|glib2-devel|libglib2.0-dev"
            "pkg|pixman-1|pixman|pixman-devel|libpixman-1-dev"
            "pkg|libpcap|libpcap|libpcap-devel|libpcap-dev"
            "pkg|samplerate|libsamplerate|libsamplerate-devel|libsamplerate0-dev")
    endif()
endif()

# ── Windows x64, cross-built here; MSVC's headers and SDK through wine ───
if(TARGET_WINDOWS)
    dep_require("Windows"
        "prog|clang-cl|clang|clang|clang"
        "prog|lld-link|lld|lld|lld"
        "prog|llvm-lib|llvm|llvm|llvm"
        "prog|llvm-rc|llvm|llvm|llvm"
        "prog|llvm-dlltool|llvm|llvm|llvm"
        "prog|x86_64-w64-mingw32-g++|mingw-w64-gcc|mingw64-gcc-c++|g++-mingw-w64-x86-64"
        "prog|7z|7zip|p7zip-plugins|p7zip-full"
        "prog|ninja|ninja|ninja-build|ninja-build"
        "prog|wine|wine|wine|wine"
        "prog|msiextract|msitools|msitools|msitools"
        "header|vulkan/vulkan.h|vulkan-headers|vulkan-headers|libvulkan-dev"
        "header|vk_video/vulkan_video_codecs_common.h|vulkan-headers|vulkan-headers|libvulkan-dev")
endif()

# ── PlayStation 4 (OpenOrbis) ─────────────────────────────────────────────
if(TARGET_PS4)
    dep_require("PlayStation 4"
        "prog|clang|clang|clang|clang"
        "prog|clang++|clang|clang|clang"
        "prog|ld.lld|lld|lld|lld"
        "prog|llvm-ar|llvm|llvm|llvm"
        "prog|llvm-ranlib|llvm|llvm|llvm"
        "prog|ninja|ninja|ninja-build|ninja-build"
        "python|mako|python-mako|python3-mako|python3-mako"
        "prog|unzip|unzip|unzip|unzip")
    # The PS4 payload SDK (cmake/ps4-payloads.sh) takes the first LLVM 15-21
    # it finds (llvm-config-21 ... llvm-config-15, then llvm-config) and
    # needs that version's clang and ld.lld.
    set(_ps4_llvm "")
    foreach(v 21 20 19 18 17 16 15 "")
        if(v STREQUAL "")
            find_program(_ps4_llvm_config_any llvm-config)
            set(_cfg "${_ps4_llvm_config_any}")
        else()
            find_program(_ps4_llvm_config_${v} llvm-config-${v})
            set(_cfg "${_ps4_llvm_config_${v}}")
        endif()
        if(_cfg)
            execute_process(COMMAND ${_cfg} --version OUTPUT_VARIABLE _ver OUTPUT_STRIP_TRAILING_WHITESPACE)
            execute_process(COMMAND ${_cfg} --bindir OUTPUT_VARIABLE _bindir OUTPUT_STRIP_TRAILING_WHITESPACE)
            string(REGEX MATCH "^[0-9]+" _major "${_ver}")
            set(_ps4_llvm "${_major}")
            break()
        endif()
    endforeach()
    if(_ps4_llvm STREQUAL "" OR _ps4_llvm GREATER 21 OR _ps4_llvm LESS 15)
        dep_require("PlayStation 4 payloads (LLVM 15-21)"
            "prog|llvm-config-21|llvm21 clang21 lld21|llvm21-devel clang21 lld21|llvm-21 clang-21 lld-21")
    else()
        # The packaged suffix: Arch llvmNN, Fedora llvmNN, Debian llvm-NN.
        foreach(tool clang ld.lld)
            if(NOT EXISTS "${_bindir}/${tool}")
                if(tool STREQUAL "clang")
                    set(_pk "clang${_ps4_llvm}|clang${_ps4_llvm}|clang-${_ps4_llvm}")
                else()
                    set(_pk "lld${_ps4_llvm}|lld${_ps4_llvm}|lld-${_ps4_llvm}")
                endif()
                dep_require("PlayStation 4 payloads (LLVM ${_ps4_llvm} in ${_bindir})"
                    "prog|${_bindir}/${tool}|${_pk}")
            endif()
        endforeach()
    endif()
endif()

# ── Xbox 360 (xsdk) ───────────────────────────────────────────────────────
if(BUILD_360)
    dep_require("Xbox 360"
        "prog|gcc|gcc|gcc|gcc"
        "prog|ninja|ninja|ninja-build|ninja-build"
        "prog|patch|patch|patch|patch")
    # Building the powerpc-xsdk-elf GCC from its tarballs, when it isn't there yet.
    if(NOT EXISTS "${XSDK_TOOLCHAIN}/bin/powerpc-xsdk-elf-gcc")
        dep_require("Xbox 360 toolchain (GCC build)"
            "prog|g++|gcc|gcc-c++|g++"
            "prog|bison|bison|bison|bison"
            "prog|flex|flex|flex|flex"
            "prog|makeinfo|texinfo|texinfo|texinfo"
            "header|gmp.h|gmp|gmp-devel|libgmp-dev"
            "header|mpfr.h|mpfr|mpfr-devel|libmpfr-dev"
            "header|mpc.h|libmpc|libmpc-devel|libmpc-dev")
    endif()
endif()

if(_deps_missing)
    list(JOIN _deps_arch " " _arch)
    list(JOIN _deps_fedora " " _fedora)
    list(JOIN _deps_debian " " _debian)
    # The distro's own command first, when we can tell which it is.
    set(_os "")
    if(EXISTS /etc/os-release)
        file(STRINGS /etc/os-release _osr REGEX "^(ID|ID_LIKE)=")
        string(TOLOWER "${_osr}" _os)
    endif()
    if(_os MATCHES "arch")
        set(_cmd "  sudo pacman -S --needed ${_arch}")
    elseif(_os MATCHES "fedora|rhel")
        set(_cmd "  sudo dnf install ${_fedora}")
    elseif(_os MATCHES "debian|ubuntu")
        set(_cmd "  sudo apt install ${_debian}")
    else()
        set(_cmd "  Arch:          sudo pacman -S --needed ${_arch}\n"
                 "  Fedora:        sudo dnf install ${_fedora}\n"
                 "  Debian/Ubuntu: sudo apt install ${_debian}")
        string(JOIN "" _cmd ${_cmd})
    endif()
    message(FATAL_ERROR
        "Missing build dependencies:${_deps_missing}\n\n"
        "Install them with:\n${_cmd}\n\n"
        "then configure again. (Package names for other distros: "
        "Arch: ${_arch} | Fedora: ${_fedora} | Debian/Ubuntu: ${_debian})")
endif()
message(STATUS "Build dependencies: all found")
