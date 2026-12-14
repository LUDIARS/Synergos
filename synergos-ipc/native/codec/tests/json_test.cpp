// SPEC-SY-json-codec: DOM では見えなくなる入力 (重複キー・"-0"・非有限の数) と、
// 呼び手が頼る問い合わせ・引用の形。
#include "synergos/codec/json.hpp"
#include <iostream>
#include <string>
#include <string_view>

namespace json = synergos::codec::json;

namespace {
int failures = 0;
void check(bool ok, std::string_view what) {
    if (ok) return;
    ++failures;
    std::cerr << "failed: " << what << '\n';
}
json::ParseError parse_error(std::string_view text, json::ParseOptions options = {}) {
    return json::Document::parse(text, options).error();
}
std::string nested(unsigned depth) { return std::string(depth, '[') + std::string(depth, ']'); }
}

int main() {
    using json::ParseError;
    constexpr json::ParseOptions zero_as_integer{json::default_max_depth, json::NegativeZero::integer_zero};

    // RFC 8259 の外は拒む。
    for (const auto* text : {"", "{", "[1,]", "{\"a\":1,}", "01", "1.", "-", "nan", "Infinity", "// c\n1", "\xEF\xBB\xBF{}",
                             "\"\\ud800\"", "\"\\udc00\\ud800\"", "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "\"\xF4\x90\x80\x80\"", "1 2"}) {
        check(parse_error(text) == ParseError::invalid, std::string("rejects ") + text);
    }
    // double を溢れる数は無限大にせず拒む。
    check(parse_error("1e400") == ParseError::invalid, "rejects 1e400");
    check(parse_error("[-1e400]") == ParseError::invalid, "rejects -1e400");
    check(parse_error("1.5") == ParseError::none, "accepts finite real");

    // 重複キーは入れ子のどこでも拒む (DOM は後勝ちにしてしまう)。
    check(parse_error("{\"a\":1,\"a\":2}") == ParseError::duplicate_key, "duplicate key at root");
    check(parse_error("[{\"x\":{\"k\":1,\"k\":1}}]") == ParseError::duplicate_key, "duplicate key nested");
    check(parse_error("{\"a\\u0000\":1,\"a\":2}") == ParseError::none, "keys differing by NUL are distinct");
    check(parse_error("{\"\\u00e9\":1,\"\xC3\xA9\":2}") == ParseError::duplicate_key, "escaped and raw key are the same bytes");
    check(parse_error("[{\"a\":1},{\"a\":2}]") == ParseError::none, "same key in sibling objects");

    // "-0" は既定で拒み、指定すれば整数 0。"-0.0" は実数。
    check(parse_error("-0") == ParseError::invalid, "rejects -0 by default");
    check(parse_error("{\"n\":[-0]}") == ParseError::invalid, "rejects nested -0 by default");
    {
        const auto doc = json::Document::parse("-0", zero_as_integer);
        check(json::is_uint(doc.root()) && json::get_uint(doc.root()) == 0, "-0 as integer zero");
    }
    check(json::is_real(json::Document::parse("-0.0").root()), "-0.0 is real");

    // 入れ子の上限。
    check(parse_error(nested(json::default_max_depth)) == ParseError::none, "depth at limit");
    check(parse_error(nested(json::default_max_depth + 1)) == ParseError::too_deep, "depth over limit");
    check(parse_error(nested(5), {4, json::NegativeZero::reject}) == ParseError::too_deep, "custom depth");

    // 数の分類。
    {
        const auto doc = json::Document::parse("[0, 7, -3, 9223372036854775807, 9223372036854775808, 18446744073709551615, "
                                               "18446744073709551616, -9223372036854775808, 2.5]");
        const auto* root = doc.root();
        check(json::is_uint(json::at(root, 0)) && json::get_uint(json::at(root, 0)) == 0, "0 is uint");
        check(json::is_uint(json::at(root, 1)) && json::get_sint(json::at(root, 1)) == 7, "7");
        check(!json::is_uint(json::at(root, 2)) && json::is_int(json::at(root, 2)) && json::get_sint(json::at(root, 2)) == -3, "-3");
        check(json::get_uint(json::at(root, 3)) == 9223372036854775807ULL, "int64 max");
        check(json::is_uint(json::at(root, 4)) && json::get_uint(json::at(root, 4)) == 9223372036854775808ULL, "beyond int64");
        check(json::get_sint(json::at(root, 4)) < 0, "uint64 above int64 wraps in get_sint");
        check(json::get_uint(json::at(root, 5)) == 18446744073709551615ULL, "uint64 max");
        check(json::is_real(json::at(root, 6)) && !json::is_int(json::at(root, 6)), "beyond uint64 is real");
        check(json::is_int(json::at(root, 7)) && !json::is_uint(json::at(root, 7)), "int64 min");
        check(json::is_real(json::at(root, 8)) && json::get_sint(json::at(root, 8)) == 0, "real has no integer value");
    }

    // 欄が無い・型が違うときは nullptr / 空。
    {
        const auto doc = json::Document::parse("{\"s\":\"x\",\"a\":[1],\"o\":{},\"b\":true,\"z\":null}");
        const auto* root = doc.root();
        check(json::obj_size(root) == 5 && json::arr_size(root) == 0, "sizes");
        check(json::str(json::get(root, "s")) == "x", "string member");
        check(json::get(root, "missing") == nullptr && json::get(json::get(root, "a"), "s") == nullptr, "missing member");
        check(json::at(json::get(root, "a"), 1) == nullptr && json::at(root, 0) == nullptr, "missing element");
        check(json::str(json::get(root, "a")).empty() && json::str(nullptr).empty(), "str of non-string");
        check(json::is_bool(json::get(root, "b")) && json::is_null(json::get(root, "z")), "literals");
        check(!json::is_obj(nullptr) && !json::is_int(nullptr) && json::get_uint(nullptr) == 0, "null-safe queries");
    }
    check(json::Document::parse("[").root() == nullptr, "no root on error");

    // 引用: 小文字 16 進、/ と U+2028 と DEL はそのまま。不正な UTF-8 は nullopt。
    {
        const std::string controls("\x01\x08\x09\x0a\x0b\x0c\x0d\x1f", 8);
        check(json::quote(controls) == "\"\\u0001\\b\\t\\n\\u000b\\f\\r\\u001f\"", "control escapes");
        check(json::quote(std::string_view("a\0b", 3)) == std::string("\"a\\u0000b\""), "NUL escape");
        check(json::quote("\"\\/\x7f\xE2\x80\xA8") == "\"\\\"\\\\/\x7f\xE2\x80\xA8\"", "no extra escapes");
        check(!json::quote("\xC0\xAF") && !json::quote("\xED\xA0\x80") && !json::quote("\xFF"), "invalid UTF-8");
        check(json::valid_utf8("\xE7\xB4\xA0\xE6\x9D\x90") && !json::valid_utf8("\xE7\xB4"), "valid_utf8");
    }

    // 書き出しは空白なし・挿入順。
    {
        const auto doc = json::Document::parse("{ \"b\" : [ 1 , 2 ] , \"a\" : \"\\u000B\" }");
        check(json::serialize(*doc.root()) == "{\"b\":[1,2],\"a\":\"\\u000b\"}", "serialize");
    }
    return failures == 0 ? 0 : 1;
}
