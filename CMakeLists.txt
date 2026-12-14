cmake_minimum_required(VERSION 3.25)
project(SynergosNative VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
include(FetchContent)
# JSON は LUDIARS 共通の Lapilli::core (lapilli::json) だけを使う。取り込みは cmake/SynergosLapilli.cmake。
include(cmake/SynergosLapilli.cmake)

add_library(synergos_native_options INTERFACE)
target_compile_features(synergos_native_options INTERFACE cxx_std_20)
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
