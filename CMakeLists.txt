cmake_minimum_required(VERSION 3.20)
project(dolnative C CXX)

# Generated code of one game (tools/recomp.py output): cmake -DGEN_DIR=<out> ...
set(GEN_DIR "" CACHE PATH "directory written by tools/recomp.py")
if(NOT GEN_DIR)
  message(FATAL_ERROR "set GEN_DIR to the tools/recomp.py output directory")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "build with clang-cl (-DCMAKE_C_COMPILER=clang-cl)")
endif()

# Aurora (GX on WebGPU, window, input): sources and an existing build of them.
# shortcut: reuses the Marioparty4 checkout and its MSVC build; build Aurora here once dolnative stands alone.
set(AURORA_DIR "$ENV{USERPROFILE}/Documents/Marioparty4/extern/aurora" CACHE PATH "Aurora sources")
set(AURORA_BUILD "$ENV{USERPROFILE}/Documents/Marioparty4/build/x-windows-ci-msvc" CACHE PATH "build that contains Aurora")
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded) # same CRT as that build (/MT)

file(GLOB GEN_SOURCES "${GEN_DIR}/*.c")
file(GLOB RUNTIME_SOURCES runtime/*.c runtime/games/*.c)
add_executable(dolnative ${GEN_SOURCES} ${RUNTIME_SOURCES})
target_include_directories(dolnative PRIVATE runtime "${GEN_DIR}" "${AURORA_DIR}/include"
  "${AURORA_BUILD}/_deps/sdl3_prebuilt-src/include")
target_compile_definitions(dolnative PRIVATE TARGET_PC AURORA AURORA_ENABLE_GX)
# Generated code leaves unused labels: that warning is noise here.
target_compile_options(dolnative PRIVATE -Wno-unused-label /fp:precise)
# Debug info for the runtime only (the generated code is too big for it to be worth the build time).
set_source_files_properties(${RUNTIME_SOURCES} PROPERTIES COMPILE_OPTIONS /Z7)
target_link_options(dolnative PRIVATE /DEBUG)

# Link what partyboard.exe links in that build (its build.ninja), minus the game itself, so this follows
# however that build was configured (abseil static or DLL, libpng static or DLL...).
set(B "${AURORA_BUILD}")
file(STRINGS "${B}/build.ninja" NINJA_LINES)
set(IN_PB OFF)
set(AURORA_LIBS "")
foreach(line IN LISTS NINJA_LINES)
  if(line MATCHES "^build partyboard\\.exe:")
    set(IN_PB ON)
  elseif(IN_PB AND line MATCHES "^  LINK_LIBRARIES = (.*)$")
    separate_arguments(items WINDOWS_COMMAND "${CMAKE_MATCH_1}")
    foreach(item IN LISTS items)
      if(item MATCHES "\\.lib$" AND NOT item MATCHES "^(dol|aurora_main|musyx|extern\\\\musyx|extern\\\\aurora\\\\aurora_main)")
        if(EXISTS "${B}/${item}")
          list(APPEND AURORA_LIBS "${B}/${item}")
        else()
          list(APPEND AURORA_LIBS "${item}")
        endif()
      endif()
    endforeach()
    break()
  endif()
endforeach()
list(FILTER AURORA_LIBS EXCLUDE REGEX "(dol\\.lib|aurora_main\\.lib|musyx[^/]*\\.lib)$")
if(NOT AURORA_LIBS)
  message(FATAL_ERROR "no partyboard.exe link line in ${B}/build.ninja")
endif()
target_link_libraries(dolnative PRIVATE ${AURORA_LIBS} dbghelp)

# Runtime DLLs of that build next to the executable (not the game's own: *Dll.dll, dol.dll).
file(GLOB AURORA_DLLS "${B}/*.dll" "${B}/bin/*.dll" "${B}/_deps/png-build/libpng16.dll")
list(FILTER AURORA_DLLS EXCLUDE REGEX "([Dd][Ll][Ll]|/dol)\\.dll$")
foreach(dll IN LISTS AURORA_DLLS)
  add_custom_command(TARGET dolnative POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${dll}" "$<TARGET_FILE_DIR:dolnative>")
endforeach()
