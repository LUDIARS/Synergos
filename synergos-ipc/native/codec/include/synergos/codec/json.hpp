// JSON の読み書き。Synergos C++ の JSON は LUDIARS 共通の Lapilli::core (lapilli::json、中身は nlohmann_json)
// だけを使い、直接触るのはこの層だけにする (redesign-cpp-architecture §5.1、SPEC-SY-json-codec)。
// 正規形 (JCS) の書き出しは trust::jcs が持つ。
#pragma once
#include <lapilli/json.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace synergos::codec::json {

/// 読んだ値。object の欄は読んだ順に並ぶ (nlohmann::ordered_json)。
using Value = lapilli::Json;
/// object の中身。要素は (キー, 値) の pair (`.first` / `.second`)。
using Object = Value::object_t;
using Array = Value::array_t;

/// 読めなかった理由。呼び手が自分のエラー型に写す。
enum class ParseError {
    none,
    invalid,       ///< JSON / UTF-8 として不正、非有限の数、BOM、拒否した -0
    too_deep,      ///< 入れ子が ParseOptions::max_depth を超えた
    duplicate_key, ///< 同じ object に同じキー (逃がしを解いたバイト列で比較) が 2 回
};

/// 整数リテラル "-0" の扱い。DOM では 0 と区別できないので、読むときに決める。
enum class NegativeZero {
    reject,       ///< 不正として拒む (既定。符号なしの欄が "-0" を受けないように)
    integer_zero, ///< 整数 0 として読む (RFC 8785 の正規化はこちら)
};

/// 入れ子の既定上限。JCS の 128 段より大きくし、段数の判定は JCS 側に残す。
inline constexpr unsigned default_max_depth = 256;

struct ParseOptions {
    unsigned max_depth = default_max_depth;
    NegativeZero negative_zero = NegativeZero::reject;
};

/// 厳密な RFC 8259 として読んだ文書 (lapilli::json::parse_strict)。コメント・末尾カンマ・BOM・NaN / Infinity・
/// 溢れる数・不正な UTF-8 と孤立サロゲートを拒み、重複キーも拒む。大きさの上限は呼び手が先に掛ける
/// (SPEC-SY-decode-bounds)。
class Document {
public:
    static Document parse(std::string_view text, ParseOptions options = {});

    [[nodiscard]] ParseError error() const noexcept { return error_; }
    explicit operator bool() const noexcept { return error_ == ParseError::none; }
    /// 読めなかったときは nullptr。
    [[nodiscard]] const Value* root() const noexcept { return error_ == ParseError::none ? &root_ : nullptr; }

private:
    Value root_;
    ParseError error_ = ParseError::invalid;
};

// 以下は nullptr を受ける問い合わせ (欄が無いのと型が違うのを同じ流れで弾けるように)。

inline bool is_obj(const Value* v) noexcept { return v && v->is_object(); }
inline bool is_arr(const Value* v) noexcept { return v && v->is_array(); }
inline bool is_str(const Value* v) noexcept { return v && v->is_string(); }
inline bool is_bool(const Value* v) noexcept { return v && v->is_boolean(); }
inline bool is_null(const Value* v) noexcept { return v && v->is_null(); }
/// 小数・指数付きの数 (uint64 / int64 に収まらない大きさの整数もここに入る)。
inline bool is_real(const Value* v) noexcept { return v && v->is_number_float(); }
/// int64 か uint64 に収まる整数。0 以上は uint64、負は int64 として持つ。
inline bool is_int(const Value* v) noexcept { return v && v->is_number_integer(); }
/// 0 以上の整数 (uint64 に収まるもの)。整数として読んだ "-0" も 0 としてここに入る。
inline bool is_uint(const Value* v) noexcept {
    return v && (v->is_number_unsigned() || (v->is_number_integer() && v->get<std::int64_t>() >= 0));
}

/// is_uint のときの値。それ以外は 0。
inline std::uint64_t get_uint(const Value* v) noexcept {
    if (!is_uint(v)) return 0;
    return v->is_number_unsigned() ? v->get<std::uint64_t>() : static_cast<std::uint64_t>(v->get<std::int64_t>());
}
/// is_int のときの値を int64 で (int64 を超える uint64 は 2 の補数で負になる)。それ以外は 0。
inline std::int64_t get_sint(const Value* v) noexcept {
    if (!is_int(v)) return 0;
    return v->is_number_unsigned() ? static_cast<std::int64_t>(v->get<std::uint64_t>()) : v->get<std::int64_t>();
}
/// 真偽値。真偽値でなければ false。
inline bool get_bool(const Value* v) noexcept { return is_bool(v) && v->get<bool>(); }
/// 文字列の中身。文字列でなければ空。
inline std::string_view str(const Value* v) noexcept {
    if (!is_str(v)) return {};
    return v->get_ref<const std::string&>();
}
inline const Object* obj(const Value* v) noexcept { return is_obj(v) ? &v->get_ref<const Object&>() : nullptr; }
inline const Array* arr(const Value* v) noexcept { return is_arr(v) ? &v->get_ref<const Array&>() : nullptr; }
inline std::size_t obj_size(const Value* v) noexcept { return is_obj(v) ? v->size() : 0; }
inline std::size_t arr_size(const Value* v) noexcept { return is_arr(v) ? v->size() : 0; }
/// object の欄。object でない・欄が無いときは nullptr。
const Value* get(const Value* v, std::string_view key) noexcept;
/// array の要素。array でない・範囲外は nullptr。
// NOLINTNEXTLINE(cpp-rules-C1.6): v は 1 つの JSON 値で index はその添字。(ptr, size) の組ではない (§C1.6)
inline const Value* at(const Value* v, std::size_t index) noexcept {
    const auto* items = arr(v);
    return items && index < items->size() ? &(*items)[index] : nullptr;
}

/// 有効な UTF-8 か (孤立サロゲートの符号化・過長符号化も拒む。lapilli::text::is_valid_utf8)。
bool valid_utf8(std::string_view text) noexcept;

/// JSON 文字列として out に足す。`"` `\` と制御文字だけを逃がし、\b \t \n \f \r 以外の制御文字は
/// 小文字 16 進の \u00xx にする (RFC 8785 と serde_json の出力に一致)。text は有効な UTF-8 であること。
void append_quoted(std::string_view text, std::string& out);

/// 検証してから引用する。text が有効な UTF-8 でなければ nullopt。
std::optional<std::string> quote(std::string_view text);

/// 空の object。
Value object();
/// object に欄を足す (挿入順に並ぶ)。同じキーがあれば値を置き換える。
/// key と文字列の値は呼び手が valid_utf8 で確かめておくこと (確かめていない値は serialize が拒む)。
void put(Value& object, std::string_view key, Value value);
/// 区切りの空白を入れずに書き出す。整数は 10 進のまま、文字列は append_quoted と同じ逃がし。
/// 不正な UTF-8 の文字列を含むと std::invalid_argument。
std::string serialize(const Value& value);

} // namespace synergos::codec::json
