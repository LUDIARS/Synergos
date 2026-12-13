// SPEC-SY-path-policy の字句判定。AT-SY-SEC-03 の `.GIT/hooks/x` と `.SYNERGOS/` を含む。
#include "synergos/core/path_policy.hpp"
#include <iostream>
#include <string_view>

using synergos::core::is_writable_asset_path;
namespace {
int failures = 0;
void expect(const std::string_view path, const bool writable) {
    if (is_writable_asset_path(path) == writable) return;
    ++failures;
    std::cerr << (writable ? "rejected: " : "accepted: ") << path << '\n';
}
}

int main() {
    // Structural rules from is_safe_relative_path still apply.
    for (const auto path : {"", "../x", "/abs", "C:/abs", "a\\b", "a/b:stream", "a//b", "./a"}) expect(path, false);

    // Protected directories at any depth and in any ASCII case.
    for (const auto path : {".git/hooks/pre-commit", ".GIT/hooks/x", "sub/.git/config", ".Git",
                            ".synergos/manifest.json", ".SYNERGOS/hooks.toml", "a/.Synergos/x",
                            ".hg/hgrc", ".svn/x", ".p4config", ".vscode/tasks.json", ".idea/x",
                            ".cargo/config.toml", ".github/workflows/x.yml", ".vs/x", ".gitattributes",
                            "a/.gitmodules"}) {
        expect(path, false);
    }

    // Aliases that file systems resolve to a protected name.
    expect(".git./hooks/x", false);                  // Windows strips the trailing dot
    expect(".git /hooks/x", false);                  // and the trailing space
    expect("GIT~1/hooks/x", false);                  // 8.3 short name
    expect("SYNERG~1/hooks.toml", false);
    expect("dir/ABCDEF~12.TXT", false);
    expect(".gi\xE2\x80\x8Ct/hooks/x", false);       // U+200C ignored by HFS+
    expect("\xEF\xBB\xBF.git/config", false);        // U+FEFF ignored by HFS+
    expect(".\xC5\xBFynergos/x", false);             // LONG S folds to s
    expect("a/shortcut.LN\xE2\x84\xAA", false);      // KELVIN SIGN folds to k

    // Windows device names, with or without an extension.
    for (const auto path : {"CON", "a/nul.txt", "aux.tar.gz", "Com1", "lpt9.log", "COM\xC2\xB9", "conin$",
                            "prn .txt"}) {
        expect(path, false);
    }

    // Shortcuts and invalid UTF-8.
    expect("tools/run.lnk", false);
    expect("a/\xC0\xAF", false);                     // overlong '/'
    expect("a/\xED\xA0\x80", false);                 // surrogate
    expect("a/\xFF", false);

    // Ordinary assets stay writable.
    for (const auto path : {"a/b.bin", ".hidden/x", "素材/試作.bin", "git/x", ".gitkeep", "a/.github-notes.md",
                            "console/x", "com10.txt", "file~draft.psd", "v1.0/a~b.txt", "a/b.lnk.bak",
                            "Ünïcode/ﬁle.png"}) {
        expect(path, true);
    }
    return failures == 0 ? 0 : 1;
}
