# All-in-one build

This branch (`allinone`) of Theseus builds the whole OG Xbox desktop from one
CMake configure and build. That is Theseus itself, the xbeloader emulator it
launches games with, and a ready Xbox hard disk folder containing the Homebrew
Store.

```sh
cmake -B out            # not "build": that is Theseus's own Makefile folder
cmake --build out
./out/dist/linux/theseus
```

## What it does

1. **Sources.** It clones the forks next to each other in `out/src`:

   | Fork | Branch (cache variable) |
   |---|---|
   | `Duron27/xbeloader` | `main` (`XBELOADER_BRANCH`) |
   | `Duron27/xboxrecomp` | `360os-work` (`XBOXRECOMP_BRANCH`) |
   | `Duron27/xboxdashboard` | `360os-work` (`XBOXDASHBOARD_BRANCH`) |
   | `Duron27/xbox360` | `main` (`XBOX360_BRANCH`) |

   - Theseus is built from this checkout. Its submodules (bx, bimg, bgfx,
     projectM) are fetched shallow if they are missing.
   - Cloning uses SSH by default, so load your key first:
     `ssh-add ~/.ssh/id_rsa`. Use `-DFORKS_HTTPS=ON` to clone over HTTPS.
   - `-DFORKS_UPDATE=ON` pulls the clones at every configure.
   - `-DLOCAL_SOURCES=/path/to/360_OS` copies your own working trees
     (`xbeloader/`, `xboxrecomp/`, ...) instead of cloning, uncommitted
     changes included. Use it to test work before it is pushed.
2. **Linux programs.** They go to `out/dist/linux`: `xbeloader`,
   `xbeloader-interp` and `theseus` (with its `lib/`, `Configs/`, `Data/` and
   `Library/`). Theseus finds the xbeloader next to it.
3. **The Xbox hard disk.** It goes in `XBOX_HDD_DIR`, which defaults to
   `out/dist/linux`, the folder Theseus looks in first. Layout:
   - `C/`
   - `E/` with `UDATA/`, `TDATA/`, `TitleCache/`
   - `F/` and `G/`
   - `Games/`
   - `System/` with `Cache/`, `SystemData/`, `TitleData/`, `UserData/`
     and `xbeloader.env`

   The partition images (`System/Partition*.img`) are created by xbeloader
   when a game first needs them. No dashboard or game files are ever copied
   in. Put your games in `Games/`, one folder each (`Name/default.xbe` or
   `Name/game/default.xbe`) or as `Name.iso`.

   If you point `XBOX_HDD_DIR` somewhere else, the Theseus install is made
   portable (`portable.txt`). Its `UserData/Configs/desktop.ini` then gets
   `XboxRootDir` set to that folder.
4. **The Homebrew Store.** The latest release of
   [Team-Resurgent/XboxHomebrewStoreApp](https://github.com/Team-Resurgent/XboxHomebrewStoreApp)
   goes in `Games/XboxHomebrewStore/game/`, with its
   `Games/XboxHomebrewStore/xbeloader.env` (`RECOMP_VK_SCALE=4`).
   - Turn it off with `-DHOMEBREW_STORE=OFF`.
   - Get a newer release with `-DHOMEBREW_STORE_UPDATE=ON`.

### Windows: `-DTARGET_WINDOWS=ON`

The output goes to `out/dist/win64`:

- **`xbeloader.exe`** is built with clang-cl and lld-link against the MSVC
  headers, CRT and Windows SDK.
  - Those come from [msvc-wine](https://github.com/mstorsjo/msvc-wine), set
    up the way openmw-mp's Wine CI does (`cmake/msvc-wine-setup.sh`, in
    `MSVC_WINE_DIR`).
  - Running it accepts Microsoft's license for the VS 2022 Build Tools.
  - The NV2A Vulkan back end is built with Vulkan headers, a `vulkan-1.dll`
    import library and glslang cross-built into `CROSS_DIR`
    (`cmake/windows-vulkan-deps.sh`).
  - The guest CPU is the x86 interpreter. Native execution on Windows is
    work in progress.
- **`theseus.exe`** uses Theseus's own mingw-w64 target
  (`cmake/theseus-windows.sh`). It fetches the prebuilt mingw SDL2, SDL2_mixer,
  libmpv and curl into `CROSS_DIR`, and builds bgfx with mingw.
- More details are in `cmake/WINDOWS.md`.

Requirements:
- clang, lld and llvm (clang-cl, lld-link, llvm-lib, llvm-rc, llvm-dlltool)
- mingw64-gcc-c++, ninja, p7zip, msitools, python3, wine

### Xbox 360: `-DBUILD_360=ON`

The output goes to `out/dist/xbox360`: `xeloader.xex`, and `theseus/theseus.xex`
with its `Configs/`, `Data/` and `Library/` beside it (`game:` on the console).
Everything comes from source; no openmw-xenon checkout is needed:

- clones the xenosworks SDK and console libraries into `out/src/xenosworks`:
  `xsdk` and `vulkan4xenon` from the forks (`XENOSWORKS_FORKS_OWNER`, main),
  `SDL-xenon` and `glslang-xenon` (xenon);
- clones sdl2-compat 2.32.74, zlib 1.3.1, libpng 1.6.44 and freetype 2.13.3
  into `out/src/xenon-deps`;
- builds the `powerpc-xsdk-elf` toolchain with xsdk's
  `tools/toolchain/build.sh` if `XSDK_TOOLCHAIN` (`~/xsdk-gcc`) has none
  (about half an hour, once);
- builds xsdk's `libxsdk.a` and `libvulkan4xenon.a`;
- builds the console libraries into `XENON_PREFIX` (`out/xenon-prefix`) with
  `cmake/xenon/xenon-toolchain.cmake`: SDL3, SDL2 over it as one static
  `libSDL2.a` (`cmake/xenon/sdl2compat`), zlib (`cmake/xenon/zlib`), libpng,
  freetype, and glslang-xenon (GLSL to SPIR-V only);
- builds xbeloader with `cmake/xenon/xeloader-toolchain.cmake`;
- builds bgfx for the 360 (`cmake/x360-build-bgfx.sh`) and Theseus
  (`cmake/x360-build-theseus.sh`).

### PlayStation 4: `-DTARGET_PS4=ON`

The output goes to `out/dist/ps4`:
- `out/dist/ps4/xbeloader/eboot.bin` and `out/dist/ps4/xbeloader.pkg`
- `out/dist/ps4/theseus/eboot.bin` (with `Configs/`, `Data/`, `Library/`) and `out/dist/ps4/theseus.pkg`

Everything required is downloaded and built automatically into `CROSS_DIR` (`~/cross`) unless already present:
- **OpenOrbis PS4 Toolchain** (`OpenOrbis/OpenOrbis-PS4-Toolchain` v0.5.4 Linux release) into `OO_PS4_TOOLCHAIN` (defaults to `$ENV{OO_PS4_TOOLCHAIN}` if set, otherwise `~/cross/openorbis`).
- **PacBrew PS4 OpenOrbis portlibs** (`SDL2`, `SDL2_mixer`, `libmpv`, `ffmpeg`, `libopus`, `libcurl`, `mbedtls`, etc.) into `PS4_PORTLIBS` (`~/cross/ps4-portlibs`) without requiring root or Arch `pacman`.
- **PS4 Vulkan 1.0 stack** (`PS4-OpenGNM/vulkan-ps4`, `PS4-OpenGNM/opengnm`, `PS4-OpenGNM/opengnm-psbc`, `KhronosGroup/Vulkan-Headers`, `KhronosGroup/SPIRV-Headers`) and cross-built **glslang** into `PS4_VULKAN_DIR` (`~/cross/vulkan-ps4`).
- **bgfx / bx / bimg** cross-compiled for PS4 with its Vulkan renderer wired to `vulkan-ps4` (keeping the submodules clean).

Requirements:
- clang, clang++, lld (`ld.lld`), llvm (`llvm-ar`, `llvm-ranlib`), ninja, curl, python3, `python3-mako`

## Linux requirements

- **Build tools:** cmake 3.20+, git, make, a C/C++17 compiler, pkg-config.
- **xbeloader:** SDL2, libepoxy, libslirp, Vulkan headers and loader, glslang,
  SPIRV-Tools.
- **Theseus:** SDL2_mixer, libmpv, libcurl, ffmpeg, opus. See the top of
  `build/Makefile`.

Fedora:

```sh
sudo dnf install cmake git make gcc-c++ pkgconf-pkg-config SDL2-devel \
    SDL2_mixer-devel libepoxy-devel libslirp-devel vulkan-loader-devel \
    vulkan-headers glslang-devel spirv-tools-devel mpv-libs-devel \
    libcurl-devel ffmpeg-devel opus-devel rsync
```
