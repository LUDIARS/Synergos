// LCT の JSON 読み取りで共通に使う小さな補助 (翻訳単位の内部用、公開しない)。JSON そのものは synergos_codec が読む。
#pragma once
#include "synergos/codec/json.hpp"
#include "synergos/trust/error.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace synergos::trust::lct::detail {

namespace json = synergos::codec::json;

[[noreturn]] inline void fail(Code code, const std::string& detail) { throw TrustError(code, detail); }

inline std::string_view sv(const json::Value* v) { return json::str(v); }

inline bool is_int(const json::Value* v) { return json::is_int(v); }
inline std::int64_t as_int(const json::Value* v) { return json::get_sint(v); }

} // namespace synergos::trust::lct::detail
