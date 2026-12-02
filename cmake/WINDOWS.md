# Windows builds (cross-compiled from Linux)

One command:

    cmake/build-windows.sh            # runtime + xbeloader.exe + Theseus
    cmake/build-windows.sh xbeloader  # xbeloader/bin/xbeloader.exe
    cmake/build-windows.sh runtime    # xboxrecomp runtime libraries -> build-win64/xboxrecomp
    cmake/build-windows.sh theseus    # Theseus -> ~/builds/theseus/desktop-win64/theseus.exe

Toolchains (same SDK as openmw-mp's Wine build, `~/.local/share/msvc-wine/msvc`,
override with `MSVC_WINE_DIR`):

- `windows-clang-cl.cmake`: clang-cl + lld-link, MSVC headers/CRT/Windows SDK
  from msvc-wine. Native Linux tools, no Wine needed to compile. The default.
- `windows-msvc-wine.cmake`: real `cl.exe` under Wine (openmw-mp
  `CI/wine/build_windows.sh`). `WIN_TOOLCHAIN=msvc-wine cmake/build-windows.sh runtime`.
  It configures, but cl rejects the GNU C in the runtime (`__atomic_*` in
  xbox_va.h, `__attribute__((weak))`), so it fails to build today.

Theseus uses its own mingw-w64 cross target (`Theseus/build/Makefile`,
`desktop-win64`): `theseus-windows.sh` fetches the prebuilt mingw SDL2,
SDL2_mixer, libmpv and curl into `~/cross` and builds bgfx with mingw first.
Needs `mingw64-gcc-c++`, curl, 7z.

Run under Wine: `cd ~/builds/theseus/desktop-win64 && wine theseus.exe`.

## xbeloader on Windows

`cmake/build-windows.sh xbeloader` builds `xbeloader/bin/xbeloader.exe` with
clang-cl:
- The CPU is the x86 interpreter (`interp_cpu.c`), in the guest-address-table
  model (`XBOXRECOMP_GUEST_TABLE`, forced on for WIN32). `native_cpu.c` stays
  Linux only: it needs an LDT segment for the guest FS, `wrfsbase` and
  SIGSEGV/ucontext handling.
- POSIX calls go through `xboxrecomp/src/platform/win_shim/win_posix.h`
  (pthread over SRW locks and condition variables, clock_gettime, nanosleep,
  setenv) and `win_mman.h` (anonymous mmap over VirtualAlloc). Crashes print
  through an unhandled-exception filter.
- The window is the runtime's Win32 window (`video/fb_present.c`).
- The NV2A Vulkan back end builds when `cmake/windows-vulkan-deps.sh` has run
  once. It puts the Vulkan headers plus a `vulkan-1.dll` import library into
  `~/cross/vulkan-win64`, and glslang 16.2.0 built with clang-cl into
  `~/cross/glslang-win64`. Without them the CPU rasteriser draws.
- A title's quick reboot (Morrowind's Default.xbe to morrowind.xbe) starts a
  new xbeloader.exe process. The old process hides its window, suspends its
  threads and exits with the new process's exit code.
- Disc images (xiso.c) are compiled out on Windows. Use an extracted folder.
  UNC paths (`\\server\share\...`) are passed through as they are.

Run under Wine: `wine xbeloader/bin/xbeloader.exe 'Z:\path\to\default.xbe'`.
Set `RECOMP_XBOX_ROOT` to a writable folder for the HDD partitions.
