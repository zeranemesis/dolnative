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
file(GLOB RUNTIME_SOURCES runtime/*.c)
add_executable(dolnative ${GEN_SOURCES} ${RUNTIME_SOURCES})
target_include_directories(dolnative PRIVATE runtime "${GEN_DIR}")
# Generated code leaves unused labels: that warning is noise here.
target_compile_options(dolnative PRIVATE -Wno-unused-label /fp:precise)
