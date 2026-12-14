// vector ファイルを書くための小さな木と整形出力 (テスト専用)。文字列の引用は synergos_codec に任せる。
// 出力は 2 空白の字下げ・"key": value・空の容器は [] / {}・末尾に改行 (既存の vector ファイルと同じ形)。
#pragma once
#include "synergos/codec/json.hpp"
#include <cstdint>
#include <deque>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace synergos::trust::test {

class JsonWriter {
public:
    struct Node {
        enum class Kind { object, array, string, number, boolean } kind;
        std::string text;      // string の中身、number / boolean の字面
        std::vector<std::pair<std::string, Node*>> members;
        std::vector<Node*> items;
    };

    Node* obj() { return make(Node::Kind::object, {}); }
    Node* arr() { return make(Node::Kind::array, {}); }
    Node* str(std::string_view text) { return make(Node::Kind::string, std::string(text)); }
    Node* num(std::int64_t value) { return make(Node::Kind::number, std::to_string(value)); }
    Node* boolean(bool value) { return make(Node::Kind::boolean, value ? "true" : "false"); }

    void put(Node* object, std::string_view key, Node* value) { object->members.emplace_back(std::string(key), value); }
    void push(Node* array, Node* value) { array->items.push_back(value); }

    void save(const Node* root, const std::string& path) {
        std::string out;
        write(root, 0, out);
        out += '\n';
        std::ofstream file(path, std::ios::binary);
        if (!file || !(file << out)) throw std::runtime_error("cannot write " + path);
    }

private:
    Node* make(Node::Kind kind, std::string text) {
        nodes_.push_back(Node{kind, std::move(text), {}, {}});
        return &nodes_.back();
    }

    static void quote(std::string_view text, std::string& out) {
        if (!codec::json::valid_utf8(text)) throw std::runtime_error("vector text is not UTF-8");
        codec::json::append_quoted(text, out);
    }

    static void write(const Node* node, unsigned depth, std::string& out) {
        const std::string inner((depth + 1) * 2, ' ');
        const std::string outer(depth * 2, ' ');
        switch (node->kind) {
        case Node::Kind::object:
            if (node->members.empty()) { out += "{}"; return; }
            out += "{\n";
            for (std::size_t i = 0; i < node->members.size(); ++i) {
                out += inner;
                quote(node->members[i].first, out);
                out += ": ";
                write(node->members[i].second, depth + 1, out);
                out += i + 1 < node->members.size() ? ",\n" : "\n";
            }
            out += outer + "}";
            return;
        case Node::Kind::array:
            if (node->items.empty()) { out += "[]"; return; }
            out += "[\n";
            for (std::size_t i = 0; i < node->items.size(); ++i) {
                out += inner;
                write(node->items[i], depth + 1, out);
                out += i + 1 < node->items.size() ? ",\n" : "\n";
            }
            out += outer + "]";
            return;
        case Node::Kind::string: quote(node->text, out); return;
        case Node::Kind::number:
        case Node::Kind::boolean: out += node->text; return;
        }
    }

    std::deque<Node> nodes_;
};

} // namespace synergos::trust::test
