cmake_minimum_required(VERSION 3.25)
project(SynergosNative VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
include(FetchContent)
# JSON は LUDIARS 共通の Lapilli::core (lapilli::json) だけを使う。取り込みは cmake/SynergosLapilli.cmake。
include(cmake/SynergosLapilli.cmake)
# MSVC 19.52 以降は /std:c++latest ではなく ISO の /std:c++23 でコンパイルする (Lorica の macro)。
lorica_use_iso_cxx23()

add_library(synergos_native_options INTERFACE)
target_compile_features(synergos_native_options INTERFACE cxx_std_23)
# 外部入力の境界の部品 (checked_size・input_budget・byte_view) は Lorica のものを使う。
target_link_libraries(synergos_native_options INTERFACE Lorica::boundary)
if(MSVC)
  target_compile_options(synergos_native_options INTERFACE /W4 /WX /permissive- /utf-8)
else()
  target_compile_options(synergos_native_options INTERFACE -Wall -Wextra -Wpedantic -Werror)
endif()

# fuzz 用のビルド (fuzz/CMakeLists.txt・scripts/gate/fuzz-run.mjs)。全体に ASan と網羅計測を付け、
# libFuzzer 本体 (main) は fuzz target だけに付ける。通常のビルドでは OFF。
option(SYNERGOS_FUZZ "Build libFuzzer targets with ASan and coverage on every native library" OFF)
if(SYNERGOS_FUZZ)
  if(MSVC)
    add_compile_options(/fsanitize=address /Zi /fsanitize-coverage=inline-8bit-counters /fsanitize-coverage=edge
                        /fsanitize-coverage=trace-cmp /fsanitize-coverage=trace-div)
    add_link_options(/INCREMENTAL:NO /DEBUG)
  else()
    add_compile_options(-fsanitize=address,fuzzer-no-link -g)
    add_link_options(-fsanitize=address)
  endif()
endif()

add_subdirectory(synergos-ipc/native)
add_subdirectory(synergos-ipc/native/codec)
add_subdirectory(synergos-core/native)
add_subdirectory(synergos-custody/native)
add_subdirectory(synergos-net/native/trust)
if(BUILD_TESTING)
  add_subdirectory(fuzz)
endif()

# Lorica のハードニング (lorica_harden_target) を、このリポでビルドする target すべてに掛ける:
# 各モジュールのライブラリ・試験・fuzz の再生と、ソースからビルドする monocypher。target を足しても漏れないよう、
# 一覧を手で持たずにこのリポのディレクトリを辿る。取り込んだ Lapilli::core は Lapilli 側で掛かっている。
# fuzz のビルド (SYNERGOS_FUZZ) は ASan と網羅計測を付ける検証用で、出荷しないので掛けない。
function(synergos_harden_directory directory)
  get_property(targets DIRECTORY ${directory} PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    if(type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY|EXECUTABLE)$")
      lorica_harden_target(${target})
      set_property(GLOBAL APPEND PROPERTY SYNERGOS_HARDENED_TARGETS ${target})
    endif()
  endforeach()
  get_property(subdirectories DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
  foreach(subdirectory IN LISTS subdirectories)
    # FetchContent が置いた依存 (ビルドディレクトリの _deps、または FETCHCONTENT_SOURCE_DIR_* の先) は辿らない。
    cmake_path(IS_PREFIX PROJECT_SOURCE_DIR ${subdirectory} NORMALIZE inside_source)
    cmake_path(IS_PREFIX PROJECT_BINARY_DIR ${subdirectory} NORMALIZE inside_build)
    if(inside_source AND NOT inside_build)
      synergos_harden_directory(${subdirectory})
    endif()
  endforeach()
endfunction()
if(NOT SYNERGOS_FUZZ)
  synergos_harden_directory(${PROJECT_SOURCE_DIR})
  get_property(hardened GLOBAL PROPERTY SYNERGOS_HARDENED_TARGETS)
  list(LENGTH hardened hardened_count)
  message(STATUS "synergos: lorica_harden_target on ${hardened_count} targets")
endif()
