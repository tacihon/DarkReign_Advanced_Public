#pragma once

#include "dk_platform.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace dk::shell_archive {

inline constexpr std::size_t capacity = 32;
inline constexpr std::size_t max_asset = 0x7a120;
inline constexpr std::size_t max_records = 512;
inline constexpr std::size_t max_path = 30;
enum class Kind : std::uint8_t { text = 1, menu = 2 };

// Stock x86 layout with checked four-byte references on ARM. The public
// SHELL_ARCHIVE_NODE is opaque to the Linux shell.
struct Node {
    Kind kind;
    std::uint8_t reserved[3];
    StoredData<const char> labels[capacity];
    std::int32_t start, length;
    StoredData<char> text;
    std::int32_t child_count;
    StoredData<Node> children[capacity];
    StoredData<Node> parent;
};
DK_ASSERT_SIZE(Node, 0x118);
DK_ASSERT_OFFSET(Node, labels, 0x04);
DK_ASSERT_OFFSET(Node, start, 0x84);
DK_ASSERT_OFFSET(Node, length, 0x88);
DK_ASSERT_OFFSET(Node, text, 0x8C);
DK_ASSERT_OFFSET(Node, child_count, 0x90);
DK_ASSERT_OFFSET(Node, children, 0x94);
DK_ASSERT_OFFSET(Node, parent, 0x114);

struct Section {
    std::string path;
    Kind kind;
    std::int32_t start, length;
    std::string text;
    std::vector<std::string> labels;
    std::size_t parent{};
    unsigned index{};
    std::array<bool, capacity> have_children{};
};

inline bool path_valid(std::string_view path) noexcept {
    if (path.size() < 2 || path.size() > max_path || path.size() % 2 || !path.starts_with("00")) return false;
    for (const auto symbol : path)
        if (symbol < '0' || symbol > '9') return false;
    return true;
}

inline unsigned index_of(std::string_view pair) noexcept {
    return 10 * (pair[0] - '0') + (pair[1] - '0');
}

[[noreturn]] inline void invalid(std::size_t offset, const char* reason) {
    throw std::runtime_error("offset " + std::to_string(offset) + ": " + reason);
}

// Equivalent to the English stock parser's text-mode route: CRLF becomes
// one newline, and physical newlines do not enter text nodes (the original
// does not advance the output position for them). Escaped controls survive.
inline std::vector<Section> parse(std::string_view bytes) {
    if (bytes.empty() || bytes.size() > max_asset || bytes.find('\0') != bytes.npos ||
        bytes.find('\x1a') != bytes.npos) invalid(0, "invalid ARCHIVE.TXT extent or control byte");
    std::vector<Section> sections;
    for (std::size_t at = 0; at < bytes.size();) {
        if (bytes[at] != '[' || sections.size() == max_records) invalid(at, "invalid section start or count");
        const auto end = bytes.find(']', at + 1);
        if (end == bytes.npos || end <= at + 3 || end - at > max_path + 2)
            invalid(at, "unterminated or oversized section header");
        const auto path = bytes.substr(at + 1, end - at - 2);
        const auto suffix = bytes[end - 1];
        if (!path_valid(path) || (suffix != 'M' && suffix != 'T')) invalid(at, "invalid section path or type");
        const auto next = bytes.find('[', end + 1);
        const auto stop = next != bytes.npos ? next : bytes.size();
        const auto body = bytes.substr(end + 1, stop - end - 1);
        Section entry{};
        entry.path = path;
        entry.kind = suffix == 'M' ? Kind::menu : Kind::text;
        // Legacy position is measured just after ] through the next [ (or EOF).
        entry.start = static_cast<std::int32_t>(end + 1);
        entry.length = static_cast<std::int32_t>(stop - end + (next != bytes.npos));
        if (body.find(']') != body.npos) invalid(end + 1, "stray section delimiter");
        std::string row;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const auto ch = body[i];
            if (ch == '\r') {
                if (i + 1 == body.size() || body[i + 1] != '\n') invalid(end + 1 + i, "lone carriage return");
                continue;
            }
            if (entry.kind == Kind::text) {
                if (ch != '\n') entry.text += ch;
            } else if (ch == '\n') {
                if (!row.empty()) {
                    if (entry.labels.size() == capacity) invalid(end + 1 + i, "too many menu labels");
                    entry.labels.push_back(std::move(row));
                    row.clear();
                }
            } else {
                if (row.size() == 255) invalid(end + 1 + i, "oversized menu label");
                row += ch;
            }
        }
        if (!row.empty() || (entry.kind == Kind::menu && entry.labels.empty()) ||
            (entry.kind == Kind::text && entry.text.empty())) invalid(at, "empty section or unterminated label");

        if (sections.empty()) {
            if (path != "00" || entry.kind != Kind::menu) invalid(at, "root must be [00M]");
        } else {
            const auto parent_path = path.substr(0, path.size() - 2);
            entry.index = index_of(path.substr(path.size() - 2));
            std::size_t parent = 0;
            while (parent < sections.size() && sections[parent].path != parent_path) ++parent;
            if (parent == sections.size() || sections[parent].kind != Kind::menu ||
                entry.index >= sections[parent].labels.size() || sections[parent].have_children[entry.index])
                invalid(at, "missing parent, out-of-range child, or duplicate section");
            sections[parent].have_children[entry.index] = true;
            entry.parent = parent;
        }
        sections.push_back(std::move(entry));
        at = stop;
    }
    for (const auto& entry : sections)
        for (std::size_t i = 0; i < entry.labels.size(); ++i)
            if (!entry.have_children[i]) invalid(entry.start, "menu label has no matching child");
    return sections;
}

inline Node* child(Node* node, unsigned index) noexcept {
    return node && node->kind == Kind::menu && node->child_count > 0 &&
           index < capacity && index < static_cast<unsigned>(node->child_count) ?
           static_cast<Node*>(node->children[index]) : nullptr;
}

inline void destroy(Node* node) noexcept {
    if (!node) return;
    if (node->kind == Kind::menu) {
        for (std::size_t i = 0; i < capacity; ++i) {
            destroy(node->children[i]);
            void* label = const_cast<char*>(static_cast<const char*>(node->labels[i]));
            dk_free(&label);
        }
    } else {
        void* text = static_cast<char*>(node->text);
        dk_free(&text);
    }
    void* allocation = node;
    dk_free(&allocation);
}

inline char* copy(std::string_view value, unsigned padding = 1) {
    if (value.size() > max_asset) throw std::length_error("archive text exceeds limit");
    auto* result = static_cast<char*>(dk_malloc(static_cast<std::uint32_t>(value.size() + padding)));
    if (!result) throw std::bad_alloc();
    std::memcpy(result, value.data(), value.size());
    std::memset(result + value.size(), 0, padding);
    return result;
}

using Owner = std::unique_ptr<Node, decltype(&destroy)>;

inline Owner make(Kind kind) {
    auto* node = static_cast<Node*>(dk_malloc(sizeof(Node)));
    if (!node) throw std::bad_alloc();
    ::new (node) Node{};
    node->kind = kind;
    return {node, &destroy};
}

inline Node* make_menu(std::span<const std::string_view> labels) {
    if (labels.empty() || labels.size() > capacity) throw std::invalid_argument("invalid archive label count");
    auto node = make(Kind::menu);
    node->start = node->length = -1;
    node->child_count = static_cast<std::int32_t>(labels.size());
    for (std::size_t i = 0; i < labels.size(); ++i) node->labels[i] = copy(labels[i]);
    return node.release();
}

inline Node* make_text(int start, int length, std::string_view text) {
    auto node = make(Kind::text);
    node->start = start;
    node->length = length;
    node->child_count = 1;
    node->text = copy(text, 5);
    return node.release();
}

inline Node* link(Node* root, Node* node, std::string_view path) noexcept {
    if (!node || node->parent || !path_valid(path)) return nullptr;
    if (path == "00") return !root ? node : nullptr;
    if (!root || node == root) return nullptr;
    auto* parent = root;
    for (std::size_t i = 2; i + 2 < path.size(); i += 2)
        parent = child(parent, index_of(path.substr(i, 2)));
    const auto index = index_of(path.substr(path.size() - 2));
    if (!parent || parent == node || parent->kind != Kind::menu || parent->child_count <= 0 || index >= capacity ||
        index >= static_cast<unsigned>(parent->child_count) || parent->children[index]) return nullptr;
    parent->children[index] = node;
    node->parent = parent;
    return root;
}

inline Node* build(const std::vector<Section>& sections) {
    std::array<Node*, max_records> nodes{};
    Owner root(nullptr, &destroy);
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const auto& section = sections[i];
        Owner next(nullptr, &destroy);
        if (section.kind == Kind::menu) {
            std::array<std::string_view, capacity> labels;
            for (std::size_t n = 0; n < section.labels.size(); ++n) labels[n] = section.labels[n];
            next.reset(make_menu(std::span(labels).first(section.labels.size())));
        } else {
            next.reset(make_text(section.start, section.length, section.text));
        }
        nodes[i] = next.get();
        if (!i) {
            root = std::move(next);
        } else {
            auto* parent = nodes[section.parent];
            parent->children[section.index] = next.get();
            next->parent = parent;
            next.release();
        }
    }
    return root.release();
}

#ifdef DARKREIGN_RUNTIME_DATA
inline Node* load(const char* path) {
    auto& platform = portmaster::EnginePlatform::current();
    const auto close = [&platform](std::FILE* file) { platform.close_asset_stream(file); };
    std::unique_ptr<std::FILE, decltype(close)> file(platform.open_asset_stream(path), close);
    if (!file || std::fseek(file.get(), 0, SEEK_END)) throw std::runtime_error("could not seek archive");
    const auto size = std::ftell(file.get());
    if (size <= 0 || static_cast<unsigned long>(size) > max_asset || std::fseek(file.get(), 0, SEEK_SET))
        throw std::runtime_error("archive size out of bounds");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size())
        throw std::runtime_error("truncated archive");
    return build(parse(bytes));
}
#endif

} // namespace dk::shell_archive
