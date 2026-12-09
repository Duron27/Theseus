# zlib 1.3.1 as one static libz.a with its two headers. zlib's own CMake builds a shared and a static library (two
# libz on the console) and renames zconf.h in the source tree, which the tools' build reads.
cmake_minimum_required(VERSION 3.20)
project(zlib C)
set(ZLIB_DIR "" CACHE PATH "zlib source tree (v1.3.1)")
add_library(z STATIC)
foreach(name adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate inftrees trees
		uncompr zutil)
	target_sources(z PRIVATE "${ZLIB_DIR}/${name}.c")
endforeach()
target_compile_definitions(z PRIVATE HAVE_UNISTD_H Z_HAVE_UNISTD_H)
target_include_directories(z PUBLIC "${ZLIB_DIR}")
install(TARGETS z ARCHIVE DESTINATION lib)
install(FILES "${ZLIB_DIR}/zlib.h" "${ZLIB_DIR}/zconf.h" DESTINATION include)
