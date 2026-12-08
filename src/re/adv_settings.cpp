#include "adv_settings.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <vector>

namespace dk::adv {
namespace {

struct Entry {
    std::string key;
    std::string value;
};

struct Section {
    std::string name;
    std::vector<Entry> entries;
};

struct Store {
    std::mutex mutex;
    std::filesystem::path path{kSettingsFile};
    std::vector<Section> sections;
    bool loaded = false;
    bool dirty = false;
};

Store& store() {
    static Store instance;
    return instance;
}

bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}

std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

void load_locked(Store& s) {
    if (s.loaded) return;
    s.loaded = true;
    s.sections.clear();
    std::ifstream in(s.path, std::ios::binary);
    if (!in) return;
    std::string line;
    Section* current = nullptr;
    while (std::getline(in, line)) {
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);
        const auto text = trim(line);
        if (text.empty() || text[0] == ';' || text[0] == '#') continue;
        if (text.front() == '[' && text.back() == ']') {
            s.sections.push_back({trim(std::string_view(text).substr(1, text.size() - 2)), {}});
            current = &s.sections.back();
            continue;
        }
        const auto equals = text.find('=');
        if (equals == std::string::npos || !current) continue;
        current->entries.push_back({trim(std::string_view(text).substr(0, equals)),
                                    trim(std::string_view(text).substr(equals + 1))});
    }
}

const std::string* find_locked(Store& s, const char* section, const char* key) {
    load_locked(s);
    for (const auto& sec : s.sections) {
        if (!same(sec.name, section)) continue;
        for (const auto& entry : sec.entries)
            if (same(entry.key, key)) return &entry.value;
    }
    return nullptr;
}

} // namespace

void SetSettingsPath(const std::filesystem::path& path) {
    auto& s = store();
    std::lock_guard lock(s.mutex);
    s.path = path;
    s.loaded = false;
    s.dirty = false;
}

const std::filesystem::path& SettingsPath() { return store().path; }

std::string GetString(const char* section, const char* key, const std::string& fallback) {
    auto& s = store();
    std::lock_guard lock(s.mutex);
    const auto* value = find_locked(s, section, key);
    return value ? *value : fallback;
}

int GetInt(const char* section, const char* key, int fallback) {
    const auto text = GetString(section, key, {});
    int value{};
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && !text.empty() ? value : fallback;
}

int GetInt(const char* section, const char* key, int fallback, int minimum, int maximum) {
    const auto value = GetInt(section, key, fallback);
    return value < minimum || value > maximum ? fallback : value;
}

void SetString(const char* section, const char* key, const std::string& value) {
    auto& s = store();
    std::lock_guard lock(s.mutex);
    load_locked(s);
    auto sec = std::find_if(s.sections.begin(), s.sections.end(),
                            [&](const Section& item) { return same(item.name, section); });
    if (sec == s.sections.end()) {
        s.sections.push_back({section, {}});
        sec = std::prev(s.sections.end());
    }
    for (auto& entry : sec->entries) {
        if (!same(entry.key, key)) continue;
        if (entry.value != value) {
            entry.value = value;
            s.dirty = true;
        }
        return;
    }
    sec->entries.push_back({key, value});
    s.dirty = true;
}

void SetInt(const char* section, const char* key, int value) {
    SetString(section, key, std::to_string(value));
}

bool Save() {
    auto& s = store();
    std::lock_guard lock(s.mutex);
    if (!s.dirty) return true;
    std::ostringstream out;
    for (std::size_t i = 0; i < s.sections.size(); ++i) {
        if (i) out << "\r\n";
        out << '[' << s.sections[i].name << "]\r\n";
        for (const auto& entry : s.sections[i].entries) out << entry.key << '=' << entry.value << "\r\n";
    }
    // Write beside the file, then replace it, so a crash never leaves half a file.
    auto temporary = s.path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        const auto text = out.str();
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file) return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, s.path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return false;
    }
    s.dirty = false;
    return true;
}

void Reload() {
    auto& s = store();
    std::lock_guard lock(s.mutex);
    s.loaded = false;
    s.dirty = false;
}

} // namespace dk::adv
