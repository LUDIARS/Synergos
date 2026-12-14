#include "token_surgery.h"
#include "synergos/trust/jcs.h"
#include "synergos/codec/json.hpp"
#include <stdexcept>

namespace synergos::trust::test {
namespace {

namespace json = synergos::codec::json;

std::string write(const json::Value* v) {
    if (!v) throw std::runtime_error("missing token part");
    return jcs::canonicalize(json::serialize(*v));
}

} // namespace

RawToken open_token(std::string_view token) {
    const auto raw = base64url_decode(token);
    const std::string text(raw.begin(), raw.end());
    const auto doc = json::Document::parse(text);
    const auto* root = doc.root();
    if (!json::is_obj(root)) throw std::runtime_error("token is not an object");
    RawToken out;
    if (const auto* blocks = json::arr(json::get(root, "blocks")))
        for (const auto& block : *blocks)
            out.blocks.emplace_back(write(json::get(&block, "body")), std::string(json::str(json::get(&block, "sig"))));
    out.proof = write(json::get(root, "proof"));
    return out;
}

std::string close_token(const RawToken& token) {
    std::string json = "{\"blocks\":[";
    for (std::size_t i = 0; i < token.blocks.size(); ++i) {
        if (i) json += ',';
        json += "{\"body\":" + token.blocks[i].first + ",\"sig\":" + jcs::quote(token.blocks[i].second) + "}";
    }
    json += "],\"proof\":" + token.proof + ",\"v\":1}";
    return close_text(jcs::canonicalize(json));
}

std::string close_text(std::string_view json) {
    return base64url_encode(reinterpret_cast<const std::uint8_t*>(json.data()), json.size());
}

std::string block_body(std::string_view caveats_json, const PublicKey& next_pub, const char* kid, const char* profile,
                       std::int64_t iat) {
    std::string json = "{\"caveats\":" + std::string(caveats_json);
    if (kid) json += ",\"iat\":" + std::to_string(iat) + ",\"kid\":" + jcs::quote(kid) + ",\"profile\":" + jcs::quote(profile);
    json += ",\"next_pub\":" + jcs::quote(base64url_encode(next_pub)) + ",\"v\":1}";
    return jcs::canonicalize(json);
}

std::string unsealed_proof(const Seed& next_seed) {
    return "{\"next_secret\":" + jcs::quote(base64url_encode(next_seed)) + "}";
}

} // namespace synergos::trust::test
