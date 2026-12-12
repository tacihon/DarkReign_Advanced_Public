#include "fog.h"
#include "adv_settings.h"
#include "video.h"
#include "save_archive.h"
#include "dk_data.h"
#ifdef _WIN32
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif
#include "debug.h"
#include "error.h"
#include "team.h"
#include "tlog.h"
#include "unitid.h"

#include "backbuf.h"
#include "dk_globals.h"
#include "dk_numeric.h"
#include "graph.h"
#include "graph_blit.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "seemap.h"
#include "unitmisc.h"
#include "timer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <vector>

namespace dk {
namespace {

using FogRows = std::uint16_t**;
auto& low_rows() noexcept { return low_fog_grids; }
auto& high_rows() noexcept { return high_fog_grids; }
std::uint8_t debug_hide_storage{};
inline auto& debug_hide() noexcept { return debug_hide_storage; }
std::uint8_t initialized_storage{};
inline auto& initialized() noexcept { return initialized_storage; }
auto& shroud_enabled() noexcept { return fog_shroud_enabled; }
inline auto& fog_enabled() noexcept { return fog_visibility_enabled; }
int descriptor_count_storage{};
inline auto& descriptor_count() noexcept { return descriptor_count_storage; }
inline auto& palette() noexcept { return ::dk::active_shade_palette; }
std::int32_t slopes_storage[67 * 20]{};
inline auto& slopes() noexcept { return slopes_storage; }
inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }
inline int& view_x() noexcept { return ::dk::view_tile_coordinates.x; }
inline int& view_y() noexcept { return ::dk::view_tile_coordinates.y; }
inline int& view_x_offset() noexcept { return ::dk::view_subtile_offset.x; }
inline int& view_y_offset() noexcept { return ::dk::view_subtile_offset.y; }
inline auto& dirty_grid() noexcept { return ::dk::map_dirty_grid; }
inline auto& clip_rect() noexcept { return ::dk::map_clip_rectangle; }
inline int& viewing_team() noexcept { return ::dk::g_viewing_team; }
std::vector<std::uint8_t> corners_vec;
std::vector<std::uint8_t> tile_codes_vec;
std::vector<std::uint8_t> fog_scanlines_vec;
struct forward_rays_array_layout { FOG_RAY values[400]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& forward_rays() noexcept {
    static auto value = std::bit_cast<forward_rays_array_layout>(original_data::fog_forward_rays_initial);
    return value.values;
}
#else
auto forward_rays_storage = std::bit_cast<forward_rays_array_layout>(original_data::fog_forward_rays_initial);
inline auto& forward_rays() noexcept { return forward_rays_storage.values; }
#endif
struct reverse_rays_array_layout { FOG_RAY values[400]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& reverse_rays() noexcept {
    static auto value = std::bit_cast<reverse_rays_array_layout>(original_data::fog_reverse_rays_initial);
    return value.values;
}
#else
auto reverse_rays_storage = std::bit_cast<reverse_rays_array_layout>(original_data::fog_reverse_rays_initial);
inline auto& reverse_rays() noexcept { return reverse_rays_storage.values; }
#endif
struct forward_steps_array_layout { std::uint16_t values[2265]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& forward_steps() noexcept {
    static auto value = std::bit_cast<forward_steps_array_layout>(original_data::fog_forward_steps_initial);
    return value.values;
}
#else
auto forward_steps_storage = std::bit_cast<forward_steps_array_layout>(original_data::fog_forward_steps_initial);
inline auto& forward_steps() noexcept { return forward_steps_storage.values; }
#endif
struct reverse_steps_array_layout { std::uint16_t values[2001]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& reverse_steps() noexcept {
    static auto value = std::bit_cast<reverse_steps_array_layout>(original_data::fog_reverse_steps_initial);
    return value.values;
}
#else
auto reverse_steps_storage = std::bit_cast<reverse_steps_array_layout>(original_data::fog_reverse_steps_initial);
inline auto& reverse_steps() noexcept { return reverse_steps_storage.values; }
#endif

struct FogDescriptor {
    void* allocation;
    const std::uint8_t* end[80];
};
FogDescriptor descriptor_storage{};
inline auto& descriptor() noexcept { return descriptor_storage; }


void assume(int line, const char* file, const char* condition) {
    ::dk::Debug_Assert(line, file, condition);
}

void load_descriptor(const char* filename) {
    const auto error = [filename](int severity, const char* file, int line, const char* message) {
        error_file() = file;
        error_line() = line;
        ::dk::_error(severity, message, filename);
    };
    const auto fd = ::dk::OPEN(filename, 0x8000);
    if (fd == -1) error(0, original_data::str_005CD930, 0x336, original_data::str_005CD950);
    const auto read = &::_read;
    char magic[4]{};
    if (read(fd, magic, sizeof(magic)) != 4 || std::memcmp(original_data::str_005CD964, magic, 4) != 0) {
        error(4, original_data::str_005CD96C, 0x33C, original_data::str_005CD98C);
    }
    int version = 0;
    if (read(fd, &version, sizeof(version)) != 4) error(4, original_data::str_005CD9A8, 0x342, original_data::str_005CD9C8);
    if (version != 0x101) {
        error(4, original_data::str_005CDAF4, 0x376, original_data::str_005CDB14);
    } else {
        int count = 0;
        if (read(fd, &count, sizeof(count)) != 4 || count < 0 || count > 1) {
            error(4, original_data::str_005CD9EC, 0x34F, original_data::str_005CDA0C);
        }
        descriptor_count() = count;
        for (int i = 0; i < count; ++i) {
            auto& info = (&descriptor())[i];
            std::uint32_t sizes[81]{};
            if (read(fd, sizes, sizeof(sizes)) != sizeof(sizes)) error(4, original_data::str_005CDA34, 0x35C, original_data::str_005CDA54);
            std::uint32_t size = 0;
            for (const auto part : sizes) size += part;
            info.allocation = dk_malloc(size);
            if (!info.allocation) assume(0x365, original_data::str_005CDA90, original_data::str_005CDA80);
            if (static_cast<std::uint32_t>(read(fd, info.allocation, size)) != size) {
                error(4, original_data::str_005CDAB0, 0x36A, original_data::str_005CDAD0);
            }
            auto address = reinterpret_cast<std::uintptr_t>(info.allocation);
            for (unsigned j = 0; j < 80; ++j) {
                address += sizes[j];
                info.end[j] = reinterpret_cast<const std::uint8_t*>(address);
            }
        }
    }
    ::_close(fd);
}

bool in_map(int x, int y) {
    return x >= 0 && x < map_width() && y >= 0 && y < map_height();
}

int terrain_height(int x, int y) {
    return in_map(x, y) ? Line_GetElement(x, y, original_data::str_005CD910, 0x90)->height_word & 31U : 0;
}

std::uint8_t fog_corner(std::uint16_t value) {
    if (value & 0x8000U) return value == 0x8000U ? 1 : 0;
    return value && fog_enabled() ? 0 : 2;
}

int add(int value, int offset) {
    return std::bit_cast<int>(static_cast<unsigned>(value) + static_cast<unsigned>(offset));
}

struct SweepBounds {
    int left;
    int top;
    int right;
    int bottom;
    int pitch;
    const std::uint8_t* pixels;
};

struct SweepAssert {
    int line;
    const char* file;
    const char* condition;
};

constexpr SweepAssert unit_slope_asserts[]{
    {0x5C9, original_data::str_005CE1B0, original_data::str_005CE190}, {0x600, original_data::str_005CE1F0, original_data::str_005CE1D0},
    {0x635, original_data::str_005CE230, original_data::str_005CE210}, {0x66A, original_data::str_005CE270, original_data::str_005CE250},
};
constexpr SweepAssert building_slope_asserts[]{
    {0x703, original_data::str_005CE320, original_data::str_005CE300}, {0x73A, original_data::str_005CE360, original_data::str_005CE340},
    {0x771, original_data::str_005CE3A0, original_data::str_005CE380}, {0x7A8, original_data::str_005CE3E0, original_data::str_005CE3C0},
};

void sweep(int x, int y, int radius, int altitude, SEEMAP* value, int owner, BUILDING* building,
           const SweepBounds* footprint) {
    radius = std::clamp(radius, 0, 19);
    const auto radius_squared = radius * radius;
    std::uint8_t* bits[2];
    std::uint8_t masks[2];
    for (int level = 0; level < 2; ++level) {
        bits[level] = Seemap_Bytemap(value->slots[level].map);
        masks[level] = value->slots[level].mask;
        if (!bits[level]) {
            constexpr SweepAssert checks[2][2]{
                {{0x599, original_data::str_005CE14C, original_data::str_005CE148}, {0x59E, original_data::str_005CE170, original_data::str_005CE16C}},
                {{0x6C8, original_data::str_005CE2BC, original_data::str_005CE2B8}, {0x6CD, original_data::str_005CE2E0, original_data::str_005CE2DC}},
            };
            const auto& check = checks[footprint != nullptr][level];
            assume(check.line, check.file, check.condition);
        }
    }
    constexpr auto minimum = std::numeric_limits<std::int32_t>::min();
    value->radius = minimum;
    const auto agrees = &::dk::Team_AgreedRelation;
    const auto valid = &::dk::UnitId_Valid;
    int teams = 0;
    for (int i = 0; i < 9; ++i) {
        if (agrees(i, owner, 4) || ::dk::teams()[i].shared_vision[owner] ||
            (building && valid(&building->team_units[i]))) {
            teams |= 1 << i;
        }
    }
    Mapgrid_ChangeFog(x - radius, y - radius, x + radius, y + radius, teams);

    const auto publish = [&](int level, int dx, int dy) {
        const auto tx = x + dx;
        const auto ty = y + dy;
        if (!in_map(tx, ty)) return;
        auto& cell = bits[level][0x2F8 + dy * 39 + dx];
        if (cell & masks[level]) {
            trace_file() = original_data::str_005CE0E4;
            trace_line() = 0x569;
            ::dk::tlog(1, original_data::str_005CE104);
        }
        cell |= masks[level];
        const auto rows = level ? high_rows() : low_rows();
        for (int mask = teams, i = 0; mask; mask >>= 1, ++i) {
            if (mask & 1) {
                auto& count = rows[i][ty][tx];
                count = static_cast<std::uint16_t>((count | 0x8000U) + 1U);
            }
        }
    };

    const auto visit = [radius_squared](int first_x, const auto& work) {
        for (int v = 0; v * v < radius_squared; ++v) {
            for (int u = first_x; u * u + v * v < radius_squared; ++u) work(u, v);
        }
    };
    int ground[400];
    int upper[400];
    int horizon[400];
    for (int quadrant = 0; quadrant < 4; ++quadrant) {
        // Native passes visit the same circular wedge in these four rotations.
        constexpr int x_axis[]{1, 0, -1, 0};
        constexpr int y_axis[]{0, 1, 0, -1};
        const auto dx = [&](int u, int v) { return u * x_axis[quadrant] - v * y_axis[quadrant]; };
        const auto dy = [&](int u, int v) { return u * y_axis[quadrant] + v * x_axis[quadrant]; };
        visit(0, [&](int u, int v) {
            const auto ox = dx(u, v);
            const auto oy = dy(u, v);
            auto elevation = terrain_height(x + ox, y + oy) - (altitude - 33);
            if (footprint && ox >= footprint->left && ox < footprint->right &&
                oy >= footprint->top && oy < footprint->bottom) {
                const auto pixel = (oy - footprint->top) * footprint->pitch + ox - footprint->left;
                elevation -= footprint->pixels[pixel * 2 + 1];
            }
            if (elevation < 0 || elevation >= 66) {
                const auto& check = (footprint ? building_slope_asserts : unit_slope_asserts)[quadrant];
                assume(check.line, check.file, check.condition);
            }
            const auto index = v * 20 + u;
            const auto distance = std::max(u, v);
            ground[index] = slopes()[elevation * 20 + distance];
            upper[index] = slopes()[(elevation + 1) * 20 + distance];
        });
        ground[0] = minimum;
        horizon[0] = minimum;
        const auto& rays = quadrant < 2 ? forward_rays() : reverse_rays();
        const auto* steps = quadrant < 2 ? forward_steps() : reverse_steps();
        visit(0, [&](int u, int v) {
            const auto index = v * 20 + u;
            const auto& ray = rays[index];
            const auto* step = steps + ray.first;
            auto peak = horizon[*step];
            for (unsigned i = 1; i < ray.count; ++i) peak = std::max(peak, ground[step[i]]);
            horizon[index] = peak;
        });
        visit(1, [&](int u, int v) {
            const auto index = v * 20 + u;
            const auto peak = horizon[index];
            if (upper[index] >= peak) publish(0, dx(u, v), dy(u, v));
            const auto high_slope = slopes()[(49 - altitude) * 20 + std::max(u, v)];
            if (high_slope >= peak) publish(1, dx(u, v), dy(u, v));
        });
    }
    publish(0, 0, 0);
    publish(1, 0, 0);
    value->radius = radius;
    value->teams = teams;
    value->x = x;
    value->y = y;
}

int visible_rect(int left, int top, int right, int bottom, int team) {
    if (debug_hide() || (!shroud_enabled() && !fog_enabled())) return 1;
    for (auto y = std::max(0, top); y < std::min(bottom, map_height()); ++y) {
        for (auto x = std::max(0, left); x < std::min(right, map_width()); ++x) {
            if (low_rows()[team][y][x] > 0x8000U) return 1;
        }
    }
    return 0;
}

} // namespace

int ALTITUDE(int x, int y) {
    return terrain_height(x, y);
}

namespace {
bool smooth_fog() {
    static const bool enabled = adv::GetInt("Display", "SmoothFog", 1, 0, 1) == 1;
    return enabled;
}
// Palette index -> the same colour darkened by level/kDarkLevels (the last level is black).
constexpr int kDarkLevels = 16;
const std::array<std::array<std::uint8_t, 256>, kDarkLevels + 1>& darkening_levels() {
    static std::array<std::array<std::uint8_t, 256>, kDarkLevels + 1> table{};
    static std::uint32_t palette_sum = 1;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    std::uint32_t sum = 0;
    for (const auto value : palette) sum = sum * 31U + value;
    // Colour-cycling (water, lights) changes a few entries every frame; the
    // nearest matches barely move, so rebuild at most once a second.
    static std::uint32_t built_ms = 0;
    static bool built = false;
    const std::uint32_t now = Timer_get_ms();
    if (sum == palette_sum || (built && now - built_ms < 1000)) return table;
    palette_sum = sum;
    built = true;
    built_ms = now;
    for (int level = 0; level <= kDarkLevels; ++level) {
        for (int i = 0; i < 256; ++i) {
            const int r = palette[i * 3] * (kDarkLevels - level) / kDarkLevels;
            const int g = palette[i * 3 + 1] * (kDarkLevels - level) / kDarkLevels;
            const int b = palette[i * 3 + 2] * (kDarkLevels - level) / kDarkLevels;
            int best = 0, best_distance = 1 << 30;
            for (int j = 0; j < 256; ++j) {
                const int dr = palette[j * 3] - r, dg = palette[j * 3 + 1] - g, db = palette[j * 3 + 2] - b;
                const int distance = dr * dr * 2 + dg * dg * 4 + db * db * 3;
                if (distance < best_distance) {
                    best_distance = distance;
                    best = j;
                }
            }
            table[static_cast<std::size_t>(level)][static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(best);
        }
    }
    return table;
}

// Corner state (0 clear, 1 fogged, 2 black) to density in halves.
constexpr int fog_density(std::uint8_t corner) { return corner == 2 ? 2 : corner == 1 ? 1 : 0; }
} // namespace

void Fog_Display(int team) {
    if ((!shroud_enabled() && !fog_enabled()) || debug_hide()) {
        Video_ClearFogOverlay();
        return;
    }
    const int width = Map_ViewTileXSize();
    const int height = Map_ViewTileYSize();
    if (width == 0 || height == 0 || view_x() >= map_width() || view_y() >= map_height()) {
        Video_ClearFogOverlay();
        return;
    }
    Fog_BuildFogTilemap(team);
    auto clip = *clip_rect();
    const int map_right = (map_width() - view_x()) * 24 - view_x_offset();
    const int map_bottom = 32 + (map_height() - view_y()) * 24 - view_y_offset();
    clip.width = std::min(clip.width, map_right - clip.x);
    clip.height = std::min(clip.height, map_bottom - clip.y);
#ifndef DARKREIGN_PORTMASTER
    if (smooth_fog()) {
        // Advanced 0.5.1: upload the compact (width+1)x(height+1) corner grid
        // and let the OpenGL 4.5 palette-resolve shader blend 32-bit smooth fog.
        const int grid_w = width + 1;
        const int grid_h = height + 1;
        static std::vector<std::uint8_t> gpu_corners;
        const std::size_t count = static_cast<std::size_t>(grid_w) * static_cast<std::size_t>(grid_h);
        gpu_corners.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const int d = fog_density(corners_vec[i]);
            gpu_corners[i] = static_cast<std::uint8_t>(d == 2 ? 255 : d == 1 ? 128 : 0);
        }
        Video_SetFogOverlay(gpu_corners.data(), grid_w, grid_h,
                            static_cast<float>(-view_x_offset()),
                            static_cast<float>(32 - view_y_offset()),
                            clip.x, clip.y, clip.width, clip.height);
        return;
    }
    Video_ClearFogOverlay();
#endif
    const int scanline_stride = width * 24 + 1;
    fog_scanlines_vec.resize(static_cast<std::size_t>(24) * scanline_stride);
    auto* backbuffer = Backbuf_GetBackbuffer();
    for (int row = 0; row < height; ++row) {
        std::uint8_t* destinations[24];
        for (int line = 0; line < 24; ++line) {
            destinations[line] = fog_scanlines_vec.data() + line * scanline_stride;
        }
        if (smooth_fog()) {
            // Advanced (as 0.7.1): the corner states blend across the whole 24 px
            // cell (clear 0, fogged 1/2, black 1) and the screen underneath is
            // darkened by that much - a soft gradient instead of black dots.
            const auto& dark = darkening_levels();
            const int corner_stride = width + 1;
            const int left_edge = (std::max)(clip.x, 0), top_edge = (std::max)(clip.y, 0);
            const int right_edge = (std::min)(clip.x + clip.width, backbuffer->width);
            const int bottom_edge = (std::min)(clip.y + clip.height, backbuffer->height);
            const int screen_y0 = row * 24 - view_y_offset() + 32;
            for (int col = 0; col < width; ++col) {
                const auto* p = corners_vec.data() + row * corner_stride + col;
                const int c00 = fog_density(p[0]), c10 = fog_density(p[1]);
                const int c01 = fog_density(p[corner_stride]), c11 = fog_density(p[corner_stride + 1]);
                if (!c00 && !c10 && !c01 && !c11) continue;
                const int screen_x0 = col * 24 - view_x_offset();
                for (int line = 0; line < 24; ++line) {
                    const int sy = screen_y0 + line;
                    if (sy < top_edge || sy >= bottom_edge) continue;
                    const int fy = 2 * line + 1; // in 48ths of a cell
                    const int left = c00 * (48 - fy) + c01 * fy;
                    const int right = c10 * (48 - fy) + c11 * fy;
                    auto* pixels = backbuffer->pixels + sy * backbuffer->width;
                    for (int px = 0; px < 24; ++px) {
                        const int sx = screen_x0 + px;
                        if (sx < left_edge || sx >= right_edge) continue;
                        const int fx = 2 * px + 1;
                        const int density = left * (48 - fx) + right * fx; // 0..2*48*48
                        const int level = density * kDarkLevels / (2 * 48 * 48);
                        if (level > 0) pixels[sx] = dark[static_cast<std::size_t>(level)][pixels[sx]];
                    }
                }
            }
            continue;
        }
        for (int col = 0; col < width; ++col) {
            const auto code = tile_codes_vec[row * width + col];
            const auto* source = code == 0 ? static_cast<const std::uint8_t*>(descriptor().allocation)
                                           : descriptor().end[code - 1];
            for (auto& dest : destinations) {
                for (auto byte = *source++; (byte & 0xC0U) != 0xC0U; byte = *source++) *dest++ = byte;
            }
        }
        for (auto* dest : destinations) *dest = 0xC0;
        Graph_BmpFogBuffer(backbuffer, &clip, dirty_grid(), -view_x_offset(),
                           row * 24 - view_y_offset() + 32, scanline_stride, 24,
                           fog_scanlines_vec.data());
    }
}

void Fog_BuildFogTilemap(int team) {
    const auto width = Map_ViewTileXSize();
    const auto height = Map_ViewTileYSize();
    const auto left = view_x();
    const auto top = view_y();
    const int corner_stride = width + 1;
    corners_vec.resize(static_cast<std::size_t>(height + 1) * corner_stride);
    tile_codes_vec.resize(static_cast<std::size_t>(height) * width);
    const int columns = std::clamp(map_width() - left, 0, corner_stride);
    const int rows = std::clamp(map_height() - top, 0, height + 1);
    if (columns == 0 || rows == 0) return;
    const auto low = low_rows()[team];
    const auto high = high_rows()[team];
    for (int y = 0; y < rows; ++y) {
        auto* row = corners_vec.data() + y * corner_stride;
        for (int x = 0; x < columns; ++x) {
            row[x] = fog_corner(low[top + y][left + x]);
        }
        std::fill(row + columns, row + corner_stride, row[columns - 1]);
    }
    for (int y = rows; y <= height; ++y) {
        auto* row = corners_vec.data() + y * corner_stride;
        std::copy_n(row - corner_stride, corner_stride, row);
    }
    const auto unit_at = &::dk::Units_UnitAtMapLevel;
    for (int y = 0; y < rows; ++y) {
        const auto row = y * corner_stride;
        for (int x = 0; x < columns; ++x) {
            if (!corners_vec[row + x] || fog_corner(high[top + y][left + x])) continue;
            const auto* unit = unit_at(0, left + x, top + y);
            if (!unit || !unit->visibility[viewing_team()]) continue;
            corners_vec[row + x] = 0;
            if (y > 0) corners_vec[row + x - corner_stride] = 0;
            if (y < height) corners_vec[row + x + corner_stride] = 0;
            if (x > 0) corners_vec[row + x - 1] = 0;
            if (x < width) corners_vec[row + x + 1] = 0;
        }
    }
    for (int y = 0; y < height; ++y) {
        const auto row = y * corner_stride;
        for (int x = 0; x < width; ++x) {
            const auto* p = corners_vec.data() + row + x;
            const int code = (p[0] * 3 + p[1]) * 9 + p[corner_stride + 1] * 3 + p[corner_stride];
            tile_codes_vec[y * width + x] = static_cast<std::uint8_t>(code);
        }
    }
}

void Fog_DisplaySmall(TILE_BITMAP* bitmap, int shade, int team) {
    if (!bitmap) assume(0x465, original_data::str_005CDF60, original_data::str_005CDF54);
    if (!bitmap->pixels) assume(0x466, original_data::str_005CDF90, original_data::str_005CDF80);
    if (bitmap->width != map_width()) assume(0x467, original_data::str_005CDFD0, original_data::str_005CDFB0);
    if (bitmap->height != map_height()) assume(0x468, original_data::str_005CE010, original_data::str_005CDFF0);
    const auto* shade_table = palette() + static_cast<unsigned>(shade) * 256U;
    ::dk::graph_bmpoverlayfog(
        bitmap->pixels, bitmap->width, 0, 0, bitmap->width, bitmap->height,
        reinterpret_cast<const std::uint8_t*>(low_rows()[team][0]), map_width() * 2, shade_table);
}

void Fog_Done() {
    if (!initialized()) return;
    for (unsigned team = 0; team < 9; ++team) {
        for (auto* rows : {&low_rows()[team], &high_rows()[team]}) {
            dk_free(reinterpret_cast<void**>(*rows));
            dk_free(reinterpret_cast<void**>(rows));
        }
    }
    for (int i = 0; i < descriptor_count(); ++i) {
        auto** slot = &(&descriptor())[i].allocation;
        if (*slot) {
            dk_free(slot);
            *slot = nullptr;
        }
    }
    initialized() = 0;
}

void Fog_Init(int, const char* filename, int shroud, int fog) {
    trace_file() = original_data::str_005CE030;
    trace_line() = 0x503;
    ::dk::tlog(0x40, original_data::str_005CE050, shroud, fog);
    shroud_enabled() = static_cast<std::uint8_t>(shroud);
    fog_enabled() = static_cast<std::uint8_t>(fog);
    debug_hide() = 0;
    const auto initial = static_cast<std::uint16_t>((shroud_enabled() ? 0U : 0x8000U) + !fog_enabled());
    const auto width = map_width();
    const auto height = map_height();
    const auto count = static_cast<unsigned>(width) * static_cast<unsigned>(height);
    for (auto* maps : {low_rows(), high_rows()}) {
        for (int team = 0; team < 9; ++team) {
            auto& rows = maps[team];
            rows = static_cast<FogRows>(dk_malloc(static_cast<unsigned>(height) * sizeof(*rows)));
            if (!rows) assume(0x516, original_data::str_005CE088, original_data::str_005CE070);
            rows[0] = static_cast<std::uint16_t*>(dk_malloc(count * 2U + 2U));
            if (!rows[0]) assume(0x519, original_data::str_005CE0C4, original_data::str_005CE0A8);
            for (int y = 1; y < height; ++y) rows[y] = rows[y - 1] + width;
            for (int y = 0; y < height; ++y) std::fill_n(rows[y], width, initial);
        }
    }
    for (int elevation = -33; elevation <= 33; ++elevation) {
        auto* row = slopes() + (elevation + 33) * 20;
        row[0] = std::numeric_limits<std::int32_t>::min();
        for (int distance = 1; distance < 20; ++distance) {
            row[distance] = ftol_low_word(static_cast<double>(elevation) / distance * 65536.0);
        }
    }
    descriptor() = {};
    descriptor_count() = 0;
    if (*filename) load_descriptor(filename);
    initialized() = 1;
    Mapgrid_ChangeFog(0, 0, width, height, 0xFFFF);
}

void Fog_DebugHide(std::uint8_t hide) {
    debug_hide() = hide;
}

void Fog_Sweep(UNIT* unit) {
    if (!(unit->flags & 0x40U)) return;
    const auto altitude = ::dk::Units_GetAltitude(unit);
    Fog_GeneralSweep(unit->tile_x, unit->tile_y, unit->type->sight, altitude, &unit->sight_map, unit->team);
}

void Fog_GeneralSweep(int x, int y, int radius, int altitude, SEEMAP* value, int owner) {
    if (radius >= 20) assume(0x58C, original_data::str_005CE128, original_data::str_005CE120);
    if (!shroud_enabled() && !fog_enabled()) return;
    sweep(x, y, radius, altitude, value, owner, nullptr, nullptr);
}

void Fog_SweepBuilding(BUILDING* building) {
    if (!building) assume(0x7FA, original_data::str_005CE404, original_data::str_005CE400);
    const auto* type = building->type;
    const auto footprint = type->placement;
    const auto x = add(building->tile_x, (std::bit_cast<int>(footprint << 12U) >> 28) / 2);
    const auto y = add(building->tile_y, (std::bit_cast<int>(footprint << 8U) >> 28) / 2);
    const auto height = std::bit_cast<int>(type->bay << 20U) >> 28;
    Fog_GeneralSweepBuilding(x, y, static_cast<std::uint8_t>(building->construction_flags),
        height + terrain_height(x, y), &building->sight_map, building->team, building);
}

void Fog_GeneralSweepBuilding(int x, int y, int radius, int altitude, SEEMAP* value, int owner,
                                        BUILDING* building) {
    if (radius >= 20) assume(0x6B5, original_data::str_005CE298, original_data::str_005CE290);
    if (!shroud_enabled() && !fog_enabled()) return;
    const auto* type = building->type;
    const auto dimensions = type->placement;
    const auto left = building->tile_x - x;
    const auto top = building->tile_y - y;
    const auto* tile = type->footprint;
    if (!tile || !tile->cells) {
        sweep(x, y, radius, altitude, value, owner, building, nullptr);
        return;
    }
    const SweepBounds footprint{left, top,
        left + (std::bit_cast<int>(dimensions << 12U) >> 28),
        top + (std::bit_cast<int>(dimensions << 8U) >> 28),
        tile->width, static_cast<const std::uint8_t*>(tile->cells)};
    sweep(x, y, radius, altitude, value, owner, building, &footprint);
}

void Fog_UnSweep(UNIT* unit) {
    Fog_GeneralUnSweep(&unit->sight_map);
}

void Fog_GeneralUnSweep(SEEMAP* value) {
    if (!shroud_enabled() && !fog_enabled()) return;
    const auto x = value->x;
    const auto y = value->y;
    auto* light = Seemap_Bytemap(value->slots[0].map);
    if (!light) assume(0x836, original_data::str_005CE428, original_data::str_005CE424);
    auto* high = Seemap_Bytemap(value->slots[1].map);
    if (!high) assume(0x83A, original_data::str_005CE44C, original_data::str_005CE448);
    const auto radius = value->radius;
    Mapgrid_ChangeFog(x - radius, y - radius, x + radius, y + radius, value->teams);
    const auto decrease = [value](FogRows (&maps)[9], std::uint8_t& cell, std::uint8_t mask, int tx, int ty) {
        if (!(cell & mask)) return;
        auto teams = value->teams;
        for (int i = 0; teams; teams >>= 1, ++i) {
            if (teams & 1) --maps[i][ty][tx];
        }
        cell &= static_cast<std::uint8_t>(~mask);
    };
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const auto index = (dy + 19) * 39 + dx + 19;
            decrease(low_rows(), light[index], value->slots[0].mask, x + dx, y + dy);
            decrease(high_rows(), high[index], value->slots[1].mask, x + dx, y + dy);
        }
    }
    value->radius = 0;
    value->teams = 0;
}

void Fog_UnSweepBuilding(BUILDING* building) {
    Fog_GeneralUnSweep(&building->sight_map);
}

static bool fog_archive_rows_ready() {
    if (map_width() <= 0 || map_height() <= 0) return false;
    for (auto* grids : {low_rows(), high_rows()}) {
        for (int team = 0; team < 9; ++team) {
            if (!grids[team]) return false;
            for (int row = 0; row < map_height(); ++row)
                if (!grids[team][row]) return false;
        }
    }
    return true;
}

bool Fog_WriteArchive(SaveWriter& writer) {
    if (!fog_archive_rows_ready()) return false;
    for (auto* grids : {low_rows(), high_rows()})
        for (int team = 0; team < 9; ++team)
            for (int row = 0; row < map_height(); ++row)
                for (int col = 0; col < map_width(); ++col)
                    writer.write_u16(grids[team][row][col]);
    return writer.good();
}

bool Fog_ReadArchive(SaveReader& reader, FogArchive& archive) {
    if (!reader.good() || !fog_archive_rows_ready()) return false;
    const auto width = static_cast<std::size_t>(map_width());
    const auto height = static_cast<std::size_t>(map_height());
    if (width > reader.remaining_bytes() / fog_archive_cell_bytes / height) return false;
    FogArchive decoded;
    for (auto& grid : decoded.grids) {
        grid.resize(width * height);
        for (auto& cell : grid) cell = reader.read_u16();
    }
    if (!reader.good()) return false;
    archive = std::move(decoded);
    return true;
}

void Fog_ApplyArchive(const FogArchive& archive) {
    const auto width = static_cast<std::size_t>(map_width());
    std::size_t index = 0;
    for (auto* grids : {low_rows(), high_rows()}) {
        for (int team = 0; team < 9; ++team) {
            const auto& grid = archive.grids[index++];
            for (int row = 0; row < map_height(); ++row)
                std::copy_n(grid.data() + static_cast<std::size_t>(row) * width, width, grids[team][row]);
        }
    }
}

int Fog_Seen(int x, int y, int team) {
    if (debug_hide()) return 1;
    return in_map(x, y) ? low_rows()[team][y][x] & 0x8000U : 0;
}

int Fog_Visible(int x, int y, int team) {
    return debug_hide() || (in_map(x, y) && low_rows()[team][y][x] > 0x8000U);
}

int Fog_HiVisible(int x, int y, int team) {
    return debug_hide() || (in_map(x, y) && high_rows()[team][y][x] > 0x8000U);
}

int Fog_VisibleTileRect(int left, int top, int right, int bottom, int team) {
    return visible_rect(left, top, right, bottom, team);
}

int Fog_VisiblePixelRect(int left, int top, int right, int bottom, int team) {
    return visible_rect(left / 24, top / 24, add(right, 23) / 24, add(bottom, 23) / 24, team);
}

} // namespace dk
