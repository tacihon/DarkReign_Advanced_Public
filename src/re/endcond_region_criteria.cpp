#if defined(DARKREIGN_RUNTIME_DATA)
#include "endcond.h"

#include "engine_trace.h"
#include "line.h"
#include "mapgrid_record.h"
#include "region_record.h"
#include "scenario_team_fields.h"
#include "team.h"
#include "unit_actor_record.h"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace dk {
namespace {
using portmaster::LegacyRef;
using portmaster::LegacyWord;
using portmaster::load_word;

constexpr int team_count = ScenarioTeamFields::count;
constexpr int enemy_relation = 1;
constexpr int unit_category_count = 5;
constexpr unsigned unit_heads_offset = 0xE4;
constexpr int grid_cell_tiles = 16;
constexpr int pixels_per_tile = 24;
using GridRow = StoredData<MAPGRID_CELL>;
DK_GLOBAL(StoredData<GridRow>, grid_rows, 0x005CE46CU)

auto& memory() { return portmaster::EnginePlatform::current().memory(); }

void check_team(int team) {
    if (team < 0 || team >= team_count) throw std::out_of_range("Region criterion TEAM index");
}

LegacyWord criterion_word(const END_CRITERIA& criterion, unsigned offset) {
    return load_word(reinterpret_cast<const std::byte*>(&criterion) + offset);
}

const REGION* region_of(const END_CRITERIA* criterion) {
    if (!criterion) throw std::invalid_argument("Null region criterion");
    return memory().get(LegacyRef<const REGION>{criterion_word(*criterion, 0xC)});
}

template<class T>
const T& row_element(LegacyWord row, int index) {
    return *memory().get(LegacyRef<const T>{
        memory().offset(row, index * static_cast<std::ptrdiff_t>(sizeof(T)))});
}

struct Bounds {
    int left, top, right, bottom;

    bool contains(const UNIT& unit) const {
        return unit.tile_x >= left && unit.tile_x <= right &&
               unit.tile_y >= top && unit.tile_y <= bottom;
    }
};

Bounds tile_bounds(const REGION& region) {
    return {region.x / pixels_per_tile, region.y / pixels_per_tile,
            region.right_or_radius / pixels_per_tile, region.bottom / pixels_per_tile};
}

int distance_axis(int center, int tile) {
    const auto delta = static_cast<unsigned>(center) - static_cast<unsigned>(tile);
    return std::bit_cast<int>(std::bit_cast<int>(delta) < 0 ? 0U - delta : delta);
}

bool circle_contains(const Bounds& bounds, const UNIT& unit) {
    const auto rows = load_word(&line_hyp_rows());
    if (!line_initialized() || !rows || map_width() <= 0 || map_height() <= 0)
        throw std::logic_error("Region circle requires initialized Line distance rows");
    const int dx = distance_axis(bounds.left, unit.tile_x);
    const int dy = distance_axis(bounds.top, unit.tile_y);
    // Line_GetHyps uses [0][0] and its stock diagnostic for an out-of-map delta.
    const bool on_map = dx >= 0 && dx < map_width() && dy >= 0 && dy < map_height();
    const auto row = load_word(&row_element<HypRow>(rows, on_map ? dy : 0));
    if (!row) throw std::logic_error("Missing Line distance row");
    (void)row_element<std::int32_t>(row, on_map ? dx : 0);
    const auto distance = Line_GetHyps(dx, dy, reinterpret_cast<const char*>(va_to_addr(0x005E62D0U)), 0x29B);
    return static_cast<unsigned>(distance) / 100U <= static_cast<unsigned>(bounds.right);
}

bool relation_query(const REGION& region, int team, int relation) {
    const auto shape = static_cast<std::uint8_t>(region.type);
    if (shape != 0 && shape != 1) return false;
    check_team(team);
    const auto bounds = tile_bounds(region);
    const int first_team = relation ? 0 : team;
    const int end_team = relation ? team_count : team + 1;
    // Iterate_UnitInit(..., 6) selects the five on-map category chains, not +0xE0.
    for (int other = first_team; other < end_team; ++other) {
        if (relation && !(Team_GetRelation(team, other) & relation)) continue;
        const auto base = ScenarioTeamFields::base + ScenarioTeamFields::stride * static_cast<unsigned>(other);
        for (unsigned category = 0; category < unit_category_count; ++category) {
            auto link = load_word(memory().resolve(base + unit_heads_offset + 4 * category, 4));
            while (link) {
                const auto* unit = memory().get(LegacyRef<const UNIT>{link});
                if (shape == 0 ? bounds.contains(*unit) : circle_contains(bounds, *unit)) return true;
                link = unit->next.value;
            }
        }
    }
    return false;
}

bool grid_query(Bounds bounds, int team, int target, bool enemy) {
    if (map_width() <= 0 || map_height() <= 0)
        throw std::logic_error("Region rectangle requires initialized map dimensions");
    bounds.left = std::max(bounds.left, 0);
    bounds.top = std::max(bounds.top, 0);
    bounds.right = std::min(bounds.right, map_width() - 1);
    bounds.bottom = std::min(bounds.bottom, map_height() - 1);
    if (bounds.left > bounds.right || bounds.top > bounds.bottom) return false;
    const auto rows = load_word(&grid_rows());
    if (!rows) throw std::logic_error("Region rectangle requires initialized Mapgrid rows");

    for (int other = 0; other < team_count; ++other) {
        if (enemy && other == team) continue;
        for (int y = bounds.top / grid_cell_tiles; y <= bounds.bottom / grid_cell_tiles; ++y) {
            const auto row = load_word(&row_element<GridRow>(rows, y));
            if (!row) throw std::logic_error("Missing region Mapgrid row");
            for (int x = bounds.left / grid_cell_tiles; x <= bounds.right / grid_cell_tiles; ++x) {
                const auto& cell = row_element<MAPGRID_CELL>(row, x);
                auto link = load_word(&cell.unit_heads[other].address);
                while (link) {
                    const auto* unit = memory().get(LegacyRef<const UNIT>{link});
                    if (bounds.contains(*unit)) {
                        const int viewed_team = unit->initial_team_by_view[team];
                        const bool matches = enemy ? Team_GetRelation(team, viewed_team) == enemy_relation :
                                                     viewed_team == target;
                        // The Mapgrid iterator accepts all categories (6). These
                        // additional occupancy exclusions belong to Endcond.
                        const auto state = load_word(reinterpret_cast<const std::byte*>(unit) + 0x100);
                        if (matches && !(unit->flags & 8U) && state != 3 && unit->category != 4)
                            return true;
                    }
                    link = unit->grid_next.value;
                }
            }
        }
    }
    return false;
}

bool specific_query(int team, const END_CRITERIA* criterion, bool enemy) {
    const auto* region = region_of(criterion);
    if (!region) return false;
    const auto shape = static_cast<std::uint8_t>(region->type);
    const auto target = std::bit_cast<int>(criterion_word(*criterion, 4));
    if (shape == 1) return relation_query(*region, enemy ? team : target, enemy ? enemy_relation : 0);
    if (shape != 0) return false;
    check_team(team);
    return grid_query(tile_bounds(*region), team, target, enemy);
}
} // namespace

int __fastcall Endcond_CheckTeamInRegion(int team, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckTeamInRegion);
    return specific_query(team, criterion, false);
}

int __fastcall Endcond_CheckEnemyInRegion(int team, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckEnemyInRegion);
    return specific_query(team, criterion, true);
}

int __fastcall Endcond_CheckInRegion(int team, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckInRegion);
    const auto* region = region_of(criterion);
    return region && relation_query(*region, team, 0);
}

} // namespace dk
#endif
