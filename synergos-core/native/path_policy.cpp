// @implements SPEC-SY-path-policy
#include "synergos/core/path_policy.hpp"
#include "synergos/core/relative_path.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace synergos::core {
namespace {
// Code points that fold to no ASCII letter are written as this marker so a
// folded name containing them never equals a protected ASCII name.
constexpr char non_ascii = '\x80';

constexpr std::array<std::string_view, 12> denied_names{
    ".synergos", ".git", ".hg", ".svn", ".p4config", ".vscode",
    ".idea", ".cargo", ".github", ".vs", ".gitattributes", ".gitmodules"};

constexpr std::array<std::string_view, 7> device_stems{
    "con", "prn", "aux", "nul", "conin$", "conout$", "clock$"};

// Decodes one UTF-8 scalar value. Rejects overlong forms, surrogates and
// values above U+10FFFF.
std::optional<char32_t> next_code_point(const std::string_view text, std::size_t& at) noexcept {
    const auto lead = static_cast<unsigned char>(text[at]);
    if (lead < 0x80U) {
        ++at;
        return lead;
    }
    std::size_t length = 0;
    char32_t value = 0;
    char32_t minimum = 0;
    if ((lead & 0xE0U) == 0xC0U) { length = 2; value = lead & 0x1FU; minimum = 0x80; }
    else if ((lead & 0xF0U) == 0xE0U) { length = 3; value = lead & 0x0FU; minimum = 0x800; }
    else if ((lead & 0xF8U) == 0xF0U) { length = 4; value = lead & 0x07U; minimum = 0x10000; }
    else return std::nullopt;
    if (text.size() - at < length) return std::nullopt;
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xC0U) != 0x80U) return std::nullopt;
        value = (value << 6U) | (next & 0x3FU);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return std::nullopt;
    at += length;
    return value;
}

// HFS+ ignores these when comparing names (same list as git's is_hfs_dotgit).
bool hfs_ignorable(const char32_t c) noexcept {
    return c == 0x200C || c == 0x200D || c == 0x200E || c == 0x200F
        || (c >= 0x202A && c <= 0x202E) || (c >= 0x206A && c <= 0x206F) || c == 0xFEFF;
}

// Folds a segment for comparison with ASCII names. Non-ASCII letters whose
// case folding is an ASCII letter (KELVIN SIGN, LONG S) and the superscript
// digits Windows accepts in COM/LPT device names are mapped to ASCII.
std::optional<std::string> fold(const std::string_view segment) {
    std::string out;
    out.reserve(segment.size());
    for (std::size_t at = 0; at < segment.size();) {
        const auto c = next_code_point(segment, at);
        if (!c) return std::nullopt;
        if (hfs_ignorable(*c)) continue;
        if (*c >= U'A' && *c <= U'Z') out.push_back(static_cast<char>(*c - U'A' + U'a'));
        else if (*c < 0x80) out.push_back(static_cast<char>(*c));
        else if (*c == 0x212A) out.push_back('k');
        else if (*c == 0x017F) out.push_back('s');
        else if (*c == 0x00B9) out.push_back('1');
        else if (*c == 0x00B2) out.push_back('2');
        else if (*c == 0x00B3) out.push_back('3');
        else out.push_back(non_ascii);
    }
    return out;
}

bool is_digit(const char c) noexcept { return c >= '0' && c <= '9'; }

// NAME~N or NAME~N.EXT, the shape of a generated 8.3 alias.
bool is_short_name(const std::string_view name) noexcept {
    const auto tilde = name.find('~');
    if (tilde == std::string_view::npos || tilde == 0 || tilde > 7) return false;
    auto at = tilde + 1;
    const auto digits_begin = at;
    while (at < name.size() && is_digit(name[at])) ++at;
    if (at == digits_begin) return false;
    if (at == name.size()) return true;
    if (name[at] != '.') return false;
    const auto extension = name.substr(at + 1);
    return extension.size() <= 3 && extension.find('.') == std::string_view::npos;
}

bool is_device_name(const std::string_view name) noexcept {
    auto stem = name.substr(0, name.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
    for (const auto device : device_stems) if (stem == device) return true;
    return stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && is_digit(stem[3]);
}

bool is_writable_segment(const std::string_view segment) {
    if (segment.back() == '.' || segment.back() == ' ') return false;
    const auto folded = fold(segment);
    if (!folded) return false;
    for (const auto denied : denied_names) if (*folded == denied) return false;
    if (folded->ends_with(".lnk")) return false;
    return !is_short_name(*folded) && !is_device_name(*folded);
}
}

bool is_writable_asset_path(const std::string_view path) noexcept {
    if (!is_safe_relative_path(path)) return false;
    try {
        std::size_t begin = 0;
        while (true) {
            auto end = path.find('/', begin);
            if (end == std::string_view::npos) end = path.size();
            if (!is_writable_segment(path.substr(begin, end - begin))) return false;
            if (end == path.size()) return true;
            begin = end + 1;
        }
    } catch (...) {
        return false;
    }
}
}
