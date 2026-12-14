# synergos_codec (L1 codec): JSON は Lapilli::core (lapilli::json) だけを使い、直接触るのはこの target だけ
# (redesign-cpp-architecture §5.1、SPEC-SY-json-codec)。I/O と実行器を持たない。
add_library(synergos_codec STATIC json.cpp)
target_include_directories(synergos_codec PUBLIC include)
target_link_libraries(synergos_codec PUBLIC synergos_native_options Lapilli::core)
if(BUILD_TESTING)
  add_executable(synergos_codec_json_test tests/json_test.cpp)
  target_link_libraries(synergos_codec_json_test PRIVATE synergos_codec)
  add_test(NAME native.codec.json COMMAND synergos_codec_json_test)
endif()
