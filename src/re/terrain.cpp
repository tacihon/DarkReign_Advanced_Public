#include "terrain.h"
#include "dk_data.h"
#include "debug.h"

#include "dk_globals.h"
#include "dk_numeric.h"
#include "line.h"
#include "map.h"
#include "tile.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace dk {
namespace {

inline auto& shade_offsets() noexcept { return terrain_shade_offsets; }
auto& fine_to_coarse() noexcept { return terrain_elevations.fine_to_coarse; }
inline auto& shade_palette() noexcept { return ::dk::active_shade_palette; }
auto& blend_tile_row_steps() noexcept { return phong_scratch.tile_row_steps; }
inline auto& altitude_levels() noexcept { return terrain_altitude_levels; }
inline auto& altitude_tree() noexcept { return terrain_altitude_tree; }
float reciprocal_lengths_storage[32 * 32]{};
inline auto& reciprocal_lengths() noexcept { return reciprocal_lengths_storage; }
VECTOR3 sun_direction_storage{};
inline auto& sun_direction() noexcept { return sun_direction_storage; }
float shade_outer_cos_storage{};
inline auto& shade_outer_cos() noexcept { return shade_outer_cos_storage; }
float shade_negative_scale_storage{};
inline auto& shade_negative_scale() noexcept { return shade_negative_scale_storage; }
float shade_positive_scale_storage{};
inline auto& shade_positive_scale() noexcept { return shade_positive_scale_storage; }
auto& altitude_values() noexcept { return terrain_elevations.heights; }
struct shade_triangles_array_layout { int values[18]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& shade_triangles() noexcept {
    static auto value = std::bit_cast<shade_triangles_array_layout>(original_data::shade_triangles_initial);
    return value.values;
}
#else
auto shade_triangles_storage = std::bit_cast<shade_triangles_array_layout>(original_data::shade_triangles_initial);
inline auto& shade_triangles() noexcept { return shade_triangles_storage.values; }
#endif

int altitude_at(int x, int y, const char* file, int line) {
    const auto* cell = Line_GetElement(x, y, file, line);
    return (cell->height_word >> 10U) & 31U;
}

int add(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) + static_cast<unsigned>(b));
}

std::uint32_t altitude_node(int x, int y, int levels, int& left, int& top, int& right, int& bottom) {
    std::uint32_t node = 0;
    for (int i = 0; i < levels; ++i) {
        const auto mid_x = add(left, right) / 2;
        const auto mid_y = add(top, bottom) / 2;
        unsigned child;
        if (y < mid_y) {
            child = 1;
            bottom = mid_y;
        } else {
            child = 3;
            top = mid_y;
        }
        if (x < mid_x) right = mid_x;
        else {
            left = mid_x;
            ++child;
        }
        node = node * 4U + child;
    }
    return node;
}

struct ShadeSample {
    TERRAIN_NORMALS normals;
    VECTOR3 average;
    std::uint8_t x;
    std::uint8_t y;
    std::uint8_t pad_0x2E[2];
    int intermediate[3][2];
};


int shade_step(int delta) {
    return std::bit_cast<int>(phong_division(delta) << 3U);
}

std::int32_t distance(std::int32_t a, std::int32_t b) {
    const auto delta = static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b);
    return std::bit_cast<std::int32_t>(std::bit_cast<std::int32_t>(delta) < 0 ? 0U - delta : delta);
}

void raise_altitude_nodes(std::int32_t x, std::int32_t y, std::int32_t altitude) {
    std::int32_t left = 0, top = 0, right = map_width(), bottom = map_height();
    std::uint32_t node = 0;
    const auto levels = altitude_levels();
    for (std::int32_t i = 0; i < levels; ++i) {
        if (altitude_tree()[node] < altitude) altitude_tree()[node] = static_cast<std::uint8_t>(altitude);
        auto child = 1U;
        const auto mid_y = (top + bottom) / 2;
        if (y < mid_y) {
            bottom = mid_y;
        } else {
            top = mid_y;
            child = 3;
        }
        const auto mid_x = (left + right) / 2;
        if (x < mid_x) {
            right = mid_x;
        } else {
            left = mid_x;
            ++child;
        }
        node = node * 4U + child;
    }
}

void reset_altitude_tree(std::int32_t width, std::int32_t height) {
    const auto extent = std::min(width, height);
    std::int32_t lower = 0;
    std::uint32_t layer_size = 1;
    std::uint32_t nodes = 1;
    altitude_levels() = 1;
    while (lower + 1 < extent && altitude_levels() < 7) {
        layer_size *= 4;
        nodes += layer_size;
        lower = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(lower) + extent) / 2;
        ++altitude_levels();
    }
    if (nodes > sizeof altitude_tree()) {
        ::dk::Debug_Assert(0xFB, original_data::str_005C4D10,
                                   original_data::str_005C4CDC);
    }
    std::fill_n(altitude_tree(), nodes, std::uint8_t{0});
}

using TileId = std::uint32_t (*)(std::int32_t, std::int32_t);

std::uint32_t tile_shades(std::int32_t x, std::int32_t y, const char* file, std::int32_t line) {
    const auto* cell = Line_GetElement(x, y, file, line);
    return cell->terrain_flags | (static_cast<std::uint32_t>(cell->shade_flags) << 16U);
}

std::uint32_t left_edge_shades(std::uint32_t shades) {
    return ((shades & 0x1C0U) >> 6U) + ((shades & 0x7000U) >> 3U) +
           ((shades & 0xE00000U) >> 6U);
}

std::uint32_t right_edge_shades(std::uint32_t shades) {
    return ((shades & 7U) << 6U) + ((shades & 0xE00U) << 3U) +
           ((shades & 0x38000U) << 6U);
}

std::uint32_t shade_at(std::uint32_t packed, unsigned index) {
    return (packed >> (index * 3U)) & 7U;
}

std::uint32_t coarse_shade(std::uint32_t packed) {
    std::uint32_t total = 0;
    for (unsigned i = 0; i < 8; ++i) total += shade_at(packed, i);
    return total / 8U;
}

void blend_shaded_tile(std::uint8_t* pixels, const std::uint32_t (&samples)[16]) {
    // The native blend helper clobbers ESI; the original Terrain_ShadeTile
    // saves it in its own prologue. Translate the blend here rather than call
    // it with a C++ ABI that promises ESI is preserved.
    const auto level = (samples[0] >> 8U) & 255U;
    const auto same_level = [level](std::uint32_t sample) { return ((sample >> 8U) & 255U) == level; };
    if (std::ranges::all_of(samples, same_level)) {
        if (level != 32U) {
            const auto* palette = (::dk::shade_palette_storage + level * 256U);
            for (unsigned i = 0; i < 24 * 24; ++i) pixels[i] = palette[pixels[i]];
        }
        return;
    }

    const auto delta = [](std::uint32_t to, std::uint32_t from) {
        return static_cast<std::uint32_t>(std::bit_cast<std::int32_t>(to - from) >> 3);
    };
    const auto* palette = shade_palette();
    auto& steps = blend_tile_row_steps();
    for (unsigned section = 0; section < 3; ++section) {
        std::uint32_t row_samples[4];
        for (unsigned col = 0; col < 4; ++col) {
            row_samples[col] = samples[section * 4 + col];
            steps[col] = delta(samples[(section + 1) * 4 + col], row_samples[col]);
        }
        for (unsigned y = 0; y < 8; ++y) {
            auto palette_offset = row_samples[3];
            auto* row = pixels + (section * 8 + y) * 24;
            for (unsigned col = 3; col > 0; --col) {
                const auto step = delta(row_samples[col - 1], row_samples[col]);
                for (unsigned x = col * 8; x > (col - 1) * 8; --x) {
                    auto& pixel = row[x - 1];
                    pixel = palette[(palette_offset & ~255U) | pixel];
                    palette_offset += step;
                }
            }
            for (unsigned col = 0; col < 4; ++col) row_samples[col] += steps[col];
        }
    }
}

std::int32_t average_shade(std::int32_t x, std::int32_t y, TileId tile_id,
                           const char* file, std::int32_t line) {
    if (x < 0 || x >= map_width() || y < 0 || y >= map_height()) return 0;

    const auto* cell = Line_GetElement(x, y, file, line);
    const auto color = Tile_AvgColor(tile_id(x, y));
    const auto shade = cell->shade_flags >> 5U;
    return shade_palette()[static_cast<std::uint32_t>(shade_offsets()[shade]) + color];
}

} // namespace

void Terrain_SetupFine2CoarseShades() {
    for (std::int32_t i = 0; i < 64; ++i) {
        std::uint8_t best = 0;
        const auto shade = i * 256;
        for (std::uint8_t candidate = 1; candidate < 8; ++candidate) {
            if (distance(shade_offsets()[candidate], shade) < distance(shade_offsets()[best], shade)) {
                best = candidate;
            }
        }
        fine_to_coarse()[i] = best;
    }
}

VECTOR3* Vector_SubAssign(VECTOR3* out, const VECTOR3* left, const VECTOR3* right) {
    out->x = left->x - right->x;
    out->y = left->y - right->y;
    out->z = left->z - right->z;
    return out;
}

VECTOR3* Vector_AddAssign(VECTOR3* out, const VECTOR3* other) {
    out->x = other->x + out->x;
    out->y = other->y + out->y;
    out->z = other->z + out->z;
    return out;
}

VECTOR3* Vector_UnitAssign(VECTOR3* vector) {
    const double x = vector->x, y = vector->y, z = vector->z;
    const double reciprocal = 1.0 / std::sqrt((y * y + z * z) + x * x);
    vector->x = static_cast<float>(x * reciprocal);
    vector->y = static_cast<float>(y * reciprocal);
    vector->z = static_cast<float>(z * reciprocal);
    return vector;
}

VECTOR3* Vector_Scale(VECTOR3* vector, float factor) {
    vector->z *= factor;
    vector->x *= factor;
    vector->y *= factor;
    return vector;
}

double Vector_Dot(const VECTOR3* left, const VECTOR3* right) {
    return (static_cast<double>(right->y) * left->y + static_cast<double>(right->z) * left->z) +
           static_cast<double>(right->x) * left->x;
}

void Terrain_ShadeTile(std::int32_t x, std::int32_t y, std::uint8_t* pixels) {
    const auto mid = tile_shades(x, y, original_data::str_005C4D34, 0x1D5);
    const auto left = x > 0 ? tile_shades(x - 1, y, original_data::str_005C4D58, 0x1D7) : left_edge_shades(mid);
    const auto right = x < map_width() - 1 ? tile_shades(x + 1, y, original_data::str_005C4D7C, 0x1DC) :
                                            right_edge_shades(mid);
    std::uint32_t top, top_left, top_right;
    if (y > 0) {
        top = tile_shades(x, y - 1, original_data::str_005C4DA0, 0x1E4);
        top_left = x > 0 ? tile_shades(x - 1, y - 1, original_data::str_005C4DC4, 0x1E6) : left_edge_shades(top);
        top_right = x < map_width() - 1 ? tile_shades(x + 1, y - 1, original_data::str_005C4DE8, 0x1EB) :
                                        right_edge_shades(top);
    } else {
        top = (mid & 0xFF8000U) >> 5U;
        top_left = (left & 0xFF8000U) >> 5U;
        top_right = (right & 0xFF8000U) >> 5U;
    }
    std::uint32_t bottom, bottom_left, bottom_right;
    if (y < map_height() - 1) {
        bottom = tile_shades(x, y + 1, original_data::str_005C4E0C, 0x1FB);
        bottom_left = x > 0 ? tile_shades(x - 1, y + 1, original_data::str_005C4E30, 0x1FD) : left_edge_shades(bottom);
        bottom_right = x < map_width() - 1 ? tile_shades(x + 1, y + 1, original_data::str_005C4E54, 0x202) :
                                           right_edge_shades(bottom);
    } else {
        bottom = (mid & 0x1FFU) << 5U;
        bottom_left = (left & 0x1FFU) << 5U;
        bottom_right = (right & 0x1FFU) << 5U;
    }
    const std::uint32_t indices[6][6]{
        {shade_at(top_left, 0), shade_at(top, 2), shade_at(top, 1), shade_at(top, 0),
            shade_at(top_right, 2), shade_at(top_right, 1)},
        {shade_at(left, 5), shade_at(mid, 7), shade_at(mid, 6), shade_at(mid, 5),
            shade_at(right, 7), shade_at(right, 6)},
        {shade_at(left, 3), shade_at(mid, 4), coarse_shade(mid), shade_at(mid, 3),
            shade_at(right, 4), coarse_shade(right)},
        {shade_at(left, 0), shade_at(mid, 2), shade_at(mid, 1), shade_at(mid, 0),
            shade_at(right, 2), shade_at(right, 1)},
        {shade_at(bottom_left, 5), shade_at(bottom, 7), shade_at(bottom, 6), shade_at(bottom, 5),
            shade_at(bottom_right, 7), shade_at(bottom_right, 6)},
        {shade_at(bottom_left, 3), shade_at(bottom, 4), coarse_shade(bottom), shade_at(bottom, 3),
            shade_at(bottom_right, 4), coarse_shade(bottom_right)}
    };
    std::uint32_t offsets[6][6];
    for (unsigned row = 0; row < 6; ++row) {
        for (unsigned col = 0; col < 6; ++col) {
            offsets[row][col] = static_cast<std::uint32_t>(shade_offsets()[indices[row][col]]);
        }
    }
    std::uint32_t samples[16];
    for (unsigned row = 1; row <= 4; ++row) {
        for (unsigned col = 1; col <= 4; ++col) {
            const auto cross = offsets[row][col - 1] + offsets[row][col + 1] +
                               offsets[row - 1][col] + offsets[row + 1][col];
            const auto corners = offsets[row - 1][col - 1] + offsets[row - 1][col + 1] +
                                 offsets[row + 1][col - 1] + offsets[row + 1][col + 1];
            samples[(row - 1) * 4 + col - 1] = (cross * 4U + offsets[row][col] * 36U + corners * 3U) >> 6U;
        }
    }
    blend_shaded_tile(pixels, samples);
}

std::int32_t Terrain_ShadedAverageTileColor(std::int32_t x, std::int32_t y) {
    return average_shade(x, y, Map_TileId, original_data::str_005C4E78, 0x26A);
}

std::int32_t Terrain_ShadedAverageSeenTileColor(std::int32_t x, std::int32_t y) {
    return average_shade(x, y, Map_SeenTileId, original_data::str_005C4E9C, 0x281);
}

void Terrain_SurfacePosition(VECTOR3* result, int x, int y, float fx, float fy) {
    const auto right = x == map_width() - 1 ? x : x + 1;
    const auto bottom = y == map_height() - 1 ? y : y + 1;
    result->y = static_cast<float>(static_cast<double>(y) + fy);
    result->x = static_cast<float>(static_cast<double>(x) + fx);
    const auto height = [](int tx, int ty, const char* file, int line) {
        const auto* cell = Line_GetElement(tx, ty, file, line);
        return altitude_values()[(cell->height_word >> 10U) & 31U];
    };
    float base, first;
    double second, first_weight, second_weight;
    if ((static_cast<unsigned>(x) + y) & 1U) {
        if (fy < fx) {
            base = height(right, y, original_data::str_005C4EC0, 0x2A6);
            first = height(x, y, original_data::str_005C4EE4, 0x2A7) - base;
            second = static_cast<double>(height(right, bottom, original_data::str_005C4F08, 0x2A8)) - base;
            first_weight = 1.0 - fx;
            second_weight = fy;
        } else {
            base = height(x, bottom, original_data::str_005C4F2C, 0x2B0);
            first = height(right, bottom, original_data::str_005C4F50, 0x2B1) - base;
            second = static_cast<double>(height(x, y, original_data::str_005C4F74, 0x2B2)) - base;
            first_weight = fx;
            second_weight = 1.0 - fy;
        }
    } else if (1.0 - fy > fx) {
        base = height(x, y, original_data::str_005C4F98, 0x2C4);
        first = height(right, y, original_data::str_005C4FBC, 0x2C5) - base;
        second = static_cast<double>(height(x, bottom, original_data::str_005C4FE0, 0x2C6)) - base;
        first_weight = fx;
        second_weight = fy;
    } else {
        base = height(right, bottom, original_data::str_005C5004, 0x2CE);
        first = height(x, bottom, original_data::str_005C5028, 0x2CF) - base;
        second = static_cast<double>(height(right, y, original_data::str_005C504C, 0x2D0)) - base;
        first_weight = 1.0 - fx;
        second_weight = static_cast<float>(1.0 - fy);
    }
    result->z = static_cast<float>((first * first_weight + second * second_weight) + base);
}

std::int32_t Terrain_RayIntersectsCellTri(const VECTOR3* origin, const VECTOR3* direction,
                                                    const VECTOR3* cell, const VECTOR3* normal,
                                                    const VECTOR3* plane_point, float* x, float* y) {
    const auto plane_value = [normal](const VECTOR3& p) {
        return (static_cast<double>(p.y) * normal->y + static_cast<double>(p.x) * normal->x) + p.z;
    };
    const auto denominator = plane_value(*direction);
    if (denominator == 0.0 || std::isnan(denominator)) return 0;
    const auto distance = (plane_value(*plane_point) - plane_value(*origin)) / static_cast<float>(denominator);
    if (!(distance >= original_data::terrain_distance_epsilon)) return 0;
    const auto t = static_cast<float>(distance);
    const auto inside = [](double relative, float* out) {
        *out = static_cast<float>(relative);
        return relative >= 0.0 && std::bit_cast<int>(*out) < 0x3F800000;
    };
    return inside((static_cast<double>(direction->x) * t - cell->x) + origin->x, x) &&
           inside((static_cast<double>(direction->y) * t - cell->y) + origin->y, y);
}

std::int32_t Terrain_RayHitsSurface(int x, int y, float fx, float fy, const VECTOR3* direction) {
    if (std::bit_cast<std::uint32_t>(direction->z) > 0x80000000U) return 1;
    const auto reverse_x = std::bit_cast<std::uint32_t>(direction->x) > 0x80000000U;
    const auto reverse_y = std::bit_cast<std::uint32_t>(direction->y) > 0x80000000U;
    const auto inverse_x = direction->x == 0.0F ? 1.0e8F : 1.0F / direction->x;
    const auto inverse_y = direction->y == 0.0F ? 1.0e8F : 1.0F / direction->y;
    VECTOR3 origin;
    Terrain_SurfacePosition(&origin, x, y, fx, fy);
    auto ray_height = origin.z;
    const auto epsilon = original_data::terrain_distance_epsilon;
    const auto advance = [&](double edge_x, double edge_y) {
        const auto tx = static_cast<float>(edge_x * inverse_x);
        const auto ty = static_cast<float>(edge_y * inverse_y);
        const auto t = ty > tx ? tx : ty;
        ray_height = static_cast<float>(static_cast<double>(direction->z) * t + origin.z);
        const auto bumped = static_cast<double>(t) + epsilon;
        x = ftol_low_word(std::floor(bumped * direction->x + origin.x));
        y = ftol_low_word(std::floor(static_cast<double>(static_cast<float>(bumped)) * direction->y + origin.y));
    };
    while (x >= 0 && x < map_width() && y >= 0 && y < map_height()) {
        int left = 0, top = 0, right = map_width(), bottom = map_height();
        unsigned node = 0;
        int level = 0;
        for (;;) {
            if (!(altitude_values()[altitude_tree()[node]] >= ray_height)) break;
            if (altitude_levels() - level == 1) break;
            const auto mid_y = (top + bottom) / 2;
            const auto mid_x = (left + right) / 2;
            auto child = 1U;
            if (y < mid_y) bottom = mid_y;
            else {
                top = mid_y;
                child = 3;
            }
            if (x < mid_x) right = mid_x;
            else {
                left = mid_x;
                ++child;
            }
            node = node * 4U + child;
            ++level;
        }
        if (!(altitude_values()[altitude_tree()[node]] >= ray_height)) {
            if (!level) return 0;
            advance(static_cast<double>(reverse_x ? left : right) - origin.x,
                    static_cast<double>(reverse_y ? top : bottom) - origin.y);
            continue;
        }
        while (x >= left && x < right && y >= top && y < bottom) {
            const auto east = x == map_width() - 1 ? x : x + 1;
            const auto south = y == map_height() - 1 ? y : y + 1;
            const auto nw = altitude_values()[altitude_at(x, y, original_data::str_005C5070, 0x31F)];
            const auto ne = altitude_values()[altitude_at(east, y, original_data::str_005C5094, 0x320)];
            const auto sw = altitude_values()[altitude_at(x, south, original_data::str_005C50B8, 0x321)];
            const auto se = altitude_values()[altitude_at(east, south, original_data::str_005C50DC, 0x322)];
            if (std::bit_cast<int>(ray_height) <= 0 || !(ray_height > std::max({nw, ne, sw, se}))) {
                const auto tx = static_cast<float>(x), ty = static_cast<float>(y);
                const VECTOR3 corner{tx, ty, nw};
                float u, v;
                if ((static_cast<unsigned>(x) + y) & 1U) {
                    const VECTOR3 a{nw - ne, ne - se, 1.0F}, b{sw - se, nw - sw, 1.0F};
                    const VECTOR3 p{tx + 1.0F, ty, ne}, q{tx, ty + 1.0F, sw};
                    if (Terrain_RayIntersectsCellTri(&origin, direction, &corner, &a, &p, &u, &v) && v < u) return 1;
                    if (Terrain_RayIntersectsCellTri(&origin, direction, &corner, &b, &q, &u, &v) && v >= u) return 1;
                } else {
                    const VECTOR3 a{nw - ne, nw - sw, 1.0F}, b{sw - se, ne - se, 1.0F};
                    const VECTOR3 q{tx + 1.0F, ty + 1.0F, se};
                    if (Terrain_RayIntersectsCellTri(&origin, direction, &corner, &a, &corner, &u, &v) && 1.0 - v > u) {
                        return 1;
                    }
                    if (Terrain_RayIntersectsCellTri(&origin, direction, &corner, &b, &q, &u, &v) && 1.0 - v <= u) {
                        return 1;
                    }
                }
            }
            advance(static_cast<double>(x) - origin.x + (reverse_x ? 0.0 : 1.0),
                    static_cast<double>(y) - origin.y + (reverse_y ? 0.0 : 1.0));
        }
    }
    return 0;
}

void Terrain_SetAltitude(std::int32_t x, std::int32_t y, std::int32_t altitude) {
    while (x < 0) x += map_width();
    while (x >= map_width()) x -= map_width();
    while (y < 0) y += map_height();
    while (y >= map_height()) y -= map_height();
    auto* cell = Line_GetElement(x, y, original_data::str_005C5100, 0x431);
    const auto word = cell->height_word;
    const auto old_altitude = (word >> 10) & 31;
    const auto height = static_cast<std::uint32_t>(altitude);
    cell->height_word = static_cast<std::uint16_t>((word & ~0x7C00U) | ((height & 31U) << 10U));
    cell->height_word = static_cast<std::uint16_t>((cell->height_word & ~31U) |
        ((height + (word & 31U) - old_altitude) & 31U));
    if (old_altitude < altitude) raise_altitude_nodes(x, y, altitude);
}

void Terrain_Tighten() {
    reset_altitude_tree(map_width(), map_height());
    for (std::int32_t y = 0; y < map_height(); ++y) {
        for (std::int32_t x = 0; x < map_width(); ++x) {
            const auto* cell = Line_GetElement(x, y, original_data::str_005C5124, 0x44D);
            raise_altitude_nodes(x, y, (cell->height_word >> 10U) & 31U);
        }
    }
}

void Terrain_AltitudeChanged(int x, int y, int width, int height,
                                        int* out_x, int* out_y, int* out_width, int* out_height) {
    const auto end_x = add(x, width);
    const auto end_y = add(y, height);
    int peak = 0;
    const auto clip_end_x = std::min(end_x, map_width());
    const auto clip_end_y = std::min(end_y, map_height());
    for (auto ty = std::max(0, y); ty < clip_end_y;) {
        auto next_y = ty;
        for (auto tx = std::max(0, x); tx < clip_end_x;) {
            int left = 0, top = 0, right = map_width(), bottom = map_height();
            const auto node = altitude_node(tx, ty, altitude_levels() - 1, left, top, right, bottom);
            peak = std::max<int>(peak, altitude_tree()[node]);
            tx = right;
            next_y = bottom;
        }
        // The native loop also leaves the candidate end row unchanged for an empty region.
        ty = next_y == ty ? end_y : next_y;
    }
    float min_x = static_cast<float>(static_cast<double>(x) - 2.0);
    float min_y = static_cast<float>(static_cast<double>(y) - 2.0);
    float max_x = static_cast<float>(static_cast<double>(end_x) + 2.0);
    float max_y = static_cast<float>(static_cast<double>(end_y) + 2.0);
    const auto& sun = sun_direction();
    if (sun.z == 0.0F) {
        if (std::bit_cast<unsigned>(sun.x) > 0x80000000U) max_x = static_cast<float>(map_width());
        else if (std::bit_cast<int>(sun.x) > 0) min_x = 0.0F;
        if (std::bit_cast<unsigned>(sun.y) > 0x80000000U) max_y = static_cast<float>(map_height());
        else if (std::bit_cast<int>(sun.y) > 0) min_y = 0.0F;
    } else {
        const auto sx = static_cast<float>(static_cast<double>(sun.x) / sun.z);
        const auto sy = static_cast<float>(static_cast<double>(sun.y) / sun.z);
        const auto altitude = altitude_values()[peak];
        const float px[]{static_cast<float>(x), static_cast<float>(end_x),
                         static_cast<float>(x), static_cast<float>(end_x)};
        const float py[]{static_cast<float>(y), static_cast<float>(y),
                         static_cast<float>(end_y), static_cast<float>(end_y)};
        for (int i = 0; i < 4; ++i) {
            const auto projected_x = static_cast<float>(px[i] - static_cast<double>(altitude) * sx);
            const auto projected_y = static_cast<float>(py[i] - static_cast<double>(altitude) * sy);
            if (projected_x < min_x) min_x = projected_x;
            else if (projected_x > max_x) max_x = projected_x;
            if (projected_y < min_y) min_y = projected_y;
            else if (projected_y > max_y) max_y = projected_y;
        }
    }
    if (std::bit_cast<unsigned>(min_x) > 0x80000000U) min_x = 0.0F;
    if (std::bit_cast<unsigned>(min_y) > 0x80000000U) min_y = 0.0F;
    if (max_x > static_cast<double>(map_width())) max_x = static_cast<float>(map_width());
    if (max_y > static_cast<double>(map_height())) max_y = static_cast<float>(map_height());
    const auto left = ftol_low_word(std::floor(min_x));
    const auto top = ftol_low_word(std::floor(min_y));
    const auto columns = ftol_low_word(std::ceil(max_x) - std::floor(min_x));
    const auto rows = ftol_low_word(std::ceil(max_y) - std::floor(min_y));
    if (out_x) *out_x = left;
    if (out_y) *out_y = top;
    if (out_width) *out_width = columns;
    if (out_height) *out_height = rows;
    Terrain_RecomputeShades(left, top, columns, rows);
}

void Terrain_RecomputeShades(int x, int y, int width, int height) {
    const auto left = std::max(0, x);
    const auto top = std::max(0, y);
    const auto right = std::min(map_width(), add(x, width));
    const auto bottom = std::min(map_height(), add(y, height));
    if (right <= left || bottom <= top) return;
    const auto columns = right - left + 2;
    void* allocation = dk_malloc(static_cast<std::uint32_t>(columns) * 2U * sizeof(ShadeSample));
    if (!allocation) {
        ::dk::Debug_Assert(0x57A, original_data::str_005C5458,
                                   original_data::str_005C5450);
    }
    auto* current = static_cast<ShadeSample*>(allocation);
    auto* prior = current + columns;
    for (int tx = left - 1; tx <= right; ++tx) {
        Terrain_SetupCellNormal(&prior[tx - left + 1].normals, tx, top - 1);
    }
    const auto accumulate = [](VECTOR3& total, const VECTOR3& next) {
        total.x += next.x;
        total.y += next.y;
        total.z += next.z;
    };
    for (int ty = top; ty <= bottom; ++ty) {
        Terrain_SetupCellNormal(&current[0].normals, left - 1, ty);
        for (int tx = left; tx <= right; ++tx) {
            const auto i = tx - left + 1;
            auto& sample = current[i];
            Terrain_SetupCellNormal(&sample.normals, tx, ty);
            const bool odd = ((static_cast<unsigned>(tx) + ty) & 1U) != 0;
            VECTOR3 sum{};
            const auto& nw = prior[i - 1].normals;
            const auto& ne = prior[i].normals;
            const auto& sw = current[i - 1].normals;
            sum.x = odd ? nw.first.x : nw.second.x;
            const auto& base = odd ? nw.first : nw.second;
            sum.y += base.y;
            sum.z += base.z;
            if (odd) accumulate(sum, nw.second);
            accumulate(sum, ne.first);
            if (odd) accumulate(sum, ne.second);
            if (odd) accumulate(sum, sw.first);
            accumulate(sum, sw.second);
            accumulate(sum, sample.normals.first);
            if (odd) accumulate(sum, sample.normals.second);
            const auto scale = odd ? 0.125F : 0.25F;
            sample.average = {sum.x * scale, sum.y * scale, sum.z * scale};
            const auto encode = [](float value) {
                return static_cast<std::uint8_t>(std::clamp(ftol_low_word(std::floor(value * 63.5 + 64.0)), 0, 127));
            };
            sample.x = encode(sample.average.x);
            sample.y = encode(sample.average.y);
            if (ty <= top) continue;
            auto px = static_cast<int>(prior[i].x) << 5;
            auto py = static_cast<int>(prior[i].y) << 5;
            const auto step_x = shade_step((static_cast<int>(sample.x) << 5) - px);
            const auto step_y = shade_step((static_cast<int>(sample.y) << 5) - py);
            for (auto& pair : prior[i].intermediate) {
                pair[0] = px;
                pair[1] = py;
                px = add(px, step_x);
                py = add(py, step_y);
            }
            if (tx <= left) continue;
            std::uint32_t packed = 0;
            for (int row = 0; row < 3; ++row) {
                auto vx = prior[i - 1].intermediate[row][0];
                auto vy = prior[i - 1].intermediate[row][1];
                const auto dx = shade_step(prior[i].intermediate[row][0] - vx);
                const auto dy = shade_step(prior[i].intermediate[row][1] - vy);
                for (int col = 0; col < 3; ++col) {
                    if (row != 1 || col != 1) {
                        const auto index = static_cast<unsigned>((vx >> 5) + (vy & ~31) * 8);
                        const auto fine = phong_shade(index);
                        auto coarse = fine_to_coarse()[fine];
                        const auto triangle = shade_triangles()[(odd ? 9 : 0) + row * 3 + col];
                        const auto dot = triangle == 0 ? nw.first_sun_dot : nw.second_sun_dot;
                        constexpr float third = 0.3333333432674408F;
                        if (std::bit_cast<int>(dot) < 0x38D1B717 ||
                            Terrain_RayHitsSurface(tx - 1, ty - 1, col * third, row * third, &sun_direction())) {
                            coarse = coarse >= 4 ? 2 : 1;
                        }
                        packed = (packed << 3U) | coarse;
                    }
                    vx = add(vx, dx);
                    vy = add(vy, dy);
                }
            }
            auto* cell = Line_GetElement(tx - 1, ty - 1, original_data::str_005C4CB8, 0x1D);
            cell->terrain_flags = static_cast<std::uint16_t>(packed);
            cell->shade_flags = static_cast<std::uint8_t>(packed >> 16U);
        }
        std::swap(prior, current);
    }
    dk_free(&allocation);
}

void Terrain_SetupCellNormal(TERRAIN_NORMALS* normals, int x, int y) {
    if (x < 0 || x >= map_width() || y < 0 || y >= map_height()) {
        const auto& normal = original_data::terrain_default_normal;
        normals->first = {normal[0], normal[1], normal[2]};
        normals->second = normals->first;
        return;
    }
    const auto right = x == map_width() - 1 ? x : x + 1;
    const auto bottom = y == map_height() - 1 ? y : y + 1;
    const auto normal = [](int dx, int dy, bool flip_x, bool flip_y) {
        const auto length = reciprocal_lengths()[std::abs(dx) * 32 + std::abs(dy)];
        const auto z = [](int delta) {
            const auto magnitude = altitude_values()[std::abs(delta)];
            return delta < 0 ? -magnitude : magnitude;
        };
        const auto px = static_cast<float>(static_cast<double>(z(dx)) * length);
        const auto py = static_cast<float>(static_cast<double>(z(dy)) * length);
        return VECTOR3{flip_x ? -px : px, flip_y ? -py : py, length};
    };
    const auto publish = [](VECTOR3& vector, float& dot, VECTOR3 computed) {
        vector = computed;
        const auto& sun = sun_direction();
        dot = static_cast<float>((static_cast<double>(sun.z) * computed.z +
                                  static_cast<double>(sun.x) * computed.x) +
                                  static_cast<double>(sun.y) * computed.y);
    };
    if ((static_cast<unsigned>(x) + y) & 1U) {
        const auto top_right = altitude_at(right, y, original_data::str_005C52A0, 0x4AF);
        const auto top_left = altitude_at(x, y, original_data::str_005C52C4, 0x4B0);
        const auto bottom_right = altitude_at(right, bottom, original_data::str_005C52E8, 0x4B1);
        publish(normals->second, normals->second_sun_dot,
                normal(top_left - top_right, bottom_right - top_right, false, true));
        const auto bottom_left = altitude_at(x, bottom, original_data::str_005C530C, 0x4CA);
        const auto east = altitude_at(right, bottom, original_data::str_005C5330, 0x4CB);
        const auto north = altitude_at(x, y, original_data::str_005C5354, 0x4CC);
        publish(normals->first, normals->first_sun_dot,
                normal(east - bottom_left, north - bottom_left, true, false));
    } else {
        const auto top_left = altitude_at(x, y, original_data::str_005C5378, 0x4EE);
        const auto east = altitude_at(right, y, original_data::str_005C539C, 0x4EF);
        const auto south = altitude_at(x, bottom, original_data::str_005C53C0, 0x4F0);
        publish(normals->first, normals->first_sun_dot,
                normal(east - top_left, south - top_left, true, true));
        const auto bottom_right = altitude_at(right, bottom, original_data::str_005C53E4, 0x509);
        const auto west = altitude_at(x, bottom, original_data::str_005C5408, 0x50A);
        const auto north = altitude_at(right, y, original_data::str_005C542C, 0x50B);
        publish(normals->second, normals->second_sun_dot,
                normal(west - bottom_right, north - bottom_right, false, false));
    }
}

void Terrain_Init(std::int32_t width, std::int32_t height) {
    const auto factor = original_data::terrain_shade_factor;
    const auto one = original_data::terrain_one;
    const auto numerator = original_data::terrain_interpolation_numerator;
    for (std::int32_t y = 0; y < 32; ++y) {
        for (std::int32_t x = 0; x < 32; ++x) {
            reciprocal_lengths()[y * 32 + x] = static_cast<float>(
                numerator / std::sqrt(static_cast<double>(x * x + y * y) * factor + one));
        }
    }
    const auto azimuth = original_data::terrain_light_azimuth;
    const auto elevation = original_data::terrain_light_elevation;
    const float x = static_cast<float>(std::cos(azimuth));
    const float y = static_cast<float>(std::sin(azimuth));
    const float z = static_cast<float>(std::tan(elevation));
    const auto length = std::sqrt((static_cast<double>(y) * y + static_cast<double>(z) * z) +
                                  static_cast<double>(x) * x);
    const auto reciprocal = one / length;
    sun_direction() = {-static_cast<float>(x * reciprocal), -static_cast<float>(y * reciprocal),
                       -static_cast<float>(z * reciprocal)};

    const float negative = static_cast<float>(std::cos(original_data::terrain_shade_negative_angle));
    const float inner = static_cast<float>(std::cos(original_data::terrain_shade_inner_angle));
    const float outer = static_cast<float>(std::cos(original_data::terrain_shade_outer_angle));
    shade_negative_scale() = std::bit_cast<std::uint32_t>(negative) > 0xB8D1B717U ? -one / negative : 0.0F;
    const auto epsilon = original_data::terrain_distance_epsilon;
    shade_positive_scale() = static_cast<double>(outer) + epsilon < inner ?
        static_cast<float>(one / (static_cast<double>(inner) - outer)) : 0.0F;
    shade_outer_cos() = outer;
    reset_altitude_tree(width, height);

    const auto altitude_factor = original_data::terrain_altitude_factor;
    for (std::int32_t i = 0; i < 32; ++i) altitude_values()[i] = static_cast<float>(i) * altitude_factor;
    Terrain_SetupFine2CoarseShades();
}

} // namespace dk
