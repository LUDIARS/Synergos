#pragma once
#include <string_view>

namespace synergos::core {
// SPEC-SY-path-policy: decides whether a project-relative path may be written
// from the network (receive, restore, checkout). Stricter than
// is_safe_relative_path, which only checks the stored metadata key shape.
//
// Rejects, at any depth, names that any supported file system treats as a
// protected tool or metadata directory: ASCII case is folded, HFS+ ignorable
// code points are skipped, trailing dots/spaces, 8.3 short names and Windows
// device names are refused, and invalid UTF-8 is refused.
//
// Lexical only. NFC identity normalization, exec bits and handle-relative
// opening are separate required layers.
[[nodiscard]] bool is_writable_asset_path(std::string_view path) noexcept;
}
