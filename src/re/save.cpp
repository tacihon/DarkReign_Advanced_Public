#include "save.h"
#include "adv_sidecar.h"
#include "save_archive.h"
#include "save_ai_fields.h"
#include "save_unit_fields.h"
#include "dk_data.h"
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#include <sys/statvfs.h>
#include <unistd.h>
#endif
#include "error.h"
#include "tlog.h"

#include "ai.h"
#include "ai_match.h"
#include "aibuild.h"
#include "anim.h"
#include "build.h"
#include "cfile.h"
#include "crc32.h"
#include "debug.h"
#include "dk_globals.h"
#include "effects.h"
#include "expl.h"
#include "fog.h"
#include "id.h"
#include "igievnt.h"
#include "iterate.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "orders.h"
#include "ovl.h"
#include "parts.h"
#include "path.h"
#include "pathsrch.h"
#include "prereq.h"
#include "random.h"
#include "region.h"
#include "saveblk.h"
#include "saveget.h"
#include "saveptr.h"
#include "schedule.h"
#include "seemap.h"
#include "sortdisp.h"
#include "sprite.h"
#include "swave.h"
#include "tactics.h"
#include "unitinit.h"
#include "unitmisc.h"
#include "unitmove.h"
#include "vortex.h"
#include "weapon.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace dk {

namespace {

struct Header {
    bool expansion;
    std::uint8_t shell_only;
    int game_type;
    char scenario[16];
    ShellProgressState shell_info;
};
using SaveType = original_data::SaveType;

#ifdef DARKREIGN_RUNTIME_DATA
auto& save_types() noexcept {
    static auto counts = original_data::save_types;
    return counts;
}
#else
auto save_type_counts = original_data::save_types;
auto& save_types() noexcept { return save_type_counts; }
#endif
Header read_header_storage{};
inline auto& read_header() noexcept { return read_header_storage; }
char game_name_storage[0x104]{};
inline auto& game_name() noexcept { return game_name_storage; }
char debug_name_storage[0x104]{};
inline auto& debug_name() noexcept { return debug_name_storage; }
[[maybe_unused]] inline int& expansion_capability() noexcept { return ::dk::g_expansion_capability; }
inline int& expansion_authorized() noexcept { return ::dk::g_expansion_authorized; }
inline int& base_authorized() noexcept { return ::dk::g_original_authorized; }
inline int& active_expansion_rules() noexcept { return ::dk::g_active_expansion_rules; }
inline auto& current_game_type() noexcept { return ::dk::g_scenario_directory_type; }
[[maybe_unused]] inline const char*& save_error_file() noexcept { return ::dk::g_error_file; }
[[maybe_unused]] inline int& save_error_line() noexcept { return ::dk::g_error_line; }
inline const char*& save_trace_file() noexcept { return ::dk::g_trace_file; }
inline int& save_trace_line() noexcept { return ::dk::g_trace_line; }
std::vector<PrereqPermissionState> saved_permissions;

bool expansion_campaign_selected() {
    return campaign_mode_word() != 0;
}

template<class... Args>
void trace_current(int level, const char* format, Args... args) {
    ::dk::tlog(level, format, args...);
}

template<class... Args>
void trace(int level, int line, const char* source, const char* format, Args... args) {
    save_trace_file() = source;
    save_trace_line() = line;
    trace_current(level, format, args...);
}

template<class... Args>
bool save_failed(const char* stage, const char* format, Args... args) {
    char message[1024]{};
    std::snprintf(message, sizeof(message), format, args...);
    std::fprintf(stderr, "Dark Reign save: %s: %s\n", stage, message);
    trace(1, __LINE__, __FILE__, "Dark Reign save: %s: %s", stage, message);
    return false;
}

bool check_save_stage(CFILE* file, const char* stage, bool succeeded) {
    if (std::ferror(file->stream)) {
        const int error = errno;
        return save_failed(stage, "stream write failed (errno %d: %s)", error, std::strerror(error));
    }
    return succeeded || save_failed(stage, "%s", "serialization rejected the state or exceeded its format limit");
}

template<class... Args>
void log(int line, const char* source, const char* format, Args... args) {
    trace(0x80, line, source, format, args...);
}

void require(bool condition, int line, const char* source, const char* expression) {
    if (!condition)
        ::dk::Debug_Assert(line, source, expression);
}

constexpr unsigned debug_dump = 1;
constexpr unsigned saving = 2;
constexpr unsigned skip_pointers = 4;
constexpr unsigned load_pending = 8;
constexpr std::uint32_t global_block = 0x10000000U;
constexpr std::uint32_t static_block = 0x20000000U;
constexpr std::uint32_t block_marker = 0x5A5A5A5AU;
constexpr std::uint32_t length_mask = 0xFFFFFU;
constexpr std::uint32_t block_type_mask = 0x0FF00000U;
constexpr std::uint32_t block_id_prefix = 0xF0000000U;
constexpr std::uint32_t save_expansion_flag = 1U;
constexpr std::array save_magic{std::byte{0x44}, std::byte{0x52}, std::byte{0x53}, std::byte{0x56}};
// The progress record contains fixed-width scalars and fixed-capacity text fields.
constexpr std::size_t progress_header_bytes =
    12 + 1 + 4 + 16 + 4 * (4 + 2 + 3 + 4 + 2 + 2) + 64 + 8 * (4 + 4 * 9 + 64);
constexpr std::int32_t tactics_section_bytes = 12 + 7 * 4 + 0x1A + 12 * 13;
constexpr std::int32_t gameplay_globals_bytes =
    12 + 18 * 4 + (2 + 2 * 9) * 200 * 4 + (4 + 2 * 200 + 5 * 9) * 4;

struct GameplayGlobals {
    PATH_POINT pixel_origin, tile_coordinates, subtile_offset;
    std::uint32_t timer, warning_prior, warning_scan, warning_found;
    int viewing_team, instant_action;
    std::uint32_t synced_seed, unsynced_seed;
    std::int32_t next_entity_id;
    std::int32_t next_projectile_id;
    PathPoolSaveState path_pool;
    EndConditionState objectives;
};

template<class Visit>
void visit_gameplay_globals(GameplayGlobals& state, Visit visit) {
    visit(state.pixel_origin.x);
    visit(state.pixel_origin.y);
    visit(state.tile_coordinates.x);
    visit(state.tile_coordinates.y);
    visit(state.subtile_offset.x);
    visit(state.subtile_offset.y);
    visit(state.timer);
    visit(state.warning_prior);
    visit(state.warning_scan);
    visit(state.warning_found);
    visit(state.viewing_team);
    visit(state.instant_action);
    visit(state.synced_seed);
    visit(state.unsynced_seed);
    visit(state.next_entity_id);
    visit(state.next_projectile_id);
    visit(state.path_pool.allocated);
    visit(state.path_pool.high_water);
    auto& objectives = state.objectives;
    visit(objectives.objective_counter_a);
    visit(objectives.objective_counter_b);
    visit(objectives.marked_items);
    visit(objectives.dead_item_count);
    for (auto& item : objectives.dead_items) {
        visit(item.id);
        visit(item.count);
    }
    for (auto* values : {objectives.initial_buildings, objectives.initial_units,
                         objectives.other_initial_buildings, objectives.other_initial_units,
                         objectives.tree_delay}) {
        for (auto& value : std::span{values, 9}) visit(value);
    }
}

bool write_gameplay_globals(CFILE* file) {
    GameplayGlobals state{
        view_pixel_origin, view_tile_coordinates, view_subtile_offset, g_timer_cycles,
        building_warning_prior, building_warning_scan, building_warning_found,
        g_viewing_team, g_instant_action, random_sync_seed(), random_non_sync_seed(), next_id(),
        Projectile_GetNextID(), Path_GetPoolSaveState(), end_conditions
    };
    SaveWriter writer(0);
    visit_gameplay_globals(state, [&]<class T>(T field) {
        if constexpr (std::is_signed_v<T>) writer.write_i32(field);
        else writer.write_u32(field);
    });
    AI_WriteMatchState(writer);
    return writer.good() && writer.bytes().size() == gameplay_globals_bytes &&
           Cfile_Put(file, writer.bytes().data(), gameplay_globals_bytes) == gameplay_globals_bytes;
}

bool read_gameplay_globals(CFILE* file, GameplayGlobals& state, AiMatchSaveState& match) {
    std::array<std::byte, gameplay_globals_bytes> bytes{};
    if (Cfile_Get(file, bytes.data(), gameplay_globals_bytes) != gameplay_globals_bytes) return false;
    SaveReader reader(bytes);
    if (!reader.good() || reader.edition_flags() != 0) return false;
    visit_gameplay_globals(state, [&]<class T>(T& field) {
        if constexpr (std::is_signed_v<T>) field = reader.read_i32();
        else field = reader.read_u32();
    });
    return AI_ReadMatchState(reader, match) && reader.at_end() &&
           state.objectives.dead_item_count >= 0 &&
           static_cast<std::size_t>(state.objectives.dead_item_count) <= std::size(state.objectives.dead_items);
}

void apply_gameplay_globals(const GameplayGlobals& state) {
    view_pixel_origin = state.pixel_origin;
    view_tile_coordinates = state.tile_coordinates;
    view_subtile_offset = state.subtile_offset;
    g_timer_cycles = state.timer;
    building_warning_prior = state.warning_prior;
    building_warning_scan = state.warning_scan;
    building_warning_found = state.warning_found;
    g_viewing_team = state.viewing_team;
    g_instant_action = state.instant_action;
    random_sync_seed() = state.synced_seed;
    random_non_sync_seed() = state.unsynced_seed;
    next_id() = state.next_entity_id;
    Projectile_SetNextID(state.next_projectile_id);
    Path_ApplyPoolSaveState(state.path_pool);
    end_conditions = state.objectives;
}

struct MapCellState {
    std::uint16_t tile, seen_tile, terrain, height;
    std::uint8_t shade, effect;
};

struct MapSaveState {
    std::vector<MapCellState> cells;
    std::vector<std::uint8_t> minimap;
    std::vector<PrereqPermissionState> permissions;
    std::vector<PATH_CELL> search_cells;
    std::vector<std::uint8_t> search_marks;
    FogArchive fog;
};

struct FrontierSaveState {
    std::vector<std::uint32_t> entries;
};

bool write_frontier(SaveWriter& writer) {
    const auto* frontier = path_frontier();
    if (!frontier || !frontier->entries)
        return save_failed("path frontier", "%s", "missing frontier storage");
    if (frontier->count > frontier->capacity)
        return save_failed("path frontier", "count %u exceeds capacity %u", frontier->count, frontier->capacity);
    writer.write_u32(frontier->capacity);
    writer.write_u32(frontier->count);
    for (const auto entry : std::span{frontier->entries + 1, frontier->count})
        writer.write_u32(entry);
    return writer.good();
}

bool read_frontier(SaveReader& reader, FrontierSaveState& state) {
    const auto capacity = reader.read_u32();
    const auto count = reader.read_u32();
    if (!reader.good() || !path_frontier() || !path_frontier()->entries ||
        capacity != path_frontier()->capacity || count > capacity ||
        count > reader.remaining_bytes() / 4) return false;
    state.entries.resize(count);
    for (auto& entry : state.entries) {
        entry = reader.read_u32();
        if ((entry & 0xFFFFU) >= static_cast<std::uint32_t>(map_width()) ||
            (entry >> 16U) >= static_cast<std::uint32_t>(map_height())) return false;
    }
    return reader.good();
}

void apply_frontier(const FrontierSaveState& state) {
    auto& frontier = *path_frontier();
    frontier.count = static_cast<std::uint32_t>(state.entries.size());
    std::ranges::copy(state.entries, frontier.entries + 1);
}

struct SearchSaveState {
    PathSearchState data{};
    std::int32_t current_id{-1};
    std::vector<std::uint8_t> steps;
};

template<class State, class Visit>
void visit_search_fields(State& state, Visit visit) {
    const auto point = [&](auto& value) {
        visit(value.x);
        visit(value.y);
    };
    visit(state.algorithm);
    visit(state.reserved);
    for (auto* value : {&state.start, &state.popped, &state.goal, &state.best,
                         &state.cached_endpoint, &state.cached_goal, &state.trace_origin,
                         &state.trace_bounds.min, &state.trace_bounds.max, &state.trace_normal}) point(*value);
    visit(state.best_remaining);
    visit(state.goal_radius);
    visit(state.call_work);
    visit(state.unit_work);
    visit(state.remaining_budget);
    visit(state.base_budget);
    visit(state.triple_budget);
    visit(state.team);
    for (auto& cursor : state.trace_cursors) {
        visit(cursor.stopped);
        visit(cursor.direction);
        point(cursor.position);
        visit(cursor.origin_visits);
    }
    visit(state.selected_walker);
}

bool valid_search_queue(const PATH_UNIT_QUEUE& queue) {
    const auto size = std::size(queue.entries);
    return queue.count >= 0 && static_cast<std::size_t>(queue.count) <= size &&
           queue.append_index < size && queue.read_index < size &&
           (queue.read_index + static_cast<std::size_t>(queue.count)) % size == queue.append_index;
}

bool write_search_state(SaveWriter& writer) {
    const auto& state = path_search_state;
    visit_search_fields(state, [&]<class T>(T field) {
        if constexpr (sizeof(T) == 1) writer.write_u8(field);
        else if constexpr (std::is_signed_v<T>) writer.write_i32(field);
        else writer.write_u32(field);
    });
    writer.write_i32(SaveBlock_ReferenceID(state.current_unit, 0x20) ? state.current_unit->id : -1);
    for (std::size_t team = 0; team < std::size(state.unit_queues); ++team) {
        const auto& queue = state.unit_queues[team];
        if (!valid_search_queue(queue))
            return save_failed("path search queue", "team %zu, count %d, read %u, append %u",
                               team, queue.count, queue.read_index, queue.append_index);
        writer.write_u32(queue.read_index);
        writer.write_u32(queue.append_index);
        writer.write_i32(queue.count);
        writer.write_u32(queue.work);
        auto index = static_cast<std::size_t>(queue.read_index);
        for (int i = 0; i < queue.count; ++i) {
            const auto& entry = queue.entries[index];
            writer.write_i32(SaveBlock_ReferenceID(entry.pointer, 0x20) && entry.pointer->id == entry.id
                                 ? entry.id : -1);
            index = (index + 1) % std::size(queue.entries);
        }
    }
    const auto& path = state.result;
    writer.write_u32(path.count);
    writer.write_i32(path.last_x);
    writer.write_i32(path.last_y);
    auto remaining = static_cast<std::size_t>(path.count);
    const PathBlock* previous{};
    for (auto* block = path.head; block; block = block->next) {
        if (!remaining || block->previous != previous)
            return save_failed("path search result", "%s", "invalid block chain");
        const auto count = (std::min)(remaining, std::size(block->steps));
        writer.write_bytes(std::as_bytes(std::span{block->steps}.first(count)));
        remaining -= count;
        previous = block;
    }
    return (writer.good() && remaining == 0 && previous == path.tail) ||
           save_failed("path search result", "%zu steps missing or tail/archive invalid", remaining);
}

bool read_search_state(SaveReader& reader, SearchSaveState& decoded) {
    auto& state = decoded.data;
    visit_search_fields(state, [&]<class T>(T& field) {
        if constexpr (sizeof(T) == 1) field = reader.read_u8();
        else if constexpr (std::is_signed_v<T>) field = reader.read_i32();
        else field = reader.read_u32();
    });
    decoded.current_id = reader.read_i32();
    if (!reader.good() || state.team >= std::size(state.unit_queues) || state.selected_walker >= 2)
        return false;
    for (auto& queue : state.unit_queues) {
        queue.read_index = reader.read_u32();
        queue.append_index = reader.read_u32();
        queue.count = reader.read_i32();
        queue.work = reader.read_u32();
        if (!reader.good() || !valid_search_queue(queue) ||
            static_cast<std::size_t>(queue.count) > reader.remaining_bytes() / 4) return false;
        auto index = static_cast<std::size_t>(queue.read_index);
        for (int i = 0; i < queue.count; ++i) {
            queue.entries[index].id = reader.read_i32();
            index = (index + 1) % std::size(queue.entries);
        }
    }
    state.result.count = reader.read_u32();
    state.result.last_x = reader.read_i32();
    state.result.last_y = reader.read_i32();
    if (!reader.good() || state.result.count != reader.remaining_bytes()) return false;
    decoded.steps.resize(state.result.count);
    return reader.read_bytes(std::as_writable_bytes(std::span{decoded.steps})) && reader.at_end();
}

bool apply_search_state(SearchSaveState& decoded) {
    auto& state = decoded.data;
    std::unordered_map<int, UNIT*> units;
    const auto index_units = [&units](UNIT* head) {
        for (auto* unit = head; unit; unit = unit->next) {
            if (!units.emplace(unit->id, unit).second) return false;
        }
        return true;
    };
    for (const auto& team : teams()) {
        if (!index_units(team.unit_head)) return false;
        for (auto* head : team.unit_heads_by_category)
            if (!index_units(head)) return false;
    }
    const auto find_unit = [&units](int id) -> UNIT* {
        const auto found = units.find(id);
        return id == -1 || found == units.end() ? nullptr : found->second;
    };
    state.current_unit = find_unit(decoded.current_id);
    if (decoded.current_id != -1 && !state.current_unit) return false;
    for (auto& queue : state.unit_queues) {
        auto index = static_cast<std::size_t>(queue.read_index);
        for (int i = 0; i < queue.count; ++i) {
            auto& entry = queue.entries[index];
            entry.pointer = find_unit(entry.id);
            index = (index + 1) % std::size(queue.entries);
        }
    }
    for (std::size_t i = 0; i < decoded.steps.size();) {
        auto* block = static_cast<PathBlock*>(dk_calloc(1, sizeof(PathBlock)));
        if (!block) {
            while (auto* head = state.result.head) {
                state.result.head = head->next;
                void* allocation = head;
                dk_free(&allocation);
            }
            return false;
        }
        block->previous = state.result.tail;
        if (state.result.tail) state.result.tail->next = block;
        else state.result.head = block;
        state.result.tail = block;
        const auto count = (std::min)(decoded.steps.size() - i, std::size(block->steps));
        std::copy_n(decoded.steps.data() + i, count, block->steps);
        i += count;
    }
    state.frontier = path_search_state.frontier;
    state.row_marks = path_search_state.row_marks;
    state.cell_rows = path_search_state.cell_rows;
    // The mobility cache is derived from the active unit definition.
    state.cached_mobility = nullptr;
    Path_Clear(&path_search_state.result);
    Path_CleanUp();
    path_search_state = state;
    return true;
}

std::int32_t map_section_size() {
    constexpr auto header_bytes = 12 + 3 * 4;
    constexpr auto cell_bytes = 4 * 2 + 2 + 1 + 6 + fog_archive_cell_bytes;
    constexpr auto row_bytes = 4 * 9;
    constexpr auto max_size = (std::numeric_limits<std::int32_t>::max)();
    const auto width = map_width();
    const auto height = map_height();
    const auto rows = PREREQ_PermissionRowCount();
    if (!map_rows() || !igi_minimap.pixels || !path_cell_rows() || !path_search_state.row_marks ||
        width <= 0 || height <= 0 ||
        rows > (max_size - header_bytes) / row_bytes) return 0;
    const auto base = header_bytes + static_cast<std::int32_t>(rows) * row_bytes;
    if (height > max_size - base) return 0;
    const auto overhead = base + height; // One search mark per row.
    const auto limit = (max_size - overhead) / cell_bytes;
    return width > limit / height ? 0 : overhead + width * height * cell_bytes;
}

bool write_map_cells(CFILE* file) {
    const auto size = map_section_size();
    if (!size || saved_permissions.size() != PREREQ_PermissionRowCount()) return false;
    SaveWriter writer(0);
    writer.write_i32(map_width());
    writer.write_i32(map_height());
    writer.write_u32(static_cast<std::uint32_t>(saved_permissions.size()));
    for (int y = 0; y < map_height(); ++y) {
        for (const auto& cell : std::span{map_rows()[y], static_cast<std::size_t>(map_width())}) {
            writer.write_u16(cell.tile_variants);
            writer.write_u16(cell.seen_tile_variants);
            writer.write_u16(cell.terrain_flags);
            writer.write_u16(cell.height_word);
            writer.write_u8(cell.shade_flags);
            writer.write_u8(cell.effect_run);
        }
    }
    const auto area = static_cast<std::size_t>(map_width()) * static_cast<std::size_t>(map_height());
    writer.write_bytes(std::as_bytes(std::span{igi_minimap.pixels, area}));
    for (const auto& row : saved_permissions) {
        writer.write_bytes(std::as_bytes(std::span{row.prerequisites}));
        writer.write_bytes(std::as_bytes(std::span{row.can_make}));
        writer.write_bytes(std::as_bytes(std::span{row.plans}));
        writer.write_bytes(std::as_bytes(std::span{row.stolen}));
    }
    for (int y = 0; y < map_height(); ++y) {
        writer.write_u8(path_search_state.row_marks[y]);
        for (const auto& cell : std::span{path_cell_rows()[y], static_cast<std::size_t>(map_width())}) {
            writer.write_u8(cell.stamp);
            writer.write_u16(cell.cost);
            writer.write_u16(cell.score);
            writer.write_u8(cell.flags);
        }
    }
    return Fog_WriteArchive(writer) && writer.bytes().size() == static_cast<std::size_t>(size) &&
           Cfile_Put(file, writer.bytes().data(), size) == static_cast<std::uint32_t>(size);
}

bool read_map_cells(CFILE* file, MapSaveState& map) {
    const auto size = map_section_size();
    if (!size) return false;
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (Cfile_Get(file, bytes.data(), size) != static_cast<std::uint32_t>(size)) return false;
    SaveReader reader(bytes);
    if (!reader.good() || reader.edition_flags() != 0 ||
        reader.read_i32() != map_width() || reader.read_i32() != map_height() ||
        reader.read_u32() != PREREQ_PermissionRowCount()) return false;
    const auto area = static_cast<std::size_t>(map_width()) * static_cast<std::size_t>(map_height());
    map.cells.resize(area);
    for (auto& cell : map.cells) {
        cell.tile = reader.read_u16();
        cell.seen_tile = reader.read_u16();
        cell.terrain = reader.read_u16();
        cell.height = reader.read_u16();
        cell.shade = reader.read_u8();
        cell.effect = reader.read_u8();
    }
    map.minimap.resize(area);
    if (!reader.read_bytes(std::as_writable_bytes(std::span{map.minimap}))) return false;
    map.permissions.resize(PREREQ_PermissionRowCount());
    for (auto& row : map.permissions) {
        if (!reader.read_bytes(std::as_writable_bytes(std::span{row.prerequisites})) ||
            !reader.read_bytes(std::as_writable_bytes(std::span{row.can_make})) ||
            !reader.read_bytes(std::as_writable_bytes(std::span{row.plans})) ||
            !reader.read_bytes(std::as_writable_bytes(std::span{row.stolen}))) return false;
    }
    map.search_marks.resize(static_cast<std::size_t>(map_height()));
    map.search_cells.resize(area);
    std::size_t index{};
    for (auto& mark : map.search_marks) {
        mark = reader.read_u8();
        for (int x = 0; x < map_width(); ++x) {
            auto& cell = map.search_cells[index++];
            cell.stamp = reader.read_u8();
            cell.cost = reader.read_u16();
            cell.score = reader.read_u16();
            cell.flags = reader.read_u8();
        }
    }
    return Fog_ReadArchive(reader, map.fog) && reader.at_end();
}

void apply_map_cells(const MapSaveState& map) {
    std::size_t index{};
    for (int y = 0; y < map_height(); ++y) {
        for (auto& cell : std::span{map_rows()[y], static_cast<std::size_t>(map_width())}) {
            const auto& state = map.cells[index++];
            cell.tile_variants = state.tile;
            cell.seen_tile_variants = state.seen_tile;
            cell.terrain_flags = state.terrain;
            cell.height_word = state.height;
            cell.shade_flags = state.shade;
            cell.effect_run = state.effect;
            // Occupancy links are rebuilt by Save_PostSave.
        }
    }
    std::ranges::copy(map.minimap, igi_minimap.pixels);
    std::ranges::copy(map.search_marks, path_search_state.row_marks);
    const auto width = static_cast<std::size_t>(map_width());
    for (std::size_t row = 0; row < map.search_marks.size(); ++row) {
        std::ranges::copy(std::span{map.search_cells}.subspan(row * width, width), path_cell_rows()[row]);
    }
    Fog_ApplyArchive(map.fog);
}

constexpr std::uint32_t region_section_limit = 16U * 1024U * 1024U;
constexpr std::uint32_t bytemap_section_limit = 64U * 1024U * 1024U;
constexpr std::uint32_t vortex_section_limit = 16U * 1024U * 1024U;
constexpr std::uint32_t wave_section_limit = 16U * 1024U * 1024U;
constexpr std::uint32_t frontier_section_limit = 16U * 1024U * 1024U;
constexpr std::uint32_t orders_section_limit = 16U * 1024U * 1024U;
constexpr std::uint32_t projectile_section_limit = 16U * 1024U * 1024U;

bool write_sized_section(CFILE* file, const SaveWriter& writer, std::uint32_t limit) {
    if (!writer.good() || writer.bytes().size() > limit) return false;
    const auto size = static_cast<std::uint32_t>(writer.bytes().size());
    std::array<std::uint8_t, 4> length{};
    for (unsigned i = 0; i < length.size(); ++i)
        length[i] = static_cast<std::uint8_t>(size >> (8 * i));
    return Cfile_Put(file, length.data(), static_cast<std::int32_t>(length.size())) == length.size() &&
           Cfile_Put(file, writer.bytes().data(), static_cast<std::int32_t>(size)) == size;
}

std::vector<std::byte> read_sized_section(CFILE* file, std::uint32_t limit) {
    std::array<std::uint8_t, 4> length{};
    if (Cfile_Get(file, length.data(), static_cast<std::int32_t>(length.size())) != length.size()) return {};
    std::uint32_t size{};
    for (unsigned i = 0; i < length.size(); ++i)
        size |= static_cast<std::uint32_t>(length[i]) << (8 * i);
    if (size < 12 || size > limit) return {};
    std::vector<std::byte> bytes(size);
    if (Cfile_Get(file, bytes.data(), static_cast<std::int32_t>(size)) != size) return {};
    return bytes;
}

bool write_effect_sections(CFILE* file) {
    SaveWriter regions(0), bytemaps(0), vortices(0), waves(0), frontier(0);
    return check_save_stage(file, "regions", region_entries && Region_WriteArchive(regions, *region_entries) &&
                            write_sized_section(file, regions, region_section_limit)) &&
           check_save_stage(file, "bytemaps", Seemap_WriteArchive(bytemaps) &&
                            write_sized_section(file, bytemaps, bytemap_section_limit)) &&
           check_save_stage(file, "vortices", VORTEX_WriteArchive(vortices) &&
                            write_sized_section(file, vortices, vortex_section_limit)) &&
           check_save_stage(file, "shock waves", Swaves_WriteArchive(waves) &&
                            write_sized_section(file, waves, wave_section_limit)) &&
           write_frontier(frontier) && write_search_state(frontier) &&
           check_save_stage(file, "path frontier and search", write_sized_section(file, frontier, frontier_section_limit));
}

RegionList read_region_section(CFILE* file) {
    const auto bytes = read_sized_section(file, region_section_limit);
    SaveReader reader(bytes);
    if (!reader.good() || reader.edition_flags() != 0) return {};
    auto list = Region_ReadArchive(reader);
    if (!reader.at_end()) return {};
    return list;
}

bool read_bytemap_section(CFILE* file, BytemapSaveState& state) {
    const auto bytes = read_sized_section(file, bytemap_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && Seemap_ReadArchive(reader, state);
}

bool read_vortex_section(CFILE* file, VortexSaveState& state) {
    const auto bytes = read_sized_section(file, vortex_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && VORTEX_ReadArchive(reader, state);
}

bool read_wave_section(CFILE* file, ShockWaveSaveState& state) {
    const auto bytes = read_sized_section(file, wave_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && Swaves_ReadArchive(reader, state);
}

bool read_frontier_section(CFILE* file, FrontierSaveState& state, SearchSaveState& search) {
    const auto bytes = read_sized_section(file, frontier_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && read_frontier(reader, state) &&
           read_search_state(reader, search);
}

bool write_orders_section(CFILE* file) {
    OrderSaveState state;
    SaveWriter writer(0);
    return check_save_stage(file, "orders capture", Orders_CaptureArchive(state)) &&
           check_save_stage(file, "orders archive", Orders_WriteArchive(writer, state) &&
                            write_sized_section(file, writer, orders_section_limit));
}

bool read_orders_section(CFILE* file, OrderSaveState& state) {
    const auto bytes = read_sized_section(file, orders_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && Orders_ReadArchive(reader, state);
}

bool write_projectiles_section(CFILE* file) {
    SaveWriter writer(0);
    return check_save_stage(file, "projectile archive", Projectile_WriteArchive(writer) &&
                            write_sized_section(file, writer, projectile_section_limit));
}

bool read_projectiles_section(CFILE* file, ProjectileArchive& state) {
    const auto bytes = read_sized_section(file, projectile_section_limit);
    SaveReader reader(bytes);
    return reader.good() && reader.edition_flags() == 0 && Projectile_ReadArchive(reader, state);
}

template<class Visit>
void visit_tactics_fields(TacticsSaveState& state, Visit visit) {
    visit(state.reserved);
    for (auto& warning : state.campaign_warnings) visit(warning);
    visit(state.single_player);
    visit(state.video_state);
    visit(state.configuration_prefix);
    visit(state.animation_file);
    visit(state.building_file);
    visit(state.damage_file);
    visit(state.effects_file);
    visit(state.overlays_file);
    visit(state.overlay_effects_file);
    visit(state.units_file);
    visit(state.weapons_file);
    visit(state.general_file);
    visit(state.map_palette);
    visit(state.radar_palette);
    visit(state.briefing_directory);
}

void initialize_mode() {
    save_mode() |= saving;
    save_mode() &= ~skip_pointers;
    save_mode() &= ~load_pending;
}

void reset() {
    for (auto& type : save_types()) {
        type.written = 0;
        type.read = 0;
    }
    initialize_mode();
}

bool is_expansion(const Header& header) {
    return header.expansion;
}

bool valid_header_context(const Header& header) {
    // The directory selector indexes four 13-byte entries in Tactics_SetScenarioDir.
    if (static_cast<unsigned>(header.game_type) >= 4 || header.shell_only > 1 ||
        (header.shell_only != 0) != (header.shell_info.progress_only != 0) ||
        !std::memchr(header.scenario, '\0', sizeof(header.scenario))) return false;
    if (!header.scenario[0]) return header.shell_only != 0;
    return !std::strpbrk(header.scenario, "\\/:") &&
        std::strcmp(header.scenario, ".") && std::strcmp(header.scenario, "..");
}

template<class Visit>
void visit_shell_progress(ShellProgressState& info, Visit visit) {
    visit(info.screen_current);
    visit(info.screen_next);
    visit(info.previous_screen);
    visit(info.scenario_mode);
    visit(info.progress_only);
    visit(info.expansion_authorized);
    visit(info.mission_highlight);
    visit(info.mission_unlocked);
    visit(info.mission_won);
    for (auto& value : info.campaign_completion) visit(value);
    visit(info.mission_selection);
    visit(info.campaign_selection);
    visit(info.scenario_title);
    visit(info.previous_mission);
    visit(info.previous_campaign);
    for (auto& team : info.teams) {
        visit(team.flag);
        for (auto& score : team.scores) visit(score);
        visit(team.team_name);
    }
}

int read_progress_header(CFILE* file, Header& header) {
    std::array<std::byte, progress_header_bytes> bytes{};
    std::ranges::copy(save_magic, bytes.begin());
    constexpr auto rest = static_cast<std::int32_t>(bytes.size() - save_magic.size());
    if (Cfile_Get(file, bytes.data() + save_magic.size(), rest) != rest) return 1;
    SaveReader reader(bytes);
    if (!reader.good() || (reader.edition_flags() & ~save_expansion_flag)) return 3;
    header.shell_only = reader.read_u8();
    header.game_type = reader.read_i32();
    reader.read_bytes(std::as_writable_bytes(std::span{header.scenario}));
    header.expansion = (reader.edition_flags() & save_expansion_flag) != 0;
    ShellProgressState info{};
    bool valid = true;
    visit_shell_progress(info, [&]<class T>(T& field) {
        if constexpr (std::is_array_v<T>) {
            reader.read_bytes(std::as_writable_bytes(std::span{field}));
        } else if constexpr (std::is_signed_v<T>) {
            field = reader.read_i32();
        } else {
            const auto value = reader.read_u32();
            if (value > (std::numeric_limits<T>::max)()) valid = false;
            field = static_cast<T>(value);
        }
    });
    if (!reader.at_end()) return 1;
    if (!valid || info.scenario_mode < 0xEB || info.scenario_mode > 0xEE ||
        (header.shell_only && info.scenario_mode != 0xEB)) return 3;
    info.scenario_title[std::size(info.scenario_title) - 1] = '\0';
    for (auto& team : info.teams) team.team_name[std::size(team.team_name) - 1] = '\0';
    header.shell_info = info;
    if (!valid_header_context(header)) return 3;
    read_header() = header;
    return 0;
}

int write_progress_header(CFILE* file, const Header& header) {
    SaveWriter writer(is_expansion(header) ? save_expansion_flag : 0U);
    writer.write_u8(header.shell_only);
    writer.write_i32(header.game_type);
    writer.write_bytes(std::as_bytes(std::span{header.scenario}));
    auto info = header.shell_info;
    visit_shell_progress(info, [&]<class T>(T& field) {
        if constexpr (std::is_array_v<T>) writer.write_bytes(std::as_bytes(std::span{field}));
        else if constexpr (std::is_signed_v<T>) writer.write_i32(field);
        else writer.write_u32(field);
    });
    if (!writer.good() || writer.bytes().size() != progress_header_bytes) return 0;
    constexpr auto size = static_cast<std::int32_t>(progress_header_bytes);
    return Cfile_Put(file, writer.bytes().data(), size) == size;
}

int read_and_check_header(CFILE* file) {
    Header header{};
    std::array<std::byte, 4> prefix{};
    if (Cfile_Get(file, prefix.data(), static_cast<std::int32_t>(prefix.size())) != prefix.size()) return 1;
    return prefix == save_magic ? read_progress_header(file, header) : 3;
}

bool can_load(const Header& header) {
    return is_expansion(header) ? Tactics_ExpansionInstalled() && expansion_authorized() : base_authorized() != 0;
}

void restore_shell_progress(const Header& header) {
    const auto authorization = shell_progress.expansion_authorized;
    shell_progress = header.shell_info;
    shell_progress.expansion_authorized = authorization;
}

template<class Predicate>
int query_header(const char* filename, Predicate predicate) {
    reset();
    auto* file = Cfile_Construct();
    if (!file) return 0;
    int result = 0;
    if (Cfile_Open(file, filename)) {
        if (read_and_check_header(file) == 0) result = predicate(read_header()) ? 1 : 0;
        Cfile_Close(file);
    }
    Cfile_Destruct(file);
    return result;
}

bool valid_type(int type) { return static_cast<unsigned>(type) < 154; }
const char* type_name(int type) { return valid_type(type) ? save_types()[type].name : original_data::str_005EEA04; }
int block_type(const SAVE_BLOCK_NODE* node) { return (node->descriptor >> 20) & 0xFF; }
int block_size(const SAVE_BLOCK_NODE* node) { return node->descriptor & length_mask; }

void count_block(const SAVE_BLOCK_NODE* node) {
    const auto type = block_type(node);
    // Both the reader and writer increment the observed count at SaveType+0xC.
    if (valid_type(type)) ++save_types()[type].read;
}

constexpr int display_tag = 0x0B;
constexpr int trail_tag = 0x1F;
constexpr int unit_list_node_tag = 0x23;
constexpr int waypoint_tag = 0x26;
constexpr int path_block_tag = 0x2B;
constexpr int condition_tree_tag = 0x40;
constexpr int condition_state_tag = 0x43;
constexpr int condition_tag = 0x46;
constexpr int alliances_tag = 0x57;
constexpr int criteria_tag = 0x58;
constexpr int region_priority_tag = 0x49;
constexpr int force_requirement_tag = 0x96;
constexpr int message_symbol_tag = 0x55;
constexpr int condition_root_tag = 0x6D;
constexpr int overlay_tag = 0x12;
constexpr int explosion_tag = 0x0C;
constexpr int explosion_animation_tag = 0x32;
constexpr int building_id_tag = 0x07;
constexpr int gameplay_building_tag = 0x08;
constexpr int gameplay_unit_tag = 0x20;
constexpr int part_tag = 0x14;
constexpr int building_package_tag = 0x09;
constexpr int mini_building_tag = 0x11;
constexpr int production_queue_tag = 0x36;
constexpr int building_queue_tag = 0x35;
constexpr int building_queue_node_tag = 0x39;
constexpr int building_queue_entry_tag = 0x3A;
constexpr int gameplay_team_tag = 0x28;
constexpr int word_array_tag = 0x03;
constexpr int pointer_array_tag = 0x01;
constexpr int string_tag = 0x9E;
constexpr int ai_fsm_choice_tag = 0x85;
constexpr int ai_grid_sort_tag = 0x72;
constexpr int ai_grid_sort_entry_tag = 0x73;
constexpr int ai_match_sort_tag = 0x74;
constexpr int ai_match_sort_entry_tag = 0x75;
constexpr int ai_squad_tag = 0x29;
constexpr int ai_schedule_match_tag = 0x86;
constexpr int ai_target_cell_tag = 0x76;
constexpr int ai_profile_tag = 0x56;
constexpr int ai_team_tag = 0x89;
constexpr int ai_resource_producer_tag = 0x8E;
constexpr int ai_priority_levels_tag = 0x7D;
constexpr int ai_account_tag = 0x7E;
constexpr int ai_priority_nodes_tag = 0x87;
constexpr int ai_priority_level_size = 16;
constexpr int ai_priority_node_size = 10;
constexpr int archive_header_size = 12;
constexpr int pointer_array_header_size = archive_header_size + 4;
constexpr int string_header_size = archive_header_size + 4;
constexpr int special_forces_tag = 0x84;
constexpr int special_forces_root_tag = 0x88;
constexpr int strategy_root_tag = 0x8A;
constexpr int strategy_map_tag = 0x8B;
constexpr unsigned condition_list_tags[] = {0x47, 0x97, 0x94, 0x4A, 0x69, 0x4D, 0x50, 0x53};

struct ListRecordType {
    int header, node, payload;
    bool cached = false;
};

constexpr ListRecordType list_record_types[] = {
    {0x37, 0x38, 0x07}, {0x41, 0x42, 0x43}, {0x44, 0x45, 0x46},
    {0x47, 0x48, 0x49}, {0x4A, 0x4B, 0x4C}, {0x4D, 0x4E, 0x4F},
    {0x50, 0x51, 0x52}, {0x53, 0x54, 0x55}, {0x65, 0x66, 0x58},
    {0x67, 0x68, 0},    {0x69, 0x6A, 0},    {0x6B, 0x6C, 0},
    {0x92, 0x93, 0x5A}, {0x94, 0x95, 0x96}, {0x97, 0x98, 0x99},
    {0x6F, 0x6E, 0x20, true}, {0x71, 0x70, 0, true},
    {0x78, 0x77, 0x76, true}, {0x7A, 0x79, 0x86, true},
    {0x7C, 0x7B, 0x29, true}, {0x80, 0x81, 0x56, true},
    {0x82, 0x83, 0x84, true}, {0x8C, 0x8D, 0x8E, true},
};

const ListRecordType* find_list_record_type(int tag) {
    for (const auto& type : list_record_types)
        if (tag == type.header || tag == type.node) return &type;
    return nullptr;
}

struct LinkedSaveRecord {
    SAVE_BLOCK_NODE* block;
    std::array<std::uint32_t, 11> links{};
    std::vector<std::uint32_t> bucket_heads;
    std::vector<std::uint32_t> words;
    unsigned reference_tag{};
    std::unique_ptr<TEAM> team;
};

template<class T, class Scalar, class Ref>
void visit_animation(T& animation, Scalar scalar, Ref ref) {
    scalar(animation.frame);
    scalar(animation.step);
    scalar(animation.remaining);
    scalar(animation.display_frame);
    scalar(animation.finished);
    scalar(animation.frame_changed);
    scalar(animation.type_changed);
    scalar(animation.loops);
    ref(animation.type, 0x05);
    ref(animation.range, 0x30);
    ref(animation.sprite, 0x2D);
}

template<class T, class Scalar, class Ref>
void visit_overlay(T& o, Scalar scalar, Ref ref) {
    scalar(o.owner_id);
    scalar(o.type);
    scalar(o.team_color);
    scalar(o.tile_x);
    scalar(o.tile_y);
    scalar(o.x_extent);
    scalar(o.y_extent);
    scalar(o.frame);
    scalar(o.x);
    scalar(o.y);
    scalar(o.health);
    scalar(o.reserved_overlay_state);
    scalar(o.hidden);
    scalar(o.pending_delete);
    scalar(o.static_mode);
    scalar(o.static_section);
    scalar(o.explosion.id);
    ref(o.element, display_tag);
    ref(o.secondary_element, display_tag);
    visit_animation(o.animation, scalar, ref);
    visit_animation(o.secondary_animation, scalar, ref);
    ref(o.explosion.pointer, explosion_tag);
    ref(o.next, overlay_tag);
    ref(o.previous, overlay_tag);
    // The map grid is rebuilt by Save_PostSave.
}

template<class T, class Scalar, class Ref>
void visit_explosion(T& e, Scalar scalar, Ref ref) {
    scalar(e.id);
    scalar(e.terminate);
    scalar(e.age);
    scalar(e.part.id);
    scalar(e.attached);
    scalar(e.team);
    scalar(e.frame);
    scalar(e.orientation);
    scalar(e.position.x);
    scalar(e.position.y);
    ref(e.type, 0x0E);
    ref(e.pending, 0x31);
    ref(e.animations, explosion_animation_tag);
    ref(e.part.pointer, 0x14);
    ref(e.sprite, 0x2D);
    ref(e.previous, explosion_tag);
    ref(e.next, explosion_tag);
}

template<class T, class Scalar, class Ref>
void visit_explosion_animation(T& a, Scalar scalar, Ref ref) {
    scalar(a.hotspot);
    ref(a.display, display_tag);
    visit_animation(a.iterator, scalar, ref);
    ref(a.previous, explosion_animation_tag);
    ref(a.next, explosion_animation_tag);
}

bool write_part_state(SaveWriter& writer, const PartState& state) {
    if (state.mode < 0 || state.mode > 4) return false;
    writer.write_i32(state.mode);
    writer.write_u32(state.mode == 1 || state.mode == 3 ? state.target_angle : 0);
    std::int32_t kind{}, tile_x{}, tile_y{}, x{}, y{}, generation{-1};
    std::uint32_t reference{};
    if (state.mode == 2) {
        const auto& target = state.target;
        kind = target.kind;
        tile_x = target.tile_x;
        tile_y = target.tile_y;
        if (kind == 1) {
            x = target.position.x;
            y = target.position.y;
        } else if (kind == 2) {
            reference = SaveBlock_ReferenceID(target.unit.pointer, 0x20);
            if (reference && target.unit.id != -1 && target.unit.id == target.unit.pointer->id)
                generation = target.unit.id;
            else reference = 0;
        } else if (kind == 3) {
            reference = SaveBlock_ReferenceID(target.building.pointer, 0x08);
            if (reference && target.building.id != -1 && target.building.id == target.building.pointer->id)
                generation = target.building.id;
            else reference = 0;
        } else if (kind != 0) {
            return false;
        }
    }
    writer.write_i32(kind);
    writer.write_i32(tile_x);
    writer.write_i32(tile_y);
    writer.write_i32(x);
    writer.write_i32(y);
    writer.write_i32(generation);
    writer.write_u32(reference);
    writer.write_i32(state.mode == 2 ? state.tick : 0);
    writer.write_i32(state.mode == 2 ? state.weapon : 0);
    writer.write_i32(state.mode == 2 ? state.once : 0);
    return writer.good();
}

bool read_part_state(SaveReader& reader, PartState& state, std::uint32_t& reference) {
    state.mode = reader.read_i32();
    const auto angle = reader.read_u32();
    const auto kind = reader.read_i32();
    const auto tile_x = reader.read_i32();
    const auto tile_y = reader.read_i32();
    const auto x = reader.read_i32();
    const auto y = reader.read_i32();
    const auto generation = reader.read_i32();
    reference = reader.read_u32();
    state.tick = reader.read_i32();
    state.weapon = reader.read_i32();
    state.once = reader.read_i32();
    if (!reader.good() || state.mode < 0 || state.mode > 4) return false;
    if (state.mode != 2) {
        state.target_angle = angle;
        return reference == 0;
    }
    if (kind < 0 || kind > 3 || state.weapon < 0 || state.weapon >= 4) return false;
    state.target = {};
    state.target.kind = kind;
    state.target.tile_x = tile_x;
    state.target.tile_y = tile_y;
    switch (kind) {
    case 1: state.target.position = {x, y}; break;
    case 2: state.target.unit = {nullptr, generation}; break;
    case 3: state.target.building = {nullptr, generation}; break;
    }
    return kind < 2 ? reference == 0 : (reference == 0) == (generation == -1);
}

bool resolve_part_state(PartState& state, std::uint32_t reference) {
    if (!reference) return true;
    auto& target = state.target;
    if (target.kind == 2) {
        auto* unit = static_cast<UNIT*>(SaveBlock_ResolveReference(reference, 0x20));
        if (!unit || unit->id != target.unit.id) return false;
        target.unit.pointer = unit;
        return true;
    }
    auto* building = static_cast<BUILDING*>(SaveBlock_ResolveReference(reference, 0x08));
    if (!building || building->id != target.building.id) return false;
    target.building.pointer = building;
    return true;
}

template<bool ReadOnly, class Scalar, class Ref>
bool visit_scalar_reference_record(const SAVE_BLOCK_NODE& block, Scalar scalar, Ref ref) {
    const auto as = [&]<class T>() -> decltype(auto) {
        using Value = std::conditional_t<ReadOnly, const T, T>;
        return *static_cast<Value*>(block.address);
    };
    switch (block_type(&block)) {
    case ai_reserved_areas_save_tag: {
        auto& areas = as.template operator()<AiReservedAreas>();
        for (auto& area : areas.entries) {
            scalar(area.x);
            scalar(area.y);
            scalar(area.width);
            scalar(area.height);
        }
        break;
    }
    case ai_reservation_flags_save_tag: {
        auto& flags = as.template operator()<AiReservationFlags>();
        for (auto& flag : flags.entries) scalar(flag);
        break;
    }
    case ai_resource_producer_tag: {
        auto& producer = as.template operator()<AiResourceProducer>();
        scalar(producer.first);
        scalar(producer.second);
        scalar(producer.building_id);
        for (auto& state : producer.teams) {
            scalar(state.assigned);
            scalar(state.controlled);
            scalar(state.score);
        }
        break;
    }
    case ai_profile_tag: {
        auto& profile = as.template operator()<AIP>();
        scalar(profile.ground_threat);
        scalar(profile.threat_priority);
        scalar(profile.distance_priority);
        scalar(profile.recon_period);
        scalar(profile.infiltrator_period);
        scalar(profile.construction_delay);
        scalar(profile.defend_buildings_priority);
        scalar(profile.attack_enemy_base_priority);
        scalar(profile.persistence_priority);
        scalar(profile.exploration_priority);
        scalar(profile.scripted_priority);
        scalar(profile.perimeter_priority);
        scalar(profile.resource_priority);
        scalar(profile.danger_priority);
        scalar(profile.danger);
        scalar(profile.maximum_matching_ratio);
        scalar(profile.minimum_matching_ratio);
        scalar(profile.generic_ground_ratio);
        scalar(profile.perimeter_min);
        scalar(profile.perimeter_max);
        scalar(profile.defense_max);
        scalar(profile.defense_min);
        scalar(profile.exploration_min);
        scalar(profile.exploration_max);
        scalar(profile.resource_min);
        scalar(profile.resource_max);
        scalar(profile.relaxation_cycles);
        scalar(profile.relaxation);
        scalar(profile.tactical_ai);
        scalar(profile.strategy_period);
        scalar(profile.last_strategy_update);
        ref(profile.construction_program, 0x01);
        for (auto& field : profile.construction_budget) scalar(field);
        for (auto& field : profile.construction_reserve) scalar(field);
        scalar(profile.repair_buildings);
        scalar(profile.builder_prerequisite);
        for (auto& field : profile.force_weight) scalar(field);
        for (auto& field : profile.building_weight) scalar(field);
        for (auto& field : profile.building_position) scalar(field);
        for (auto& assignment : profile.assignments) ref(assignment, 0x24);
        for (auto& field : profile.unit_weight) scalar(field);
        for (auto& field : profile.enemy_weight) scalar(field);
        for (auto& character : profile.debug_name) scalar(character);
        break;
    }
    case ai_account_tag: {
        auto& account = as.template operator()<AI_CONSTRUCTION_ACCOUNT>();
        scalar(account.count);
        ref(account.levels, ai_priority_levels_tag);
        break;
    }
    case ai_target_cell_tag: {
        auto& cell = as.template operator()<AITargetCell>();
        scalar(cell.priority_00);
        scalar(cell.unknown_04);
        scalar(cell.priority_08);
        scalar(cell.threat);
        scalar(cell.relaxed_threat);
        scalar(cell.death_differential);
        scalar(cell.unit_count);
        scalar(cell.priority_1c);
        scalar(cell.priority_20);
        scalar(cell.priority_24);
        scalar(cell.priority_28);
        scalar(cell.priority_2c);
        scalar(cell.priority_30);
        scalar(cell.priority_34);
        scalar(cell.field_38);
        scalar(cell.field_3c);
        scalar(cell.field_40);
        scalar(cell.x);
        scalar(cell.y);
        scalar(cell.matched_first);
        scalar(cell.matched_second);
        scalar(cell.desired_second);
        scalar(cell.minimum_second);
        scalar(cell.desired_first);
        scalar(cell.minimum_first);
        scalar(cell.assigned);
        scalar(cell.squad_kind);
        scalar(cell.field_6c);
        scalar(cell.field_70);
        ref(cell.squad, ai_squad_tag);
        break;
    }
    case ai_squad_tag: {
        auto& squad = as.template operator()<AI_SQUAD>();
        scalar(squad.id);
        scalar(squad.x);
        scalar(squad.y);
        scalar(squad.units.count);
        scalar(squad.units.modified);
        scalar(squad.matched_first);
        scalar(squad.matched_second);
        scalar(squad.initial_first);
        scalar(squad.initial_second);
        scalar(squad.travel);
        scalar(squad.strength);
        scalar(squad.first_strength);
        scalar(squad.second_strength);
        scalar(squad.retained);
        scalar(squad.temporary);
        ref(squad.units.head, 0x6E);
        ref(squad.units.cached_cell, 0x6E);
        ref(squad.units.tail, 0x6E);
        ref(squad.goal, 0x76);
        ref(squad.owner, 0x89);
        break;
    }
    case ai_schedule_match_tag: {
        auto& match = as.template operator()<SCHEDULE_MATCH>();
        scalar(match.matched_first);
        scalar(match.matched_second);
        scalar(match.source_strength);
        scalar(match.unknown_0x18);
        scalar(match.score);
        scalar(match.retained);
        ref(match.destination, ai_squad_tag);
        ref(match.source, ai_squad_tag);
        ref(match.goal, 0x76);
        break;
    }
    case gameplay_building_tag: {
        auto& building = as.template operator()<BUILDING>();
        scalar(building.id);
        scalar(building.team);
        scalar(building.category);
        scalar(building.action_total_ticks);
        scalar(building.action_remaining_ticks);
        for (auto& field : building.action_words) scalar(field);
        scalar(building.hp);
        scalar(building.health_flags);
        scalar(building.tile_x);
        scalar(building.tile_y);
        for (auto* destination : {&building.rally, &building.exit, &building.cluster}) {
            scalar(destination->x);
            scalar(destination->y);
        }
        scalar(building.construction_flags);
        for (auto& field : building.production_words) scalar(field);
        for (auto& resource : building.resources) {
            scalar(resource.production_percent);
            scalar(resource.stored);
        }
        scalar(building.primary_maker);
        scalar(building.repairing);
        scalar(building.production_paused);
        scalar(building.operational_flags);
        scalar(building.held_units.count);
        scalar(building.sight_map.teams);
        scalar(building.sight_map.x);
        scalar(building.sight_map.y);
        scalar(building.sight_map.radius);
        scalar(building.explosion.id);
        for (auto& field : building.scan_words) scalar(field);
        for (auto& field : building.upgrade_words) scalar(field);
        for (auto& field : building.priority_words) scalar(field);
        scalar(building.disable_flags);
        ref(building.type, 0x0A);
        for (auto& overlay : building.overlays) ref(overlay, overlay_tag);
        ref(building.action_overlay, overlay_tag);
        ref(building.extra_overlay, overlay_tag);
        ref(building.upgrade_overlay, overlay_tag);
        const auto unit_handle = [&](auto& handle) {
            scalar(handle.id);
            ref(handle.pointer, 0x20);
        };
        for (auto& handle : building.occupants) unit_handle(handle);
        unit_handle(building.service_unit);
        for (auto& handle : building.team_units) unit_handle(handle);
        ref(building.product, 0x24);
        ref(building.builder, 0x20);
        ref(building.held_units.head, unit_list_node_tag);
        ref(building.held_units.tail, unit_list_node_tag);
        for (auto& slot : building.sight_map.slots) {
            scalar(slot.mask);
            ref(slot.map, 0x2E);
        }
        ref(building.explosion.pointer, explosion_tag);
        ref(building.next, gameplay_building_tag);
        ref(building.team_previous, gameplay_building_tag);
        ref(building.team_next, gameplay_building_tag);
        ref(building.grid_previous, gameplay_building_tag);
        ref(building.grid_next, gameplay_building_tag);
        ref(building.minimap, mini_building_tag);
        for (auto& links : building.production_influence) {
            ref(links.previous, gameplay_building_tag);
            ref(links.next, gameplay_building_tag);
        }
        for (auto& links : building.defense_influence) {
            ref(links.previous, gameplay_building_tag);
            ref(links.next, gameplay_building_tag);
        }
        ref(building.assistants, 0x37);
        ref(building.waiting_units, building_queue_tag);
        break;
    }
    case part_tag: {
        auto& part = as.template operator()<PART>();
        scalar(part.id);
        scalar(part.base_animation);
        scalar(part.stop_animation);
        scalar(part.firing_animation);
        scalar(part.restored_display);
        scalar(part.scan_countdown);
        scalar(part.animation_mode);
        scalar(part.animation);
        scalar(part.frame_fixed);
        scalar(part.animation_rate);
        scalar(part.relative_angle);
        scalar(part.angle);
        scalar(part.rotation_time);
        for (auto& ammo : part.ammo) {
            scalar(ammo.remaining);
            scalar(ammo.field_04);
        }
        scalar(part.explosion.id);
        scalar(part.explosion_health);
        ref(part.type, 0x17);
        ref(part.sprite, 0x2D);
        ref(part.element, display_tag);
        ref(part.explosion.pointer, explosion_tag);
        ref(part.owner, 0x20);
        ref(part.next, part_tag);
        ref(part.previous, part_tag);
        break;
    }
    case ai_grid_sort_tag: case ai_match_sort_tag: {
        auto& list = as.template operator()<SORTLIST>();
        scalar(list.count);
        scalar(list.capacity);
        ref(list.entries, pointer_array_tag);
        break;
    }
    case ai_grid_sort_entry_tag: case ai_match_sort_entry_tag: {
        auto& entry = as.template operator()<SORTLIST_ENTRY>();
        scalar(entry.key);
        ref(entry.data, block_type(&block) == ai_grid_sort_entry_tag ? 0x76 : 0x86);
        break;
    }
    case overlay_tag: visit_overlay(as.template operator()<OVERLAY>(), scalar, ref); break;
    case explosion_tag: visit_explosion(as.template operator()<EXPLOSION>(), scalar, ref); break;
    case explosion_animation_tag:
        visit_explosion_animation(as.template operator()<EXPLOSION_ANIMATION>(), scalar, ref);
        break;
    case special_forces_tag: {
        auto& forces = as.template operator()<SPECIAL_FORCES>();
        scalar(forces.id);
        scalar(forces.team);
        scalar(forces.state);
        for (auto& field : forces.arguments) scalar(field);
        scalar(forces.units.count);
        scalar(forces.units.modified);
        ref(forces.units.head, 0x70);
        ref(forces.units.cached_cell, 0x70);
        ref(forces.units.tail, 0x70);
        break;
    }
    case strategy_map_tag: {
        auto& map = as.template operator()<STRATEGY_MAP>();
        scalar(map.field_0x24);
        scalar(map.field_0x28);
        scalar(map.field_0x2C);
        scalar(map.field_0x30);
        scalar(map.field_0x34);
        for (auto& team : map.teams) ref(team, 0x89);
        break;
    }
    case gameplay_team_tag: {
        auto& team = as.template operator()<TEAM>();
        scalar(team.type);
        scalar(team.controller);
        for (auto& character : team.player_name) scalar(character);
        scalar(team.group);
        scalar(team.command_point_load);
        for (auto& field : team.relations) scalar(field);
        for (auto& field : team.shared_vision) scalar(field);
        for (auto& field : team.seen_resources) scalar(field);
        scalar(team.credits);
        scalar(team.starting_credits);
        for (auto& resource : team.resources) {
            scalar(resource.supply);
            scalar(resource.usage);
            scalar(resource.efficiency);
        }
        scalar(team.command_point_supply);
        scalar(team.command_point_capacity);
        scalar(team.reserved_economy);
        scalar(team.command_point_percent);
        scalar(team.unit_list.count);
        scalar(team.unit_count);
        scalar(team.side);
        scalar(team.presentation_flags);
        scalar(team.colour);
        scalar(team.palette_colour);
        scalar(team.surrendered);
        for (auto& field : team.reserved_presentation) scalar(field);
        scalar(team.unit_kills);
        scalar(team.building_kills);
        scalar(team.unit_losses);
        scalar(team.building_losses);
        scalar(team.units_created);
        scalar(team.buildings_completed);
        for (auto& field : team.resources_collected) scalar(field);
        scalar(team.won);
        scalar(team.map_flag);
        scalar(team.map_flag_x);
        scalar(team.map_flag_y);
        scalar(team.start.x);
        scalar(team.start.y);
        scalar(team.autonomy);
        scalar(team.tenacity);
        scalar(team.self_preservation);
        scalar(team.emp_active);
        scalar(team.emp_cooldown);
        scalar(team.emp_next);
        scalar(team.power_spike);
        scalar(team.expansion_units);
        ref(team.unit_head, 0x20);
        for (auto& head : team.unit_heads_by_category) ref(head, 0x20);
        ref(team.building_head, 0x08);
        ref(team.unit_list.head, unit_list_node_tag);
        ref(team.unit_list.tail, unit_list_node_tag);
        for (auto& trail : team.trails) {
            ref(trail.head, waypoint_tag);
            ref(trail.tail, waypoint_tag);
        }
        break;
    }
    case mini_building_tag: {
        auto& mini = as.template operator()<MINI_BUILDING>();
        scalar(mini.building.id);
        scalar(mini.x);
        scalar(mini.y);
        scalar(mini.width);
        scalar(mini.height);
        scalar(mini.team);
        scalar(mini.fogged);
        scalar(mini.remove_on_reveal);
        scalar(mini.displayable);
        ref(mini.previous, mini_building_tag);
        ref(mini.next, mini_building_tag);
        ref(mini.grid_previous, mini_building_tag);
        ref(mini.grid_next, mini_building_tag);
        ref(mini.building.pointer, 0x08);
        break;
    }
    case building_queue_tag: {
        auto& queue = as.template operator()<BuildingUnitQueue>();
        scalar(queue.overflow.count);
        scalar(queue.overflow.modified);
        scalar(queue.occupied);
        ref(queue.overflow.head, building_queue_node_tag);
        ref(queue.overflow.cached_cell, building_queue_node_tag);
        ref(queue.overflow.tail, building_queue_node_tag);
        for (auto& entry : queue.front) {
            scalar(entry.id.id);
            scalar(entry.previous_order);
            ref(entry.id.pointer, 0x20);
        }
        break;
    }
    case building_queue_node_tag: {
        auto& node = as.template operator()<C_LIST_CELL>();
        ref(node.next, building_queue_node_tag);
        ref(node.previous, building_queue_node_tag);
        ref(node.data, building_queue_entry_tag);
        break;
    }
    case building_queue_entry_tag: {
        auto& entry = as.template operator()<BuildingQueueEntry>();
        scalar(entry.id.id);
        scalar(entry.previous_order);
        ref(entry.id.pointer, 0x20);
        break;
    }
    case building_package_tag: {
        auto& package = as.template operator()<BuildingPackage>();
        scalar(package.equivalent_type);
        ref(package.retained_unit, 0x20);
        break;
    }
    default: return false;
    }
    return true;
}

int explicit_record_size(int tag) {
    if (const auto* type = find_list_record_type(tag))
        return 12 + (tag == type->header ? 5 : 3) * 4;
    switch (tag) {
    case display_tag: return 12 + 9 * 4;
    case display_bucket_save_tag: return 12 + display_bucket_count * 4;
    case trail_tag: return 12 + 2 * 4;
    case unit_list_node_tag: return 12 + 3 * 4;
    case waypoint_tag: return 12 + 6 * 4;
    case path_block_tag: return 12 + 32 + 2 * 4;
    case condition_tree_tag: return 12 + 5 * 4;
    case condition_state_tag: return 12 + 2 * 13 + 12 * 4;
    case condition_tag: return 12 + 60 + 5 * 4;
    case alliances_tag: return 12 + 8 * 4;
    case criteria_tag: return 12 + 2 + 2 + 1 + (6 + 4) * 4;
    case region_priority_tag: return 12 + 5 * 4;
    case force_requirement_tag: return 12 + 64 + 3 * 4;
    case message_symbol_tag: return 12 + 64;
    case 0x4C: case 0x4F: case 0x52: case 0x99: return 12 + 2 * 4;
    case condition_root_tag: return 12 + 4;
    case explosion_root_save_tag: case overlay_root_save_tag: case scalar_save_tag: return 12 + 4;
    case special_forces_root_tag: case strategy_root_tag: return 12 + 4;
    case special_forces_tag: return 12 + 11 * 4;
    case strategy_map_tag: return 12 + 14 * 4;
    case ai_grid_sort_tag: case ai_match_sort_tag: return 12 + 3 * 4;
    case ai_grid_sort_entry_tag: case ai_match_sort_entry_tag: return 12 + 8 + 4;
    case ai_squad_tag: return 12 + 18 * 4 + 2 * 2;
    case ai_schedule_match_tag: return 12 + 9 * 4;
    case ai_target_cell_tag: return 12 + 27 * 4 + 2 * 2 + 1;
    case ai_profile_tag: return 12 + (101 + 6 * AIP::type_count) * 4 + sizeof(AIP::debug_name);
    case ai_reserved_areas_save_tag: return 12 + 32 * 4 * 2;
    case ai_reservation_flags_save_tag: return 12 + 32;
    case ai_resource_producer_tag: return 12 + (3 + 9 * 3) * 4;
    case ai_account_tag: return 12 + 2 * 4;
    case gameplay_team_tag: return 12 + (88 + 69) * 4;
    case ai_fsm_choice_tag: return 12 + 4 * 4;
    case building_id_tag: return 12 + 2 * 4;
    case gameplay_building_tag: return 12 + (63 + 99) * 4 + 2;
    case part_tag: return 12 + (29 + 2 * 12) * 4 + 1;
    case building_package_tag: return 12 + 2 * 4;
    case mini_building_tag: return 12 + 10 * 4 + 4;
    case building_queue_tag: return 12 + 21 * 4;
    case building_queue_node_tag: case building_queue_entry_tag: return 12 + 3 * 4;
    case production_queue_tag: return 12 + 7 * 4;
    case overlay_tag: return 12 + (15 + 8 + 11) * 4 + 10;
    case explosion_tag: return 12 + (10 + 7) * 4;
    case explosion_animation_tag: return 12 + (5 + 6) * 4 + 4;
    default: return 0;
    }
}

std::size_t linked_record_allocation_size(int tag) {
    if (const auto* type = find_list_record_type(tag)) {
        if (type->cached) return tag == type->header ? sizeof(C_LINKED_LIST) : sizeof(C_LIST_CELL);
        return tag == type->header ? sizeof(GLL) : sizeof(GLL_NODE);
    }
    switch (tag) {
    case display_tag: return sizeof(DISPLAY_ELEMENT);
    case trail_tag: return sizeof(TRAIL);
    case unit_list_node_tag: return sizeof(UNIT_LIST_NODE);
    case waypoint_tag: return sizeof(WAYPOINT);
    case path_block_tag: return sizeof(PathBlock);
    case condition_tree_tag: return sizeof(END_TREE);
    case condition_state_tag: return sizeof(END_STATE);
    case condition_tag: return sizeof(END_CONDITION);
    case alliances_tag: return sizeof(std::int32_t[8]);
    case criteria_tag: return sizeof(END_CRITERIA);
    case region_priority_tag: return sizeof(EndRegionPriority);
    case force_requirement_tag: return sizeof(EndForceRequirement);
    case message_symbol_tag: return sizeof(char[64]);
    case 0x4C: case 0x4F: case 0x52: case 0x99: return sizeof(EndActionPair);
    case condition_root_tag: return sizeof(END_TREE*);
    case overlay_tag: return sizeof(OVERLAY);
    case explosion_tag: return sizeof(EXPLOSION);
    case explosion_animation_tag: return sizeof(EXPLOSION_ANIMATION);
    case special_forces_tag: return sizeof(SPECIAL_FORCES);
    case strategy_map_tag: return sizeof(STRATEGY_MAP);
    case ai_grid_sort_tag: case ai_match_sort_tag: return sizeof(SORTLIST);
    case ai_grid_sort_entry_tag: case ai_match_sort_entry_tag: return sizeof(SORTLIST_ENTRY);
    case ai_squad_tag: return sizeof(AI_SQUAD);
    case ai_schedule_match_tag: return sizeof(SCHEDULE_MATCH);
    case ai_target_cell_tag: return sizeof(AITargetCell);
    case ai_profile_tag: return sizeof(AIP);
    case ai_resource_producer_tag: return sizeof(AiResourceProducer);
    case ai_account_tag: return sizeof(AI_CONSTRUCTION_ACCOUNT);
    case building_id_tag: return sizeof(BUILD_ID);
    case gameplay_building_tag: return sizeof(BUILDING);
    case gameplay_unit_tag: return sizeof(UNIT);
    case ai_team_tag: return sizeof(AI_TEAM);
    case part_tag: return sizeof(PART);
    case building_package_tag: return sizeof(BuildingPackage);
    case mini_building_tag: return sizeof(MINI_BUILDING);
    case building_queue_tag: return sizeof(BuildingUnitQueue);
    case building_queue_node_tag: return sizeof(C_LIST_CELL);
    case building_queue_entry_tag: return sizeof(BuildingQueueEntry);
    case production_queue_tag: return sizeof(ProductionQueue);
    default: return 0;
    }
}

bool encode_word_array(SaveWriter& writer, const SAVE_BLOCK_NODE& block) {
    const auto size = block_size(&block);
    if (size % 4) return false;
    const auto* source = static_cast<const std::byte*>(block.address);
    for (int offset = 0; offset < size; offset += 4) {
        std::uint32_t word;
        std::memcpy(&word, source + offset, sizeof(word));
        writer.write_u32(word);
    }
    return writer.good();
}

bool encode_linked_record(SaveWriter& writer, const SAVE_BLOCK_NODE& block) {
    const auto tag = block_type(&block);
    const auto link = [&](const void* pointer, unsigned type) {
        const auto id = SaveBlock_ReferenceID(pointer, type);
        writer.write_u32(id);
        return pointer == nullptr || id != 0 ||
               save_failed("block reference", "block 0x%08x (tag 0x%02x) references unregistered tag 0x%02x",
                           block.id, static_cast<unsigned>(tag), type);
    };
    if (tag == ai_priority_levels_tag) {
        const auto size = static_cast<std::size_t>(block_size(&block));
        if (size % sizeof(AI_PRIORITY_LEVEL)) return false;
        const auto levels = std::span{static_cast<const AI_PRIORITY_LEVEL*>(block.address), size / sizeof(AI_PRIORITY_LEVEL)};
        for (const auto& level : levels) {
            if (level.count < 0 || (level.count > 0 && !level.nodes)) return false;
            writer.write_i32(level.first);
            writer.write_i32(level.kind);
            writer.write_i32(level.count);
            if (!link(level.nodes, ai_priority_nodes_tag)) return false;
        }
        return writer.good();
    }
    if (tag == ai_priority_nodes_tag) {
        const auto size = static_cast<std::size_t>(block_size(&block));
        if (size % sizeof(AI_PRIORITY_NODE)) return false;
        const auto nodes = std::span{static_cast<const AI_PRIORITY_NODE*>(block.address), size / sizeof(AI_PRIORITY_NODE)};
        for (const auto& node : nodes) {
            writer.write_u16(node.id);
            writer.write_i32(node.count);
            writer.write_i32(node.third);
        }
        return writer.good();
    }
    if (tag == string_tag) {
        const auto size = block_size(&block);
        const auto text = static_cast<const char*>(block.address);
        if (size < 1 || text[size - 1] != '\0') return false;
        writer.write_string(std::string_view(text, static_cast<std::size_t>(size - 1)));
        return writer.good();
    }
    if (tag == pointer_array_tag) {
        const auto capacity = static_cast<std::size_t>(block_size(&block)) / sizeof(void*);
        if (block.initialized_slots > capacity || block.reference_tag > 255) return false;
        writer.write_u32(block.reference_tag);
        const auto* slots = static_cast<const std::byte*>(block.address);
        for (std::size_t i = 0; i < capacity; ++i) {
            void* pointer{};
            if (i < block.initialized_slots) std::memcpy(&pointer, slots + i * sizeof(pointer), sizeof(pointer));
            if (!link(pointer, block.reference_tag)) return false;
        }
        return writer.good();
    }
    if (tag == word_array_tag) return encode_word_array(writer, block);
    const auto write_scalar = [&]<class T>(T field) {
        if constexpr (std::is_same_v<T, double>) writer.write_f64(field);
        else if constexpr (std::is_same_v<T, float>) writer.write_f32(field);
        else if constexpr (sizeof(T) == 1) writer.write_u8(std::bit_cast<std::uint8_t>(field));
        else if constexpr (sizeof(T) == 2) writer.write_u16(std::bit_cast<std::uint16_t>(field));
        else if constexpr (std::is_signed_v<T>) writer.write_i32(field);
        else writer.write_u32(field);
    };
    bool refs_valid = true;
    const auto write_ref = [&](const void* pointer, unsigned type) {
        refs_valid = link(pointer, type) && refs_valid;
    };
    if (tag == ai_team_tag)
        return save_detail::visit_ai_team(*static_cast<const AI_TEAM*>(block.address), write_scalar, write_ref) &&
               refs_valid && writer.good();
    if (tag == gameplay_unit_tag) {
        const auto write_handle = [&](const auto* pointer, int id, unsigned type) {
            const auto reference = SaveBlock_ReferenceID(pointer, type);
            const bool valid = reference && id != -1 && pointer->id == id;
            writer.write_i32(valid ? id : -1);
            writer.write_u32(valid ? reference : 0);
        };
        return save_detail::visit_unit(*static_cast<const UNIT*>(block.address), write_scalar, write_ref,
                                       write_handle) && refs_valid && writer.good();
    }
    auto sanitized = block;
    OVERLAY overlay{};
    EXPLOSION explosion{};
    MINI_BUILDING mini{};
    PART part{};
    BUILDING building{};
    BuildingUnitQueue waiting_queue{};
    BuildingQueueEntry entry{};
    const auto normalize_unit = [](UNIT_ID& handle) {
        if (!SaveBlock_ReferenceID(handle.pointer, 0x20) || handle.id == -1 || handle.pointer->id != handle.id)
            handle = {nullptr, -1};
    };
    const auto normalize_explosion = [](EXPLOSION_REF& handle) {
        if (!SaveBlock_ReferenceID(handle.pointer, explosion_tag) || !Expl_ValidExpl(&handle))
            handle = {nullptr, -1};
    };
    if (tag == overlay_tag) {
        overlay = *static_cast<const OVERLAY*>(block.address);
        normalize_explosion(overlay.explosion);
        sanitized.address = &overlay;
    } else if (tag == explosion_tag) {
        explosion = *static_cast<const EXPLOSION*>(block.address);
        if (!SaveBlock_ReferenceID(explosion.part.pointer, part_tag) || explosion.part.pointer->id != explosion.part.id)
            explosion.part = {nullptr, -1};
        sanitized.address = &explosion;
    } else if (tag == gameplay_building_tag) {
        building = *static_cast<const BUILDING*>(block.address);
        normalize_explosion(building.explosion);
        for (auto& handle : building.occupants) normalize_unit(handle);
        normalize_unit(building.service_unit);
        for (auto& handle : building.team_units) normalize_unit(handle);
        sanitized.address = &building;
    } else if (tag == part_tag) {
        part = *static_cast<const PART*>(block.address);
        normalize_explosion(part.explosion);
        sanitized.address = &part;
    } else if (tag == mini_building_tag) {
        mini = *static_cast<const MINI_BUILDING*>(block.address);
        const auto& handle = mini.building;
        if (!SaveBlock_ReferenceID(handle.pointer, 0x08) || handle.id == -1 || handle.pointer->id != handle.id)
            mini.building = {nullptr, -1};
        sanitized.address = &mini;
    } else if (tag == building_queue_tag) {
        auto& queue = waiting_queue;
        queue = *static_cast<const BuildingUnitQueue*>(block.address);
        if (queue.occupied < 0 || static_cast<std::size_t>(queue.occupied) > std::size(queue.front) ||
            queue.overflow.count < 0 ||
            (queue.overflow.count && static_cast<std::size_t>(queue.occupied) != std::size(queue.front)))
            return false;
        for (std::size_t i = 0; i < std::size(queue.front); ++i) {
            if (i < static_cast<std::size_t>(queue.occupied)) normalize_unit(queue.front[i].id);
            else queue.front[i] = {{nullptr, -1}, 0};
        }
        sanitized.address = &queue;
    } else if (tag == building_queue_entry_tag) {
        entry = *static_cast<const BuildingQueueEntry*>(block.address);
        normalize_unit(entry.id);
        sanitized.address = &entry;
    }
    if (visit_scalar_reference_record<true>(sanitized, write_scalar, write_ref)) {
        return refs_valid && writer.good() &&
               (tag != part_tag || (write_part_state(writer, part.active) && write_part_state(writer, part.pending)));
    }
    const auto write_text = [&]<std::size_t N>(const char (&text)[N]) {
        std::array<char, N> clean{};
        const auto end = std::find(std::begin(text), std::end(text), '\0');
        if (end == std::end(text)) return false;
        std::copy(std::begin(text), end, clean.begin());
        writer.write_bytes(std::as_bytes(std::span{clean}));
        return writer.good();
    };
    if (const auto* type = find_list_record_type(tag)) {
        const auto node_tag = static_cast<unsigned>(type->node);
        if (tag == type->header) {
            if (type->cached) {
                const auto& header = *static_cast<const C_LINKED_LIST*>(block.address);
                writer.write_i32(header.count);
                writer.write_i32(header.modified);
                return link(header.head, node_tag) && link(header.cached_cell, node_tag) &&
                       link(header.tail, node_tag);
            }
            const auto& header = *static_cast<const GLL*>(block.address);
            writer.write_i32(header.count);
            writer.write_i32(header.position);
            return link(header.head, node_tag) && link(header.current, node_tag) && link(header.tail, node_tag);
        }
        const auto write_node = [&](const auto& node) {
            if (!link(node.next, node_tag) || !link(node.previous, node_tag)) return false;
            if (type->payload) return link(node.data, static_cast<unsigned>(type->payload));
            const auto data = reinterpret_cast<std::intptr_t>(node.data);
            if (!std::in_range<std::int32_t>(data)) return false;
            writer.write_i32(static_cast<std::int32_t>(data));
            return writer.good();
        };
        if (type->cached) return write_node(*static_cast<const C_LIST_CELL*>(block.address));
        return write_node(*static_cast<const GLL_NODE*>(block.address));
    }
    switch (tag) {
    case ai_fsm_choice_tag: {
        const auto& choice = *static_cast<const AiFsmChoice*>(block.address);
        if (choice.variation < 0 || choice.variation >= 3) return false;
        writer.write_i32(choice.variation);
        for (const auto* name : choice.names)
            if (!link(name, string_tag)) return false;
        return writer.good();
    }
    case production_queue_tag:
    case building_id_tag: {
        const auto* queue = tag == production_queue_tag ? static_cast<const ProductionQueue*>(block.address) : nullptr;
        const auto& handle = queue ? queue->primary : *static_cast<const BUILD_ID*>(block.address);
        const auto valid = SaveBlock_ReferenceID(handle.pointer, 0x08) != 0 && handle.id != -1 &&
                           handle.pointer->id == handle.id;
        writer.write_i32(valid ? handle.id : -1);
        if (!link(valid ? handle.pointer : nullptr, 0x08)) return false;
        if (!queue) return writer.good();
        writer.write_i32(queue->priority);
        writer.write_i32(queue->general_paused);
        writer.write_i32(queue->primary_paused);
        return link(queue->makers, 0x37) && link(queue->paused, 0x37);
    }
    case overlay_root_save_tag: return link(*static_cast<OVERLAY* const*>(block.address), overlay_tag);
    case explosion_root_save_tag: return link(*static_cast<EXPLOSION* const*>(block.address), explosion_tag);
    case special_forces_root_tag: return link(*static_cast<SPECIAL_FORCES* const*>(block.address), special_forces_tag);
    case strategy_root_tag: return link(*static_cast<STRATEGY_MAP* const*>(block.address), strategy_map_tag);
    case scalar_save_tag:
        writer.write_i32(*static_cast<const std::int32_t*>(block.address));
        return writer.good();
    case display_bucket_save_tag:
        for (auto* element : std::span{static_cast<DISPLAY_ELEMENT* const*>(block.address), display_bucket_count})
            if (!link(element, display_tag)) return false;
        return writer.good();
    case condition_root_tag:
        return link(*static_cast<END_TREE* const*>(block.address), condition_tree_tag);
    case condition_tree_tag: {
        const auto& tree = *static_cast<const END_TREE*>(block.address);
        writer.write_i32(tree.current);
        writer.write_i32(tree.elapsed);
        writer.write_i32(tree.time_limit);
        return link(tree.states, 0x41) && link(tree.allocated_data, string_tag);
    }
    case condition_state_tag: {
        const auto& state = *static_cast<const END_STATE*>(block.address);
        writer.write_i32(state.stop_messages);
        if (!write_text(state.aip_name) || !write_text(state.messages) || !link(state.conditions, 0x44))
            return false;
        for (std::size_t i = 0; i < std::size(condition_list_tags); ++i)
            if (!link(state.action_lists[i], condition_list_tags[i])) return false;
        return link(state.aip, 0x56) && link(state.allocated_data, alliances_tag);
    }
    case condition_tag: {
        const auto& condition = *static_cast<const END_CONDITION*>(block.address);
        for (const auto field : condition.arguments) writer.write_i32(field);
        return write_text(condition.description) && link(condition.criteria, criteria_tag);
    }
    case criteria_tag: {
        const auto& criteria = *static_cast<const END_CRITERIA*>(block.address);
        if (criteria.kind > 37) return false;
        writer.write_u16(criteria.kind);
        writer.write_u16(criteria.prerequisite);
        writer.write_u8(criteria.recipient);
        for (auto field : criteria.arguments) writer.write_i32(field);
        return link(criteria.child, criteria_tag) && link(criteria.list, criteria.kind <= 1 ? 0x65 : 0x6B) &&
               link(criteria.region, 0x5A) && link(criteria.name, string_tag);
    }
    case region_priority_tag: {
        const auto& action = *static_cast<const EndRegionPriority*>(block.address);
        writer.write_i32(action.id);
        writer.write_i32(action.first);
        writer.write_i32(action.second);
        writer.write_i32(action.third);
        return link(action.region, 0x5A);
    }
    case force_requirement_tag: {
        const auto& action = *static_cast<const EndForceRequirement*>(block.address);
        writer.write_i32(action.force_id);
        writer.write_i32(action.count);
        return write_text(action.symbol) && link(action.type, 0x24);
    }
    case message_symbol_tag:
        return write_text(*static_cast<const char (*)[64]>(block.address));
    case 0x4C: case 0x4F: case 0x52: case 0x99: {
        const auto& action = *static_cast<const EndActionPair*>(block.address);
        writer.write_i32(action.first);
        writer.write_i32(action.second);
        return writer.good();
    }
    case alliances_tag:
        for (const auto field : std::span{static_cast<const std::int32_t*>(block.address), 8})
            writer.write_i32(field);
        return writer.good();
    case display_tag: {
        const auto& element = *static_cast<const DISPLAY_ELEMENT*>(block.address);
        writer.write_u32(element.flags);
        writer.write_u32(element.render_flags);
        writer.write_i32(element.x);
        writer.write_i32(element.y);
        return link(element.sprite, 0x2D) && link(element.connected_next, display_tag) &&
               link(element.connected_previous, display_tag) &&
               link(element.next, display_tag) && link(element.previous, display_tag);
    }
    case waypoint_tag: {
        const auto& waypoint = *static_cast<const WAYPOINT*>(block.address);
        writer.write_i32(waypoint.action);
        writer.write_i32(waypoint.x);
        writer.write_i32(waypoint.y);
        writer.write_i32(waypoint.delay);
        return link(waypoint.next, waypoint_tag) && link(waypoint.previous, waypoint_tag);
    }
    case trail_tag: {
        const auto& trail = *static_cast<const TRAIL*>(block.address);
        return link(trail.head, waypoint_tag) && link(trail.tail, waypoint_tag);
    }
    case unit_list_node_tag: {
        const auto& node = *static_cast<const UNIT_LIST_NODE*>(block.address);
        const auto valid = node.handle.id != -1 && node.handle.pointer &&
                           node.handle.pointer->id == node.handle.id;
        writer.write_i32(valid ? node.handle.id : -1);
        if (!link(valid ? node.handle.pointer : nullptr, 0x20)) return false;
        return link(node.next, unit_list_node_tag);
    }
    case path_block_tag: {
        const auto& path = *static_cast<const PathBlock*>(block.address);
        writer.write_bytes(std::as_bytes(std::span{path.steps}));
        return link(path.next, path_block_tag) && link(path.previous, path_block_tag);
    }
    default:
        return false;
    }
}

bool decode_linked_record(SaveReader& reader, LinkedSaveRecord& record) {
    if (!reader.good() || reader.edition_flags() != 0) return false;
    const auto tag = block_type(record.block);
    if (tag == ai_priority_levels_tag) {
        if (reader.remaining_bytes() % ai_priority_level_size) return false;
        const auto count = reader.remaining_bytes() / ai_priority_level_size;
        auto levels = std::span{static_cast<AI_PRIORITY_LEVEL*>(record.block->address), count};
        record.words.reserve(count);
        for (auto& level : levels) {
            level.first = reader.read_i32();
            level.kind = reader.read_i32();
            level.count = reader.read_i32();
            if (level.count < 0) return false;
            record.words.push_back(reader.read_u32());
        }
        return reader.at_end();
    }
    if (tag == ai_priority_nodes_tag) {
        if (reader.remaining_bytes() % ai_priority_node_size) return false;
        const auto count = reader.remaining_bytes() / ai_priority_node_size;
        auto nodes = std::span{static_cast<AI_PRIORITY_NODE*>(record.block->address), count};
        for (auto& node : nodes) {
            node.id = reader.read_u16();
            node.count = reader.read_i32();
            node.third = reader.read_i32();
        }
        return reader.at_end();
    }
    if (tag == string_tag) {
        const auto record_size = reader.remaining_bytes();
        const auto text = reader.read_string();
        if (!reader.at_end() || record_size != text.size() + 4 || text.find('\0') != std::string::npos)
            return false;
        std::memcpy(record.block->address, text.c_str(), text.size() + 1);
        return true;
    }
    if (tag == pointer_array_tag) {
        record.reference_tag = reader.read_u32();
        if (!reader.good() || record.reference_tag > 255 || reader.remaining_bytes() % 4) return false;
        record.words.resize(reader.remaining_bytes() / 4);
        for (auto& id : record.words) id = reader.read_u32();
        return reader.at_end();
    }
    if (tag == word_array_tag) {
        if (reader.remaining_bytes() % 4) return false;
        record.words.resize(reader.remaining_bytes() / 4);
        for (auto& word : record.words) word = reader.read_u32();
        return reader.at_end();
    }
    const auto read_scalar = [&]<class T>(T& field) {
        if constexpr (std::is_same_v<T, double>) field = reader.read_f64();
        else if constexpr (std::is_same_v<T, float>) field = reader.read_f32();
        else if constexpr (sizeof(T) == 1) field = std::bit_cast<T>(reader.read_u8());
        else if constexpr (sizeof(T) == 2) field = std::bit_cast<T>(reader.read_u16());
        else if constexpr (std::is_signed_v<T>) field = reader.read_i32();
        else field = reader.read_u32();
    };
    if (tag == gameplay_unit_tag || tag == ai_team_tag) {
        const auto remember = [&](auto&, unsigned) { record.words.push_back(reader.read_u32()); };
        if (tag == ai_team_tag)
            return save_detail::visit_ai_team(*static_cast<AI_TEAM*>(record.block->address), read_scalar, remember) &&
                   reader.at_end();
        const auto read_handle = [&](auto& pointer, int& id, unsigned type) {
            read_scalar(id);
            remember(pointer, type);
        };
        auto& unit = *static_cast<UNIT*>(record.block->address);
        return save_detail::visit_unit(unit, read_scalar, remember, read_handle) &&
               reader.at_end() && unit.team < 9 && unit.category >= 0 && unit.category < 5 &&
               unit.targets.count >= 0;
    }
    if (tag == ai_reserved_areas_save_tag || tag == ai_reservation_flags_save_tag) {
        const auto count = tag == ai_reserved_areas_save_tag ? 32 * 4 : 32;
        record.words.reserve(count);
        for (int i = 0; i < count; ++i) {
            record.words.push_back(tag == ai_reserved_areas_save_tag ? reader.read_u16() : reader.read_u8());
        }
        return reader.at_end();
    }
    if (tag == gameplay_team_tag || tag == gameplay_building_tag || tag == ai_profile_tag) {
        auto staged = *record.block;
        if (tag == gameplay_team_tag) {
            record.team = std::make_unique<TEAM>();
            staged.address = record.team.get();
        }
        const auto read_team_ref = [&](auto&, unsigned) { record.words.push_back(reader.read_u32()); };
        if (!visit_scalar_reference_record<false>(staged, read_scalar, read_team_ref) || !reader.at_end()) return false;
        if (tag == ai_profile_tag) return static_cast<const AIP*>(staged.address)->debug_name[0x12F] == '\0';
        return !record.team || (record.team->unit_list.count >= 0 && record.team->unit_count >= 0);
    }
    std::size_t next_ref = 0;
    const auto read_ref = [&](auto&, unsigned) { record.links[next_ref++] = reader.read_u32(); };
    if (visit_scalar_reference_record<false>(*record.block, read_scalar, read_ref)) {
        if (tag == part_tag) {
            auto& part = *static_cast<PART*>(record.block->address);
            if (!read_part_state(reader, part.active, record.links[next_ref++]) ||
                !read_part_state(reader, part.pending, record.links[next_ref])) return false;
        }
        return reader.at_end();
    }
    const auto read_text = [&]<std::size_t N>(char (&text)[N]) {
        return reader.read_bytes(std::as_writable_bytes(std::span{text})) && text[N - 1] == '\0';
    };
    if (const auto* type = find_list_record_type(tag)) {
        if (tag == type->header) {
            const auto count = reader.read_i32();
            const auto state = reader.read_i32();
            if (count < 0) return false;
            if (type->cached) {
                auto& header = *static_cast<C_LINKED_LIST*>(record.block->address);
                header.count = count;
                header.modified = state;
            } else {
                auto& header = *static_cast<GLL*>(record.block->address);
                header.count = count;
                header.position = state;
            }
        }
        for (auto& id : std::span{record.links}.first<3>()) id = reader.read_u32();
        return reader.at_end();
    }
    switch (tag) {
    case ai_fsm_choice_tag:
        for (auto& value : std::span{record.links}.first<4>()) value = reader.read_u32();
        if (record.links[0] >= 3) return false;
        break;
    case building_id_tag:
    case production_queue_tag:
        for (auto& value : std::span{record.links}.first(tag == production_queue_tag ? 7 : 2))
            value = reader.read_u32();
        break;
    case scalar_save_tag:
    case overlay_root_save_tag:
    case explosion_root_save_tag:
    case special_forces_root_tag:
    case strategy_root_tag:
        record.links[0] = reader.read_u32();
        break;
    case display_bucket_save_tag:
        record.bucket_heads.resize(display_bucket_count);
        for (auto& id : record.bucket_heads) id = reader.read_u32();
        break;
    case condition_root_tag:
        record.links[0] = reader.read_u32();
        break;
    case condition_tree_tag: {
        auto& tree = *static_cast<END_TREE*>(record.block->address);
        tree.current = reader.read_i32();
        tree.elapsed = reader.read_i32();
        tree.time_limit = reader.read_i32();
        record.links[0] = reader.read_u32();
        record.links[1] = reader.read_u32();
        break;
    }
    case condition_state_tag: {
        auto& state = *static_cast<END_STATE*>(record.block->address);
        state.stop_messages = reader.read_i32();
        if (!read_text(state.aip_name) || !read_text(state.messages)) return false;
        for (auto& id : record.links) id = reader.read_u32();
        break;
    }
    case condition_tag: {
        auto& condition = *static_cast<END_CONDITION*>(record.block->address);
        for (auto& field : condition.arguments) field = reader.read_i32();
        if (!read_text(condition.description)) return false;
        record.links[0] = reader.read_u32();
        break;
    }
    case criteria_tag: {
        auto& criteria = *static_cast<END_CRITERIA*>(record.block->address);
        criteria.kind = reader.read_u16();
        if (criteria.kind > 37) return false;
        criteria.prerequisite = reader.read_u16();
        criteria.recipient = reader.read_u8();
        for (auto& field : criteria.arguments) field = reader.read_i32();
        for (auto& id : std::span{record.links}.first<4>()) id = reader.read_u32();
        break;
    }
    case region_priority_tag: {
        auto& action = *static_cast<EndRegionPriority*>(record.block->address);
        action.id = reader.read_i32();
        action.first = reader.read_i32();
        action.second = reader.read_i32();
        action.third = reader.read_i32();
        record.links[0] = reader.read_u32();
        break;
    }
    case force_requirement_tag: {
        auto& action = *static_cast<EndForceRequirement*>(record.block->address);
        action.force_id = reader.read_i32();
        action.count = reader.read_i32();
        if (!read_text(action.symbol)) return false;
        record.links[0] = reader.read_u32();
        break;
    }
    case message_symbol_tag:
        if (!read_text(*static_cast<char (*)[64]>(record.block->address))) return false;
        break;
    case 0x4C: case 0x4F: case 0x52: case 0x99: {
        auto& action = *static_cast<EndActionPair*>(record.block->address);
        action.first = reader.read_i32();
        action.second = reader.read_i32();
        break;
    }
    case alliances_tag:
        for (auto& field : std::span{static_cast<std::int32_t*>(record.block->address), 8})
            field = reader.read_i32();
        break;
    case display_tag: {
        auto& element = *static_cast<DISPLAY_ELEMENT*>(record.block->address);
        element.flags = reader.read_u32();
        element.render_flags = reader.read_u32();
        element.x = reader.read_i32();
        element.y = reader.read_i32();
        for (auto& id : std::span{record.links}.first<5>()) id = reader.read_u32();
        break;
    }
    case waypoint_tag: {
        auto& waypoint = *static_cast<WAYPOINT*>(record.block->address);
        waypoint.action = reader.read_i32();
        waypoint.x = reader.read_i32();
        waypoint.y = reader.read_i32();
        waypoint.delay = reader.read_i32();
        record.links[0] = reader.read_u32();
        record.links[1] = reader.read_u32();
        break;
    }
    case trail_tag:
        record.links[0] = reader.read_u32();
        record.links[1] = reader.read_u32();
        break;
    case unit_list_node_tag: {
        auto& node = *static_cast<UNIT_LIST_NODE*>(record.block->address);
        node.handle.id = reader.read_i32();
        record.links[0] = reader.read_u32();
        record.links[1] = reader.read_u32();
        break;
    }
    case path_block_tag: {
        auto& block = *static_cast<PathBlock*>(record.block->address);
        if (!reader.read_bytes(std::as_writable_bytes(std::span{block.steps}))) return false;
        record.links[0] = reader.read_u32();
        record.links[1] = reader.read_u32();
        break;
    }
    default:
        return false;
    }
    return reader.at_end();
}

bool resolve_linked_records(std::span<const LinkedSaveRecord> records) {
    struct DisplayRoot {
        DISPLAY_ELEMENT** destination;
        std::array<DISPLAY_ELEMENT*, display_bucket_count> resolved{};
    };
    std::vector<DisplayRoot> displays;
    std::vector<std::pair<END_TREE**, END_TREE*>> condition_roots;
    std::vector<std::pair<OVERLAY**, OVERLAY*>> overlay_roots;
    std::vector<std::pair<EXPLOSION**, EXPLOSION*>> explosion_roots;
    std::vector<std::pair<SPECIAL_FORCES**, SPECIAL_FORCES*>> special_forces_roots;
    std::vector<std::pair<STRATEGY_MAP**, STRATEGY_MAP*>> strategy_roots;
    std::vector<std::pair<std::int32_t*, std::int32_t>> scalar_roots;
    std::vector<std::pair<ProductionQueue*, ProductionQueue>> production_roots;
    std::vector<std::pair<AiFsmChoice*, AiFsmChoice>> fsm_roots;
    std::vector<std::pair<std::byte*, std::vector<void*>>> pointer_arrays;
    std::unordered_map<const void*, std::size_t> priority_array_counts;
    for (const auto& record : records) {
        const auto tag = block_type(record.block);
        if (tag == ai_priority_levels_tag || tag == ai_priority_nodes_tag) {
            const auto stride = tag == ai_priority_levels_tag ? ai_priority_level_size : ai_priority_node_size;
            priority_array_counts.emplace(record.block->address,
                                          static_cast<std::size_t>((block_size(record.block) - archive_header_size) / stride));
        }
    }
    const auto priority_array_matches = [&priority_array_counts](const void* array, int count) {
        if (!array) return count == 0;
        const auto found = priority_array_counts.find(array);
        return count >= 0 && found != priority_array_counts.end() && found->second == static_cast<std::size_t>(count);
    };
    for (const auto& record : records) {
        const auto tag = static_cast<unsigned>(block_type(record.block));
        const auto link = [&]<class T>(T*& field, unsigned index, unsigned type) {
            const auto id = record.links[index];
            field = static_cast<T*>(SaveBlock_ResolveReference(id, type));
            return id == 0 || field;
        };
        bool refs_valid = true;
        std::size_t next_ref = 0;
        const auto resolve_ref = [&](auto& value, unsigned type) {
            refs_valid = link(value, static_cast<unsigned>(next_ref++), type) && refs_valid;
        };
        if (tag == gameplay_unit_tag || tag == ai_team_tag) {
            const auto resolve_unit_ref = [&]<class T>(T*& value, unsigned type) {
                const auto id = record.words[next_ref++];
                value = static_cast<T*>(SaveBlock_ResolveReference(id, type));
                refs_valid = (id == 0 || value) && refs_valid;
            };
            const auto resolve_handle = [&](auto& value, int id, unsigned type) {
                resolve_unit_ref(value, type);
                refs_valid = (value ? id != -1 && value->id == id : id == -1) && refs_valid;
            };
            if (tag == ai_team_tag) {
                auto& team = *static_cast<AI_TEAM*>(record.block->address);
                if (!save_detail::visit_ai_team(team, [](auto&) {}, resolve_unit_ref) || !refs_valid) return false;
                for (int i = 0; i < team.build_queue.count; ++i) {
                    const auto& entry = team.build_queue.nodes[i];
                    if (entry.kind != 1 && entry.kind != 2) continue;
                    const auto found = priority_array_counts.find(entry.priority_nodes);
                    if (entry.priority_index < 0 || found == priority_array_counts.end() ||
                        static_cast<std::size_t>(entry.priority_index) >= found->second) return false;
                }
            } else {
                auto& unit = *static_cast<UNIT*>(record.block->address);
                if (!save_detail::visit_unit(unit, [](auto&) {}, resolve_unit_ref, resolve_handle) ||
                    !refs_valid || !unit.type) return false;
            }
        } else if (tag == ai_priority_levels_tag) {
            auto levels = std::span{static_cast<AI_PRIORITY_LEVEL*>(record.block->address), record.words.size()};
            for (std::size_t i = 0; i < levels.size(); ++i) {
                levels[i].nodes = static_cast<AI_PRIORITY_NODE*>(
                    SaveBlock_ResolveReference(record.words[i], ai_priority_nodes_tag));
                if ((record.words[i] && !levels[i].nodes) ||
                    !priority_array_matches(levels[i].nodes, levels[i].count)) return false;
            }
        } else if (tag == gameplay_team_tag || tag == gameplay_building_tag || tag == ai_profile_tag) {
            auto staged = *record.block;
            if (record.team) staged.address = record.team.get();
            const auto resolve_team_ref = [&]<class T>(T*& value, unsigned type) {
                const auto id = record.words[next_ref++];
                value = static_cast<T*>(SaveBlock_ResolveReference(id, type));
                refs_valid = (id == 0 || value) && refs_valid;
            };
            if (!visit_scalar_reference_record<false>(staged, [](auto&) {}, resolve_team_ref) || !refs_valid)
                return false;
            if (tag == gameplay_building_tag) {
                const auto& building = *static_cast<const BUILDING*>(staged.address);
                const auto valid_unit = [](const UNIT_ID& id) {
                    return id.pointer ? id.id != -1 && id.pointer->id == id.id : id.id == -1;
                };
                if (!building.type || building.team < 0 || building.team >= 9 || building.held_units.count < 0 ||
                    !std::ranges::all_of(building.occupants, valid_unit) || !valid_unit(building.service_unit) ||
                    !std::ranges::all_of(building.team_units, valid_unit)) return false;
            }
        } else if (tag == pointer_array_tag) {
            std::vector<void*> values;
            values.reserve(record.words.size());
            for (const auto id : record.words) {
                auto* value = SaveBlock_ResolveReference(id, record.reference_tag);
                if (id && !value) return false;
                values.push_back(value);
            }
            pointer_arrays.emplace_back(static_cast<std::byte*>(record.block->address), std::move(values));
        } else if (tag == word_array_tag || tag == string_tag || tag == ai_priority_nodes_tag ||
                   tag == ai_reserved_areas_save_tag || tag == ai_reservation_flags_save_tag) {
            continue;
        } else if (visit_scalar_reference_record<false>(*record.block, [](auto&) {}, resolve_ref)) {
            if (!refs_valid) return false;
            const auto valid_unit = [](const UNIT_ID& id) {
                return id.pointer ? id.id != -1 && id.pointer->id == id.id : id.id == -1;
            };
            if (tag == part_tag) {
                auto& part = *static_cast<PART*>(record.block->address);
                if (!resolve_part_state(part.active, record.links[next_ref++]) ||
                    !resolve_part_state(part.pending, record.links[next_ref])) return false;
            } else if (tag == mini_building_tag) {
                const auto& handle = static_cast<MINI_BUILDING*>(record.block->address)->building;
                if (handle.pointer ? handle.id == -1 || handle.pointer->id != handle.id : handle.id != -1)
                    return false;
            } else if (tag == building_queue_tag) {
                const auto& queue = *static_cast<const BuildingUnitQueue*>(record.block->address);
                if (queue.occupied < 0 || static_cast<std::size_t>(queue.occupied) > std::size(queue.front) ||
                    queue.overflow.count < 0 ||
                    (queue.overflow.count && static_cast<std::size_t>(queue.occupied) != std::size(queue.front)))
                    return false;
                for (std::size_t i = 0; i < std::size(queue.front); ++i) {
                    if (!valid_unit(queue.front[i].id) ||
                        (i >= static_cast<std::size_t>(queue.occupied) &&
                         (queue.front[i].id.pointer || queue.front[i].previous_order))) return false;
                }
            } else if (tag == building_queue_entry_tag) {
                if (!valid_unit(static_cast<const BuildingQueueEntry*>(record.block->address)->id)) return false;
            } else if (tag == ai_grid_sort_tag || tag == ai_match_sort_tag) {
                const auto& list = *static_cast<const SORTLIST*>(record.block->address);
                if (list.count < 0 || list.capacity < list.count || (!list.entries && list.capacity)) return false;
            } else if (tag == ai_account_tag) {
                const auto& account = *static_cast<const AI_CONSTRUCTION_ACCOUNT*>(record.block->address);
                if (!priority_array_matches(account.levels, account.count)) return false;
            }
        } else if (tag == ai_fsm_choice_tag) {
            AiFsmChoice choice{};
            choice.variation = static_cast<std::int32_t>(record.links[0]);
            for (unsigned i = 0; i < std::size(choice.names); ++i)
                if (!link(choice.names[i], i + 1, string_tag)) return false;
            fsm_roots.emplace_back(static_cast<AiFsmChoice*>(record.block->address), choice);
        } else if (tag == production_queue_tag || tag == building_id_tag) {
            BUILD_ID handle{nullptr, std::bit_cast<std::int32_t>(record.links[0])};
            if (!link(handle.pointer, 1, 0x08)) return false;
            if (handle.pointer ? handle.id == -1 || handle.pointer->id != handle.id : handle.id != -1)
                return false;
            if (tag == building_id_tag) {
                *static_cast<BUILD_ID*>(record.block->address) = handle;
            } else {
                ProductionQueue queue{};
                queue.primary = handle;
                queue.priority = std::bit_cast<std::int32_t>(record.links[2]);
                queue.general_paused = std::bit_cast<std::int32_t>(record.links[3]);
                queue.primary_paused = std::bit_cast<std::int32_t>(record.links[4]);
                if (!link(queue.makers, 5, 0x37) || !link(queue.paused, 6, 0x37)) return false;
                production_roots.emplace_back(static_cast<ProductionQueue*>(record.block->address), queue);
            }
        } else if (tag == scalar_save_tag) {
            scalar_roots.emplace_back(static_cast<std::int32_t*>(record.block->address),
                                      std::bit_cast<std::int32_t>(record.links[0]));
        } else if (tag == overlay_root_save_tag) {
            OVERLAY* root{};
            if (!link(root, 0, overlay_tag)) return false;
            overlay_roots.emplace_back(static_cast<OVERLAY**>(record.block->address), root);
        } else if (tag == explosion_root_save_tag) {
            EXPLOSION* root{};
            if (!link(root, 0, explosion_tag)) return false;
            explosion_roots.emplace_back(static_cast<EXPLOSION**>(record.block->address), root);
        } else if (tag == special_forces_root_tag) {
            SPECIAL_FORCES* root{};
            if (!link(root, 0, special_forces_tag)) return false;
            special_forces_roots.emplace_back(static_cast<SPECIAL_FORCES**>(record.block->address), root);
        } else if (tag == strategy_root_tag) {
            STRATEGY_MAP* root{};
            if (!link(root, 0, strategy_map_tag)) return false;
            strategy_roots.emplace_back(static_cast<STRATEGY_MAP**>(record.block->address), root);
        } else if (const auto* type = find_list_record_type(static_cast<int>(tag))) {
            const auto node_tag = static_cast<unsigned>(type->node);
            if (tag == static_cast<unsigned>(type->header)) {
                const auto resolve_header = [&](auto& header, auto& cursor) {
                    return link(header.head, 0, node_tag) && link(cursor, 1, node_tag) &&
                           link(header.tail, 2, node_tag);
                };
                if (type->cached) {
                    auto& header = *static_cast<C_LINKED_LIST*>(record.block->address);
                    if (!resolve_header(header, header.cached_cell)) return false;
                } else {
                    auto& header = *static_cast<GLL*>(record.block->address);
                    if (!resolve_header(header, header.current)) return false;
                }
            } else {
                const auto resolve_node = [&](auto& node) {
                    if (!link(node.next, 0, node_tag) || !link(node.previous, 1, node_tag)) return false;
                    if (type->payload) return link(node.data, 2, static_cast<unsigned>(type->payload));
                    node.data = reinterpret_cast<void*>(static_cast<std::intptr_t>(
                        std::bit_cast<std::int32_t>(record.links[2])));
                    return true;
                };
                if (type->cached ? !resolve_node(*static_cast<C_LIST_CELL*>(record.block->address))
                                 : !resolve_node(*static_cast<GLL_NODE*>(record.block->address))) return false;
            }
        } else if (tag == display_bucket_save_tag) {
            displays.push_back({static_cast<DISPLAY_ELEMENT**>(record.block->address)});
            auto& resolved = displays.back().resolved;
            for (std::size_t i = 0; i < resolved.size(); ++i) {
                const auto id = record.bucket_heads[i];
                resolved[i] = static_cast<DISPLAY_ELEMENT*>(SaveBlock_ResolveReference(id, display_tag));
                if (id && !resolved[i]) return false;
            }
        } else if (tag == condition_root_tag) {
            END_TREE* tree{};
            if (!link(tree, 0, condition_tree_tag)) return false;
            condition_roots.emplace_back(static_cast<END_TREE**>(record.block->address), tree);
        } else if (tag == condition_tree_tag) {
            auto& tree = *static_cast<END_TREE*>(record.block->address);
            if (!link(tree.states, 0, 0x41) || !link(tree.allocated_data, 1, string_tag)) return false;
        } else if (tag == condition_state_tag) {
            auto& state = *static_cast<END_STATE*>(record.block->address);
            if (!link(state.conditions, 0, 0x44) || !link(state.aip, 9, 0x56) ||
                !link(state.allocated_data, 10, alliances_tag)) return false;
            for (unsigned i = 0; i < std::size(condition_list_tags); ++i)
                if (!link(state.action_lists[i], i + 1, condition_list_tags[i])) return false;
        } else if (tag == condition_tag) {
            auto& condition = *static_cast<END_CONDITION*>(record.block->address);
            if (!link(condition.criteria, 0, criteria_tag)) return false;
        } else if (tag == criteria_tag) {
            auto& criteria = *static_cast<END_CRITERIA*>(record.block->address);
            if (!link(criteria.child, 0, criteria_tag) ||
                !link(criteria.list, 1, criteria.kind <= 1 ? 0x65 : 0x6B) ||
                !link(criteria.region, 2, 0x5A) || !link(criteria.name, 3, string_tag)) return false;
        } else if (tag == region_priority_tag) {
            auto& action = *static_cast<EndRegionPriority*>(record.block->address);
            if (!link(action.region, 0, 0x5A)) return false;
        } else if (tag == force_requirement_tag) {
            auto& action = *static_cast<EndForceRequirement*>(record.block->address);
            if (!link(action.type, 0, 0x24)) return false;
        } else if (tag == alliances_tag || tag == message_symbol_tag ||
                   tag == 0x4C || tag == 0x4F || tag == 0x52 || tag == 0x99) {
            continue;
        } else if (tag == display_tag) {
            auto& element = *static_cast<DISPLAY_ELEMENT*>(record.block->address);
            if (!link(element.sprite, 0, 0x2D) || !link(element.connected_next, 1, tag) ||
                !link(element.connected_previous, 2, tag) ||
                !link(element.next, 3, tag) || !link(element.previous, 4, tag)) return false;
        } else if (tag == waypoint_tag) {
            auto& waypoint = *static_cast<WAYPOINT*>(record.block->address);
            if (!link(waypoint.next, 0, tag) || !link(waypoint.previous, 1, tag)) return false;
        } else if (tag == trail_tag) {
            auto& trail = *static_cast<TRAIL*>(record.block->address);
            if (!link(trail.head, 0, waypoint_tag) || !link(trail.tail, 1, waypoint_tag)) return false;
        } else if (tag == unit_list_node_tag) {
            auto& node = *static_cast<UNIT_LIST_NODE*>(record.block->address);
            if (!link(node.handle.pointer, 0, 0x20) || !link(node.next, 1, tag)) return false;
            if (node.handle.pointer ? node.handle.id == -1 || node.handle.pointer->id != node.handle.id
                                    : node.handle.id != -1) return false;
        } else {
            auto& block = *static_cast<PathBlock*>(record.block->address);
            if (!link(block.next, 0, tag) || !link(block.previous, 1, tag)) return false;
        }
    }
    for (const auto& [destination, tree] : condition_roots) *destination = tree;
    for (const auto& [destination, root] : overlay_roots) *destination = root;
    for (const auto& [destination, root] : explosion_roots) *destination = root;
    for (const auto& [destination, root] : special_forces_roots) *destination = root;
    for (const auto& [destination, root] : strategy_roots) *destination = root;
    for (const auto& [destination, value] : scalar_roots) *destination = value;
    for (const auto& [destination, value] : production_roots) *destination = value;
    for (const auto& [destination, value] : fsm_roots) *destination = value;
    for (const auto& [destination, values] : pointer_arrays) {
        if (!values.empty()) std::memcpy(destination, values.data(), values.size() * sizeof(void*));
    }
    for (const auto& record : records) {
        if (record.team) {
            *static_cast<TEAM*>(record.block->address) = *record.team;
            continue;
        }
        const auto tag = block_type(record.block);
        if (tag == ai_reserved_areas_save_tag || tag == ai_reservation_flags_save_tag) {
            std::size_t next = 0;
            const auto restore = [&]<class T>(T& field) {
                if constexpr (sizeof(T) == 1)
                    field = std::bit_cast<T>(static_cast<std::uint8_t>(record.words[next++]));
                else if constexpr (sizeof(T) == 2)
                    field = std::bit_cast<T>(static_cast<std::uint16_t>(record.words[next++]));
            };
            visit_scalar_reference_record<false>(*record.block, restore, [](auto&, unsigned) {});
            continue;
        }
        if (tag != word_array_tag) continue;
        auto* destination = static_cast<std::byte*>(record.block->address);
        for (const auto word : record.words) {
            std::memcpy(destination, &word, sizeof(word));
            destination += sizeof(word);
        }
    }
    for (const auto& display : displays) std::ranges::copy(display.resolved, display.destination);
    return true;
}

std::filesystem::path save_destination(const char* filename) {
#ifdef _WIN32
    return filename;
#else
    return posix::ResolveAssetPath(filename, true);
#endif
}

void log_disk_available(const std::filesystem::path& directory) {
    unsigned long long bytes{};
#ifdef _WIN32
    ULARGE_INTEGER available{};
    if (!::GetDiskFreeSpaceExW(directory.c_str(), &available, nullptr, nullptr)) {
        save_failed("GetDiskFreeSpaceExW", "Win32 error %lu", ::GetLastError());
        return;
    }
    bytes = available.QuadPart;
#else
    struct statvfs space{};
    if (::statvfs(directory.c_str(), &space) != 0) {
        const int error = errno;
        save_failed("statvfs", "errno %d: %s", error, std::strerror(error));
        return;
    }
    bytes = static_cast<unsigned long long>(space.f_bavail) * space.f_frsize;
#endif
    std::fprintf(stderr, "Dark Reign save: destination has %llu bytes available\n", bytes);
    trace(1, __LINE__, __FILE__, "Dark Reign save: destination has %llu bytes available", bytes);
}

class SaveTransaction {
public:
    explicit SaveTransaction(std::filesystem::path target) : target_(std::move(target)) {}
    SaveTransaction(const SaveTransaction&) = delete;
    SaveTransaction& operator=(const SaveTransaction&) = delete;

    ~SaveTransaction() {
        if (stream_) std::fclose(stream_);
        if (!temporary_.empty()) {
            std::error_code error;
            std::filesystem::remove(temporary_, error);
            if (error) save_failed("remove temporary file", "%s", error.message().c_str());
        }
    }

    std::filesystem::path directory() const {
        const auto parent = target_.parent_path();
        return parent.empty() ? std::filesystem::path(".") : parent;
    }

    std::FILE* open() {
        const auto parent = directory();
        std::error_code ec;
        if (parent != "." && !std::filesystem::is_directory(parent, ec)) {
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                save_failed("create save directory", "%s (%s)", parent.string().c_str(), ec.message().c_str());
                return nullptr;
            }
        }
#ifdef _WIN32
        wchar_t name[MAX_PATH]{};
        if (!::GetTempFileNameW(parent.c_str(), L"drs", 0, name)) {
            save_failed("create temporary file", "Win32 error %lu", ::GetLastError());
            return nullptr;
        }
        temporary_ = name;
        stream_ = ::_wfopen(temporary_.c_str(), L"wb");
#else
        auto name = (parent / ".darkreign-save.XXXXXX").string();
        const int fd = ::mkstemp(name.data());
        if (fd < 0) {
            log_io_error("create temporary file", errno);
            return nullptr;
        }
        temporary_ = name;
        stream_ = ::fdopen(fd, "wb");
        if (!stream_) {
            const int error = errno;
            ::close(fd);
            log_io_error("open temporary stream", error);
            return nullptr;
        }
#endif
        if (!stream_) log_io_error("open temporary stream", errno);
        return stream_;
    }

    bool commit() {
        if (std::fflush(stream_) != 0 || std::ferror(stream_)) return log_io_error("flush temporary file", errno);
#ifdef _WIN32
        if (::_commit(::_fileno(stream_)) != 0) return log_io_error("sync temporary file", errno);
#else
        if (::fsync(::fileno(stream_)) != 0) return log_io_error("sync temporary file", errno);
#endif
        if (std::fclose(std::exchange(stream_, nullptr)) != 0) return log_io_error("close temporary file", errno);
#ifdef _WIN32
        if (!::MoveFileExW(temporary_.c_str(), target_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return save_failed("replace destination", "Win32 error %lu", ::GetLastError());
#else
        if (::rename(temporary_.c_str(), target_.c_str()) != 0)
            return log_io_error("replace destination", errno);
#endif
        temporary_.clear();
        return true;
    }

private:
    static bool log_io_error(const char* stage, int error) {
        return save_failed(stage, "errno %d: %s", error, std::strerror(error));
    }

    std::filesystem::path target_, temporary_;
    std::FILE* stream_{};
};

double elapsed(DWORD start) {
    const auto duration = ::timeGetTime() - start;
    return static_cast<double>(duration) * original_data::save_seconds_per_tick;
}

void dump_block(_iobuf* stream, const std::uint8_t* bytes, int length) {
    const auto print = &std::fprintf;
    print(stream, original_data::str_005EEC84, 0);
    for (int i = 0; i < length; ++i) {
        print(stream, original_data::str_005EEC90, static_cast<unsigned>(bytes[i]));
        if ((i & 15) == 15) print(stream, original_data::str_005EEC98, i + 1);
    }
    print(stream, original_data::str_005EECA4);
}

void log_counts() {
    log(0x516, original_data::str_005EEFBC, original_data::str_005EEFE0);
    for (const auto& type : save_types()) {
        if (type.read) log(0x519, original_data::str_005EF014, original_data::str_005EF038, type.read, type.name, type.stride);
    }
    log(0x51A, original_data::str_005EF04C, original_data::str_005EF070);
}

bool make_header(Header& header, int shell_only) {
    if (shell_only != 0 && shell_only != 1) return false;
    header.shell_only = static_cast<std::uint8_t>(shell_only);
    const bool expansion = shell_only ? expansion_campaign_selected() : active_expansion_rules() != 0;
    header.expansion = expansion;
    header.shell_info = shell_progress;
    // Both shell-only writers save fixed-campaign progress, not the last map picker directory.
    header.game_type = shell_only ? 0 : current_game_type();
    if (shell_only) {
        // A progress save describes the campaign, even when written from the neutral screen.
        header.shell_info.scenario_mode = 0xEB;
    }
    const auto* scenario = ::dk::scenario_paths.name;
    const auto scenario_length = std::strlen(scenario);
    if (scenario_length >= sizeof(header.scenario)) return false;
    std::memcpy(header.scenario, scenario, scenario_length + 1);
    return valid_header_context(header);
}

int write_header(CFILE* file, const Header& header) {
    return write_progress_header(file, header);
}

} // namespace

#ifdef DARKREIGN_RUNTIME_DATA
const std::array<original_data::SaveType, 154>&
original_data::RuntimeSaveTypeCounts() noexcept { return ::dk::save_types(); }
#endif

const char* Save_Types(int type) {
    return type_name(type);
}

bool Save_ReadBlockList(CFILE* file) {
    std::vector<LinkedSaveRecord> linked;
    std::uint32_t next_id = 1;
    const auto read_id = [&](std::uint32_t descriptor) {
        const auto id = Cfile_Geti(file);
        const auto expected = block_id_prefix | (descriptor & block_type_mask) | next_id++;
        return id == expected ? id : 0U;
    };
    const auto read_explicit = [&](SAVE_BLOCK_NODE* node, int size, std::uint32_t crc) {
        if (block_size(node) != size) return false;
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (Cfile_Get(file, bytes.data(), size) != static_cast<unsigned>(size) ||
            CRC32_buff(bytes.data(), size) != crc) return false;
        SaveReader reader(bytes);
        LinkedSaveRecord record{};
        record.block = node;
        linked.push_back(std::move(record));
        return decode_linked_record(reader, linked.back());
    };
    log(0x2E2, original_data::str_005EEA50, original_data::str_005EEA74);
    const auto global_count = Cfile_Geti(file);
    if (global_count != static_cast<unsigned>(SaveBlock_Globals())) {
        trace(1, 0x2E8, original_data::str_005EEA90, original_data::str_005EEAB4, global_count, SaveBlock_Globals());
        return false;
    }
    for (auto* node = SaveBlock_FirstGlobal(); node; node = SaveBlock_Next()) {
        if (!(node->descriptor & global_block)) {
            trace(1, 0x32A, original_data::str_005EEBAC, original_data::str_005EEBD0);
            continue;
        }
        if (Cfile_Geti(file) != block_marker) return false;
        const auto expected_type = block_type(node);
        const auto expected_size = block_size(node);
        const auto expected_reference_tag = node->reference_tag;
        const auto expected_flags = node->descriptor & (global_block | static_block);
        node->descriptor = Cfile_Geti(file);
        count_block(node);
        const auto type = block_type(node);
        if (type != expected_type || (node->descriptor & (global_block | static_block)) != expected_flags) {
            trace(1, 0x2FC, original_data::str_005EEB18, original_data::str_005EEB3C, type, type_name(type), expected_type, type_name(expected_type));
            return false;
        }
        node->id = read_id(node->descriptor);
        if (!node->id) return false;
        const auto crc = Cfile_Geti(file);
        if (node->descriptor & static_block) {
            if (block_size(node) != 0 || crc != 0) return false;
            continue;
        }
        if (type == word_array_tag) {
            if (expected_size > static_cast<int>(length_mask) - archive_header_size ||
                !read_explicit(node, expected_size + archive_header_size, crc)) return false;
            continue;
        }
        if (type == pointer_array_tag) {
            const auto capacity = static_cast<std::size_t>(expected_size) / sizeof(void*);
            const auto size = pointer_array_header_size + static_cast<int>(capacity * 4);
            if (!read_explicit(node, size, crc) || linked.back().reference_tag != expected_reference_tag)
                return false;
            continue;
        }
        if (const auto size = explicit_record_size(type)) {
            if (!read_explicit(node, size, crc)) return false;
            continue;
        }
        return false;
    }
    const auto local_count = Cfile_Geti(file);
    if (global_count > length_mask || local_count > length_mask - global_count) return false;
    log(0x330, original_data::str_005EEBE0, original_data::str_005EEC04);
    for (auto remaining = local_count; remaining; --remaining) {
        if (Cfile_Geti(file) != block_marker) return false;
        const auto descriptor = Cfile_Geti(file);
        const auto tag = static_cast<int>((descriptor >> 20) & 0xFF);
        if (tag == display_bucket_save_tag || tag == condition_root_tag || tag == scalar_save_tag ||
            tag == overlay_root_save_tag || tag == explosion_root_save_tag ||
            tag == special_forces_root_tag || tag == strategy_root_tag || tag == ai_fsm_choice_tag ||
            tag == gameplay_team_tag || tag == ai_reserved_areas_save_tag || tag == ai_reservation_flags_save_tag ||
            (tag == string_tag && static_cast<int>(descriptor & length_mask) < string_header_size) ||
            (descriptor & (global_block | static_block))) return false;
        const auto id = read_id(descriptor);
        if (!id) return false;
        const auto crc = Cfile_Geti(file);
        const auto size = static_cast<int>(descriptor & length_mask);
        const auto wire_size = tag == word_array_tag || tag == pointer_array_tag || tag == string_tag ||
                                       tag == ai_priority_levels_tag || tag == ai_priority_nodes_tag ||
                                       tag == gameplay_unit_tag || tag == ai_team_tag
                                   ? size : explicit_record_size(tag);
        auto native_size = linked_record_allocation_size(tag);
        if ((tag == gameplay_unit_tag || tag == ai_team_tag) && wire_size < archive_header_size) return false;
        if (tag == word_array_tag || tag == pointer_array_tag) {
            const auto header_size = tag == word_array_tag ? archive_header_size : pointer_array_header_size;
            if (wire_size < header_size || (wire_size - header_size) % 4) return false;
            const auto count = static_cast<std::size_t>((wire_size - header_size) / 4);
            native_size = count * (tag == word_array_tag ? 4 : sizeof(void*));
        } else if (tag == string_tag) {
            native_size = static_cast<std::size_t>(wire_size - string_header_size + 1);
        } else if (tag == ai_priority_levels_tag || tag == ai_priority_nodes_tag) {
            const auto stride = tag == ai_priority_levels_tag ? ai_priority_level_size : ai_priority_node_size;
            if (wire_size < archive_header_size || (wire_size - archive_header_size) % stride) return false;
            const auto count = static_cast<std::size_t>((wire_size - archive_header_size) / stride);
            native_size = count * (tag == ai_priority_levels_tag ? sizeof(AI_PRIORITY_LEVEL) : sizeof(AI_PRIORITY_NODE));
        }
        if (wire_size < archive_header_size) return false;
        void* address = dk_calloc(1, (std::max)(native_size, std::size_t{1}));
        if (!address) return false;
        auto* node = SaveBlock_NodeNew();
        node->descriptor = descriptor;
        node->id = id;
        node->address = address;
        count_block(node);
        SaveBlock_NodeAddId(node);
        if (!read_explicit(node, wire_size, crc)) return false;
    }
    SaveBlock_InsertGlobals();
    return resolve_linked_records(linked);
}

void Save_DumpBlock(_iobuf* stream, const std::uint8_t* bytes, int length) {
    dump_block(stream, bytes, length);
}

bool Save_WriteBlockList(CFILE* file) {
    const auto encode = [&](const SAVE_BLOCK_NODE& node, SaveWriter& record) -> std::span<const std::byte> {
        const auto tag = block_type(&node);
        if (tag == gameplay_unit_tag || tag == ai_team_tag) {
            if (!encode_linked_record(record, node) || record.bytes().size() > length_mask) return {};
            return record.bytes();
        }
        auto size = explicit_record_size(tag);
        if (tag == word_array_tag) size = block_size(&node) + archive_header_size;
        else if (tag == string_tag) size = block_size(&node) + string_header_size - 1;
        else if (tag == pointer_array_tag) {
            const auto slots = static_cast<std::size_t>(block_size(&node)) / sizeof(void*);
            size = pointer_array_header_size + static_cast<int>(slots * 4);
        } else if (tag == ai_priority_levels_tag || tag == ai_priority_nodes_tag) {
            const auto native_stride = tag == ai_priority_levels_tag ? sizeof(AI_PRIORITY_LEVEL) : sizeof(AI_PRIORITY_NODE);
            const auto wire_stride = tag == ai_priority_levels_tag ? ai_priority_level_size : ai_priority_node_size;
            const auto count = static_cast<std::size_t>(block_size(&node)) / native_stride;
            size = archive_header_size + static_cast<int>(count) * wire_stride;
        }
        if (size) {
            if (size <= static_cast<int>(length_mask) && encode_linked_record(record, node) && record.good() &&
                record.bytes().size() == static_cast<std::size_t>(size)) return record.bytes();
            return {};
        }
        return {};
    };
    _iobuf* dump{};
#ifdef DARKREIGN_RUNTIME_DATA
    if (save_mode() & debug_dump) dump = posix::OpenAsset(debug_name(), original_data::str_005EECA8);
#else
    if (save_mode() & debug_dump) dump = std::fopen(debug_name(), original_data::str_005EECA8);
#endif
    const std::unique_ptr<std::FILE, decltype(&std::fclose)> dump_owner(dump, std::fclose);
    if ((save_mode() & debug_dump) && !dump)
        return save_failed("open block dump", "%s", std::strerror(errno));
    const auto write_record = [file](const SAVE_BLOCK_NODE& node, std::span<const std::byte> payload,
                                     std::uint32_t crc) {
        const auto size = static_cast<std::int32_t>(payload.size());
        return (Cfile_Puti(file, block_marker) &&
                Cfile_Puti(file, (node.descriptor & (0x3FFFFFFFU & ~length_mask)) | static_cast<std::uint32_t>(size)) &&
                Cfile_Puti(file, node.id) && Cfile_Puti(file, crc) &&
                (!size || Cfile_Put(file, payload.data(), size) == payload.size())) ||
               save_failed("write block", "tag 0x%02x, id 0x%08x: %s",
                           static_cast<unsigned>(block_type(&node)), node.id, std::strerror(errno));
    };
    log(0x38D, original_data::str_005EECAC, original_data::str_005EECD0);
    Cfile_Puts(file, original_data::str_005EECE4);
    int remaining = SaveBlock_Globals();
    Cfile_Puts(file, original_data::str_005EECEC, remaining);
    if (!Cfile_Puti(file, remaining))
        return check_save_stage(file, "global block count", false);
    if (save_mode() & debug_dump) std::fprintf(dump, original_data::str_005EECFC, remaining);
    unsigned ordinal = 0;
    for (auto* node = SaveBlock_FirstGlobal(); node; node = SaveBlock_Next()) {
        if (!(node->descriptor & (global_block | static_block))) {
            trace(1, 0x3C9, original_data::str_005EED4C, original_data::str_005EED70);
            continue;
        }
        ++ordinal;
        SaveWriter record(0);
        const bool is_static = (node->descriptor & static_block) != 0;
        const auto payload = is_static ? std::span<const std::byte>{} : encode(*node, record);
        if (!is_static && payload.empty())
            return save_failed("encode global block", "tag 0x%02x, id 0x%08x, native size %d",
                               static_cast<unsigned>(block_type(node)), node->id, block_size(node));
        const auto size = static_cast<std::int32_t>(payload.size());
        const auto crc = is_static ? 0 : CRC32_buff(payload.data(), size);
        if (!write_record(*node, payload, crc)) return false;
        count_block(node);
        if (save_mode() & debug_dump) {
            const auto type = block_type(node);
            std::fprintf(dump, original_data::str_005EED1C, ordinal, block_size(node), node->id, type,
                           type_name(type), is_static ? 0U : crc, is_static ? original_data::str_005EED0C : original_data::str_005EED18);
        }
        --remaining;
    }
    if (remaining) return save_failed("global block count", "%d blocks missing or extra", remaining);
    const int count = SaveBlock_Count();
    remaining = count - SaveBlock_Globals();
    Cfile_Puts(file, original_data::str_005EEDBC, remaining);
    if (!Cfile_Puti(file, remaining))
        return check_save_stage(file, "local block count", false);
    if (save_mode() & debug_dump) std::fprintf(dump, original_data::str_005EEDC8, remaining);
    ordinal = 0;
    for (auto* node = SaveBlock_First(); node; node = SaveBlock_Next()) {
        if (node->descriptor & (global_block | static_block)) continue;
        ++ordinal;
        SaveWriter record(0);
        const auto payload = encode(*node, record);
        if (payload.empty())
            return save_failed("encode local block", "tag 0x%02x, id 0x%08x, native size %d",
                               static_cast<unsigned>(block_type(node)), node->id, block_size(node));
        const auto size = static_cast<std::int32_t>(payload.size());
        const auto crc = CRC32_buff(payload.data(), size);
        if (!write_record(*node, payload, crc)) return false;
        count_block(node);
        if (save_mode() & debug_dump) {
            const auto type = block_type(node);
            const bool is_static = (node->descriptor & static_block) != 0;
            std::fprintf(dump, original_data::str_005EEDE8, ordinal, block_size(node), node->id, type,
                           type_name(type), crc, is_static ? original_data::str_005EEDD8 : original_data::str_005EEDE4);
            dump_block(dump, reinterpret_cast<const std::uint8_t*>(payload.data()), size);
        }
        --remaining;
    }
    if (dump) save_mode() &= ~debug_dump;
    return remaining == 0 || save_failed("local block count", "%d blocks missing or extra", remaining);
}

static void register_block(int flags, void* address, int type, int length,
                           unsigned reference_tag, unsigned initialized_slots) {
    if (!flags && address && !(save_mode() & 4U)) {
        const auto* registered = SaveBlock_Search(address);
        if (registered && block_type(registered) == type && block_size(registered) == length &&
            registered->reference_tag == reference_tag && registered->initialized_slots == initialized_slots)
            return;
    }
    auto* node = SaveBlock_NodeNew();
    node->address = address;
    node->reference_tag = reference_tag;
    node->initialized_slots = initialized_slots;
    if (!address) {
        ::dk::Debug_Assert(
            0x444, original_data::str_005EEED4, original_data::str_005EEED0);
    }
    node->descriptor = ((static_cast<unsigned>(flags) & 3U) << 28) |
                       ((static_cast<unsigned>(type) & 0xFFU) << 20) |
                       (static_cast<unsigned>(length) & 0xFFFFFU);
    if (flags) SaveBlock_NodeAddGlobal(node);
    else SaveBlock_NodeAdd(node);
}

void Save_GetMain() {
    log(0x482, original_data::str_005EEEF8, original_data::str_005EEF1C);
    Save_GetBuildings();
    Save_GetParts();
    Save_GetPixeldata();
    Save_GetExplosions();
    Save_GetSprites();
    Save_GetBytemaps();
    Save_GetUnits();
    Save_GetEffecttypes();
    Save_GetTeamData();
    Save_GetDisplay();
    Save_GetAnimtypes();
    Save_GetOvls();
    Save_GetProjectiles();
    Save_GetAcceleratedProduction();
    Save_GetRegions();
    Save_GetEndconditions();
    Save_GetAI();
}

void Save_Block_(int flags, void* address, int type, int length) {
    register_block(flags, address, type, length, 0, 0);
}

void Save_RegisterPointerArray(int flags, void* address, std::size_t capacity,
                               std::size_t used, unsigned target_tag) {
    require(capacity <= length_mask / sizeof(void*) && used <= capacity && target_tag <= 255,
            0x444, original_data::str_005EEED4, original_data::str_005EEED0);
    register_block(flags, address, pointer_array_tag, static_cast<int>(capacity * sizeof(void*)),
                   target_tag, static_cast<unsigned>(used));
}

void Save_RegisterString(char* text) {
    if (!text) return;
    const auto size = std::strlen(text) + 1;
    require(size <= length_mask - string_header_size + 1, 0x444,
            original_data::str_005EEED4, original_data::str_005EEED0);
    Save_Block_(0, text, string_tag, static_cast<int>(size));
}

bool Save_WriteTacticsState(CFILE* file) {
    SaveWriter writer(0);
    const auto* warning = tactics_save_state.warning_unit_type;
    const auto index = warning ? warning->index : -1;
    if (warning && (index < 0 || index >= Units_UnitTypeCount() || warning != &unit_types()[index]))
        return false;
    writer.write_i32(index);
    visit_tactics_fields(tactics_save_state, [&]<class T>(const T& field) {
        if constexpr (std::is_array_v<T>) writer.write_bytes(std::as_bytes(std::span{field}));
        else if constexpr (std::is_signed_v<T>) writer.write_i32(field);
        else writer.write_u32(field);
    });
    return writer.good() && writer.bytes().size() == tactics_section_bytes &&
           Cfile_Put(file, writer.bytes().data(), tactics_section_bytes) == tactics_section_bytes;
}

static bool read_tactics_state(CFILE* file, TacticsSaveState& state) {
    std::array<std::byte, tactics_section_bytes> bytes{};
    if (Cfile_Get(file, bytes.data(), tactics_section_bytes) != tactics_section_bytes) return false;
    SaveReader reader(bytes);
    if (!reader.good() || reader.edition_flags() != 0) return false;
    const int index = reader.read_i32();
    if (index < -1 || (index >= 0 && index >= Units_UnitTypeCount())) return false;
    // Install, authorization, edition selection and launch paths remain live.
    state.warning_unit_type = index < 0 ? nullptr : &unit_types()[index];
    visit_tactics_fields(state, [&]<class T>(T& field) {
        if constexpr (std::is_array_v<T>) {
            reader.read_bytes(std::as_writable_bytes(std::span{field}));
            field[std::size(field) - 1] = '\0';
        } else if constexpr (std::is_signed_v<T>) {
            field = reader.read_i32();
        } else {
            field = reader.read_u32();
        }
    });
    return reader.at_end();
}

bool Save_ReadTacticsState(CFILE* file) {
    auto state = tactics_save_state;
    if (!read_tactics_state(file, state)) return false;
    tactics_save_state = state;
    return true;
}

void Save_Reset() {
    reset();
}

void Save_LogCounts() {
    log_counts();
}

void Save_PreSave() {
    log(0x526, original_data::str_005EF0A4, original_data::str_005EF0C8);
    saved_permissions.resize(PREREQ_PermissionRowCount());
    PREREQ_CapturePermissions(saved_permissions);
    Units_ClearConstructQueue();
    Path_CleanUp();
    PREREQ_Done();
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (unit->flags & 2U) Units_UnClaimTile(unit);
    }
    Iterate_BuildInit(&iterator, 0, 7);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        Fog_UnSweepBuilding(building);
        if (building->minimap) Mapgrid_RemoveMiniBuilding(building->minimap);
        Mapgrid_RemoveBuilding(building, building->tile_x, building->tile_y);
    }
    Ovl_AllOff();
}

void Save_PostSave() {
    log(0x562, original_data::str_005EF0DC, original_data::str_005EF100);
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (unit->flags & 2U) Units_ClaimTile(unit);
    }
    Iterate_BuildInit(&iterator, 0, 7);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        Mapgrid_PutBuilding(building, building->tile_x, building->tile_y);
        if (building->minimap) Mapgrid_PutMiniBuilding(building->minimap);
        Fog_SweepBuilding(building);
    }
    Ovl_AllOn();
    PREREQ_Init();
    PREREQ_ApplyPermissions(saved_permissions);
    for (std::uint8_t team = 0; team < 9; ++team) PREREQ_Update(team);
    saved_permissions.clear();
    IGI_TriggerInterfaceEvent(1);
}

int Save_WriteMain(CFILE* file) {
    log(0x5B5, original_data::str_005EF158, original_data::str_005EF17C);
    AI_LogState();
    log(0x5B7, original_data::str_005EF190, original_data::str_005EF1B4);
    Save_PreSave();
    SaveBlock_Init();
    Save_GetMain();
    SaveBlock_Stats();
    // The native block total is not the serialized size. Let the actual writes
    // and final flush determine whether the destination has enough space.
    SaveBlock_AssignIds();
    const bool saved = check_save_stage(file, "tactics state", Save_WriteTacticsState(file)) &&
        check_save_stage(file, "gameplay globals", write_gameplay_globals(file)) &&
        check_save_stage(file, "map cells", write_map_cells(file)) &&
        write_effect_sections(file) && write_orders_section(file) &&
        write_projectiles_section(file) && Save_WriteBlockList(file);
    SaveBlock_Shutdown();
    Save_PostSave();
    log(0x5D0, original_data::str_005EF1FC, original_data::str_005EF220);
    log_counts();
    for (int i = 0; i < 154; ++i) {
        const auto& entry = save_types()[i];
        if (entry.written)
            trace(1, 0x5D7, original_data::str_005EF228, original_data::str_005EF254, i, entry.written, entry.name,
                  entry.written > 1 ? original_data::str_005EF24C : original_data::str_005EF250, entry.stride);
    }
    return saved;
}

int Save_ReadMain(CFILE* file) {
    auto tactics = tactics_save_state;
    GameplayGlobals globals{};
    AiMatchSaveState match{};
    MapSaveState map;
    if (!read_tactics_state(file, tactics) || !read_gameplay_globals(file, globals, match) ||
        !read_map_cells(file, map)) return 0;
    auto regions = read_region_section(file);
    BytemapSaveState bytemaps;
    VortexSaveState vortices;
    ShockWaveSaveState waves;
    FrontierSaveState frontier;
    SearchSaveState search;
    OrderSaveState orders;
    ProjectileArchive projectiles;
    if (!regions || !read_bytemap_section(file, bytemaps) || !read_vortex_section(file, vortices) ||
        !read_wave_section(file, waves) || !read_frontier_section(file, frontier, search) ||
        !read_orders_section(file, orders) || !read_projectiles_section(file, projectiles)) return 0;
    log(0x5E6, original_data::str_005EF270, original_data::str_005EF294);
    Save_PreSave();
    Orders_Close();
    auto* previous_regions = region_entries;
    region_entries = regions.release();
    regions.reset(previous_regions);
    Seemap_SwapArchive(bytemaps);
    SaveBlock_Init();
    save_mode() |= skip_pointers;
    Save_GetMain();
    save_mode() &= ~skip_pointers;
    save_mode() &= ~saving;
    SaveBlock_Stats();
    SaveBlock_Discard();
    if (!Save_ReadBlockList(file)) {
        SaveBlock_Discard();
        SaveBlock_Shutdown();
        save_mode() |= saving;
        return 0;
    }
    SaveBlock_Stats();
    const bool projectiles_restored = Projectile_ApplyArchive(projectiles);
    const bool vortices_restored = projectiles_restored && VORTEX_ApplyArchive(vortices);
    if (!vortices_restored) VORTEX_ClearArchiveState();
    const bool waves_restored = projectiles_restored && Swaves_ApplyArchive(waves);
    if (!waves_restored) Swaves_ClearArchiveState();
    log_counts();
    SaveBlock_Shutdown();
    save_mode() |= saving;
    tactics_save_state = tactics;
    const bool search_restored = apply_search_state(search);
    apply_gameplay_globals(globals);
    AI_ApplyMatchState(match);
    apply_map_cells(map);
    apply_frontier(frontier);
    saved_permissions.swap(map.permissions);
    Save_PostSave();
    Orders_Init();
    const bool orders_restored = Orders_ApplyArchive(orders);
    log(0x5FD, original_data::str_005EF2A0, original_data::str_005EF2C4);
    Debug_HeapCheck();
    log(0x5FF, original_data::str_005EF2CC, original_data::str_005EF2F0);
    AI_LogState();
    const int bottom = map_height() - 1;
    Map_DirtyArea(0, 0, map_width() - 1, bottom);
    IGI_CalcGroupsFromUnitData();
    return vortices_restored && waves_restored && search_restored && orders_restored ? 1 : 0;
}

int Save_WriteHeader(CFILE* file, int shell_only) {
    Header header{};
    return make_header(header, shell_only) ? write_header(file, header) : 0;
}

int Save_ReadHeader(CFILE* file) {
    const int status = read_and_check_header(file);
    return !status && !can_load(read_header()) ? 3 : status;
}

void Save_Init() {
    initialize_mode();
}

int Save_WriteGame(const char* filename, int shell_only) {
    if (!filename || !*filename) return save_failed("resolve destination", "%s", "empty save filename");
    Header header{};
    if (!make_header(header, shell_only))
        return save_failed("build header", "invalid save context (shell_only=%d)", shell_only);
    const auto destination = save_destination(filename);
    if (destination.empty()) return save_failed("resolve destination", "%s", filename);
    const auto start = ::timeGetTime();
    trace(4, 0x6A0, original_data::str_005EF31C, original_data::str_005EF340);
    Debug_HeapCheck();
    reset();
    SaveTransaction transaction(destination);
    bool saved = false;
    if (auto* stream = transaction.open()) {
        CFILE file{};
        file.stream = stream;
        file.filename = filename;
        if (check_save_stage(&file, "write header", write_header(&file, header)) &&
            (shell_only || Save_WriteMain(&file))) {
            saved = transaction.commit();
            if (!saved) save_failed("commit destination", "%s", destination.string().c_str());
            else if (!shell_only) adv::Sidecar_Write(filename); // Advanced: building groups, hold position
        }
    } else {
        save_failed("open destination", "%s", destination.string().c_str());
    }
    if (!saved) log_disk_available(transaction.directory());
    log(0x6C1, original_data::str_005EF360, original_data::str_005EF384, elapsed(start));
    Debug_HeapCheck();
    trace(4, 0x6C3, original_data::str_005EF394, original_data::str_005EF3B8);
    return saved;
}

int Save_ReadGame(const char* filename, int read_body) {
    const auto start = ::timeGetTime();
    trace(4, 0x6D4, original_data::str_005EF3D0, original_data::str_005EF3F4);
    reset();
    int status = 1;
    if (auto* file = Cfile_Construct()) {
        if (Cfile_Open(file, filename)) {
            status = read_and_check_header(file);
            if (!status) {
                const auto& header = read_header();
                if (!can_load(header) || header.shell_only) {
                    status = 3;
                } else {
                    const bool matches_live_context = (active_expansion_rules() != 0) == is_expansion(header) &&
                        header.game_type == current_game_type() &&
                        !::_stricmp(header.scenario, ::dk::scenario_paths.name);
                    if (read_body && !matches_live_context) {
                        log(0x6F3, original_data::str_005EF49C, original_data::str_005EF4C0, header.scenario, ::dk::scenario_paths.name);
                        status = 3;
                    } else {
                        if (read_body) {
                            log(0x6E6, original_data::str_005EF414, original_data::str_005EF438);
                            if (Save_ReadMain(file)) {
                                restore_shell_progress(header);
                                adv::Sidecar_Read(filename); // Advanced: building groups, hold position
                            } else status = 1;
                            save_mode() &= ~load_pending;
                        } else {
                            log(0x6EC, original_data::str_005EF458, original_data::str_005EF47C);
                            status = 2;
                            save_mode() |= load_pending;
                        }
                    }
                }
            }
            Cfile_Close(file);
        }
        Cfile_Destruct(file);
    }
    log(0x6FD, original_data::str_005EF4E4, original_data::str_005EF508, elapsed(start));
    trace(4, 0x6FE, original_data::str_005EF518, original_data::str_005EF53C);
    return status;
}

int Save_ReadShellInfo(const char* filename, void* output) {
    reset();
    int status = 1;
    if (auto* file = Cfile_Construct()) {
        if (Cfile_Open(file, filename)) {
            status = read_and_check_header(file);
            if (!status) std::memcpy(output, &read_header().shell_info, sizeof(read_header().shell_info));
            Cfile_Close(file);
        }
        Cfile_Destruct(file);
    }
    return status;
}

void Save_DebugOn(const char* filename) {
    std::memcpy(debug_name(), filename, std::strlen(filename) + 1);
    save_mode() |= debug_dump;
}

int Save_IsGameType(const char* filename, int type) {
    return query_header(filename, [type](const Header& header) {
        return header.game_type == type && is_expansion(header) == expansion_campaign_selected();
    });
}

int Save_IsGameTypeAnyCampaign(const char* filename, int type) {
    return query_header(filename, [type](const Header& header) { return header.game_type == type; });
}

int Save_IsGameShellOnly(const char* filename) {
    return query_header(filename, [](const Header& header) { return header.shell_only != 0; });
}

int Save_IsGameExpansion(const char* filename) {
    // The historical name is used as the valid-save predicate by SList's neutral listing.
    return query_header(filename, [](const Header&) { return true; });
}

std::uint32_t Save_SetReadGame(const char* filename) {
    // The pinned copy leaves its NUL-inclusive byte count in EAX.
    const auto size = std::strlen(filename) + 1;
    std::memcpy(game_name(), filename, size);
    return static_cast<std::uint32_t>(size);
}

int Save_GameType() {
    return read_header().game_type;
}

bool Save_GameExpansion() {
    return is_expansion(read_header());
}

char* Save_ScenarioName() {
    return read_header().scenario;
}

int Save_LoadPending() {
    return save_mode() & load_pending ? -1 : 0;
}

void Save_CancelLoad() {
    save_mode() &= ~load_pending;
}

char* Save_GameName() {
    return game_name();
}

} // namespace dk
