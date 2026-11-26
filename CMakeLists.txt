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

# MusyX (the sound engine most GameCube games link) in native code: AxioDL's decompilation with its PC
# backend (hw_pc.c), which mixes in software where the console used its DSP. Taken from the Marioparty4
# checkout; runtime/musyx.c bridges the game's calls to it.
set(MUSYX_DIR "$ENV{USERPROFILE}/Documents/Marioparty4/extern/musyx" CACHE PATH "MusyX sources (PC backend)")
set(MUSYX_PORT_INCLUDE "$ENV{USERPROFILE}/Documents/Marioparty4/include" CACHE PATH "port/audio_lifetime.h")
set(MUSYX_SOURCES "")
foreach(f seq synth seq_api snd_synthapi stream synthdata synthmacros synthvoice synth_ac synth_adsr synth_vsamples
          synth_dbtab s_data hw_dspctrl hw_volconv snd3d snd_init snd_math snd_midictrl snd_service hardware
          hw_aramdma dsp_import hw_dolphin hw_pc hw_memory hw_lib_dolphin CheapReverb/creverb_fx CheapReverb/creverb
          StdReverb/reverb_fx StdReverb/reverb Delay/delay_fx Chorus/chorus_fx)
  list(APPEND MUSYX_SOURCES "${MUSYX_DIR}/src/musyx/runtime/${f}.c") # same list as its own CMakeLists.txt
endforeach()
add_library(musyx STATIC ${MUSYX_SOURCES})
target_include_directories(musyx PUBLIC "${MUSYX_DIR}/include" PRIVATE "${AURORA_DIR}/include"
  "${AURORA_BUILD}/_deps/sdl3_prebuilt-src/include" "${MUSYX_PORT_INCLUDE}")
target_compile_definitions(musyx PUBLIC MUSY_TARGET=MUSY_TARGET_PC MUSY_VERSION_MAJOR=1 MUSY_VERSION_MINOR=5
  MUSY_VERSION_PATCH=4 PRIVATE TARGET_PC NDEBUG)
target_compile_options(musyx PRIVATE /std:clatest -Wno-everything)
target_link_libraries(dolnative PRIVATE musyx)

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
