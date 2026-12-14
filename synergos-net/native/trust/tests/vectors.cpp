// golden vector の照合。ファイルの入力だけから実装で結果を求め、期待値と比べる (生成コードは使わない)。
#include "vectors.h"
#include "synergos/trust/envelope.h"
#include "synergos/trust/error.h"
#include "synergos/trust/jcs.h"
#include "synergos/trust/lct.h"
#include "synergos/trust/receipt.h"
#include "synergos/codec/json.hpp"
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>

namespace synergos::trust::test {
namespace {

namespace json = synergos::codec::json;

json::Document load(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!file.good() && !file.eof()) throw std::runtime_error("cannot read " + path);
    auto doc = json::Document::parse(bytes);
    if (!doc) throw std::runtime_error("cannot parse " + path);
    return doc;
}

std::string text(const json::Value* obj, const char* key) {
    auto* v = json::get(obj, key);
    if (!json::is_str(v)) throw std::runtime_error(std::string("missing string ") + key);
    return std::string(json::str(v));
}

std::int64_t integer(const json::Value* v) { return json::get_sint(v); }

void each(const json::Value* arr, const std::function<void(const json::Value*)>& fn) {
    if (const auto* items = json::arr(arr)) for (const auto& item : *items) fn(&item);
}

/// 期待: "error" があればそのコードで失敗、無ければ成功。
void compare(const std::string& file, const json::Value* item, const std::function<void()>& run) {
    const auto name = text(item, "name");
    auto* error = json::get(item, "error");
    std::string got = "ok";
    try { run(); } catch (const TrustError& e) { got = std::string(code_name(e.code())); }
    const std::string want = error ? text(item, "error") : "ok";
    if (got != want) throw std::runtime_error(file + " " + name + ": expected " + want + " but got " + got);
}

void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

void check_registry(const std::string& dir) {
    const auto doc = load(dir + "/ctx-registry.json");
    auto* rows = json::get(doc.root(), "rows");
    std::size_t count = 0;
    each(rows, [&](const json::Value* row) {
        const auto name = text(row, "ctx");
        const auto ctx = parse_ctx(name);
        require(ctx.has_value(), "ctx-registry: unknown ctx " + name);
        std::set<std::string> listed;
        each(json::get(row, "signers"), [&](const json::Value* s) { listed.emplace(json::str(s)); });
        for (const auto s : {Signer::cernere, Signer::node, Signer::control_deny, Signer::custody, Signer::curare, Signer::holder})
            require(signer_allowed(*ctx, s) == (listed.count(std::string(signer_name(s))) == 1),
                    "ctx-registry: signers differ for " + name);
        ++count;
    });
    require(count == static_cast<std::size_t>(Ctx::journal_checkpoint) + 1, "ctx-registry: row count differs from the implementation");
}

void check_jcs(const std::string& dir) {
    const auto doc = load(dir + "/jcs.json");
    each(json::get(doc.root(), "cases"), [&](const json::Value* item) {
        compare("jcs.json", item, [&] {
            const auto canonical = jcs::canonicalize(text(item, "input"));
            require(canonical == text(item, "canonical"), "jcs.json " + text(item, "name") + ": canonical form differs");
        });
    });
}

void check_envelope(const std::string& dir) {
    const auto doc = load(dir + "/envelope.json");
    each(json::get(doc.root(), "cases"), [&](const json::Value* item) {
        const auto name = text(item, "name");
        const auto ctx = parse_ctx(text(item, "ctx"));
        const auto signer = parse_signer(text(item, "signer"));
        require(ctx && signer, "envelope.json " + name + ": unknown ctx or signer");
        const auto ver = static_cast<std::uint8_t>(integer(json::get(item, "ver")));
        const auto payload = text(item, "payload");
        const auto msg = message(*ctx, ver, payload);
        require(base64url_encode(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()) == text(item, "message"),
                "envelope.json " + name + ": message bytes differ");
        compare("envelope.json", item, [&] {
            verify(*ctx, ver, payload, *signer, base64url_decode_fixed<32>(text(item, "public_key")),
                   base64url_decode_fixed<64>(text(item, "signature")));
        });
    });
}

std::optional<lct::Profile> profile_of(const std::string& name) {
    for (const auto p : {lct::Profile::membership, lct::Profile::custody_delegation, lct::Profile::custody_capability})
        if (lct::profile_name(p) == name) return p;
    return std::nullopt;
}

lct::RevocationView revocation_of(const json::Value* rev) {
    lct::RevocationView out;
    each(json::get(rev, "revoked_jti"), [&](const json::Value* s) { out.revoked_jti.emplace(json::str(s)); });
    each(json::get(rev, "frozen_project_refs"), [&](const json::Value* s) { out.frozen_project_refs.emplace(json::str(s)); });
    if (auto* cut = json::get(rev, "cap_issued_before")) out.cap_issued_before = integer(cut);
    return out;
}

void check_lct(const std::string& dir) {
    const auto doc = load(dir + "/lct.json");
    auto* root = doc.root();
    std::map<std::string, lct::IssuerKey> issuers;
    each(json::get(root, "issuers"), [&](const json::Value* i) {
        const auto profile = profile_of(text(i, "profile"));
        require(profile.has_value(), "lct.json: unknown issuer profile");
        issuers.emplace(text(i, "kid"), lct::IssuerKey{base64url_decode_fixed<32>(text(i, "public_key")), *profile});
    });
    each(json::get(root, "cases"), [&](const json::Value* item) {
        const auto name = text(item, "name");
        compare("lct.json", item, [&] {
            const auto presented = profile_of(text(item, "presented"));
            require(presented.has_value(), "lct.json " + name + ": unknown presented profile");
            const auto v = lct::verify(text(item, "token"), issuers, revocation_of(json::get(item, "revocation")),
                                       integer(json::get(item, "now")),
                                       lct::Presented{*presented, json::get_bool(json::get(item, "url_form"))});
            auto* expect = json::get(item, "expect");
            require(lct::profile_name(v.profile) == text(expect, "profile")
                        && lct::profile_name(v.issued_profile) == text(expect, "issued_profile") && v.kid == text(expect, "kid")
                        && v.iat == integer(json::get(expect, "iat")) && v.exp == integer(json::get(expect, "exp"))
                        && v.caveats_json == text(expect, "caveats"),
                    "lct.json " + name + ": verified result differs");
        });
    });
}

void check_receipt(const std::string& dir) {
    const auto doc = load(dir + "/receipt.json");
    auto* root = doc.root();
    std::map<std::string, PublicKey> pinned;
    each(json::get(root, "pinned"), [&](const json::Value* p) {
        pinned.emplace(text(p, "kid"), base64url_decode_fixed<32>(text(p, "public_key")));
    });
    each(json::get(root, "cases"), [&](const json::Value* item) {
        const auto name = text(item, "name");
        compare("receipt.json", item, [&] {
            const auto r = receipt::verify(text(item, "payload"), base64url_decode_fixed<64>(text(item, "signature")), pinned,
                                           integer(json::get(item, "now")));
            auto* expect = json::get(item, "expect");
            require(r.kid == text(expect, "kid") && r.opaque_object_id == text(expect, "opaqueObjectId")
                        && r.byte_length == integer(json::get(expect, "byteLength"))
                        && static_cast<std::int64_t>(r.digests.size()) == integer(json::get(expect, "digests")),
                    "receipt.json " + name + ": verified result differs");
        });
    });
}

} // namespace

void check_vectors(const std::string& dir) {
    check_registry(dir);
    check_jcs(dir);
    check_envelope(dir);
    check_lct(dir);
    check_receipt(dir);
}

} // namespace synergos::trust::test
