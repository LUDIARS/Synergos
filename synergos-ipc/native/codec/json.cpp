// @implements SPEC-SY-json-codec
// @decoder codec.json
#include "synergos/codec/json.hpp"
#include <lapilli/text.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace synergos::codec::json {
namespace {

ParseError classify(lapilli::json::JsonErrorKind kind) noexcept {
    switch (kind) {
    case lapilli::json::JsonErrorKind::too_deep: return ParseError::too_deep;
    case lapilli::json::JsonErrorKind::duplicate_key: return ParseError::duplicate_key;
    case lapilli::json::JsonErrorKind::too_large:
    case lapilli::json::JsonErrorKind::invalid: break;
    }
    return ParseError::invalid;
}

} // namespace

Document Document::parse(std::string_view text, ParseOptions options) {
    lapilli::json::StrictOptions strict;
    // 大きさと要素数は呼び手が入力の長さで先に切る (SPEC-SY-decode-bounds)。ここでは入れ子だけを数える。
    strict.limits.max_bytes = std::numeric_limits<std::size_t>::max();
    strict.limits.max_elements = std::numeric_limits<std::size_t>::max();
    strict.limits.max_depth = options.max_depth;
    strict.negative_zero_as_integer = options.negative_zero == NegativeZero::integer_zero;
    Document doc;
    try {
        doc.root_ = lapilli::json::parse_strict(text, strict);
        doc.error_ = ParseError::none;
    } catch (const lapilli::json::JsonError& error) {
        doc.error_ = classify(error.kind());
    }
    return doc;
}

const Value* get(const Value* v, std::string_view key) noexcept {
    const auto* members = obj(v);
    if (!members) return nullptr;
    for (const auto& member : *members) {
        if (member.first == key) return &member.second;
    }
    return nullptr;
}

bool valid_utf8(std::string_view text) noexcept { return lapilli::text::is_valid_utf8(text); }

void append_quoted(std::string_view text, std::string& out) { lapilli::json::append_json_string(out, text); }

std::optional<std::string> quote(std::string_view text) {
    if (!valid_utf8(text)) return std::nullopt;
    std::string out;
    out.reserve(text.size() + 2);
    append_quoted(text, out);
    return out;
}

Value object() { return Value::object(); }

void put(Value& object, std::string_view key, Value value) { object[std::string(key)] = std::move(value); }

std::string serialize(const Value& value) {
    try {
        return value.dump();
    } catch (const lapilli::Json::type_error&) {
        throw std::invalid_argument("JSON string is not valid UTF-8");
    }
}

} // namespace synergos::codec::json
