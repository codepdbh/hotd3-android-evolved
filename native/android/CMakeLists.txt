# libmain.so: the recompiled hod3pc.exe (recomp/generated, made locally from the user's own copy), PCRecomp's
# win32hle core (patched: patches/pcrecomp-hotd3.patch) and this port's runtime, with SDL3 and OpenGL ES 3.
cmake_minimum_required(VERSION 3.22)
project(hotd3 C)

set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
set(HLE ${ROOT}/upstream/pcrecomp/runtime/win32hle)
set(RT32 ${ROOT}/upstream/pcrecomp/runtime/recomp32)
set(GEN ${ROOT}/recomp/generated)
if(NOT EXISTS ${GEN}/recomp_dispatch.c)
  message(FATAL_ERROR "recomp/generated is missing: run scripts/generate_recomp.py on your hod3pc.exe first")
endif()

set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory(${HOTD3_SDL3_DIR} sdl3 EXCLUDE_FROM_ALL)

file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN}/recomp_0*.c)
list(APPEND GEN_SOURCES ${GEN}/recomp_dispatch.c)
file(GLOB HLE_SOURCES CONFIGURE_DEPENDS ${HLE}/*.c)
list(FILTER HLE_SOURCES EXCLUDE REGEX "_selftest\\.c$|/(dsound|gdidc|present|screen|host)\\.c$")
file(GLOB_RECURSE RT_SOURCES CONFIGURE_DEPENDS ${ROOT}/runtime/*.c)
list(FILTER RT_SOURCES EXCLUDE REGEX "d3d8_backend_null\\.c$")

add_library(main SHARED ${GEN_SOURCES} ${HLE_SOURCES} ${RT_SOURCES})
target_include_directories(main PRIVATE ${RT32} ${HLE} ${GEN} ${ROOT}/runtime/graphics ${ROOT}/runtime/input)
target_compile_definitions(main PRIVATE HOTD3_NO_MAIN
    # loops look at handing the machine over every 8192 back edges (65536 upstream): a sound decoder or loader gives
    # it back to the drawing thread within a fraction of a millisecond (host_lite.c's priority thread)
    RECOMP_YIELD_EVERY=0x2000u)
# the lifted C: -O2 (measured on a Redmi Note 8 in play, where one core runs the game: see DEVELOPMENT_STATUS);
# everything is built without warnings, the generated code's are expected
set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
target_compile_options(main PRIVATE -w -fno-strict-aliasing)
target_link_libraries(main PRIVATE SDL3::SDL3-shared GLESv3 EGL android log m)
target_link_options(main PRIVATE -Wl,-z,max-page-size=16384)
