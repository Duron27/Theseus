# SDL2's API on the console: sdl2-compat (SDL2COMPAT_DIR, unmodified) over SDL-xenon's SDL3, in one static
# libSDL2.a, with an SDL2Config.cmake for find_package(SDL2). sdl2-compat builds static only on Linux and loads SDL3
# with dlopen; here SDL3 is linked in with its SDL_* symbols renamed SDL3_* (rename_sdl3.py) and dlfcn.c stands in for
# the loader. SDL3 must be installed in CMAKE_INSTALL_PREFIX first (the allinone build's xenon_sdl3 step).
cmake_minimum_required(VERSION 3.20)
project(sdl2compat_xenon C)

set(SDL2COMPAT_DIR "" CACHE PATH "sdl2-compat source tree (release-2.32.74)")
set(COMPAT_DIR "${SDL2COMPAT_DIR}")
if(NOT EXISTS "${COMPAT_DIR}/src/sdl2_compat.c")
	message(FATAL_ERROR "No sdl2-compat at SDL2COMPAT_DIR (${COMPAT_DIR})")
endif()
set(SDL3_ARCHIVE "${CMAKE_INSTALL_PREFIX}/lib/libSDL3.a")
set(SDL3_INCLUDE "${CMAKE_INSTALL_PREFIX}/include")
if(NOT EXISTS "${SDL3_ARCHIVE}")
	message(FATAL_ERROR "No SDL3 at ${SDL3_ARCHIVE}")
endif()
string(REPLACE "-objdump" "-objcopy" XENON_OBJCOPY "${CMAKE_OBJDUMP}")
string(REPLACE "-objdump" "-nm" XENON_NM "${CMAKE_OBJDUMP}")

set(RENAMED "${CMAKE_CURRENT_BINARY_DIR}/libSDL3-renamed.a")
set(TABLE "${CMAKE_CURRENT_BINARY_DIR}/sdl3_symbols.c")
add_custom_command(OUTPUT "${RENAMED}" "${TABLE}"
	COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/rename_sdl3.py" "${XENON_NM}" "${XENON_OBJCOPY}" "${SDL3_ARCHIVE}"
		"${RENAMED}" "${TABLE}"
	DEPENDS "${SDL3_ARCHIVE}" "${CMAKE_CURRENT_SOURCE_DIR}/rename_sdl3.py"
	VERBATIM)

configure_file("${COMPAT_DIR}/include/SDL2/SDL_revision.h.cmake" "${CMAKE_CURRENT_BINARY_DIR}/include/SDL2/SDL_revision.h"
	@ONLY)
# xsdk's GCC defines __unix__, so SDL_config.h takes the Unix config; as sdl2-compat's CMake does, with no X11.
set(SDL2COMPAT_DISABLE_X11 ON)
configure_file("${COMPAT_DIR}/include/SDL2/SDL_config_unix.h.cmake" "${CMAKE_CURRENT_BINARY_DIR}/include/SDL2/SDL_config_unix.h")

add_library(sdl2compat STATIC "${COMPAT_DIR}/src/sdl2_compat.c" "${COMPAT_DIR}/src/dynapi/SDL_dynapi.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/dlfcn.c" "${TABLE}")
# Its loader's Unix path, with this dlfcn.h; SDL3's headers for its declarations of SDL3's API.
target_compile_definitions(sdl2compat PRIVATE SDL_PLATFORM_UNIX=1 _REENTRANT "SDL2COMPAT_REVISION=\"xenon\"")
target_include_directories(sdl2compat PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include"
	"${CMAKE_CURRENT_BINARY_DIR}/include" "${COMPAT_DIR}/include" "${COMPAT_DIR}/include/SDL2" "${SDL3_INCLUDE}")

# One archive: sdl2-compat, then SDL3 renamed.
set(MERGED "${CMAKE_CURRENT_BINARY_DIR}/libSDL2.a")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/merge.mri"
	"CREATE ${MERGED}\nADDLIB $<TARGET_FILE:sdl2compat>\nADDLIB ${RENAMED}\nSAVE\nEND\n")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/merge-generated.mri"
	INPUT "${CMAKE_CURRENT_BINARY_DIR}/merge.mri")
add_custom_command(OUTPUT "${MERGED}"
	COMMAND "${CMAKE_COMMAND}" -E rm -f "${MERGED}"
	COMMAND "${CMAKE_AR}" -M < "${CMAKE_CURRENT_BINARY_DIR}/merge-generated.mri"
	COMMAND "${CMAKE_RANLIB}" "${MERGED}"
	DEPENDS sdl2compat "${RENAMED}"
	VERBATIM)
add_custom_target(sdl2_merged ALL DEPENDS "${MERGED}")

install(FILES "${MERGED}" DESTINATION lib)
file(GLOB SDL2_HEADERS "${COMPAT_DIR}/include/SDL2/*.h")
install(FILES ${SDL2_HEADERS} "${CMAKE_CURRENT_BINARY_DIR}/include/SDL2/SDL_revision.h"
	"${CMAKE_CURRENT_BINARY_DIR}/include/SDL2/SDL_config_unix.h" DESTINATION include/SDL2)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/SDL2Config.cmake" "${CMAKE_CURRENT_SOURCE_DIR}/SDL2ConfigVersion.cmake"
	DESTINATION lib/cmake/SDL2)
