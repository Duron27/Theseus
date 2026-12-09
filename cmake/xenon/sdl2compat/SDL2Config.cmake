# SDL2 on the console: sdl2-compat over SDL3 in one static libSDL2.a (xenon/sdl2compat).
get_filename_component(_sdl2_prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(SDL2_INCLUDE_DIRS "${_sdl2_prefix}/include" "${_sdl2_prefix}/include/SDL2")
set(SDL2_LIBRARIES SDL2::SDL2)
if(NOT TARGET SDL2::SDL2)
	add_library(SDL2::SDL2 STATIC IMPORTED)
	set_target_properties(SDL2::SDL2 PROPERTIES
		IMPORTED_LOCATION "${_sdl2_prefix}/lib/libSDL2.a"
		INTERFACE_INCLUDE_DIRECTORIES "${SDL2_INCLUDE_DIRS}")
	add_library(SDL2::SDL2main INTERFACE IMPORTED)
endif()
set(SDL2_FOUND TRUE)
unset(_sdl2_prefix)
