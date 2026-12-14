// @implements SPEC-SY-opaque-custody
// @decoder custody.canonical
#include "synergos/custody/signature.hpp"
#include "synergos/codec/json.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace synergos::custody {
namespace {
namespace json = synergos::codec::json;

// serde_json と同じ書き方: 文字列は小文字 16 進の \u00xx (synergos_codec)、整数は 10 進。
void scalar(const json::Value* value, std::string& output) {
    if (json::is_real(value)) throw std::invalid_argument("Custody signatures require integer JSON numbers");
    if (json::is_str(value)) json::append_quoted(json::str(value), output);
    else if (json::is_uint(value)) output += std::to_string(json::get_uint(value));
    else if (json::is_int(value)) output += std::to_string(json::get_sint(value));
    else if (json::is_bool(value)) output += json::get_bool(value) ? "true" : "false";
    else output += "null";
}
void append(const json::Value* value, std::string& output, unsigned depth) {
    if (depth > 128) throw std::invalid_argument("Custody signature JSON nesting exceeds 128");
    if (const auto* object = json::obj(value)) {
        std::vector<const json::Object::value_type*> members;
        members.reserve(object->size());
        for (const auto& member : *object) members.push_back(&member);
        std::sort(members.begin(), members.end(), [](const auto* a, const auto* b) { return a->first < b->first; });
        output += '{';
        for (std::size_t i = 0; i < members.size(); ++i) {
            if (i) output += ',';
            json::append_quoted(members[i]->first, output);
            output += ':';
            append(&members[i]->second, output, depth + 1);
        }
        output += '}';
    } else if (const auto* array = json::arr(value)) {
        output += '[';
        bool first = true;
        for (const auto& item : *array) {
            if (!first) output += ',';
            first = false;
            append(&item, output, depth + 1);
        }
        output += ']';
    } else scalar(value, output);
}
std::string quote(std::string_view value) {
    auto quoted = json::quote(value);
    if (!quoted) throw std::invalid_argument("Invalid capability string");
    return std::move(*quoted);
}
}
std::string canonical(std::string_view text) {
    if (text.size() > 1024 * 1024) throw std::invalid_argument("Custody signature JSON exceeds 1 MiB");
    // 以前の実装と同じく "-0" は整数 0 として読む。重複キーは読む段階で拒む。
    const auto doc = json::Document::parse(text, {json::default_max_depth, json::NegativeZero::integer_zero});
    switch (doc.error()) {
    case json::ParseError::none: break;
    case json::ParseError::too_deep: throw std::invalid_argument("Custody signature JSON nesting exceeds 128");
    case json::ParseError::duplicate_key: throw std::invalid_argument("Duplicate custody JSON key");
    case json::ParseError::invalid: throw std::invalid_argument("Invalid custody JSON");
    }
    std::string result;
    append(doc.root(), result, 0);
    return result;
}
std::string capability_message(std::string_view method, std::string_view key,
                               std::int64_t expires, std::string_view name) {
    return "{\"expires\":" + std::to_string(expires) + ",\"key\":" + quote(key)
        + ",\"method\":" + quote(method) + ",\"name\":" + quote(name) + "}";
}
}
