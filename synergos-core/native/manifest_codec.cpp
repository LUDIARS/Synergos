// @implements SPEC-SY-native-metadata SPEC-SY-decode-bounds
// @decoder core.manifest
// @decoder core.version_state
#include "synergos/core/manifest_codec.hpp"
#include "synergos/codec/json.hpp"
#include <limits>
#include <stdexcept>
#include <utility>

namespace synergos::core {
DecodeTooLarge::DecodeTooLarge(std::string decoder_id, std::size_t declared, std::size_t max)
    : std::length_error("decode.too_large " + decoder_id + ": " + std::to_string(declared) + " > " + std::to_string(max)),
      decoder_id_(std::move(decoder_id)), declared_(declared), max_(max) {}

const std::string& DecodeTooLarge::decoder_id() const noexcept { return decoder_id_; }
std::size_t DecodeTooLarge::declared() const noexcept { return declared_; }
std::size_t DecodeTooLarge::max() const noexcept { return max_; }

namespace {
namespace json = synergos::codec::json;
void bounded(const char* decoder_id, std::size_t declared, std::size_t max) {
    if (declared > max) throw DecodeTooLarge(decoder_id, declared, max);
}
std::string_view string_value(const json::Value* value) {
    if (!json::is_str(value)) throw std::invalid_argument("Expected JSON string");
    return json::str(value);
}
const json::Object& object(const json::Value* value) {
    if (!json::is_obj(value)) throw std::invalid_argument("Expected JSON object");
    return *json::obj(value); // 重複キーは読む段階 (json::Document) で拒んでいる
}
std::uint64_t unsigned_integer(const json::Value* value) {
    if (!json::is_uint(value)) throw std::invalid_argument("Expected unsigned integer");
    return json::get_uint(value);
}
json::Document document(std::string_view text, std::string_view project_id, bool allow_empty_id) {
    if (project_id.empty()) throw std::invalid_argument("Project id is required");
    auto doc = json::Document::parse(text);
    if (doc.error() == json::ParseError::duplicate_key) throw std::invalid_argument("Duplicate JSON key");
    if (!doc) throw std::invalid_argument("Invalid metadata JSON");
    const auto* root = doc.root();
    object(root);
    if (const auto* format = json::get(root, "format"); format && unsigned_integer(format) != 1) {
        throw std::invalid_argument("Unsupported metadata format");
    }
    const auto actual = string_value(json::get(root, "project_id"));
    if (actual != project_id && !(allow_empty_id && actual.empty())) throw std::invalid_argument("Wrong project");
    return doc;
}
/// 書き出す文字列 (キーと値) は UTF-8 でなければならない。
json::Value text(std::string_view value) {
    if (!json::valid_utf8(value)) throw std::invalid_argument("Cannot encode metadata JSON");
    return json::Value(std::string(value));
}
void put(json::Value& object, std::string_view key, json::Value value) {
    if (!json::valid_utf8(key)) throw std::invalid_argument("Cannot encode metadata JSON");
    json::put(object, key, std::move(value));
}
json::Value header(std::string_view project_id) {
    auto root = json::object();
    put(root, "format", json::Value(std::uint64_t{1}));
    put(root, "project_id", text(project_id));
    return root;
}
}
ManifestVersions decode_manifest(std::string_view text, std::string_view project_id) {
    bounded("core.manifest", text.size(), max_manifest_bytes);
    const auto doc = document(text, project_id, true);
    ManifestVersions result;
    const auto* files = json::get(doc.root(), "files");
    if (!files) return result;
    if (json::is_obj(files)) bounded("core.manifest", json::obj_size(files), max_manifest_files);
    for (const auto& file : object(files)) {
        const auto* value = &file.second;
        object(value);
        const auto crc = unsigned_integer(json::get(value, "crc"));
        if (crc > std::numeric_limits<std::uint32_t>::max()) throw std::invalid_argument("CRC32 out of range");
        const auto* publisher = json::get(value, "publisher");
        result.receive(file.first, {
            unsigned_integer(json::get(value, "version")), unsigned_integer(json::get(value, "size")),
            static_cast<std::uint32_t>(crc), unsigned_integer(json::get(value, "updated_at")),
            publisher ? std::string(string_value(publisher)) : std::string{}});
    }
    return result;
}
std::string encode_manifest(const ManifestVersions& manifest, std::string_view project_id) {
    if (project_id.empty()) throw std::invalid_argument("Project id is required");
    auto root = header(project_id);
    auto files = json::object();
    for (const auto& [path, entry] : manifest.entries()) {
        auto file = json::object();
        put(file, "version", json::Value(entry.version));
        put(file, "size", json::Value(entry.size));
        put(file, "crc", json::Value(std::uint64_t{entry.crc}));
        put(file, "updated_at", json::Value(entry.updated_at));
        put(file, "publisher", text(entry.publisher));
        put(files, path, std::move(file));
    }
    put(root, "files", std::move(files));
    return json::serialize(root);
}
VersionState decode_version_state(std::string_view text, std::string_view project_id) {
    bounded("core.version_state", text.size(), max_version_state_bytes);
    const auto doc = document(text, project_id, false);
    VersionState result;
    const auto* versions = json::get(doc.root(), "versions");
    if (!versions) return result;
    if (json::is_obj(versions)) bounded("core.version_state", json::obj_size(versions), max_version_state_entries);
    for (const auto& version : object(versions)) result.note(version.first, unsigned_integer(&version.second));
    return result;
}
std::string encode_version_state(const VersionState& state, std::string_view project_id) {
    if (project_id.empty()) throw std::invalid_argument("Project id is required");
    auto root = header(project_id);
    auto versions = json::object();
    for (const auto& [path, version] : state.entries()) put(versions, path, json::Value(version));
    put(root, "versions", std::move(versions));
    return json::serialize(root);
}
}
