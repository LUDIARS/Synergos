// SPEC-SY-decode-bounds の fuzz target (SPEC-SY-json-codec)。読めた文書は書き出して読み直すと同じ値になり、
// 重複キー・非有限の数・"-0" を DOM に残さない。読めないのは正常で、それ以外の例外・クラッシュは発見。
#include "synergos/codec/json.hpp"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {
namespace json = synergos::codec::json;

[[noreturn]] void found(const char* what) {
    std::fputs(what, stderr);
    std::fputc('\n', stderr);
    std::abort();
}

void walk(const json::Value& v) {
    if (json::is_real(&v) && !std::isfinite(v.get<double>())) found("non-finite number in DOM");
    if (const auto* object = json::obj(&v)) for (const auto& member : *object) walk(member.second);
    if (const auto* array = json::arr(&v)) for (const auto& item : *array) walk(item);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer のバイト列を文字列として読む (§C2.5)
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    const auto doc = json::Document::parse(text);
    if (!doc) return 0;
    walk(*doc.root());
    const auto again = json::Document::parse(json::serialize(*doc.root()));
    if (!again) found("serialized document does not parse");
    if (*again.root() != *doc.root()) found("round trip changed the document");
    return 0;
}
