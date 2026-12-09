# cmake -DXEMU_SRC=<xemu checkout> -P xemu-patch.cmake
#
# xemu links a system glslang when meson finds one, but Fedora's static
# libglslang.a needs SPIRV-Tools that xemu doesn't link. Make it always use
# the glslang in its own subprojects, which is its fallback anyway.
file(READ "${XEMU_SRC}/meson.build" text)
string(REGEX REPLACE "\n  libglslang = dependency\\('glslang'[^\n]*"
       "\n  libglslang = not_found  # theseus-allinone: the bundled glslang" patched "${text}")
if(NOT patched STREQUAL text)
    file(WRITE "${XEMU_SRC}/meson.build" "${patched}")
    message(STATUS "xemu: meson.build uses the bundled glslang")
endif()
