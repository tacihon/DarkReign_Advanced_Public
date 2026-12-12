#pragma once

#include "aibuild_team_records.h"
#include "linklist.h"
#include "stratmap_records.h"

namespace dk {

struct AI_SQUAD;

#if defined(DARKREIGN_RUNTIME_DATA)
using AiTeamList = C_LINKED_LIST;
#else
struct AiTeamList {
    std::int32_t modified;
    StoredData<C_LIST_CELL> cached_cell;
    std::int32_t count;
    StoredData<C_LIST_CELL> head, tail;
};
#endif
DK_ASSERT_SIZE(AiTeamList, 0x14);

struct AiTeamTargetCell {
    std::int32_t priority_00, unknown_04, priority_08, threat, relaxed_threat;
    float death_differential;
    std::int32_t unit_count, priority_1c, priority_20, priority_24, priority_28, priority_2c, priority_30, priority_34;
    std::int32_t field_38, field_3c, field_40;
    std::uint16_t x, y;
    std::byte unknown_48[0x18];
    StoredData<AI_SQUAD> squad;
    std::int32_t unknown_64, squad_kind, field_6c;
    std::uint8_t field_70, unknown_71[3];
};
DK_ASSERT_SIZE(AiTeamTargetCell, 0x74);
DK_ASSERT_OFFSET(AiTeamTargetCell, priority_08, 0x08);
DK_ASSERT_OFFSET(AiTeamTargetCell, threat, 0x0C);
DK_ASSERT_OFFSET(AiTeamTargetCell, relaxed_threat, 0x10);
DK_ASSERT_OFFSET(AiTeamTargetCell, death_differential, 0x14);
DK_ASSERT_OFFSET(AiTeamTargetCell, unit_count, 0x18);
DK_ASSERT_OFFSET(AiTeamTargetCell, priority_28, 0x28);
DK_ASSERT_OFFSET(AiTeamTargetCell, priority_30, 0x30);
DK_ASSERT_OFFSET(AiTeamTargetCell, priority_34, 0x34);
DK_ASSERT_OFFSET(AiTeamTargetCell, field_38, 0x38);
DK_ASSERT_OFFSET(AiTeamTargetCell, field_3c, 0x3C);
DK_ASSERT_OFFSET(AiTeamTargetCell, field_40, 0x40);
DK_ASSERT_OFFSET(AiTeamTargetCell, x, 0x44);
DK_ASSERT_OFFSET(AiTeamTargetCell, y, 0x46);
DK_ASSERT_OFFSET(AiTeamTargetCell, squad, 0x60);
DK_ASSERT_OFFSET(AiTeamTargetCell, squad_kind, 0x68);
DK_ASSERT_OFFSET(AiTeamTargetCell, field_6c, 0x6C);
DK_ASSERT_OFFSET(AiTeamTargetCell, field_70, 0x70);

using AiTeamTargetSlot = StoredData<AiTeamTargetCell>;
using AiTeamTargetRow = StoredData<AiTeamTargetSlot>;
using AiTeamControlRow = StoredData<std::int32_t>;
DK_ASSERT_SIZE(AiTeamTargetSlot, 4);
DK_ASSERT_SIZE(AiTeamTargetRow, 4);
DK_ASSERT_SIZE(AiTeamControlRow, 4);

struct AI_TEAM {
    std::int32_t index, constructor_argument;
    AiTeamList lists[3];
    std::int32_t next_squad_id;
    StoredData<AIP> profile;
    std::byte unknown_0x4C[0x24];
    std::int32_t peak_threat, enemy_units;
    std::byte unknown_0x78[0xC];
    std::int32_t rows, columns;
    StoredData<AiTeamTargetRow> targets;
    StoredData<AiTeamControlRow> control, control_distance;
    std::int32_t maximum_control_distance;
    StoredData<AiTeamControlRow> explored, explored_distance;
    std::int32_t planning_phase, planning_clean, phase_ac, phase_b0, squads_ready;
    std::int32_t sub_ready, matches_ready, storage_ready, resources_ready, squads_updated, phase_cc;
    std::int32_t goal_index;
    StoredData<void> sorted_goals, sorted_matches, active_goals, active_matches;
    std::int32_t match_index, assigned_strength;
    std::byte unknown_0xEC[4];
    AibuildTeamConstruction construction;
    StoredData<StrategyPartitionRow> grid;
    std::byte unknown_0x1024[4];
};
DK_ASSERT_SIZE(AI_TEAM, 0x1028);
DK_ASSERT_OFFSET(AI_TEAM, index, 0);
DK_ASSERT_OFFSET(AI_TEAM, constructor_argument, 4);
DK_ASSERT_OFFSET(AI_TEAM, lists, 8);
DK_ASSERT_OFFSET(AI_TEAM, next_squad_id, 0x44);
DK_ASSERT_OFFSET(AI_TEAM, profile, 0x48);
DK_ASSERT_OFFSET(AI_TEAM, peak_threat, 0x70);
DK_ASSERT_OFFSET(AI_TEAM, enemy_units, 0x74);
DK_ASSERT_OFFSET(AI_TEAM, rows, 0x84);
DK_ASSERT_OFFSET(AI_TEAM, columns, 0x88);
DK_ASSERT_OFFSET(AI_TEAM, targets, 0x8C);
DK_ASSERT_OFFSET(AI_TEAM, control, 0x90);
DK_ASSERT_OFFSET(AI_TEAM, control_distance, 0x94);
DK_ASSERT_OFFSET(AI_TEAM, explored, 0x9C);
DK_ASSERT_OFFSET(AI_TEAM, explored_distance, 0xA0);
DK_ASSERT_OFFSET(AI_TEAM, planning_phase, 0xA4);
DK_ASSERT_OFFSET(AI_TEAM, planning_clean, 0xA8);
DK_ASSERT_OFFSET(AI_TEAM, phase_cc, 0xCC);
DK_ASSERT_OFFSET(AI_TEAM, goal_index, 0xD0);
DK_ASSERT_OFFSET(AI_TEAM, sorted_goals, 0xD4);
DK_ASSERT_OFFSET(AI_TEAM, sorted_matches, 0xD8);
DK_ASSERT_OFFSET(AI_TEAM, active_goals, 0xDC);
DK_ASSERT_OFFSET(AI_TEAM, active_matches, 0xE0);
DK_ASSERT_OFFSET(AI_TEAM, match_index, 0xE4);
DK_ASSERT_OFFSET(AI_TEAM, assigned_strength, 0xE8);
DK_ASSERT_OFFSET(AI_TEAM, construction, AibuildTeamConstruction::offset);
DK_ASSERT_OFFSET(AI_TEAM, grid, 0x1020);

} // namespace dk
