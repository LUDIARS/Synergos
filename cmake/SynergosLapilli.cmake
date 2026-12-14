# Lapilli::core (LUDIARS の C++ 共通基盤) を取り込み、JSON は lapilli::json (nlohmann_json 3.11.3) だけを使う
# (redesign-cpp-architecture §5.1.1 SPEC-SY-json-codec)。他の LUDIARS の C++ リポ (Ingenium・Odeum ほか) と同じ部品。
#
# 取得は SPEC-SY-arch-dependency-intake どおり、すべて URL (commit archive / release tarball) と URL_HASH SHA256。
# Lapilli は自分の依存 (Lorica・nlohmann_json) を同じ名前の FetchContent 宣言で探すので、先にここで宣言した
# 固定版が使われる (Lapilli の既定の git 取得は走らない)。手元の checkout を使うときは
# FETCHCONTENT_SOURCE_DIR_LAPILLI (リポの根) / FETCHCONTENT_SOURCE_DIR_LORICA を指す。

set(LORICA_BUILD_PROTECTION OFF CACHE BOOL "" FORCE)
set(LORICA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(lorica
  URL https://github.com/LUDIARS/Lorica/archive/cab4f12086e30484f249d1b4aa479bf7cdec13a9.tar.gz
  URL_HASH SHA256=413c920aa0f2a200edcf755e07afda559517f09930208df777f9c872a581b986
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

FetchContent_MakeAvailable(lorica json)

# Synergos が使うのは Lapilli::core だけ。暗号 (OpenSSL)・HTTP (Boost)・one-shot と Lapilli 自身の試験は作らない。
set(LAPILLI_NATIVE_CRYPTO OFF CACHE BOOL "" FORCE)
set(LAPILLI_NATIVE_NET OFF CACHE BOOL "" FORCE)
set(LAPILLI_NATIVE_ONE_SHOT OFF CACHE BOOL "" FORCE)
set(LAPILLI_NATIVE_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(lapilli
  URL https://github.com/LUDIARS/Lapilli/archive/38ad9925e37dc83810440e77980061c7337db041.tar.gz
  URL_HASH SHA256=9e09bba2704eb21d1632d853b71445a4ef8c52521ef573d442b9560173027fff
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR native)
FetchContent_MakeAvailable(lapilli)
