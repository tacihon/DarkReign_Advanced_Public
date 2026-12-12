#if defined(DARKREIGN_RUNTIME_DATA)
#include "endcond.h"

#include "building_actor_record.h"
#include "building_type_records.h"
#include "engine_trace.h"
#include "scenario_team_fields.h"
#include "team.h"

#include <array>
#include <bit>
#include <stdexcept>

namespace dk {
namespace {
using portmaster::LegacyRef;
using portmaster::LegacyWord;
using portmaster::load_word;

constexpr int team_count = ScenarioTeamFields::count;
constexpr int neutral_team = 8;
constexpr int enemy_relation = 1;
constexpr int allied_relation = 4;
constexpr unsigned team_buildings = 0xF8;
constexpr unsigned team_unit_count = 0x108;

DK_GLOBAL_ARRAY(int, initial_buildings, team_count, 0x00718AD0U)
DK_GLOBAL_ARRAY(int, other_initial_units, team_count, 0x00718B00U)
DK_GLOBAL_ARRAY(int, initial_units, team_count, 0x00718B30U)
DK_GLOBAL_ARRAY(int, other_initial_buildings, team_count, 0x00718B60U)
DK_GLOBAL(StoredData<BUILDING>, world_buildings, 0x0071792CU)
// Stock NET_multiplay (0x0058D400) returns this word unchanged.
DK_GLOBAL(std::int32_t, multiplayer_active, 0x0060F4F4U)
DK_GLOBAL(std::int32_t, skirmish_active, 0x0074F294U)
DK_GLOBAL(std::uint8_t, allied_victory, 0x0074F176U)

auto& memory() { return portmaster::EnginePlatform::current().memory(); }

void check_team(int team) {
    if (team < 0 || team >= team_count) throw std::out_of_range("Victory criterion TEAM index");
}

int unit_count(int team) { return ScenarioTeamFields::get<team_unit_count>(team); }

LegacyWord building_head(int team) {
    const auto team_address = ScenarioTeamFields::base + ScenarioTeamFields::stride * static_cast<LegacyWord>(team);
    return load_word(memory().resolve(team_address + team_buildings, 4));
}

template<class T>
const T* resolve(LegacyWord word) { return memory().get(LegacyRef<const T>{word}); }

int operand(const END_CRITERIA* criterion, unsigned offset) {
    if (!criterion) throw std::invalid_argument("Null victory criterion");
    return std::bit_cast<int>(load_word(reinterpret_cast<const std::byte*>(criterion) + offset));
}

int add(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) + static_cast<unsigned>(right));
}

int multiply(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) * static_cast<unsigned>(right));
}

template<class Visit>
void each_world_building(Visit visit) {
    for (auto word = load_word(&world_buildings()); auto* building = resolve<BUILDING>(word);
         word = load_word(&building->next)) {
        check_team(building->team);
        visit(*building);
    }
}

int check_elimination(int team, bool preserve_allies) {
    check_team(team);
    bool victory = true;
    for (int other = 0; other < neutral_team; ++other) {
        if (preserve_allies ? Team_GetRelation(other, team) == allied_relation &&
                              Team_GetRelation(team, other) == allied_relation :
                              other == team)
            continue;

        int builders = 0;
        for (auto word = building_head(other); auto* building = resolve<BUILDING>(word);
             word = load_word(&building->team_next)) {
            if (!Endcond_ProducerBuilding(building)) victory = false;
            else if (load_word(&building->builder)) ++builders;
        }
        // TEAM's total includes detached/off-map actors; each producer with a
        // builder offsets one unit, without testing the builder's identity.
        if (unit_count(other) > builders) return 0;
    }
    return victory;
}

template<class Counts>
int enemy_total(int team, Counts counts) {
    check_team(team);
    int total = 0;
    for (int other = 0; other < team_count; ++other)
        if (Team_GetRelation(team, other) == enemy_relation) total = add(total, counts(other));
    return total;
}

int enemy_remaining_limit(int initial, const END_CRITERIA* criterion) {
    // Enemy variants use percent eliminated, unlike the named-team variants.
    return add(initial, multiply(operand(criterion, 8), initial) / -100);
}
} // namespace

void __fastcall Endcond_GrabCurrentState() {
    DK_HIT(Endcond_GrabCurrentState);
    std::array<int, team_count> buildings{};
    each_world_building([&](const BUILDING& building) { ++buildings[building.team]; });

    for (int team = 0; team < team_count; ++team) {
        initial_units()[team] = unit_count(team);
        initial_buildings()[team] = buildings[team];
    }
    for (int team = 0; team < team_count; ++team) {
        int units = 0, count = 0;
        for (int other = 0; other < team_count; ++other) {
            if (other == team) continue;
            units = add(units, initial_units()[other]);
            count = add(count, initial_buildings()[other]);
        }
        other_initial_units()[team] = units;
        other_initial_buildings()[team] = count;
    }
}

int __fastcall Endcond_ProducerBuilding(const BUILDING* building) {
    DK_HIT(Endcond_ProducerBuilding);
    if (!building) throw std::invalid_argument("Null victory building");
    const auto* type = resolve<BUILDING_TYPE>(load_word(&building->type));
    if (!type) throw std::logic_error("Victory building has no definition");
    for (const auto& resource : type->resources)
        if (resource.rate > 0) return 1;
    return 0;
}

int __fastcall Endcond_CheckKillTeamUnits(int, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckKillTeamUnits);
    const int team = operand(criterion, 4);
    check_team(team);
    return unit_count(team) <= multiply(initial_units()[team], operand(criterion, 8)) / 100;
}

int __fastcall Endcond_CheckDestroyTeamBuildings(int, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckDestroyTeamBuildings);
    const int team = operand(criterion, 4);
    check_team(team);
    const int maximum = multiply(initial_buildings()[team], operand(criterion, 8)) / 100;
    int remaining = 0;
    each_world_building([&](const BUILDING& building) {
        if (building.team == team && !Endcond_ProducerBuilding(&building)) ++remaining;
    });
    return remaining <= maximum;
}

int __fastcall Endcond_CheckKillEnemyUnits(int team, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckKillEnemyUnits);
    const int initial = enemy_total(team, [](int other) { return initial_units()[other]; });
    return enemy_total(team, unit_count) <= enemy_remaining_limit(initial, criterion);
}

int __fastcall Endcond_CheckDestroyEnemyBuildings(int team, const END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckDestroyEnemyBuildings);
    const int initial = enemy_total(team, [](int other) { return initial_buildings()[other]; });
    int remaining = 0;
    each_world_building([&](const BUILDING& building) {
        if (Team_GetRelation(team, building.team) == enemy_relation) ++remaining;
    });
    return remaining <= enemy_remaining_limit(initial, criterion);
}

int __fastcall Endcond_CheckKillAll(int team) {
    DK_HIT(Endcond_CheckKillAll);
    return check_elimination(team, true);
}

int __fastcall Endcond_CheckKillAllAndAllies(int team) {
    DK_HIT(Endcond_CheckKillAllAndAllies);
    return check_elimination(team, false);
}

int __fastcall Endcond_CheckDefaultWinCond(int team) {
    DK_HIT(Endcond_CheckDefaultWinCond);
    return check_elimination(team, (multiplayer_active() || skirmish_active()) && allied_victory());
}

} // namespace dk
#endif
