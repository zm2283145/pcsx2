add_library(pcsx2-xdelta3 STATIC
	include/pcsx2_xdelta3.h
	src/pcsx2_xdelta3.c
	src/xdelta3.h
	src/xdelta3-cfgs.h
	src/xdelta3-decode.h
	src/xdelta3-djw.h
	src/xdelta3-fgk.h
	src/xdelta3-hash.h
	src/xdelta3-internal.h
	src/xdelta3-list.h
	src/xdelta3-second.h
)

# xdelta3.c is #included by pcsx2_xdelta3.c rather than compiled on its own.
set_source_files_properties(src/xdelta3.c PROPERTIES HEADER_FILE_ONLY TRUE)
target_sources(pcsx2-xdelta3 PRIVATE src/xdelta3.c)

target_include_directories(pcsx2-xdelta3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(pcsx2-xdelta3 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
	target_compile_options(pcsx2-xdelta3 PRIVATE -w)
endif()

add_library(xdelta3::xdelta3 ALIAS pcsx2-xdelta3)
