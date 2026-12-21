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
  URL https://github.com/LUDIARS/Lorica/archive/8ca65b83061d828f2b4cb044c50e0ba20214e64e.tar.gz
  URL_HASH SHA256=4e8a52574d350160cf4c33aab4743fc684540af91435ab7c847ab8e44ce9542a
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
  URL https://github.com/LUDIARS/Lapilli/archive/ddb3a35b009984e492e29c0a25997b68fbae0d78.tar.gz
  URL_HASH SHA256=a9219cc039c302b6210003adf74e2fd952eccd6f5f12b45d91f209f99d5df8e1
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR native)
FetchContent_MakeAvailable(lapilli)
