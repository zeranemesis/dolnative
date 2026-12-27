cmake_minimum_required(VERSION 3.25)
project(dolnative_menu LANGUAGES CXX)

# The game menu: the discs of a few folders (banner and title read from the disc), the enhancement settings,
# and a game prepared and launched through tools/dolnative.py, the menu coming back when it closes.
# A project of its own (no game needed). SDL3: the one the games' build fetched, else downloaded,
# or -DSDL3_DIR=<SDL3>/cmake.
# What it asks of the system is in windows.hpp and linux.hpp. `python tools/dolnative.py` builds and opens it.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded) # starts on a PC without Visual C++'s DLLs
if(NOT DEFINED DOLN_ROOT) # (the package's launcher finds its tools next to itself)
  get_filename_component(DOLN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
endif()
include(FetchContent)

if(NOT WIN32)
  enable_language(C)
  if(NOT SDL3_DIR) # the same version as Aurora's, built here
    set(sdl "$ENV{LOCALAPPDATA}/dolnative/build/_deps/sdl-src")
    if(EXISTS "${sdl}/CMakeLists.txt" AND NOT FETCHCONTENT_SOURCE_DIR_SDL)
      set(FETCHCONTENT_SOURCE_DIR_SDL "${sdl}")
    endif()
    set(SDL_SHARED OFF)
    set(SDL_STATIC ON)
    set(SDL_TEST_LIBRARY OFF)
    FetchContent_Declare(sdl GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-3.4.10 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(sdl)
  else()
    find_package(SDL3 REQUIRED CONFIG)
  endif()
  find_package(Freetype REQUIRED)
  find_package(Fontconfig REQUIRED)
  find_package(Threads REQUIRED)
  if(NOT sdl_SOURCE_DIR) # for stb_image.h, which SDL's sources hold
    FetchContent_Declare(sdl GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-3.4.10 GIT_SHALLOW TRUE SOURCE_SUBDIR none)
    FetchContent_MakeAvailable(sdl)
  endif()
  add_executable(dolnative_menu menu.cpp ../runtime/linux/windows.c)
  target_include_directories(dolnative_menu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${sdl_SOURCE_DIR}/src/video")
  target_compile_options(dolnative_menu PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/linux/crt.h" -Wall)
  target_compile_definitions(dolnative_menu PRIVATE DOLN_ROOT="${DOLN_ROOT}")
  target_link_libraries(dolnative_menu PRIVATE SDL3::SDL3 Freetype::Freetype Fontconfig::Fontconfig Threads::Threads m)
  return()
endif()

enable_language(RC)
if(NOT SDL3_DIR AND EXISTS "$ENV{LOCALAPPDATA}/dolnative/build/_deps/sdl3_prebuilt-src/cmake")
  set(SDL3_DIR "$ENV{LOCALAPPDATA}/dolnative/build/_deps/sdl3_prebuilt-src/cmake")
elseif(NOT SDL3_DIR) # first launch, no game built yet: the same package as Aurora's
  FetchContent_Declare(sdl3_prebuilt DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    URL https://github.com/encounter/sdl3-build/releases/download/v3.4.10/SDL3-windows-amd64.tar.gz)
  FetchContent_MakeAvailable(sdl3_prebuilt)
  set(SDL3_DIR "${sdl3_prebuilt_SOURCE_DIR}/cmake")
endif()
find_package(SDL3 REQUIRED CONFIG)
add_executable(dolnative_menu WIN32 menu.cpp logo.rc)
target_include_directories(dolnative_menu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(dolnative_menu PRIVATE SDL3::SDL3 gdi32 ole32 shell32 advapi32)
target_compile_definitions(dolnative_menu PRIVATE DOLN_ROOT="${DOLN_ROOT}" UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(dolnative_menu PRIVATE /W4 /utf-8)
add_custom_command(TARGET dolnative_menu POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3> "$<TARGET_FILE_DIR:dolnative_menu>")
