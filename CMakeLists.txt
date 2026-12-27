cmake_minimum_required(VERSION 3.25)
project(dolnative C CXX)

# Generated code of one game (tools/recomp.py output): cmake -DGEN_DIR=<out> ...
set(GEN_DIR "" CACHE PATH "directory written by tools/recomp.py")
option(DOLN_ENGINE "The engine alone, for games compiled apart from it as a game.dll (tools/engine.py)" OFF)
if(NOT GEN_DIR AND NOT DOLN_ENGINE)
  message(FATAL_ERROR "set GEN_DIR to the tools/recomp.py output directory")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "build C with clang-cl (-DCMAKE_C_COMPILER=clang-cl)")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded) # /MT everywhere: one CRT for the game, Aurora and MusyX

# One ThinLTO job per ~3 GB of RAM, at most one per core: one per core ran Mario Party 7's link out of memory on
# 32 GB, and a PC with less RAM fails sooner. A compiler takes far less (about 200 MB): one per GB
cmake_host_system_information(RESULT ram_mb QUERY TOTAL_PHYSICAL_MEMORY)
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR doln_jobs "${ram_mb} / 3072")
if(doln_jobs LESS 1)
  set(doln_jobs 1)
elseif(doln_jobs GREATER cores)
  set(doln_jobs ${cores})
endif()
math(EXPR doln_compilers "${ram_mb} / 1024")
if(doln_compilers LESS 1)
  set(doln_compilers 1)
elseif(doln_compilers GREATER cores)
  set(doln_compilers ${cores})
endif()
set_property(GLOBAL APPEND PROPERTY JOB_POOLS doln_compile=${doln_compilers})
set(CMAKE_JOB_POOL_COMPILE doln_compile)

# ---- Aurora (GX on WebGPU, window, input, memory card): the submodule plus our patch
set(AURORA_DIR "${CMAKE_SOURCE_DIR}/extern/aurora")
if(NOT EXISTS "${AURORA_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "extern/aurora is empty: git submodule update --init")
endif()
execute_process(COMMAND git apply --reverse --check "${CMAKE_SOURCE_DIR}/patches/aurora.patch"
                WORKING_DIRECTORY "${AURORA_DIR}" RESULT_VARIABLE patched OUTPUT_QUIET ERROR_QUIET)
if(NOT patched EQUAL 0)
  execute_process(COMMAND git apply "${CMAKE_SOURCE_DIR}/patches/aurora.patch"
                  WORKING_DIRECTORY "${AURORA_DIR}" RESULT_VARIABLE applied ERROR_QUIET)
  if(NOT applied EQUAL 0)
    # an older patch is in place (the patch changed in an update): back to the submodule's own files, then this one
    message(STATUS "extern/aurora holds another version of patches/aurora.patch: restoring it, then patching")
    # what was there is kept first: it may be work not yet in the patch
    execute_process(COMMAND git add -N . WORKING_DIRECTORY "${AURORA_DIR}" ERROR_QUIET)
    string(TIMESTAMP now "%Y%m%d-%H%M%S")
    execute_process(COMMAND git diff OUTPUT_FILE "${CMAKE_BINARY_DIR}/aurora-replaced-${now}.patch"
                    WORKING_DIRECTORY "${AURORA_DIR}" ERROR_QUIET)
    execute_process(COMMAND git reset -q WORKING_DIRECTORY "${AURORA_DIR}")
    execute_process(COMMAND git checkout -- . WORKING_DIRECTORY "${AURORA_DIR}")
    execute_process(COMMAND git clean -fdq WORKING_DIRECTORY "${AURORA_DIR}")
    execute_process(COMMAND git apply "${CMAKE_SOURCE_DIR}/patches/aurora.patch"
                    WORKING_DIRECTORY "${AURORA_DIR}" RESULT_VARIABLE applied)
  endif()
  if(NOT applied EQUAL 0)
    message(FATAL_ERROR "patches/aurora.patch does not apply to extern/aurora")
  endif()
endif()
set(AURORA_ENABLE_GX ON CACHE BOOL "" FORCE)
set(AURORA_ENABLE_CARD ON CACHE BOOL "" FORCE)
set(AURORA_ENABLE_DVD OFF CACHE BOOL "" FORCE) # the disc is read by runtime/natives_dvd.c
set(AURORA_ENABLE_RMLUI OFF CACHE BOOL "" FORCE)
add_subdirectory("${AURORA_DIR}" aurora EXCLUDE_FROM_ALL)

# ---- MusyX (third_party/musyx, see ORIGIN.md): the sound engine, mixing in software
set(MUSYX_DIR "${CMAKE_SOURCE_DIR}/third_party/musyx")
set(MUSYX_SOURCES "")
foreach(f seq synth seq_api snd_synthapi stream synthdata synthmacros synthvoice synth_ac synth_adsr synth_vsamples
          synth_dbtab s_data hw_dspctrl hw_volconv snd3d snd_init snd_math snd_midictrl snd_service hardware
          hw_aramdma dsp_import hw_dolphin hw_pc hw_memory hw_lib_dolphin CheapReverb/creverb_fx CheapReverb/creverb
          StdReverb/reverb_fx StdReverb/reverb Delay/delay_fx Chorus/chorus_fx)
  list(APPEND MUSYX_SOURCES "${MUSYX_DIR}/src/musyx/runtime/${f}.c")
endforeach()
add_library(musyx STATIC ${MUSYX_SOURCES})
target_include_directories(musyx PUBLIC "${MUSYX_DIR}/include" PRIVATE "${AURORA_DIR}/include" "${MUSYX_DIR}/port_include")
target_compile_definitions(musyx PUBLIC MUSY_TARGET=MUSY_TARGET_PC MUSY_VERSION_MAJOR=1 MUSY_VERSION_MINOR=5
  MUSY_VERSION_PATCH=4 PRIVATE TARGET_PC NDEBUG)
target_compile_options(musyx PRIVATE /std:clatest -Wno-everything)
target_link_libraries(musyx PRIVATE SDL3::SDL3)

# ---- rcheevos (RetroAchievements' client library, MIT): fetched once, no CMake of its own
include(FetchContent)
FetchContent_Declare(rcheevos GIT_REPOSITORY https://github.com/RetroAchievements/rcheevos.git GIT_TAG v12.5.0
                     GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(rcheevos)
file(GLOB RC_SOURCES "${rcheevos_SOURCE_DIR}/src/*.c" "${rcheevos_SOURCE_DIR}/src/rapi/*.c"
     "${rcheevos_SOURCE_DIR}/src/rcheevos/*.c" "${rcheevos_SOURCE_DIR}/src/rhash/*.c")
list(FILTER RC_SOURCES EXCLUDE REGEX "rc_libretro|raintegration")
add_library(rcheevos STATIC ${RC_SOURCES})
target_include_directories(rcheevos PUBLIC "${rcheevos_SOURCE_DIR}/include")
target_compile_definitions(rcheevos PUBLIC RC_CLIENT_SUPPORTS_HASH PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(rcheevos PRIVATE -Wno-everything)

# ---- the game
if(NOT DOLN_ENGINE)
  file(GLOB GEN_SOURCES "${GEN_DIR}/*.c")
endif()
file(GLOB RUNTIME_SOURCES runtime/*.c runtime/*.cpp runtime/games/*.c)
if(DOLN_ENGINE)
  set(code dolnative_runtime)
  add_library(dolnative_runtime OBJECT ${RUNTIME_SOURCES})
  target_compile_definitions(dolnative_runtime PRIVATE DOLN_ENGINE)
  # both written by tools/engine.py, from what the engine's objects define and miss
  add_executable(dolnative $<TARGET_OBJECTS:dolnative_runtime> "${CMAKE_BINARY_DIR}/engine_game.c")
  target_compile_definitions(dolnative PRIVATE DOLN_ENGINE TARGET_PC AURORA AURORA_ENABLE_GX)
  target_include_directories(dolnative PRIVATE runtime)
  set_property(TARGET dolnative APPEND PROPERTY LINK_DEPENDS "${CMAKE_BINARY_DIR}/engine.def")
  target_link_options(dolnative PRIVATE "/DEF:${CMAKE_BINARY_DIR}/engine.def" "/IMPLIB:${CMAKE_BINARY_DIR}/engine.lib")
  target_link_libraries(dolnative_runtime PRIVATE aurora::core aurora::gx aurora::card aurora::pad aurora::vi aurora::si
    aurora::mtx aurora::os musyx rcheevos SDL3::SDL3)
  add_custom_target(engine_parts DEPENDS dolnative_runtime aurora::core aurora::gx aurora::card aurora::pad aurora::vi
    aurora::si aurora::mtx aurora::os musyx rcheevos)
else()
  set(code dolnative)
  add_executable(dolnative ${GEN_SOURCES} ${RUNTIME_SOURCES})
endif()
set_target_properties(${code} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
# Generated files include "funcs.h" from their own directory. Keep the shared
# runtime compile commands independent of the selected game.
target_include_directories(${code} PRIVATE runtime)
target_compile_definitions(${code} PRIVATE TARGET_PC AURORA AURORA_ENABLE_GX DOLN_FAST_MEM)
# Detect host features without compiling the entire game with -march=native.
set(DOLN_CPU "auto" CACHE STRING "x86-64 CPU profile: auto, sse2, avx2 or avx512")
set(cpu "${DOLN_CPU}")
if(cpu STREQUAL "auto")
  set(cpu sse2)
  if(NOT CMAKE_CROSSCOMPILING)
    execute_process(COMMAND "${CMAKE_C_COMPILER}" --driver-mode=gcc -march=native -E -P
                    "${CMAKE_SOURCE_DIR}/tools/cpu_profile.c" OUTPUT_VARIABLE detected
                    OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE probe)
    if(probe EQUAL 0 AND detected MATCHES "^(sse2|avx2|avx512)$")
      set(cpu "${detected}")
    endif()
  endif()
endif()
set(cpu_flags "")
if(cpu STREQUAL "avx2" OR cpu STREQUAL "avx512")
  list(APPEND cpu_flags -mavx2 -mfma)
  if(cpu STREQUAL "avx512")
    list(APPEND cpu_flags -mavx512f -mavx512bw -mavx512dq -mavx512vl -mavx512cd)
  endif()
elseif(NOT cpu STREQUAL "sse2")
  message(FATAL_ERROR "Unknown DOLN_CPU profile: ${cpu}")
endif()
message(STATUS "dolnative CPU profile: ${cpu}")
file(WRITE "${CMAKE_BINARY_DIR}/cpu-profile.txt" "${cpu}")

# The Hudson debug hook needs g_HuPrcVSleep_orig: older translations implement HuPrcVSleep directly, and games
# translated before the hook existed (no Hudson code: TP) have no "not in this game" stub for it in table.c.
set(sleep_hook "")
if(NOT DOLN_ENGINE)
  set(GEN_TABLE "${GEN_DIR}/table.c")
endif()
foreach(_src IN LISTS GEN_TABLE GEN_SOURCES) # table.c first: it answers for nearly every game, without reading the rest
  file(STRINGS "${_src}" sleep_hook REGEX "^void g_HuPrcVSleep_orig\\(" LIMIT_COUNT 1)
  if(sleep_hook)
    break()
  endif()
endforeach()
if(NOT sleep_hook AND NOT DOLN_ENGINE)
  set_source_files_properties(runtime/games/hudson_warp.c PROPERTIES COMPILE_DEFINITIONS DOLN_LEGACY_SLEEP)
endif()
# Keep two roundings for a*b+c, and one for explicit fma().
target_compile_options(${code} PRIVATE -Wno-unused-label /fp:precise ${cpu_flags} /clang:-ffp-contract=off)
# Instrument only the shared runtime and mixer, keeping generated game objects reusable.
option(DOLN_FAST_FLUSH "Experimental reverse search for texture writes" OFF)
if(DOLN_FAST_FLUSH)
  set_property(SOURCE runtime/gx_bridge.c APPEND PROPERTY COMPILE_DEFINITIONS DOLN_FAST_FLUSH)
endif()
option(DOLN_TRAIN "Collect native runtime counters in LLVM_PROFILE_FILE" OFF)
set(DOLN_PROFILE "" CACHE FILEPATH "Merged LLVM runtime profile for an optimized build (none: without)")
# The profile that comes with dolnative (docs/MESURES.md): as text, which every LLVM reads, made this one's own here
set(shipped "${CMAKE_SOURCE_DIR}/runtime/profile.zip")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shipped}")
if(NOT DOLN_TRAIN AND NOT DOLN_PROFILE AND EXISTS "${shipped}")
  get_filename_component(clang_bin "${CMAKE_C_COMPILER}" DIRECTORY)
  find_program(LLVM_PROFDATA llvm-profdata HINTS "${clang_bin}")
  if(LLVM_PROFDATA)
    file(ARCHIVE_EXTRACT INPUT "${shipped}" DESTINATION "${CMAKE_BINARY_DIR}/profile")
    execute_process(COMMAND "${LLVM_PROFDATA}" merge -o "${CMAKE_BINARY_DIR}/profile/engine.profdata"
                    "${CMAKE_BINARY_DIR}/profile/engine.proftext" RESULT_VARIABLE probe)
    if(probe EQUAL 0)
      set(DOLN_PROFILE "${CMAKE_BINARY_DIR}/profile/engine.profdata") # (this run's only: the cache keeps the player's choice)
    endif()
  endif()
  if(NOT DOLN_PROFILE)
    message(WARNING "llvm-profdata is missing or refuses runtime/profile.zip: the engine is built without its profile, slower")
  endif()
endif()
if(DOLN_PROFILE MATCHES "(^|/)none$") # (CMake makes a full path of it)
  set(DOLN_PROFILE "")
endif()
if(DOLN_TRAIN AND DOLN_PROFILE)
  message(FATAL_ERROR "Training and profile use require separate builds")
endif()
if(DOLN_TRAIN)
  execute_process(COMMAND "${CMAKE_C_COMPILER}" -print-resource-dir
                  OUTPUT_VARIABLE clang_dir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(profile_lib "${clang_dir}/lib/windows/clang_rt.profile-x86_64.lib")
  if(NOT EXISTS "${profile_lib}")
    message(FATAL_ERROR "Missing LLVM profile runtime: ${profile_lib}")
  endif()
  set_property(SOURCE runtime/natives_vi.c APPEND PROPERTY COMPILE_DEFINITIONS DOLN_TRAIN)
  target_link_libraries(dolnative PRIVATE "${profile_lib}")
  target_link_options(dolnative PRIVATE /INCLUDE:__llvm_profile_runtime)
  set(pgo_flag /clang:-fprofile-instr-generate)
elseif(DOLN_PROFILE)
  if(NOT EXISTS "${DOLN_PROFILE}")
    message(FATAL_ERROR "Missing LLVM profile: ${DOLN_PROFILE}")
  endif()
  file(SHA256 "${DOLN_PROFILE}" profile_hash)
  # Use a content-specific path so Ninja and ThinLTO invalidate stale objects.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DOLN_PROFILE}")
  set(profile_copy "${CMAKE_BINARY_DIR}/${profile_hash}.profdata")
  configure_file("${DOLN_PROFILE}" "${profile_copy}" COPYONLY)
  # (functions changed since are compiled as without a profile)
  set(pgo_flag "/clang:-fprofile-instr-use=${profile_copy}" -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled
      -Wno-backend-plugin)
endif()
find_program(LLD_LINK lld-link)
set(DOLN_LTO_FLAGS "")
if(LLD_LINK)
  set(CMAKE_LINKER "${LLD_LINK}" CACHE FILEPATH "" FORCE)
  set(DOLN_LTO_FLAGS -flto=thin)
  target_compile_options(${code} PRIVATE -flto=thin)
  target_link_options(dolnative PRIVATE "/opt:lldltojobs=${doln_jobs}" "/lldltocache:${CMAKE_BINARY_DIR}/ltocache"
    # without a limit it grew past 20 GB; a fixed 4 GB held a few games only, and with a whole collection every link
    # started from nothing (2 to 3 minutes): a share of the free space instead
    "/lldltocachepolicy:cache_size=8%:prune_after=336h")
endif()
foreach(_t aurora_core aurora_gx aurora_gd aurora_pad aurora_si aurora_mtx aurora_vi aurora_os aurora_card musyx)
  if(TARGET ${_t})
    target_compile_options(${_t} PRIVATE ${cpu_flags} ${DOLN_LTO_FLAGS})
  endif()
endforeach()
# Debug info for the runtime only (the generated code is too big for it to be worth the build time).
if(NOT DOLN_ENGINE)
  set_source_files_properties(${RUNTIME_SOURCES} PROPERTIES COMPILE_OPTIONS /Z7)
endif()
if(DOLN_TRAIN OR DOLN_PROFILE)
  set_property(SOURCE ${RUNTIME_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "${pgo_flag}")
  foreach(_t musyx aurora_core aurora_gx aurora_gd aurora_pad aurora_si aurora_mtx aurora_vi aurora_os aurora_card)
    if(TARGET ${_t})
      target_compile_options(${_t} PRIVATE ${pgo_flag})
    endif()
  endforeach()
endif()
# /DEBUG alone keeps every unreferenced function and data (lld, like link.exe): /OPT:REF drops them
if(DOLN_ENGINE)
  target_link_options(dolnative PRIVATE /OPT:REF) # no debug file, nor the name of its folder in the program
else()
  target_link_options(dolnative PRIVATE /DEBUG /OPT:REF)
endif()
target_sources(dolnative PRIVATE runtime/dolnative.manifest)
target_link_libraries(dolnative PRIVATE aurora::core aurora::gx aurora::card aurora::pad aurora::vi aurora::si
  aurora::mtx aurora::os musyx rcheevos SDL3::SDL3 dbghelp winmm winhttp)

# Runtime DLLs (SDL3, Dawn, and the D3D shader compiler Dawn loads itself) next to the executable.
include("${AURORA_DIR}/cmake/AuroraCopyRuntimeDLLs.cmake")
aurora_copy_runtime_dlls(dolnative)
# Dawn's D3D11 (a GPU that D3D12 and Vulkan refuse) compiles its shaders with Windows' own d3dcompiler_47.dll, which it
# finds next to the program only: without it "No supported adapters", on any PC
file(TO_CMAKE_PATH "$ENV{SystemRoot}/System32/d3dcompiler_47.dll" fxc_dll)
if(EXISTS "${fxc_dll}")
  add_custom_command(TARGET dolnative POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${fxc_dll}" $<TARGET_FILE_DIR:dolnative>)
endif()
