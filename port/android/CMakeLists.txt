# PSP2i for Android, native part (built by app/build.gradle).
#
#   libmain.so         the psprecomp runtime (with online play: the MMO client,
#                      the F2 menu), the SDL3 host (host/sdl_main.c),
#                      the GE on OpenGL ES 3.0 (host/gl_ge.c) and the game's
#                      generated code (build/gen) when it is there
#   libSDL3.so         SDL3, from SDL_DIR (the source app/build.gradle fetches)
#   libpsp2i_atrac.so  the LGPL ATRAC decoder (atrac_dll/), loaded at run time
#
# build/gen is the C that allegrexrecomp generates from your own decrypted
# EBOOT.BIN; it is derived from the game, so the repository does not carry it.
# Without it the app builds (src/gen_stub.c) and says so when started.

cmake_minimum_required(VERSION 3.22)
project(psp2i_android C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(PSPRECOMP_DIR ${PORT}/../psprecomp)
if(NOT SDL_DIR OR NOT EXISTS ${SDL_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "SDL_DIR must point at SDL3's source (app/build.gradle fetches it)")
endif()

add_subdirectory(${SDL_DIR} SDL EXCLUDE_FROM_ALL)
# Online play, as on the desktop: the MMO client through our server (client_config.toml in the
# app's data folder; without one, a server on the local network is looked for). ENet is fetched.
set(ENABLE_MMO_NET ON CACHE BOOL "Build the online client (always on)" FORCE)
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)
add_subdirectory(${PORT}/atrac_dll atrac_dll)

get_filename_component(_PSP2I_ROOT ${PORT}/.. ABSOLUTE)
set(PSP2I_GEN_DIR ${_PSP2I_ROOT}/build/gen CACHE PATH "Generated game code (allegrexrecomp emit)")
if(EXISTS ${PSP2I_GEN_DIR}/recomp_funcs.c)
    # ~200 MB of C in one file is more than clang can hold while optimising
    # (it ran out of memory with 32 GB): split_gen.py cuts it into parts that
    # compile alone, without debug information (-g0). -O2: the parts are small
    # enough for it, and the game's CPU work is most of a frame on a phone.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(SPLIT_DIR ${CMAKE_BINARY_DIR}/gen_split)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/split_gen.py
                            ${PSP2I_GEN_DIR}/recomp_funcs.c ${SPLIT_DIR} 24
                    RESULT_VARIABLE split_rc)
    if(NOT split_rc EQUAL 0)
        message(FATAL_ERROR "split_gen.py could not split build/gen/recomp_funcs.c")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PSP2I_GEN_DIR}/recomp_funcs.c)
    file(GLOB GEN_PARTS ${SPLIT_DIR}/recomp_part_*.c)
    set(GAME_SOURCES ${GEN_PARTS} ${PSP2I_GEN_DIR}/recomp_imports.c)
    set_source_files_properties(${GEN_PARTS} PROPERTIES COMPILE_OPTIONS "-O2;-g0")
    set(HAVE_GAME_CODE ON)
    message(STATUS "PSP2i: building with the game code in build/gen")
else()
    set(GAME_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/gen_stub.c)
    set(HAVE_GAME_CODE OFF)
    message(STATUS "PSP2i: no build/gen; the app will build but cannot start the game")
endif()

add_library(main SHARED
    ${PORT}/host/sdl_main.c
    ${PORT}/host/gl_ge.c
    ${PORT}/host/gl_load.c
    ${PORT}/host/atrac_at3.c
    ${PORT}/host/camera.c
    ${PORT}/host/framerate.c
    ${PORT}/host/menu.c
    ${PORT}/host/texpack.c
    ${PORT}/host/postfx.c
    ${PORT}/host/h264_mediacodec.c
    ${PORT}/host/mmo_client.c
    ${PORT}/host/party_ui.c
    ${PORT}/host/charswap.c
    ${PORT}/host/lobby.c
    ${PORT}/host/infra.c
    ${PORT}/host/rewards.c
    ${PORT}/host/gamelog.c
    ${PORT}/host/logfile.c
    ${GAME_SOURCES})
target_include_directories(main PRIVATE ${PORT}/host ${PSP2I_GEN_DIR} ${CMAKE_BINARY_DIR}/gen_split
    ${PORT}/third_party/xxhash ${PORT}/third_party/stb)
target_compile_definitions(main PRIVATE PSP2I_GLES)
if(NOT HAVE_GAME_CODE)
    target_compile_definitions(main PRIVATE PSP2I_NO_GAME_CODE)
endif()
include(${PORT}/savecrypt.cmake)
target_link_libraries(main PRIVATE psprecomp psp2i_savecrypt SDL3::SDL3 android log m dl mediandk)
