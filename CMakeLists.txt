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

set(B "${AURORA_BUILD}")
target_link_libraries(dolnative PRIVATE
  ${B}/extern/aurora/aurora_card.lib ${B}/extern/aurora/aurora_dvd.lib ${B}/_deps/nod_prebuilt-src/lib/nod.lib
  ${B}/extern/aurora/aurora_gx.lib ${B}/_deps/png-build/libpng16_static.lib ${B}/extern/aurora/aurora_mtx.lib
  ${B}/extern/aurora/aurora_os.lib ${B}/extern/aurora/aurora_vi.lib ${B}/extern/aurora/aurora_pad.lib
  ${B}/extern/aurora/aurora_si.lib ${B}/extern/aurora/aurora_core.lib ${B}/_deps/xxhash-build/xxhash.lib
  ${B}/extern/aurora/extern/sqlite3.lib ${B}/_deps/tracy-build/TracyClient.lib ${B}/_deps/zstd-build/lib/zstd_static.lib
  ${B}/extern/aurora/extern/imgui.lib ${B}/extern/aurora/extern/imgui_backends.lib
  ${B}/extern/aurora/extern/rmlui_backends.lib ${B}/_deps/dawn_prebuilt-src/lib/webgpu_dawn.lib
  ${B}/_deps/abseil-cpp-build/absl/abseil_dll.lib ${B}/_deps/fmt-build/fmt.lib ${B}/rmlui_debugger.lib ${B}/rmlui.lib
  ${B}/_deps/freetype-build/freetype.lib ${B}/_deps/zlib-build/zlib.lib ${B}/_deps/sdl3_prebuilt-src/lib/SDL3.lib
  wbemuuid comsuppw ntdll DXGI ws2_32 dbghelp)

# Runtime DLLs of that build next to the executable.
foreach(dll SDL3 dxcompiler dxil fmt freetype nod rmlui rmlui_debugger webgpu_dawn zlib1)
  add_custom_command(TARGET dolnative POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${B}/${dll}.dll" "$<TARGET_FILE_DIR:dolnative>")
endforeach()
add_custom_command(TARGET dolnative POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
  "${B}/bin/abseil_dll.dll" "$<TARGET_FILE_DIR:dolnative>")
