#include "mm_instant_maps.h"
#include "mm_instant_chat_state.h"
#include "mm_instant_entry.h"
#include "net_session.h"
#include "dk_globals.h"
#include "dk_data.h"
#include "mm_instant_io.h"
#include <cstdio>

#include "debug.h"
#include "dk_platform.h"
#include "error.h"
#include "mm_instant_button.h"
#include "mm_instant_config.h"
#include "mm_instant_desktop.h"
#include "mm_instant_match.h"
#include "mm_instant_scenario.h"
#include "mm_instant_scrollbox.h"
#include "mm_instant_scrolltext.h"
#include "str.h"
#include "tactics.h"
#include "tlog.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <fstream>
#ifdef _WIN32
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif
#include <limits>
#include <utility>

namespace dk {
namespace {

inline auto& select_map_button() noexcept { return ::dk::mm_instant::chat_lobby.select_map_button; }
inline auto& current_map_type() noexcept { return ::dk::g_lobby_map_type; }
inline auto& browse_map_type() noexcept { return ::dk::g_lobby_browse_type; }
inline auto& random_map() noexcept { return ::dk::g_lobby_random_map; }
inline auto& session_rules() noexcept { return ::dk::net_current_session.rules.options; }
inline auto& active_desktop() noexcept { return ::dk::mm_instant::active_native_desktop; }
inline auto& map_list() noexcept { return ::dk::mm_instant::lobby_map_list; }
inline auto& dimensions_label() noexcept { return ::dk::mm_instant::lobby_map_dimensions; }
inline auto& players_label() noexcept { return ::dk::mm_instant::lobby_map_players; }
inline auto& map_popup() noexcept { return ::dk::mm_instant::lobby_map_popup; }

// Mm_Browse (00524FF0) reads 0x240 bytes; Mm_Load (00525050) reads
// the same header then imports an indexed bitmap and coordinate groups.
using PreviewHeader = std::array<std::uint8_t, 0x240>;

std::uint16_t word(const std::uint8_t* data) noexcept {
    return static_cast<std::uint16_t>(data[0] | (static_cast<unsigned>(data[1]) << 8));
}

std::int32_t integer(const std::uint8_t* data) noexcept {
    return std::bit_cast<std::int32_t>(
        static_cast<std::uint32_t>(word(data)) | (static_cast<std::uint32_t>(word(data + 2)) << 16));
}

InstantMapMetadata decode_metadata(const PreviewHeader& header) noexcept {
    const auto* bytes = header.data();
    return {integer(bytes + 0x04), integer(bytes + 0x08),
            std::bit_cast<std::int16_t>(word(bytes + 0x20)), word(bytes + 0x0c),
            word(bytes + 0x0e), integer(bytes + 0x1c)};
}

bool read_bytes(std::ifstream& stream, std::uint8_t* destination, std::size_t size) {
    return static_cast<bool>(
        stream.read(reinterpret_cast<char*>(destination), static_cast<std::streamsize>(size)));
}

InstantMapEntry make_entry(const std::filesystem::path& root, std::string name) {
    const auto directory = root / name;
    return {name, directory / (name + ".scn"), directory / "tactics.mm"};
}

struct DirectorySearch {
    std::intptr_t handle;
    ~DirectorySearch() { if (handle != -1) _findclose(handle); }
};

void collect_maps(const std::filesystem::path& root, std::vector<InstantMapEntry>& entries) {
    // The directory bit can coexist with NTFS attributes such as 0x2000.
    _finddata_t entry{};
    const DirectorySearch search{_findfirst((root / "*.*").string().c_str(), &entry)};
    if (search.handle == -1) return;
    do {
        std::string name(entry.name);
        if (!(entry.attrib & _A_SUBDIR) || name == "." || name == "..") continue;
        for (char& byte : name) {
            byte = static_cast<char>(std::tolower(static_cast<unsigned char>(byte)));
        }
        name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())));

        auto map = make_entry(root, std::move(name));
        if (!std::ifstream(root / map.name / (map.name + ".map")) || !std::ifstream(map.scenario)) continue;
        entries.push_back(std::move(map));
    } while (_findnext(search.handle, &entry) == 0);

    // The scroll box uses sorted insertion (+0x50), with the IString
    // byte comparison at 005A0740, not a natural or localized sort.
    std::stable_sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return left.name < right.name;
    });
}

} // namespace

std::optional<InstantMapMetadata> read_instant_map_metadata(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    PreviewHeader header{};
    if (!read_bytes(stream, header.data(), header.size())) return std::nullopt;
    return decode_metadata(header);
}

std::optional<InstantMapPreview> read_instant_map_preview(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const std::streamoff length = stream.tellg();
    stream.seekg(0);

    PreviewHeader header{};
    std::array<std::uint8_t, 8> dimensions{};
    if (!read_bytes(stream, header.data(), header.size()) ||
        !read_bytes(stream, dimensions.data(), dimensions.size())) return std::nullopt;

    InstantMapPreview result{decode_metadata(header), word(header.data()) != 0, integer(dimensions.data()),
                             integer(dimensions.data() + 4), {}, {}};
    if (result.width <= 0 || result.height <= 0) return std::nullopt;
    const auto pixels = static_cast<std::uint64_t>(result.width) * static_cast<std::uint64_t>(result.height);

    std::array<std::uint16_t, 5> marker_counts{};
    std::uint64_t marker_bytes = 0;
    if (word(header.data() + 0x02) != 0) {
        for (std::size_t group = 0; group < marker_counts.size(); ++group) {
            marker_counts[group] = word(header.data() + 0x0c + group * 2);
            marker_bytes += static_cast<std::uint64_t>(marker_counts[group]) * 8;
        }
    }
    const auto total = pixels + marker_bytes + header.size() + dimensions.size();
    if (length < 0 || total > static_cast<std::uint64_t>(length) ||
        pixels > result.pixels.max_size() ||
        pixels > static_cast<std::uint64_t>((std::numeric_limits<std::streamsize>::max)())) {
        return std::nullopt;
    }

    result.pixels.resize(static_cast<std::size_t>(pixels));
    if (!read_bytes(stream, result.pixels.data(), result.pixels.size())) return std::nullopt;
    for (std::size_t group = 0; group < marker_counts.size(); ++group) {
        auto& points = result.markers[group];
        points.reserve(marker_counts[group]);
        for (std::uint16_t i = 0; i < marker_counts[group]; ++i) {
            std::array<std::uint8_t, 8> point{};
            if (!read_bytes(stream, point.data(), point.size())) return std::nullopt;
            points.push_back({integer(point.data()), integer(point.data() + 4)});
        }
    }
    return result;
}

bool InstantMapPicker::initialize(std::filesystem::path multi_directory) {
    cancel();
    selected_map_.reset();
    selected_preview_.reset();
    multi_directory_ = std::move(multi_directory);
    if (multi_directory_.empty()) return false;

    // The single-player start in MM_chat_start loads "default" in MULTI
    // directly. It does not enumerate and choose the first row.
    selected_map_ = make_entry(multi_directory_, "default");
    selected_preview_ = read_instant_map_preview(selected_map_->preview);
    return selected_preview_ && selected_preview_->available;
}

bool InstantMapPicker::open() {
    cancel();
    if (multi_directory_.empty()) return false;
    // 005421F3 returns to the modal caller even when enumeration fails.
    collect_maps(multi_directory_, entries_);
    open_ = true;
    return true;
}

bool InstantMapPicker::highlight(std::size_t row) {
    if (!open_ || row >= entries_.size()) return false;
    highlighted_row_ = row;
    highlighted_metadata_ = read_instant_map_metadata(entries_[row].preview);
    return highlighted_metadata_.has_value();
}

bool InstantMapPicker::accept(std::optional<std::size_t> row) {
    if (!open_) return false;
    const bool committed = row && *row < entries_.size();
    if (committed) {
        selected_map_ = std::move(entries_[*row]);
        selected_preview_ = read_instant_map_preview(selected_map_->preview);
    }
    cancel();
    return committed;
}

void InstantMapPicker::cancel() noexcept {
    open_ = false;
    entries_.clear();
    highlighted_row_.reset();
    highlighted_metadata_.reset();
}

namespace mm_instant {

int HighlightInstantMapRow(mm_instant_ui::Object*, int event, mm_instant_ui::Mouse*) {
    if (event != select_map_highlight) return 0;
    auto* list = map_list();
    const auto& box = *reinterpret_cast<const ScrollBox*>(list);
    auto* row = box.items.first;
    for (int i = box.selected; row && i > 0; --i) row = row->next;
    String selected_name;
    ConstructString(&selected_name, nullptr, reinterpret_cast<const ScrollText*>(row)->text.data);
    char path[260];
    auto* out = path;
    const char* const parts[]{
        tactics_save_state.scenarios_directory, original_data::str_00606190, selected_name.data,
        original_data::str_00606194, original_data::str_00606198, original_data::str_006061A0,
    };
    for (const auto* part : parts) {
        const auto length = std::strlen(part);
        std::memcpy(out, part, length + 1);
        out += length;
    }
    InstantScenarioHeader header{};
    BrowseInstantScenario(&header, path);
    const auto set_label = [](mm_instant::StaticLabel* label, const char* string) {
        using SetText = void (*)(mm_instant::StaticLabel*, void*, const char*);
        reinterpret_cast<SetText>(label->base.vtable[0x40 / 4])(label, nullptr, string);
    };
    String label_text{};
    FormatInterfaceString(label_text, 0x19, original_data::str_006061A4, header.width, header.height);
    set_label(dimensions_label(), label_text.data);
    FormatInterfaceString(label_text, 0x19, original_data::str_006061AC, static_cast<int>(header.players));
    set_label(players_label(), label_text.data);
    list->flags |= 0x200U;
    using Draw = void (*)(mm_instant::Layer*, void*, const NativeRect*);
    auto* popup = map_popup();
    reinterpret_cast<Draw>(popup->vtable[0x20 / 4])(popup, nullptr, nullptr);
    DestroyString(&label_text);
    DestroyString(&selected_name);
    return 0;
}

void CollectInstantMapRows() {
    using FindData = _finddata_t;
    auto* list = map_list();
    const auto* root = ::dk::tactics_save_state.scenarios_directory;
    ScrollBoxClear(list, nullptr);
    char search_path[260];
    strmcpy(search_path, root, sizeof(search_path));
    strmcat(search_path, original_data::str_006061B0, sizeof(search_path));
    FindData entry{};
    const auto search = FindMapDirectory(search_path, &entry);
    if (search == -1) Error_ReportAt(original_data::str_006062B8, 0x1455, 0, original_data::str_006062E8, root);
    const auto ensure_file = [&](const char* format, const char* mode, const char* file,
                                 int line, const char* message) {
        char path[260];
        std::sprintf(path, format, root, entry.name, entry.name);
#ifdef DARKREIGN_RUNTIME_DATA
        if (auto* stream = ::dk::posix::OpenAsset(path, mode)) {
#else
        if (auto* stream = std::fopen(path, mode)) {
#endif
            std::fclose(stream);
            return true;
        }
        ::dk::g_trace_file = file;
        ::dk::g_trace_line = line;
        tlog(0x1000, message, entry.name);
        return false;
    };
    do {
        if (!(entry.attrib & 0x10U) || !std::strcmp(entry.name, original_data::str_006061B8) ||
            !std::strcmp(entry.name, original_data::str_006061BC)) continue;
        LowercaseMapDirectory(entry.name);
        entry.name[0] = static_cast<char>(std::toupper(
            static_cast<unsigned char>(entry.name[0])));
        if (!ensure_file(original_data::str_006061C0, original_data::str_006061D0, original_data::str_006061D4, 0x143E, original_data::str_00606204) ||
            !ensure_file(original_data::str_0060623C, original_data::str_0060624C, original_data::str_00606250, 0x1446, original_data::str_00606280)) continue;
        auto* row = static_cast<ScrollDropText*>(AllocateObject(scroll_drop_text_size));
        String name;
        ConstructString(&name, nullptr, entry.name);
        auto* font = ::dk::mm_instant::active_menu.fonts[4];
        ConstructScrollDropText(row, nullptr, font, font, font, &name, nullptr, 0, 1);
        DestroyString(&name);
        ScrollBoxInsertItem(list, nullptr, reinterpret_cast<ScrollItem*>(row));
    } while (NextMapDirectory(search, &entry) == 0);
    CloseMapDirectory(search);
    list->flags |= 0x200U;
}

void InstantMapPopupListen(mm_instant_ui::Object* popup, void*,
                                     mm_instant_ui::Object* button, int event,
                                     mm_instant_ui::Mouse*) {
    if (event != select_map_release) return;
    constexpr std::array results{select_map_confirm, select_map_cancel, 0x1B, 0x1C, 0x1D};
    for (std::size_t i = 0; i < results.size(); ++i) {
        if (reinterpret_cast<mm_instant_ui::Object*>(reinterpret_cast<Popup*>(popup)->buttons[i]) != button) continue;
        auto* desktop = active_desktop();
        desktop->flags &= ~2U;
        desktop->modal_result = results[i];
        return;
    }
}

void EnableInstantMapSelector() {
    auto* button = static_cast<mm_instant::TIButton*>(select_map_button());
    const auto* table = button->vtable;
    using Enable = void (*)(void*, void*);
    reinterpret_cast<Enable>(table[0x0C / 4])(button, nullptr);
}

bool BeginInstantMapSelection(int event) {
    if (event != select_map_release) return false;
    // 00540177–00540190: Instant Action forces Normal (scenario/MULTI).
    browse_map_type() = 0;
    Tactics_SetScenarioDir(2);
    return true;
}

void ApplyInstantMapSelection(int result, const char* selected_name,
                              RefreshInstantScenario refresh) {
    if (result != select_map_confirm) {
        // 005419FF: restore only the directory. The modal teardown and
        // subsequent rules/briefing refresh run outside this branch.
        Tactics_SetScenarioDir(current_map_type() == 0 ? 2 : 3);
        return;
    }

    // Confirm without a row skips both refresh and directory restore.
    if (!selected_name) return;
    String name;
    ConstructString(&name, nullptr, selected_name);
    current_map_type() = browse_map_type();
    random_map() = 0;
    // NET_SESSION_current_set_random_map(0), 00592E40.
    if (!IsLocalHost()) {
        Debug_Assert(0x849, original_data::str_00610B6C,
                     original_data::str_00610A9C);
    }
    session_rules() &= ~0x2000U;
    refresh(name.data); // 0053F8D0: commits the name before loading tactics.mm.
    DestroyString(&name);
}

} // namespace mm_instant

} // namespace dk
