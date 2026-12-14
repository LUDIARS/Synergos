// @implements SPEC-SY-signed-envelope
// @decoder trust.jcs
#include "synergos/trust/jcs.h"
#include "synergos/trust/error.h"
#include "synergos/codec/json.hpp"
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace synergos::trust::jcs {
namespace {

namespace json = synergos::codec::json;

/// UTF-8 (synergos_codec が検証済み) を UTF-16 コード単位列に直す。JCS はキーを UTF-16 単位で並べる。
std::vector<std::uint16_t> utf16(std::string_view s) {
    std::vector<std::uint16_t> out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        std::uint32_t cp{};
        std::size_t n{};
        if (b0 < 0x80) { cp = b0; n = 1; }
        else if ((b0 >> 5) == 0x6) { cp = b0 & 0x1f; n = 2; }
        else if ((b0 >> 4) == 0xe) { cp = b0 & 0x0f; n = 3; }
        else { cp = b0 & 0x07; n = 4; }
        if (i + n > s.size()) throw TrustError(Code::jcs_invalid_json, "truncated UTF-8");
        for (std::size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<std::uint16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<std::uint16_t>(0xdc00 + (cp & 0x3ff)));
        } else {
            out.push_back(static_cast<std::uint16_t>(cp));
        }
    }
    return out;
}

void append(const json::Value* v, std::string& out, unsigned depth) {
    // depth は 0 始まりなので段数は depth + 1。
    if (depth >= max_depth) throw TrustError(Code::jcs_too_deep, "nesting exceeds 128");
    if (const auto* object = json::obj(v)) {
        struct Entry { const json::Object::value_type* member; std::vector<std::uint16_t> order; };
        std::vector<Entry> entries;
        entries.reserve(object->size());
        for (const auto& member : *object) entries.push_back({&member, utf16(member.first)});
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.order < b.order; });
        out += '{';
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i && entries[i - 1].order == entries[i].order) throw TrustError(Code::jcs_duplicate_key, "duplicate object key");
            if (i) out += ',';
            json::append_quoted(entries[i].member->first, out);
            out += ':';
            append(&entries[i].member->second, out, depth + 1);
        }
        out += '}';
    } else if (const auto* array = json::arr(v)) {
        out += '[';
        bool first = true;
        for (const auto& item : *array) {
            if (!first) out += ',';
            first = false;
            append(&item, out, depth + 1);
        }
        out += ']';
    } else if (json::is_str(v)) {
        json::append_quoted(json::str(v), out);
    } else if (json::is_real(v)) {
        throw TrustError(Code::jcs_float, "floating point numbers are not allowed");
    } else if (json::is_uint(v)) {
        const auto n = json::get_uint(v);
        if (n > static_cast<std::uint64_t>(max_safe_integer)) throw TrustError(Code::jcs_unsafe_integer, "integer exceeds 2^53-1");
        out += std::to_string(n);
    } else if (json::is_int(v)) {
        const auto n = json::get_sint(v);
        if (n < -max_safe_integer) throw TrustError(Code::jcs_unsafe_integer, "integer exceeds 2^53-1");
        out += std::to_string(n);
    } else if (json::is_bool(v)) {
        out += json::get_bool(v) ? "true" : "false";
    } else if (json::is_null(v)) {
        out += "null";
    } else {
        throw TrustError(Code::jcs_invalid_json, "unsupported JSON value");
    }
}

} // namespace

std::string canonicalize(std::string_view text) {
    if (text.size() > max_bytes) throw TrustError(Code::jcs_too_large, "payload exceeds 1 MiB");
    // RFC 8785 は "-0" を 0 に正規化する。
    const auto doc = json::Document::parse(text, {json::default_max_depth, json::NegativeZero::integer_zero});
    switch (doc.error()) {
    case json::ParseError::none: break;
    case json::ParseError::too_deep: throw TrustError(Code::jcs_too_deep, "nesting exceeds 128");
    case json::ParseError::duplicate_key: throw TrustError(Code::jcs_duplicate_key, "duplicate object key");
    case json::ParseError::invalid: throw TrustError(Code::jcs_invalid_json, "invalid JSON or UTF-8");
    }
    std::string out;
    out.reserve(text.size());
    append(doc.root(), out, 0);
    return out;
}

std::string quote(std::string_view utf8) {
    // 不正な UTF-8 を通さないよう、synergos_codec の検証を経由する。
    auto quoted = json::quote(utf8);
    if (!quoted) throw TrustError(Code::jcs_invalid_json, "invalid UTF-8 string");
    return std::move(*quoted);
}

} // namespace synergos::trust::jcs
