#include "map.h"
#include "dk_data.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include "backbuf.h"
#include "display.h"
#include "error.h"
#include "graph.h"
#include "tlog.h"

#include "dk_globals.h"
#include "fog.h"
#include "line.h"
#include "mapgrid.h"
#include "pathsrch.h"
#include "random.h"
#include "terrain.h"
#include "tile.h"
#include "utils.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <numeric>
#include <random>
#include <vector>

namespace dk {
namespace {

inline std::int32_t& view_pixel_x() noexcept { return ::dk::view_pixel_origin.x; }
inline std::int32_t& view_pixel_y() noexcept { return ::dk::view_pixel_origin.y; }
inline std::int32_t& view_x() noexcept { return ::dk::view_tile_coordinates.x; }
inline std::int32_t& view_y() noexcept { return ::dk::view_tile_coordinates.y; }
inline std::uint32_t& view_x_offset() noexcept { return reinterpret_cast<std::uint32_t&>(::dk::view_subtile_offset.x); }
inline std::uint32_t& view_y_offset() noexcept { return reinterpret_cast<std::uint32_t&>(::dk::view_subtile_offset.y); }
std::int32_t view_tile_width_storage{};
inline auto& view_tile_width() noexcept { return view_tile_width_storage; }
std::int32_t view_tile_height_storage{};
inline auto& view_tile_height() noexcept { return view_tile_height_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& cached_view_x() noexcept {
    static std::int32_t value = original_data::cached_view_x_initial;
    return value;
}
inline auto& cached_view_right() noexcept {
    static std::int32_t value = original_data::cached_view_right_initial;
    return value;
}
#else
std::int32_t cached_view_x_storage = original_data::cached_view_x_initial;
inline auto& cached_view_x() noexcept { return cached_view_x_storage; }
std::int32_t cached_view_right_storage = original_data::cached_view_right_initial;
inline auto& cached_view_right() noexcept { return cached_view_right_storage; }
#endif
std::int32_t cached_view_y_storage{};
inline auto& cached_view_y() noexcept { return cached_view_y_storage; }
std::int32_t cached_view_bottom_storage{};
inline auto& cached_view_bottom() noexcept { return cached_view_bottom_storage; }
int redraw_cursor_storage{};
inline auto& redraw_cursor() noexcept { return redraw_cursor_storage; }
std::int32_t view_ready_storage{};
inline auto& view_ready() noexcept { return view_ready_storage; }
inline auto& view_redraw() noexcept { return map_redraw_pending; }
std::int32_t animation_cursor_storage{};
inline auto& animation_cursor() noexcept { return animation_cursor_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& animation_count() noexcept {
    static std::int32_t value = original_data::map_animation_count_initial;
    return value;
}
inline auto& animation_delay() noexcept {
    static std::int32_t value = original_data::map_animation_delay_initial;
    return value;
}
inline auto& animation_enabled() noexcept {
    static std::int32_t value = original_data::map_animation_enabled_initial;
    return value;
}
#else
std::int32_t animation_count_storage = original_data::map_animation_count_initial;
inline auto& animation_count() noexcept { return animation_count_storage; }
std::int32_t animation_delay_storage = original_data::map_animation_delay_initial;
inline auto& animation_delay() noexcept { return animation_delay_storage; }
std::int32_t animation_enabled_storage = original_data::map_animation_enabled_initial;
inline auto& animation_enabled() noexcept { return animation_enabled_storage; }
#endif
inline std::int32_t& visible_team() noexcept { return ::dk::g_viewing_team; }
inline auto& fog_setting() noexcept { return ::dk::game_rule_flags[0]; }
inline auto& shroud_setting() noexcept { return ::dk::game_rule_flags[1]; }
int viewport_pixel_w = 448;
int viewport_pixel_h = 448;
int cache_cols = 20;
int cache_rows = 20;
std::vector<std::uint8_t> tile_cache_vec(400, 0x80);
std::vector<std::int32_t> tile_anim_slots_vec(400, -1);
std::vector<std::int32_t> anim_order_vec(400);
std::uint32_t mapsetup_state_storage[5]{};
inline auto& mapsetup_state() noexcept { return mapsetup_state_storage; }
MAP_ANIMATION animations_storage[80]{};
inline auto& animations() noexcept { return animations_storage; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }


template<class... Args>
void map_error(int severity, const char* file, int line, const char* message, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(severity, message, args...);
}

std::int32_t add(std::int32_t a, std::int32_t b) {
    return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

void invalidate_tile(std::int32_t index) {
    tile_cache_vec[index] = 0x80;
    if (index >= 0 && index < 400) ::dk::map_tile_cache[index] = 0x80;
}

bool tile_visible(int x, int y) {
    return Fog_Visible(x, y, visible_team()) != 0;
}

void reset_animation_tables() {
    std::ranges::fill(tile_anim_slots_vec, -1);
    animation_count() = std::clamp(Tile_AnimationsOnScreen(), 0, 80);
    animation_delay() = std::max(1, Tile_AnimationDelay());
}

void rebuild_animation_order() {
    const int cache_count = cache_cols * cache_rows;
    anim_order_vec.resize(cache_count);
    if (cache_count == 400) {
        // Keep the original animation order for the default terrain ring.
        int entries = 0;
        unsigned state = 1;
        do {
            if (state < 400) anim_order_vec[entries++] = static_cast<int>(state);
            state = (state ^ ((state & 1U) ? 0x480U : 0U)) >> 1U;
        } while (state != 1);
        anim_order_vec[entries] = 0;
    } else {
        std::iota(anim_order_vec.begin(), anim_order_vec.end(), 0);
        std::mt19937 random(1);
        std::shuffle(anim_order_vec.begin(), anim_order_vec.end(), random);
    }
}

void start_animations() {
    reset_animation_tables();
    animation_enabled() = 1;
    for (std::int32_t i = 0; i < animation_count(); ++i) {
        auto& entry = animations()[i];
        entry.tile = anim_order_vec[animation_cursor()];
        animation_cursor() = add(animation_cursor(), 1);
        entry.frame = 0;
        entry.countdown = static_cast<std::uint8_t>(animation_delay() + Random_NonSync(8));
        tile_anim_slots_vec[entry.tile] = i;
        if (animation_cursor() == cache_cols * cache_rows) animation_cursor() = 0;
    }
}

MAPCELL* map_cell(std::int32_t x, std::int32_t y, const char* file, std::int32_t line) {
    return Line_GetElement(x, y, file, line);
}

bool in_bounds(std::int32_t x, std::int32_t y) {
    return x >= 0 && x < map_width() && y >= 0 && y < map_height();
}

bool has_effect(const MAPCELL& cell) {
    return (cell.tile_variants & 15U) == 0 || (cell.height_word & 0x3E0U) != 0x3E0U;
}

void recompute_effect_run(std::int32_t x, std::int32_t y, std::uint32_t effects) {
    const auto first = std::max(0, std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(x) - 7U));
    const auto shift = (static_cast<std::uint32_t>(x) - static_cast<std::uint32_t>(first)) & 31U;
    auto mask = static_cast<std::uint8_t>(1U << shift);
    auto value = static_cast<std::uint8_t>(effects << shift);
    auto* cell = map_cell(first, y, original_data::str_005D3E84, 0x7F);
    for (auto i = first; i <= x; ++i, ++cell, mask >>= 1U, value >>= 1U) {
        cell->effect_run = static_cast<std::uint8_t>((cell->effect_run & ~mask) | value);
    }
}

void set_variation(std::int32_t x, std::int32_t y, std::uint32_t value, unsigned shift,
                   std::uint16_t mask, const char* file, std::int32_t line) {
    if (!in_bounds(x, y)) return;
    auto* cell = map_cell(x, y, file, line);
    cell->tile_variants = static_cast<std::uint16_t>((cell->tile_variants & ~mask) | ((value << shift) & mask));
}

template<class Recompute>
void set_texture(int x, int y, std::uint32_t texture, Recompute recompute) {
    if (!in_bounds(x, y)) return;
    auto& cell = *map_cell(x, y, original_data::str_005D3EC4, 0xA7);
    const auto before = has_effect(cell);
    cell.tile_variants = static_cast<std::uint16_t>((cell.tile_variants & ~15U) | (texture & 15U));
    const auto after = has_effect(cell);
    if (before != after) recompute(x, y, after);
}

struct TileDiagnostic {
    const char* file;
    std::int32_t line;
};

std::uint32_t tile_id(std::int32_t x, std::int32_t y, std::uint16_t MAPCELL::*variants,
                      const TileDiagnostic (&sites)[4]) {
    if (!in_bounds(x, y)) return 0;
    const auto next_x = x + (x + 1 < map_width());
    const auto next_y = y + (y + 1 < map_height());
    const auto first = map_cell(x, y, sites[0].file, sites[0].line)->*variants;
    const auto second = map_cell(next_x, y, sites[1].file, sites[1].line)->*variants;
    const auto third = map_cell(next_x, next_y, sites[2].file, sites[2].line)->*variants;
    const auto fourth = map_cell(x, next_y, sites[3].file, sites[3].line)->*variants;
    return ((first & 0xFF0U) << 12U) | (first & 15U) | ((second & 15U) << 4U) |
           ((third & 15U) << 8U) | ((fourth & 15U) << 12U);
}

std::int32_t view_coordinate(std::uint32_t pixel, std::int32_t origin,
                             std::int32_t dimension, std::int32_t scale) {
    const auto scaled = std::bit_cast<std::int32_t>(pixel * static_cast<std::uint32_t>(scale));
    return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(origin) +
                                      static_cast<std::uint32_t>(scaled / dimension));
}

void scroll(std::int32_t x, std::int32_t y, std::uint32_t view_w, std::uint32_t view_h, bool redraw) {
    const auto limit = [](int size, std::uint32_t view, int requested) {
        const auto max = std::max<std::int64_t>(0, static_cast<std::int64_t>(size) * 24 - view);
        return static_cast<int>(std::clamp<std::int64_t>(requested, 0, max));
    };
    const auto pixel_x = limit(map_width(), view_w, x);
    const auto pixel_y = limit(map_height(), view_h, y);
    view_pixel_x() = pixel_x;
    view_pixel_y() = pixel_y;
    view_x() = pixel_x / 24;
    view_x_offset() = static_cast<std::uint32_t>(pixel_x % 24);
    view_y() = pixel_y / 24;
    if (redraw) view_redraw() = 1;
    view_y_offset() = static_cast<std::uint32_t>(pixel_y % 24);
}

} // namespace

void Map_SetEffects(std::int32_t x, std::int32_t y, std::uint32_t effects) {
    if (!in_bounds(x, y)) return;
    auto& cell = *map_cell(x, y, original_data::str_005D3EA4, 0x91);
    const auto before = has_effect(cell);
    cell.height_word = static_cast<std::uint16_t>((cell.height_word & ~0x3E0U) | ((effects << 5U) & 0x3E0U));
    const auto after = has_effect(cell);
    if (before != after) recompute_effect_run(x, y, after);
}

void Map_SetTileTexture(std::int32_t x, std::int32_t y, std::uint32_t texture) {
    set_texture(x, y, texture, recompute_effect_run);
}

void Map_RecomputeEffBitsRuns(std::int32_t x, std::int32_t y, std::uint32_t effects) {
    recompute_effect_run(x, y, effects);
}

std::uint32_t Map_TileId(std::int32_t x, std::int32_t y) {
    constexpr TileDiagnostic sites[]{
        {original_data::str_005D3F44, 0x109}, {original_data::str_005D3F64, 0x110}, {original_data::str_005D3F84, 0x114}, {original_data::str_005D3FA4, 0x118}
    };
    return tile_id(x, y, &MAPCELL::tile_variants, sites);
}

std::uint32_t Map_SeenTileId(std::int32_t x, std::int32_t y) {
    constexpr TileDiagnostic sites[]{
        {original_data::str_005D3FC4, 0x130}, {original_data::str_005D3FE4, 0x137}, {original_data::str_005D4004, 0x13B}, {original_data::str_005D4024, 0x13F}
    };
    return tile_id(x, y, &MAPCELL::seen_tile_variants, sites);
}

void Map_TurnAnimationsOff() {
    reset_animation_tables();
    animation_enabled() = 0;
}

void Map_TurnAnimationsOn() {
    start_animations();
}

void Map_SetTileMaskVariation(std::int32_t x, std::int32_t y, std::uint32_t variation) {
    set_variation(x, y, variation, 4, 0x30, original_data::str_005D3EE4, 0xB9);
}

void Map_SetTileTextureVariation(std::int32_t x, std::int32_t y, std::uint32_t variation) {
    set_variation(x, y, variation, 6, 0x1C0, original_data::str_005D3F04, 0xC5);
}

void Map_SetTileId(std::int32_t x, std::int32_t y, std::uint32_t tile) {
    if (!in_bounds(x, y)) return;
    const auto next_x = x + (x + 1 < map_width());
    const auto next_y = y + (y + 1 < map_height());
    auto& cell = *map_cell(x, y, original_data::str_005D3F24, 0xD7);
    cell.tile_variants = static_cast<std::uint16_t>((cell.tile_variants & ~0xFF0U) | ((tile >> 12U) & 0xFF0U));
    set_texture(x, y, tile, recompute_effect_run);
    if (next_x > x) {
        set_texture(next_x, y, tile >> 4U, recompute_effect_run);
        if (next_y > y) set_texture(next_x, next_y, tile >> 8U, recompute_effect_run);
    }
    if (next_y > y) set_texture(x, next_y, tile >> 12U, Map_RecomputeEffBitsRuns);
}

std::int32_t Map_ViewTileXSize() {
    return view_tile_width();
}

std::int32_t Map_ViewTileYSize() {
    return view_tile_height();
}

void Map_SetViewportSize(int view_w, int view_h) {
    viewport_pixel_w = std::max(448, view_w);
    viewport_pixel_h = std::max(448, view_h);
    cache_cols = (viewport_pixel_w + 23) / 24 + 1;
    cache_rows = (viewport_pixel_h + 23) / 24 + 1;
    const int cache_count = cache_cols * cache_rows;
    Display_ResizeTerrainBuffer(cache_cols * 24, cache_rows * 24);
    tile_cache_vec.assign(cache_count, 0x80);
    tile_anim_slots_vec.assign(cache_count, -1);
    rebuild_animation_order();
    cached_view_x() = -1;
    cached_view_right() = -1;
    cached_view_y() = 0;
    cached_view_bottom() = 0;
    redraw_cursor() = 0;
    animation_cursor() = 0;
    view_tile_width() = 0;
    view_tile_height() = 0;
    view_ready() = 0;
    view_redraw() = 1;
    if (animation_enabled()) start_animations();
    if (map_width() > 0 && map_height() > 0) Map_ScrollTo(view_pixel_x(), view_pixel_y());
}

int Map_ViewPixelXSize() noexcept { return viewport_pixel_w; }
int Map_ViewPixelYSize() noexcept { return viewport_pixel_h; }

std::int32_t Map_OnScreen(std::int32_t x, std::int32_t y) {
    return x >= view_x() && x <= add(view_x(), cache_cols) &&
           y >= view_y() && y <= add(view_y(), cache_rows);
}

std::int32_t Map_GetMap(const char* filename) {
    void* allocation = nullptr;
    bool recompute_shades = true;
    if (mapsetup_state()[0]) {
        map_width() = std::bit_cast<int>(mapsetup_state()[1]);
        map_height() = std::bit_cast<int>(mapsetup_state()[2]);
    } else {
        auto* stream = ::dk::FOPEN(filename, original_data::str_005D4070);
        if (!stream) map_error(0, original_data::str_005D4074, 0x257, original_data::str_005D4094, filename);
        const auto read = &std::fread;
        const auto read_word = [&]() {
            int word = 0;
            read(&word, 4, 1, static_cast<std::FILE*>(stream));
            return word;
        };
        if (read_word() != 0x5F50414D) map_error(4, original_data::str_005D40AC, 0x25E, original_data::str_005D40CC, filename);
        const auto version = read_word();
        if (version > 0x300) map_error(4, original_data::str_005D40E8, 0x265, original_data::str_005D4108, filename);
        const auto width = read_word();
        const auto height = read_word();
        if (width <= 0 || height <= 0) map_error(4, original_data::str_005D4128, 0x26F, original_data::str_005D4148, filename);
        map_width() = width;
        map_height() = height;
        const auto count = static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
        if (version == 0x200 || version == 0x210) {
            const auto old = version == 0x200;
            void* legacy = dk_calloc(count, 7);
            if (!legacy) {
                if (old) map_error(3, original_data::str_005D4168, 0x27F, original_data::str_005D4188);
                else map_error(3, original_data::str_005D4204, 0x2A7, original_data::str_005D4224);
            }
            if (read(legacy, 7, count, static_cast<std::FILE*>(stream)) != count) {
                if (old) map_error(4, original_data::str_005D4198, 0x284, original_data::str_005D41B8, filename);
                else map_error(4, original_data::str_005D4234, 0x2AC, original_data::str_005D4254, filename);
            }
            allocation = dk_calloc(count, 6);
            if (!allocation) {
                if (old) map_error(3, original_data::str_005D41D8, 0x289, original_data::str_005D41F8);
                else map_error(3, original_data::str_005D4274, 0x2B1, original_data::str_005D4294);
            }
            auto* cells = static_cast<MAP_DISK_CELL*>(allocation);
            const auto* bytes = static_cast<const std::uint8_t*>(legacy);
            for (std::uint32_t i = 0; i < count; ++i, bytes += 7) {
                std::uint32_t packed;
                std::memcpy(&packed, bytes, sizeof packed);
                const auto variants = old ? ((packed >> 8U) & 0xFF0U) : ((packed >> 12U) & 0xFF0U);
                cells[i] = {static_cast<std::uint16_t>(variants | (packed & (old ? 7U : 15U))), bytes[4], 0, 0};
            }
            dk_free(&legacy);
        } else if (version == 0x300) {
            recompute_shades = read_word() != 2;
            allocation = dk_calloc(count, 6);
            if (!allocation) map_error(3, original_data::str_005D42A0, 0x2D3, original_data::str_005D42C0);
            if (read(allocation, 6, count, static_cast<std::FILE*>(stream)) != count) {
                map_error(4, original_data::str_005D42CC, 0x2D8, original_data::str_005D42EC, filename);
            }
        } else {
            map_error(4, original_data::str_005D430C, 0x2DF, original_data::str_005D432C, filename);
        }
        std::fclose(static_cast<std::FILE*>(stream));
    }

    Line_Init();
    Pathsrch_Reset();
    if (mapsetup_state()[0]) {
        const auto random = &std::rand;
        const auto altitude = mapsetup_state()[3] & 31U;
        for (int y = 0; y < map_height(); ++y) {
            for (int x = 0; x < map_width(); ++x) {
                auto& cell = *map_cell(x, y, original_data::str_005D4350, 0x2F1);
                cell.height_word = static_cast<std::uint16_t>((cell.height_word & ~0x7C1FU) |
                                                              altitude | (altitude << 10U));
                cell.tile_variants = static_cast<std::uint16_t>((cell.tile_variants & 0x0FF0U) |
                                                                 (mapsetup_state()[4] & 15U));
                cell.tile_variants = static_cast<std::uint16_t>((cell.tile_variants & ~0x30U) |
                                                                 ((random() & 3) << 4));
                cell.tile_variants = static_cast<std::uint16_t>((cell.tile_variants & ~0x0FC0U) |
                                                                 ((random() & 7) << 6));
                cell.height_word |= 0x3E0U;
            }
        }
    } else {
        const auto* disk = static_cast<const MAP_DISK_CELL*>(allocation);
        for (int y = 0; y < map_height(); ++y) {
            for (int x = 0; x < map_width(); ++x, ++disk) {
                const auto altitude = disk->altitude & 31U;
                auto& cell = *map_cell(x, y, original_data::str_005D4370, 0x30C);
                cell.height_word = static_cast<std::uint16_t>((cell.height_word & ~0x7C1FU) |
                                                              altitude | (altitude << 10U) | 0x3E0U);
                cell.tile_variants = disk->tile_variants & 0xFFFU;
                cell.terrain_flags = disk->terrain_flags;
                cell.shade_flags = disk->shade_flags;
            }
        }
    }
    if (allocation) dk_free(&allocation);
    for (int y = 0; y < map_height(); ++y) {
        for (int x = 0; x < map_width(); ++x) {
            auto& cell = *map_cell(x, y, original_data::str_005D4390, 0x323);
            cell.seen_tile_variants = cell.tile_variants;
        }
    }
    for (int y = 0; y < map_height(); ++y) {
        std::uint8_t run = 255U;
        for (int x = map_width() - 1; x >= 0; --x) {
            auto& cell = *map_cell(x, y, original_data::str_005D3E64, 0x65);
            run = static_cast<std::uint8_t>((run << 1U) | static_cast<int>(has_effect(cell)));
            cell.effect_run = run;
        }
    }
    Terrain_Init(map_width(), map_height());
    Terrain_Tighten();
    if (recompute_shades) {
        Terrain_AltitudeChanged(0, 0, map_width(), map_height(), nullptr, nullptr, nullptr, nullptr);
    }

    rebuild_animation_order();
    redraw_cursor() = 0;
    start_animations();
    Map_ForceRedrawNextDisplay();
    Mapgrid_Init();
    char path[260]{};
    Utils_MakeFN(path, ::dk::tactics_save_state.media_directory, original_data::str_005D43C4, original_data::str_005D43C0,
                 original_data::str_005D43B4, original_data::str_005D43B0);
    Fog_Init(3, path, shroud_setting() < 1, fog_setting() < 1);
    mapsetup_state()[0] = 0;
    return 1;
}

std::int32_t Map_SaveMap(const char* filename) {
    const auto report = &::dk::_error;
    auto* stream = ::dk::FOPEN(filename, original_data::str_005D43C8);
    if (!stream) {
        error_file() = original_data::str_005D43CC;
        error_line() = 0x357;
        report(1, original_data::str_005D43EC, filename, ::_errno());
    }
    const auto width = map_width();
    const auto height = map_height();
    const std::uint32_t words[]{0x5F50414DU, 0x300U, static_cast<std::uint32_t>(width),
                                static_cast<std::uint32_t>(height), 2U};
    const auto write = &std::fwrite;
    for (const auto& word : words) write(&word, 4, 1, static_cast<std::FILE*>(stream));
    const auto bytes = static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height) *
                       static_cast<std::uint32_t>(sizeof(MAP_DISK_CELL));
    void* allocation = dk_malloc(bytes);
    if (!allocation) {
        error_file() = original_data::str_005D4400;
        error_line() = 0x367;
        report(3, original_data::str_005D4420);
    }
    auto* out = static_cast<MAP_DISK_CELL*>(allocation);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto* cell = map_cell(x, y, original_data::str_005D442C, 0x36F);
            *out++ = {cell->tile_variants, static_cast<std::uint8_t>((cell->height_word >> 10U) & 31U),
                      cell->terrain_flags, cell->shade_flags};
        }
    }
    write(allocation, bytes, 1, static_cast<std::FILE*>(stream));
    dk_free(&allocation);
    std::fclose(static_cast<std::FILE*>(stream));
    Terrain_Tighten();
    return 1;
}

void Map_ForceRedrawNextDisplay() {
    std::ranges::fill(tile_cache_vec, std::uint8_t{0x80});
    std::ranges::fill(::dk::map_tile_cache, std::uint8_t{0x80});
    view_ready() = 0;
    view_redraw() = 1;
}

void Map_ScrollTo(std::int32_t x, std::int32_t y) {
    scroll(x, y, viewport_pixel_w, viewport_pixel_h, false);
}

void Map_ScrollToZoom(std::int32_t x, std::int32_t y, std::int32_t zoom) {
    const auto span = static_cast<std::uint32_t>(zoom) * 19U * 24U;
    scroll(x, y, span, span, false);
}

void Map_ScrollBy(std::int32_t x, std::int32_t y) {
    scroll(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(view_pixel_x()) + x),
           std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(view_pixel_y()) + y),
           viewport_pixel_w, viewport_pixel_h, false);
}

void Map_JumpScroll(std::int32_t x, std::int32_t y) {
    scroll(x, y, viewport_pixel_w, viewport_pixel_h, true);
}

std::int32_t Map_ReadyToDraw() {
    return view_ready();
}

void Map_DisplayMapView() {
    const int cache_count = cache_cols * cache_rows;
    if (animation_enabled()) {
        for (int i = 0; i < animation_count(); ++i) {
            auto& animation = animations()[i];
            if (--animation.countdown != 0) continue;
            ++animation.frame;
            animation.countdown = static_cast<std::uint8_t>(animation_delay());
            if (animation.frame != 8) continue;
            Map_DoneAnim(i);
            const auto cursor = animation_cursor();
            animation_cursor() = add(cursor, 1);
            animation.tile = anim_order_vec[cursor];
            animation.frame = 0;
            animation.countdown = static_cast<std::uint8_t>(Random_NonSync(8) + animation_delay());
            tile_anim_slots_vec[animation.tile] = i;
            if (animation_cursor() == cache_count) animation_cursor() = 0;
        }
    }

    const auto abs_delta = [](int first, int second) {
        const auto delta = static_cast<unsigned>(first) - static_cast<unsigned>(second);
        return std::bit_cast<int>(delta) < 0 ? 0U - delta : delta;
    };
    const auto delta = abs_delta(view_x(), cached_view_x()) + abs_delta(view_y(), cached_view_y());
    const auto mip = view_redraw() ? 0 : std::clamp(std::bit_width(delta) - 2, 0, 2);
    Map_MakeMapView(view_x(), view_y(), static_cast<std::uint32_t>(mip));
    if (!view_ready()) return;
    view_redraw() = 0;

    const int redraw_budget = std::max(80, cache_count / 5);
    for (int visited = 0, redrawn = 0; visited < cache_count && redrawn < redraw_budget; ++visited) {
        const auto tile = anim_order_vec[redraw_cursor()];
        const auto dx = tile % cache_cols;
        const auto dy = tile / cache_cols;
        const auto x = add(cached_view_x(), dx);
        const auto y = add(cached_view_y(), dy);
        const auto col = x % cache_cols;
        const auto row = y % cache_rows;
        if (dx < view_tile_width() && dy < view_tile_height() &&
            (tile_cache_vec[row * cache_cols + col] & 0x7FU)) {
            Map_DrawTile(x, y, col, row, 0);
            ++redrawn;
        }
        if (++redraw_cursor() >= cache_count) redraw_cursor() = 0;
    }

    const int draw_w = std::clamp(map_width() * 24 - view_pixel_x(), 0, viewport_pixel_w);
    const int draw_h = std::clamp(map_height() * 24 - view_pixel_y(), 0, viewport_pixel_h);
    auto* buffer = Backbuf_GetBackbuffer();
    if (draw_w < viewport_pixel_w) {
        Graph_BmpFilledBox(buffer, map_clip_rectangle, map_dirty_grid,
                           draw_w, 32, viewport_pixel_w - draw_w, viewport_pixel_h, 0);
    }
    if (draw_h < viewport_pixel_h && draw_w > 0) {
        Graph_BmpFilledBox(buffer, map_clip_rectangle, map_dirty_grid,
                           0, 32 + draw_h, draw_w, viewport_pixel_h - draw_h, 0);
    }

    const int buf_w = cache_cols * 24;
    const int buf_h = cache_rows * 24;
    const int source_x = (view_x() % cache_cols) * 24 + static_cast<int>(view_x_offset());
    const int source_y = (view_y() % cache_rows) * 24 + static_cast<int>(view_y_offset());
    const int width = std::min(draw_w, buf_w - source_x);
    const int height = std::min(draw_h, buf_h - source_y);
    const int wrap_width = draw_w - width;
    const int wrap_height = draw_h - height;
    const auto copy = [buffer](int x, int y, int from_x, int from_y, int w, int h) {
        Graph_BmpCopy(buffer, map_clip_rectangle, map_dirty_grid, x, y,
                      &map_terrain_buffer, from_x, from_y, w, h);
    };
    if (width > 0 && height > 0) copy(0, 32, source_x, source_y, width, height);
    if (wrap_width > 0 && height > 0) copy(width, 32, 0, source_y, wrap_width, height);
    if (width > 0 && wrap_height > 0) copy(0, height + 32, source_x, 0, width, wrap_height);
    if (wrap_width > 0 && wrap_height > 0) copy(width, height + 32, 0, 0, wrap_width, wrap_height);
}

void Map_MouseViewConvert(std::int32_t x, std::int32_t y, std::int32_t* tile_x,
                                    std::int32_t* tile_y, std::int32_t width, std::int32_t height,
                                    std::int32_t scale) {
    *tile_x = view_coordinate(view_x_offset() + static_cast<std::uint32_t>(x), view_x(), width, scale);
    *tile_y = view_coordinate(view_y_offset() + static_cast<std::uint32_t>(y) - 32U, view_y(), height, scale);
}

std::int32_t Map_ValidLocation(std::int32_t x, std::int32_t y) {
    return x > 0 && y > 0 && x < map_width() && y < map_height();
}

void Map_DoneAnim(std::int32_t index) {
    const auto tile = animations()[index].tile;
    if (cached_view_x() >= 0) {
        const auto dx = (tile % cache_cols - cached_view_x() % cache_cols + cache_cols) % cache_cols;
        const auto dy = (tile / cache_cols - cached_view_y() % cache_rows + cache_rows) % cache_rows;
        const auto x = cached_view_x() + dx;
        const auto y = cached_view_y() + dy;
        if (dx < view_tile_width() && dy < view_tile_height() &&
            in_bounds(x, y) && !(Map_TileId(x, y) & 0xFFFFU)) invalidate_tile(tile);
    }
    tile_anim_slots_vec[tile] = -1;
}

std::uint32_t Map_DrawTile(std::int32_t x, std::int32_t y, std::int32_t column,
                                     std::int32_t row, std::uint32_t mip) {
    const auto visible = tile_visible(x, y);
    const auto index = column + row * cache_cols;
    const auto slot = tile_anim_slots_vec[index];
    const auto frame = slot == -1 ? 0U : static_cast<std::uint32_t>(animations()[slot].frame);
    auto tile = visible ? Map_TileId(x, y) : Map_SeenTileId(x, y);
    tile = (tile & ~0xE00000U) | ((frame & 7U) << 21U);
    auto& bitmap = map_scratch_bitmap;
    const auto result = Tile_Pixmap(&bitmap, mip, tile);
    tile_cache_vec[index] = static_cast<std::uint8_t>(result == 4 ? 0 : result);
    Terrain_ShadeTile(x, y, bitmap.pixels);
    ::dk::Graph_BmpCopy(&map_terrain_buffer, 0,
                              0, column * 24, row * 24, &bitmap, 0, 0, bitmap.width, bitmap.height);
    return result;
}

void Map_MakeMapView(int x, int y, std::uint32_t mip) {
    const int cache_count = cache_cols * cache_rows;
    const int budget = original_data::map_draw_costs[0] * std::max(80, cache_count / 5);
    const int visible_cols = std::min(map_width(), (viewport_pixel_w + 23) / 24);
    const int visible_rows = std::min(map_height(), (viewport_pixel_h + 23) / 24);
    x = std::clamp(x, 0, std::max(0, map_width() - visible_cols));
    y = std::clamp(y, 0, std::max(0, map_height() - visible_rows));
    const int width = std::min(map_width() - x, std::min(cache_cols, visible_cols + 1));
    const int height = std::min(map_height() - y, std::min(cache_rows, visible_rows + 1));
    const auto right = x + width;
    const auto bottom = y + height;
    auto* cache = tile_cache_vec.data();
    view_ready() = 1;
    for (auto ty = y; ty < bottom; ++ty) {
        const auto row = ty % cache_rows;
        for (auto tx = x; tx < right; ++tx) {
            const auto col = tx % cache_cols;
            const auto index = row * cache_cols + col;
            if (ty < cached_view_y() || ty >= cached_view_bottom() ||
                tx < cached_view_x() || tx >= cached_view_right()) {
                cache[index] = static_cast<std::uint8_t>(mip | 0x80U);
            }
            if (cache[index] & 0x80U) view_ready() = 0;
            if (tile_anim_slots_vec[index] != -1 && !(Map_TileId(tx, ty) & 0xFFFFU)) {
                invalidate_tile(index);
                view_ready() = 0;
            }
            auto& cell = *map_cell(tx, ty, original_data::str_005D444C, 0x3C9);
            if (cell.tile_variants != cell.seen_tile_variants && tile_visible(tx, ty)) {
                cell.seen_tile_variants = cell.tile_variants;
                const auto prev_row = ty > y ? (row + cache_rows - 1) % cache_rows : row;
                const auto prev_col = tx > x ? (col + cache_cols - 1) % cache_cols : col;
                invalidate_tile(prev_row * cache_cols + prev_col);
                invalidate_tile(prev_row * cache_cols + col);
                invalidate_tile(row * cache_cols + prev_col);
                invalidate_tile(index);
                view_ready() = 0;
            }
        }
    }
    if (!view_ready()) {
        int spent = 0;
        for (auto ty = y; ty < bottom; ++ty) {
            const auto row = ty % cache_rows;
            for (auto tx = x; tx < right; ++tx) {
                const auto col = tx % cache_cols;
                const auto flags = cache[row * cache_cols + col];
                if (!(flags & 0x80U)) continue;
                const auto result = Map_DrawTile(tx, ty, col, row, flags & 0x7FU);
                spent = add(spent, original_data::map_draw_costs[result]);
                if (spent > budget) break;
            }
            if (spent > budget) break;
        }
        if (spent <= budget) view_ready() = 1;
    }
    view_tile_width() = width;
    view_tile_height() = height;
    cached_view_x() = x;
    cached_view_right() = right;
    cached_view_y() = y;
    cached_view_bottom() = bottom;
}

void Map_DirtyArea(std::int32_t left, std::int32_t top, std::int32_t right, std::int32_t bottom) {
    left = std::max(left, view_x());
    right = std::min({right, view_x() + cache_cols - 1, map_width() - 1});
    top = std::max(top, view_y());
    bottom = std::min({bottom, view_y() + cache_rows - 1, map_height() - 1});
    for (auto y = top; y <= bottom; ++y) {
        for (auto x = left; x <= right; ++x) invalidate_tile(y % cache_rows * cache_cols + x % cache_cols);
    }
}

std::int32_t Map_FindBlock(void* stream, std::uint32_t tag, std::uint32_t version) {
    const auto seek = &std::fseek;
    const auto read = &std::fread;
    seek(static_cast<std::FILE*>(stream), 0, 0);
    const auto read_word = [&]() {
        std::uint32_t value = 0;
        read(&value, sizeof(value), 1, static_cast<std::FILE*>(stream));
        return value;
    };
    if (read_word() != 0x5F50414DU) return 0;
    const auto format = read_word();
    const auto width = read_word();
    const auto height = read_word();
    std::uint32_t cell_bytes;
    if (format == 0x200 || format == 0x210) {
        cell_bytes = 7;
    } else if (format == 0x300) {
        read_word();
        cell_bytes = 6;
    } else {
        return 0;
    }
    seek(static_cast<std::FILE*>(stream), std::bit_cast<std::int32_t>(cell_bytes * width * height), 1);
    std::uint32_t block[3]{};
    while (read(block, 1, sizeof(block), static_cast<std::FILE*>(stream))) {
        if (block[0] == tag && block[1] == version) return 1;
        seek(static_cast<std::FILE*>(stream), std::bit_cast<std::int32_t>(block[2]), 1);
    }
    return 0;
}

void Mapsetup_Init() {
    std::ranges::fill(mapsetup_state(), 0U);
}

void Mapsetup_Create(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    mapsetup_state()[1] = a;
    mapsetup_state()[2] = b;
    mapsetup_state()[0] = 1;
    mapsetup_state()[3] = c;
    mapsetup_state()[4] = d;
}

} // namespace dk
