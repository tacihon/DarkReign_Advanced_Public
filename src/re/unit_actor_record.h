#pragma once

#include "unit_type_record.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include "building_id_record.h"
#include "seemap_records.h"
#include "unit_id_record.h"

namespace dk {

struct PART;
struct DISPLAY_ELEMENT;
struct TRAIL;

// Actor storage, distinct from UNIT_TYPE. Unknown and currently unported
// inline subsystems keep their original extents.
struct UNIT {
    StoredData<UNIT_TYPE> type;
    std::int32_t id, category, map_level;
    std::uint8_t team;
    std::byte unknown_0x11[3];
    std::uint32_t idle_delay;
    std::uint32_t flags;
    BUILD_ID building_target{{}, 0};
    std::uint8_t visibility[9];
    std::byte unknown_0x2D[9];
    std::uint8_t initial_team_by_view[9];
    std::byte unknown_0x3F[0x15];
    StoredData<TRAIL> local_trail;
    std::byte unknown_0x58[0x70];
    std::int32_t tenacity, autonomy, self_preservation;
    std::int32_t initial_tenacity, initial_autonomy, initial_self_preservation;
    std::int32_t hp;
    std::byte unknown_0xE4[4];
    std::int32_t definition_value_e8;
    std::byte unknown_0xEC[4];
    std::uint32_t last_hit;
    std::byte unknown_0xF4[0x38];
    std::int32_t tile_x, tile_y, pixel_x, pixel_y;
    SEEMAP visibility_map;
    std::byte unit_list[0xC];
    BUILD_ID building_handle_168{{}, 0}, building_handle_170{{}, 0};
    UNIT_ID unit_handle_178, unit_handle_180;
    std::byte unknown_0x188[0x20];
    std::byte empty_path[0x14];
    std::byte unknown_0x1BC[4];
    std::int32_t path_target_x, path_target_y;
    std::byte unknown_0x1C8[8];
    std::int32_t destination_x, destination_y;
    std::byte unknown_0x1D8[2];
    std::uint8_t interpolation;
    std::byte unknown_0x1DB[0x3D];
    StoredData<PART> primary_part;
    portmaster::LegacyRef<UNIT> next, previous;
    portmaster::LegacyRef<UNIT> grid_next, grid_previous;
    portmaster::LegacyRef<UNIT> tile_next, tile_previous;
    StoredData<DISPLAY_ELEMENT> element;
    std::byte unknown_0x238[0x80];
    std::int32_t definition_value_2b8;
    std::byte unknown_0x2BC[0xC];
    std::int32_t initial_state_2c8;
    std::byte unknown_0x2CC[4];
    BUILD_ID building_handle_2d0{{}, 0};
    std::byte unknown_0x2D8[0x10];
};
DK_ASSERT_SIZE(UNIT, 0x2E8);
DK_ASSERT_OFFSET(UNIT, type, 0);
DK_ASSERT_OFFSET(UNIT, id, 4);
DK_ASSERT_OFFSET(UNIT, category, 8);
DK_ASSERT_OFFSET(UNIT, map_level, 0x0C);
DK_ASSERT_OFFSET(UNIT, team, 0x10);
DK_ASSERT_OFFSET(UNIT, idle_delay, 0x14);
DK_ASSERT_OFFSET(UNIT, flags, 0x18);
DK_ASSERT_OFFSET(UNIT, building_target, 0x1C);
DK_ASSERT_OFFSET(UNIT, visibility, 0x24);
DK_ASSERT_OFFSET(UNIT, initial_team_by_view, 0x36);
DK_ASSERT_OFFSET(UNIT, local_trail, 0x54);
DK_ASSERT_OFFSET(UNIT, tenacity, 0xC8);
DK_ASSERT_OFFSET(UNIT, initial_self_preservation, 0xDC);
DK_ASSERT_OFFSET(UNIT, hp, 0xE0);
DK_ASSERT_OFFSET(UNIT, definition_value_e8, 0xE8);
DK_ASSERT_OFFSET(UNIT, last_hit, 0xF0);
DK_ASSERT_OFFSET(UNIT, tile_x, 0x12C);
DK_ASSERT_OFFSET(UNIT, tile_y, 0x130);
DK_ASSERT_OFFSET(UNIT, visibility_map, 0x13C);
DK_ASSERT_OFFSET(UNIT, unit_list, 0x15C);
DK_ASSERT_OFFSET(UNIT, building_handle_168, 0x168);
DK_ASSERT_OFFSET(UNIT, unit_handle_178, 0x178);
DK_ASSERT_OFFSET(UNIT, empty_path, 0x1A8);
DK_ASSERT_OFFSET(UNIT, path_target_x, 0x1C0);
DK_ASSERT_OFFSET(UNIT, destination_x, 0x1D0);
DK_ASSERT_OFFSET(UNIT, interpolation, 0x1DA);
DK_ASSERT_OFFSET(UNIT, primary_part, 0x218);
DK_ASSERT_OFFSET(UNIT, next, 0x21C);
DK_ASSERT_OFFSET(UNIT, previous, 0x220);
DK_ASSERT_OFFSET(UNIT, grid_next, 0x224);
DK_ASSERT_OFFSET(UNIT, grid_previous, 0x228);
DK_ASSERT_OFFSET(UNIT, tile_next, 0x22C);
DK_ASSERT_OFFSET(UNIT, tile_previous, 0x230);
DK_ASSERT_OFFSET(UNIT, element, 0x234);
DK_ASSERT_OFFSET(UNIT, definition_value_2b8, 0x2B8);
DK_ASSERT_OFFSET(UNIT, initial_state_2c8, 0x2C8);
DK_ASSERT_OFFSET(UNIT, building_handle_2d0, 0x2D0);

inline constexpr std::uint32_t unit_on_map = 2;

} // namespace dk
#endif
