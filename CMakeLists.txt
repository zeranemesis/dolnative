cmake_minimum_required(VERSION 3.20)
project(dolnative C)

# Generated code of one game (tools/recomp.py output): cmake -DGEN_DIR=<out> ...
set(GEN_DIR "" CACHE PATH "directory written by tools/recomp.py")
if(NOT GEN_DIR)
  message(FATAL_ERROR "set GEN_DIR to the tools/recomp.py output directory")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "build with clang-cl (-DCMAKE_C_COMPILER=clang-cl)")
endif()

file(GLOB GEN_SOURCES "${GEN_DIR}/*.c")
add_library(game SHARED ${GEN_SOURCES} runtime/runtime.c)
target_include_directories(game PRIVATE runtime "${GEN_DIR}")
# Guest code reads uninitialised registers and leaves unused labels: those warnings are noise here.
target_compile_options(game PRIVATE -Wno-unused-label -Wno-unused-variable /fp:precise)
set_target_properties(game PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
