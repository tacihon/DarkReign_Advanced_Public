#include "endcond.h"
#include "dk_data.h"
#include "ai.h"
#include "debug.h"
#include "display.h"
#include "error.h"
#include "genllist.h"
#include "net.h"
#include "prereq.h"
#include "sound.h"
#include "tfparse.h"
#include "tlog.h"
#include "unitinit.h"

#include "build.h"
#include "dk_globals.h"
#include "gamemsg.h"
#include "iterate.h"
#include "region.h"
#include "team.h"
#include "unitmisc.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <type_traits>

namespace dk {
namespace {

inline auto& objective_names() noexcept { return ::dk::g_objective_names; }
inline auto& primary_trees() noexcept { return ::dk::g_primary_condition_trees; }
inline auto& secondary_trees() noexcept { return ::dk::g_secondary_condition_trees; }
std::uint8_t mission_flags_storage[8]{};
inline auto& mission_flags() noexcept { return mission_flags_storage; }
struct flag_masks_array_layout { int values[8]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& flag_masks() noexcept {
    static auto value = std::bit_cast<flag_masks_array_layout>(original_data::objective_flag_masks);
    return value.values;
}
#else
auto flag_masks_storage = std::bit_cast<flag_masks_array_layout>(original_data::objective_flag_masks);
inline auto& flag_masks() noexcept { return flag_masks_storage.values; }
#endif
auto& objective_counter_a() noexcept { return end_conditions.objective_counter_a; }
auto& objective_counter_b() noexcept { return end_conditions.objective_counter_b; }
auto& marked_items() noexcept { return end_conditions.marked_items; }
auto& dead_item_count() noexcept { return end_conditions.dead_item_count; }
auto& dead_items() noexcept { return end_conditions.dead_items; }
auto& initial_buildings() noexcept { return end_conditions.initial_buildings; }
auto& initial_units() noexcept { return end_conditions.initial_units; }
auto& other_initial_units() noexcept { return end_conditions.other_initial_units; }
auto& other_initial_buildings() noexcept { return end_conditions.other_initial_buildings; }
int aip_team_storage{};
inline auto& aip_team() noexcept { return aip_team_storage; }
inline int& skirmish_active() noexcept { return ::dk::g_instant_action; }
inline auto& allied_victory() noexcept { return ::dk::game_rule_flags[4]; }
inline auto& state_messages() noexcept { return ::dk::tactics_run_options.state_messages; }
inline int& local_team() noexcept { return ::dk::g_viewing_team; }
inline int& process_all_teams() noexcept { return ::dk::g_single_player; }
auto& tree_delay() noexcept { return end_conditions.tree_delay; }
inline auto& old_state_message() noexcept { return ::dk::game_message_slots[14]; }
inline auto& new_state_message() noexcept { return ::dk::game_message_slots[15]; }
inline auto& condition_alert() noexcept { return ::dk::game_message_slots[18]; }
inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }

template<class T>
void free_local(T* pointer) {
    void* storage = pointer;
    dk_free(&storage);
}


template<class... Args>
void log(int line, const char* file, const char* format, Args... args) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(1, format, args...);
}

void log_list_error(int line, const char* file, const char* format) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(2, format);
}

template<class... Args>
void error(int level, int line, const char* file, const char* format, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(level, format, args...);
}

int add(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) + static_cast<unsigned>(b));
}

int subtract(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) - static_cast<unsigned>(b));
}

int multiply(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) * static_cast<unsigned>(b));
}

template<class T, void (* Callback)(T*)>
void destroy_item(void* data) {
    Callback(static_cast<T*>(data));
}

void destroy(GLL* list, std::uintptr_t policy) {
    ::dk::GLL_Destroy(list, reinterpret_cast<GLL_DestroyCallback>(policy));
}

void free_action_data(void* data) {
    dk_free(&data);
}

template<class T, int (* Callback)(T, int)>
int visit_item(void* data, int index) {
    if constexpr (std::is_pointer_v<T>) return Callback(static_cast<T>(data), index);
    else return Callback(static_cast<int>(reinterpret_cast<std::uintptr_t>(data)), index);
}

void free_criteria_payload(END_CRITERIA* criteria) {
    switch (criteria->kind) {
    case 0: case 1:
        GLL_Destroy(criteria->list, destroy_item<END_CRITERIA, Endcond_FreeCriteria>);
        break;
    case 2: case 31: case 33:
        Endcond_FreeCriteria(criteria->child);
        break;
    case 5: case 6: case 19: case 27: case 30:
        free_local(criteria->name);
        break;
    case 7: case 8: case 9: case 10: case 35: case 36:
        destroy(criteria->list, std::uintptr_t{0});
        break;
    case 24:
        free_local(criteria->name);
        break;
    }
}

int check_dead_criteria(END_CRITERIA* criteria) {
    switch (criteria->kind) {
    case 0: case 1:
        GLL_Traverse(criteria->list, visit_item<END_CRITERIA*, Endcond_DeadItemCheckCriteria>);
        break;
    case 2: case 31: case 33:
        Endcond_DeadItemCheckCriteria(criteria->child, 0);
        break;
    case 35:
        if (auto* list = criteria->list) GLL_Traverse(list, visit_item<int, Endcond_DeadItemCheckSingleBuilding>);
        break;
    case 36:
        if (auto* list = criteria->list) GLL_Traverse(list, visit_item<int, Endcond_DeadItemCheckSingleUnit>);
        break;
    }
    return 0;
}

int reset_timer(END_CRITERIA* criteria) {
    if (criteria->kind == 22)
        criteria->arguments[1] = std::bit_cast<int>(static_cast<unsigned>(criteria->arguments[0]) + timer_cycles());
    switch (criteria->kind) {
    case 0: case 1:
        GLL_Traverse(criteria->list, visit_item<END_CRITERIA*, Endcond_CriteriaResetTimerTime>);
        break;
    case 2: case 31: case 33:
        Endcond_CriteriaResetTimerTime(criteria->child, 0);
        break;
    }
    return 0;
}

void close_trees() {
    // Free and Shutdown release local copies without clearing the global tree slots.
    for (int i = 0; i < 9; ++i) {
        if (auto* tree = secondary_trees()[i]) Endcond_CloseCondTree(tree);
        if (auto* tree = primary_trees()[i]) Endcond_CloseCondTree(tree);
    }
}

int count_buildings(int team, END_CRITERIA* criteria, bool begun) {
    int prerequisite = criteria->arguments[3];
    if (!prerequisite) {
        prerequisite = ::dk::PREREQ_WhatIs(criteria->name);
        criteria->arguments[3] = prerequisite;
        if (!prerequisite) {
            log(begun ? 0x34B : 0x312, begun ? original_data::str_005EA6B8 : original_data::str_005EA678,
                begun ? original_data::str_005EA6DC : original_data::str_005EA69C, criteria->name);
            criteria->arguments[3] = -1;
        }
    }
    prerequisite = criteria->arguments[3];
    if (prerequisite == -1) return 0;
    int count = 0;
    for (auto* building = building_head(); building; building = building->next) {
        if (building->team != team) continue;
        const auto* type = building->type;
        if (type->prerequisite_id != prerequisite &&
            (!begun || building->category != 7 ||
                type->upgrade->prerequisite_id != prerequisite)) continue;
        if (!begun && !(building->operational_flags & 1U)) continue;
        if (const auto* region = criteria->region) {
            const auto placement = type->placement;
            const int w = static_cast<int>(((placement >> 16) & 15U) ^ 8U) - 8;
            const int h = static_cast<int>(((placement >> 20) & 15U) ^ 8U) - 8;
            const int x = subtract(multiply(building->tile_x, 24), 12);
            const int y = subtract(multiply(building->tile_y, 24), 12);
            if (region->x > x || region->y > y ||
                region->right_or_radius < add(x, multiply(w, 24)) || region->bottom < add(y, multiply(h, 24))) continue;
        }
        ++count;
    }
    return count >= criteria->arguments[4];
}

template<class Predicate>
int poll_list(END_CRITERIA* criteria, int line, const char* file, const char* format, Predicate remove, bool move = false) {
    const auto list = [&] { return criteria->list; };
    if (!list()) {
        log_list_error(line, file, format);
        return 0;
    }
    ::dk::GLL_First(list());
    while (list()->count >= list()->position && list()->count) {
        const int id = static_cast<int>(reinterpret_cast<std::uintptr_t>(::dk::GLL_Get(list())));
        if (remove(id)) ::dk::GLL_Remove(list());
        ::dk::GLL_Next(list());
    }
    return move ? list()->count <= criteria->arguments[4] : list()->count == 0;
}

int dead_count(int id) {
    for (int i = 0; i < dead_item_count(); ++i) {
        if (dead_items()[i].id == id) return dead_items()[i].count;
    }
    return -1;
}

int relation(int team, int other) {
    return teams()[team].relations[other];
}

const REGION* region_of(const END_CRITERIA* criteria) {
    return criteria->region;
}

int region_query(const REGION* region, int team, int relation) {
    const int x = region->x / 24;
    const int y = region->y / 24;
    const int x2 = region->right_or_radius / 24;
    const auto shape = static_cast<std::uint8_t>(region->type);
    if (shape == 1) {
        return Units_RelationInCircle(x, y, static_cast<unsigned>(x2), team, relation);
    }
    if (shape == 0) {
        return Units_RelationInRectangle(x, y, x2, region->bottom / 24, team, relation);
    }
    return 0;
}

bool region_unit(const UNIT* unit) {
    return !(unit->flags & 8U) && unit->action_state[0] != 3 && unit->category != 4;
}

bool check_specific_region(int team, const END_CRITERIA* criteria, bool enemy) {
    const auto* region = region_of(criteria);
    if (!region) {
        log(enemy ? 0x1F3 : 0x23F, enemy ? original_data::str_005EA5A8 : original_data::str_005EA5DC,
            enemy ? original_data::str_005EA5CC : original_data::str_005EA600);
        return false;
    }
    const auto shape = static_cast<std::uint8_t>(region->type);
    if (shape == 1) return region_query(region, enemy ? team : criteria->arguments[0], enemy ? 1 : 0) != 0;
    if (shape != 0) return false;
    const int x = region->x / 24, y = region->y / 24;
    const int x2 = region->right_or_radius / 24, y2 = region->bottom / 24;
    ITERATOR units{};
    for (int i = 0; i < 9; ++i) {
        if (enemy && i == team) continue;
        Iterate_UnitInitMapGrid(&units, i, 0, 6, x, y, x2, y2);
        while (auto* unit = Iterate_UnitNextMapGrid(&units)) {
            const int visible_team = unit->known_team[team];
            const bool matches = enemy ? Team_GetRelation(team, visible_team) == 1 : visible_team == criteria->arguments[0];
            if (matches && region_unit(unit)) return true;
        }
    }
    return false;
}

int check_elimination(int team, bool preserve_allies) {
    bool victory = true;
    ITERATOR buildings{};
    for (int other = 0; other < 8; ++other) {
        if (preserve_allies ? Team_GetRelation(other, team) == 4 && Team_GetRelation(team, other) == 4 : other == team) continue;
        int builders = 0;
        Iterate_BuildInit(&buildings, other, 0);
        while (auto* building = Iterate_BuildNext(&buildings)) {
            if (!Endcond_ProducerBuilding(building)) victory = false;
            else if (building->builder) ++builders;
        }
        if (teams()[other].unit_count > builders) return 0;
    }
    return victory;
}

template<class... Args>
void log_level(int level, int line, const char* file, const char* format, Args... args) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(level, format, args...);
}

void require(bool valid, int line, const char* file, const char* detail) {
    if (!valid) ::dk::Debug_Assert(line, file, detail);
}

void first(GLL* list) { ::dk::GLL_First(list); }
void next(GLL* list) { ::dk::GLL_Next(list); }
void go_to(GLL* list, int position) { ::dk::GLL_Goto(list, position); }
void* data(GLL* list) { return ::dk::GLL_Get(list); }

template<class Entry, class Action>
void visit_actions(GLL* const& list, Action action) {
    if (!list) return;
    first(list);
    while (list->count >= list->position && list->count) {
        action(static_cast<Entry*>(data(list)));
        next(list);
    }
}

int no_buildings_of_type(END_CRITERIA* criteria, int line, const char* file, const char* format) {
    if (!criteria->arguments[3]) {
        const auto id = ::dk::PREREQ_WhatIs(criteria->name);
        criteria->arguments[3] = id;
        if (!id) {
            log(line, file, format, criteria->name);
            criteria->arguments[3] = -1;
        }
    }
    const int id = criteria->arguments[3];
    return id != -1 && !::dk::PREREQ_HowMany(
        static_cast<std::uint16_t>(id), static_cast<std::uint8_t>(criteria->arguments[5]));
}

} // namespace

int Endcond_DeadItemCheckSingleUnit(int id, int) {
    auto* unit = Units_IdToUnitPtr(id, -1);
    if (!unit) log(0x46, original_data::str_005EA3D4, original_data::str_005EA3F8, id);
    else if (!(unit->flags & 0x200U)) {
        if (++marked_items() == 200) error(4, 0x51, original_data::str_005EA428, original_data::str_005EA44C, 200);
        unit->flags |= 0x200U;
    }
    return 0;
}

int Endcond_DeadItemCheckSingleBuilding(int id, int) {
    auto* building = Build_ID2Pointer(id);
    if (!building) log(0x66, original_data::str_005EA480, original_data::str_005EA4A4, id);
    else if (!(building->operational_flags & 8U)) {
        if (++marked_items() == 200) error(4, 0x72, original_data::str_005EA4DC, original_data::str_005EA500, 200);
        building->operational_flags |= 8U;
    }
    return 0;
}

int Endcond_DeadItemCheckCriteria(END_CRITERIA* criteria, int) {
    return check_dead_criteria(criteria);
}

int Endcond_DeadItemCheckCondition(END_CONDITION* condition, int) {
    return check_dead_criteria(condition->criteria);
}

void Endcond_DeadItemAdd(int id, int count) {
    if (dead_item_count() == 200) {
        ::dk::Debug_Assert(
            0xCB, original_data::str_005EA554, original_data::str_005EA534);
    }
    const int index = dead_item_count();
    dead_items()[index].id = id;
    dead_item_count() = add(index, 1);
    dead_items()[index].count = count;
}

void Endcond_Init() {
    std::fill_n(objective_names(), 9, nullptr);
    std::fill_n(primary_trees(), 9, nullptr);
    std::fill_n(secondary_trees(), 9, nullptr);
    objective_counter_a() = 0;
    objective_counter_b() = 0;
    std::fill_n(mission_flags(), 4, std::uint8_t{});
    dead_item_count() = 0;
    std::fill_n(mission_flags() + 4, 4, std::uint8_t{});
}

void Endcond_Shutdown() {
    close_trees();
    for (int i = 0; i < 9; ++i) {
        if (objective_names()[i]) dk_free(reinterpret_cast<void**>(&objective_names()[i]));
    }
}

void Endcond_InitCondTree(END_TREE* tree) {
    tree->current = 1;
    tree->elapsed = 0;
    tree->states = nullptr;
}

void Endcond_FreeCriteria(END_CRITERIA* criteria) {
    free_criteria_payload(criteria);
    free_local(criteria);
}

void Endcond_FreeCond(END_CONDITION* condition) {
    auto* criteria = condition->criteria;
    free_criteria_payload(criteria);
    free_local(criteria);
    free_local(condition);
}

void Endcond_FreeCondState(END_STATE* state) {
    if (state->conditions) GLL_Destroy(state->conditions, destroy_item<END_CONDITION, Endcond_FreeCond>);
    GLL_Destroy(state->action_lists[2], free_action_data);
    GLL_Destroy(state->action_lists[3], free_action_data);
    // This list's original destructor callback returned without freeing its payload.
    destroy(state->action_lists[4], std::uintptr_t{0});
    GLL_Destroy(state->action_lists[5], free_action_data);
    destroy(state->action_lists[0], ~std::uintptr_t{0});
    destroy(state->action_lists[7], ~std::uintptr_t{0});
    GLL_Destroy(state->action_lists[6], free_action_data);
    GLL_Destroy(state->action_lists[1], free_action_data);
    if (state->allocated_data) dk_free(&state->allocated_data);
    free_local(state);
}

void Endcond_CloseCondTree(END_TREE* tree) {
    if (tree->states) GLL_Destroy(tree->states, destroy_item<END_STATE, Endcond_FreeCondState>);
    tree->states = nullptr;
    tree->current = 0;
    if (tree->allocated_data) dk_free(&tree->allocated_data);
    free_local(tree);
}

void Endcond_Free() {
    close_trees();
}

int Endcond_ProducerBuilding(const BUILDING* building) {
    for (const auto& resource : building->type->resources) {
        if (resource.generation > 0) return 1;
    }
    return 0;
}

END_CRITERIA* Endcond_CreateCritIncomplete() {
    auto* criteria = static_cast<END_CRITERIA*>(dk_calloc(1, sizeof(END_CRITERIA)));
    if (criteria) criteria->kind = 37;
    else error(3, 0x1DC, original_data::str_005EA578, original_data::str_005EA59C);
    return criteria;
}

int Endcond_CheckEnemyInRegion(int team, const END_CRITERIA* criteria) {
    return check_specific_region(team, criteria, true);
}

int Endcond_CheckTeamInRegion(int team, const END_CRITERIA* criteria) {
    return check_specific_region(team, criteria, false);
}

int Endcond_CheckInRegion(int team, const END_CRITERIA* criteria) {
    const auto* region = region_of(criteria);
    if (!region) {
        log(0x282, original_data::str_005EA610, original_data::str_005EA634);
        return 0;
    }
    return region_query(region, team, 0) != 0;
}

int Endcond_CheckHoldRegion(int team, END_CRITERIA* criteria) {
    const auto* region = region_of(criteria);
    if (!region) {
        log(0x2AD, original_data::str_005EA644, original_data::str_005EA668);
        return 0;
    }
    if (region_query(region, team, 1) || !region_query(region, team, 4)) return 0;
    const int remaining = subtract(criteria->arguments[5], 1);
    criteria->arguments[5] = remaining;
    return remaining <= 0;
}

int Endcond_CheckHarassRegion(int team, END_CRITERIA* criteria) {
    auto& pending = criteria->region->damage_received[team];
    const auto flags = static_cast<unsigned>(criteria->arguments[4]);
    if (pending) {
        criteria->arguments[5] = add(criteria->arguments[5], (flags & 2U) ? pending : 1);
        pending = 0;
    } else if (!(flags & 1U)) {
        criteria->arguments[5] = 0;
    }
    return criteria->arguments[5] >= criteria->arguments[3];
}

int Endcond_CheckBuildBuilding(int team, END_CRITERIA* criteria) {
    return count_buildings(team, criteria, false);
}

int Endcond_CheckBeginBuildBuilding(int team, END_CRITERIA* criteria) {
    return count_buildings(team, criteria, true);
}

int Endcond_CheckBuildUnit(int team, END_CRITERIA* criteria) {
    int prerequisite = criteria->arguments[3];
    if (!prerequisite) {
        prerequisite = ::dk::PREREQ_WhatIs(criteria->name);
        criteria->arguments[3] = prerequisite;
        if (!prerequisite) {
            log(0x383, original_data::str_005EA6F8, original_data::str_005EA71C, criteria->name);
            criteria->arguments[3] = -1;
        }
    }
    if (criteria->arguments[3] == -1) return 0;
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, team, 0, 6);
    int count = 0;
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (unit->type->prerequisite_id == criteria->arguments[3]) ++count;
    }
    return count >= criteria->arguments[4];
}

int Endcond_CheckMoveUnitsToRegion(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x3C8, original_data::str_005EA734, original_data::str_005EA758, [&](int id) {
        const auto* unit = Units_IdToUnitPtr(id, -1);
        return unit && Region_IsTileXYInRegion(criteria->region, unit->tile_x, unit->tile_y);
    }, true);
}

int Endcond_CheckDestroyBuilding(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x3E6, original_data::str_005EA77C, original_data::str_005EA7A0, [](int id) { return !Build_ID2Pointer(id); });
}

int Endcond_CheckTeamDestroyBuilding(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x404, original_data::str_005EA7C0, original_data::str_005EA7E4,
        [&](int id) { return dead_count(id) == criteria->arguments[5]; });
}

int Endcond_CheckHaveCredits(int team, const END_CRITERIA* criteria) {
    return teams()[team].credits >= criteria->arguments[0];
}

int Endcond_CheckFlag(int, const END_CRITERIA* criteria) {
    const auto flag = criteria->arguments[1];
    return (mission_flags()[flag / 8] & flag_masks()[flag % 8]) != 0;
}

int Endcond_CheckDestroyUnit(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x498, original_data::str_005EA884, original_data::str_005EA8A8,
        [](int id) { return !Units_IdToUnitPtrOffMap(id, -1) && !Units_IdToUnitPtr(id, -1); });
}

int Endcond_CheckTeamDestroyUnit(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x4B7, original_data::str_005EA8C4, original_data::str_005EA8E8,
        [&](int id) { return dead_count(id) == criteria->arguments[5]; });
}

int Endcond_CheckCaptureUnit(int, END_CRITERIA* criteria) {
    return poll_list(criteria, 0x4E2, original_data::str_005EA904, original_data::str_005EA928, [](int id) {
        const auto* unit = Units_IdToUnitPtr(id, -1);
        return unit && (unit->flags & 1U);
    });
}

int Endcond_CheckCollectMineral(int team, const END_CRITERIA* criteria) {
    return Build_TotalResourceCollected(team, 1) >= criteria->arguments[0];
}

int Endcond_CheckCollectResource(int team, const END_CRITERIA* criteria) {
    return Build_TotalResourceCollected(team, criteria->arguments[1]) >= criteria->arguments[0];
}

int Endcond_CheckCollectWater(int team, const END_CRITERIA* criteria) {
    return Build_TotalResourceCollected(team, 0) >= criteria->arguments[0];
}

int Endcond_CheckKillTeamUnits(int, const END_CRITERIA* criteria) {
    const int team = criteria->arguments[0];
    return multiply(initial_units()[team], criteria->arguments[1]) / 100 >= teams()[team].unit_count;
}

int Endcond_CheckDestroyTeamBuildings(int, const END_CRITERIA* criteria) {
    const int team = criteria->arguments[0];
    const int maximum = multiply(initial_buildings()[team], criteria->arguments[1]) / 100;
    int count = 0;
    for (auto* building = building_head(); building; building = building->next) {
        if (building->team == team && !Endcond_ProducerBuilding(building)) ++count;
    }
    return count <= maximum;
}

int Endcond_CheckTimer(int, const END_CRITERIA* criteria) {
    return static_cast<unsigned>(criteria->arguments[1]) < timer_cycles();
}

int Endcond_CheckTimerGame(int, const END_CRITERIA* criteria) {
    return static_cast<unsigned>(criteria->arguments[0]) < timer_cycles();
}

int Endcond_CheckStealPlan(int, END_CRITERIA* criteria) {
    if (!criteria->prerequisite) {
        const auto* name = criteria->name;
        const auto prerequisite = ::dk::PREREQ_WhatIs(name);
        if (prerequisite) criteria->prerequisite = prerequisite;
        else {
            log(0x573, original_data::str_005EA944, original_data::str_005EA968, criteria->name);
            criteria->prerequisite = 0xFFFF;
        }
    }
    const auto id = criteria->prerequisite;
    return id != 0xFFFF && ::dk::PREREQ_HaveStolen(
        id, criteria->recipient);
}

int Endcond_CheckKillEnemyUnits(int team, const END_CRITERIA* criteria) {
    int initial = 0;
    for (int i = 0; i < 9; ++i) {
        if (relation(team, i) == 1) initial = add(initial, initial_units()[i]);
    }
    const int maximum = add(initial, multiply(criteria->arguments[1], initial) / -100);
    int remaining = 0;
    for (int i = 0; i < 9; ++i) {
        if (relation(team, i) == 1) remaining = add(remaining, teams()[i].unit_count);
    }
    return remaining <= maximum;
}

int Endcond_CheckLessUnitsThanEnemy(int team, const END_CRITERIA* criteria) {
    return ::dk::AI_StrengthWeaker(team, criteria->arguments[1]) != 0;
}

int Endcond_CheckMoreUnitsThanEnemy(int team, const END_CRITERIA* criteria) {
    return ::dk::AI_StrengthGreater(team, criteria->arguments[1]) != 0;
}

int Endcond_CheckDestroyEnemyBuildings(int team, const END_CRITERIA* criteria) {
    int initial = 0;
    for (int i = 0; i < 9; ++i) {
        if (relation(team, i) == 1) initial = add(initial, initial_buildings()[i]);
    }
    const int maximum = add(initial, multiply(criteria->arguments[1], initial) / -100);
    int remaining = 0;
    for (auto* building = building_head(); building; building = building->next) {
        if (relation(team, building->team) == 1) ++remaining;
    }
    return remaining <= maximum;
}

int Endcond_CheckKillAll(int team) {
    return check_elimination(team, true);
}

int Endcond_CheckKillAllAndAllies(int team) {
    return check_elimination(team, false);
}

int Endcond_CheckDefaultWinCond(int team) {
    const bool preserve_allies = (::dk::NET_multiplay() || skirmish_active()) && allied_victory();
    return check_elimination(team, preserve_allies);
}

int Endcond_CheckCriteria(int team, END_CRITERIA* criteria, int tree_kind) {
    while (criteria->kind == 33) {
        team = criteria->arguments[2];
        criteria = criteria->child;
    }
    switch (criteria->kind) {
    case 0:
    case 1: {
        const bool any = criteria->kind == 0;
        const auto list = [&] { return criteria->list; };
        first(list());
        while (list()->count >= list()->position && list()->count) {
            const int result = Endcond_CheckCriteria(team, static_cast<END_CRITERIA*>(data(list())), tree_kind);
            if (any ? result == 1 : result == 0) return any;
            next(list());
        }
        return !any;
    }
    case 2: return Endcond_CheckCriteria(team, criteria->child, tree_kind) != 1;
    case 3: return Endcond_CheckHoldRegion(team, criteria);
    case 4: return Endcond_CheckHarassRegion(team, criteria);
    case 5: return Endcond_CheckBuildBuilding(team, criteria);
    case 6: return Endcond_CheckBuildUnit(team, criteria);
    case 7: return Endcond_CheckMoveUnitsToRegion(team, criteria);
    case 8: return Endcond_CheckDestroyBuilding(team, criteria);
    case 9: return Endcond_CheckDestroyUnit(team, criteria);
    case 10: return Endcond_CheckCaptureUnit(team, criteria);
    case 11: return Endcond_CheckCollectMineral(team, criteria);
    case 12: return Endcond_CheckCollectWater(team, criteria);
    case 13: return Endcond_CheckKillTeamUnits(team, criteria);
    case 14: return Endcond_CheckKillEnemyUnits(team, criteria);
    case 15: return Endcond_CheckDestroyTeamBuildings(team, criteria);
    case 16: return Endcond_CheckDestroyEnemyBuildings(team, criteria);
    case 17: return Endcond_CheckKillAll(team);
    case 18: return Endcond_CheckKillAllAndAllies(team);
    case 19: return no_buildings_of_type(criteria, 0x41D, original_data::str_005EA804, original_data::str_005EA828);
    case 20: return Endcond_CheckMoreUnitsThanEnemy(team, criteria);
    case 21: return Endcond_CheckLessUnitsThanEnemy(team, criteria);
    case 22: return Endcond_CheckTimer(team, criteria);
    case 23: return Endcond_CheckTimerGame(team, criteria);
    case 24: return Endcond_CheckStealPlan(team, criteria);
    case 25: return Endcond_CheckEnemyInRegion(team, criteria);
    case 26: return Endcond_CheckInRegion(team, criteria);
    case 27: return Endcond_CheckBeginBuildBuilding(team, criteria);
    case 28: return Endcond_CheckHaveCredits(team, criteria);
    case 29: return Endcond_CheckTeamInRegion(team, criteria);
    case 30: return no_buildings_of_type(criteria, 0x43F, original_data::str_005EA844, original_data::str_005EA868);
    case 31:
        if (!criteria->arguments[1] &&
            Endcond_CheckCriteria(team, criteria->child, tree_kind) == 1) {
            criteria->arguments[1] = 1;
            return 1;
        }
        return 0;
    case 32: return Endcond_CheckCollectResource(team, criteria);
    case 34: return Endcond_CheckFlag(team, criteria);
    case 35: return Endcond_CheckTeamDestroyBuilding(team, criteria);
    case 36: return Endcond_CheckTeamDestroyUnit(team, criteria);
    default:
        ::dk::Debug_Assert(
            0x73B, original_data::str_005EA9AC, original_data::str_005EA998);
        return 0;
    }
}

int Endcond_CriteriaResetTimerTime(END_CRITERIA* criteria, int) {
    return reset_timer(criteria);
}

int Endcond_ConditionResetTimerTime(END_CONDITION* condition, int) {
    return reset_timer(condition->criteria);
}

void Endcond_EnterState(END_STATE* state, int team, int) {
    if (state->conditions) GLL_Traverse(state->conditions, visit_item<END_CONDITION*, Endcond_ConditionResetTimerTime>);

    const auto find_force = &::dk::AI_IdToSpecialForces;
    visit_actions<EndForceRequirement>(state->action_lists[2], [&](EndForceRequirement* action) {
        require(action != nullptr, 0x799, original_data::str_005EA9D8, original_data::str_005EA9D0);
        auto* force = find_force(action->force_id);
        require(force != nullptr, 0x79E, original_data::str_005EAA04, original_data::str_005EA9FC);
        if (!action->type) action->type = ::dk::Units_FindType(action->symbol);
        if (action->type) {
            ::dk::AI_SpecialForcesHave(force, action->type, action->count);
        } else {
            log(0x7A9, original_data::str_005EAA28, original_data::str_005EAA4C, action->symbol);
        }
    });
    visit_actions<EndActionPair>(state->action_lists[5], [&](const EndActionPair* action) {
        require(action != nullptr, 0x7BB, original_data::str_005EAA80, original_data::str_005EAA78);
        auto* force = find_force(action->first);
        require(force != nullptr, 0x7C0, original_data::str_005EAAAC, original_data::str_005EAAA4);
        ::dk::AI_SpecialForcesGive(force, action->second);
    });
    visit_actions<EndActionPair>(state->action_lists[3], [&](const EndActionPair* action) {
        require(action != nullptr, 0x7D5, original_data::str_005EAAD8, original_data::str_005EAAD0);
        auto* force = find_force(action->first);
        require(force != nullptr, 0x7DA, original_data::str_005EAB04, original_data::str_005EAAFC);
        const auto* region = Region_FindRegionID(static_cast<std::uint32_t>(action->second));
        require(region != nullptr, 0x7DE, original_data::str_005EAB30, original_data::str_005EAB28);
        require(static_cast<std::uint8_t>(region->type) == 0, 0x7DF, original_data::str_005EAB74, original_data::str_005EAB54);
        ::dk::AI_SpecialForcesTrigger(
            force, region->x / 24, region->y / 24, region->right_or_radius / 24, region->bottom / 24);
    });
    visit_actions<void>(state->action_lists[4], [&](void* data) {
        if (auto* force = find_force(static_cast<int>(reinterpret_cast<std::intptr_t>(data)))) {
            ::dk::AI_SpecialForcesRelease(force);
        }
    });
    visit_actions<EndActionPair>(state->action_lists[6], [](const EndActionPair* action) {
        Team_ChangeCredits(action->first, action->second);
        ::dk::AI_UnspentCreditAdd(action->first, action->second);
    });
    visit_actions<EndActionPair>(state->action_lists[1], [](const EndActionPair* action) {
        const int flag = action->first;
        auto& slot = mission_flags()[flag / 8];
        const auto mask = static_cast<std::uint8_t>(flag_masks()[flag % 8]);
        slot &= static_cast<std::uint8_t>(0xFFU - mask);
        if (action->second) slot |= mask;
    });
    if (state->stop_messages) ::dk::Sound_StopAllVoices();
    visit_actions<const char>(state->action_lists[7], [](const char* symbol) {
        if (symbol) {
            if (auto* message = ::dk::GameMsg_SymToData(symbol)) GameMsg_TriggerStd(message);
        }
    });
    if (state->allocated_data) {
        for (int other = 0; other < 8; ++other) {
            if (other != team) Team_ForceRelation(team, other, static_cast<const int*>(state->allocated_data)[other]);
        }
    }
    visit_actions<EndRegionPriority>(state->action_lists[0], [&](const EndRegionPriority* action) {
        require(static_cast<std::uint8_t>(action->region->type) == 0, 0x84A, original_data::str_005EABC0, original_data::str_005EAB98);
        const auto* region = action->region;
        ::dk::AI_RegionTweak(
            team, action->first, action->second, action->third, region->x / 24, region->y / 24,
            region->right_or_radius / 24, region->bottom / 24);
    });
    if (state->aip) ::dk::AI_AIPSwitch(team, state->aip);
}

int Endcond_ProcessCondTree(END_TREE* tree, int team, int tree_kind) {
    const bool primary = static_cast<std::uint8_t>(tree_kind) != 0;
    if (!tree) return primary ? 0 : Endcond_CheckDefaultWinCond(team);
    int step = 36;
    if (tree_delay()[team]) {
        const int delay = (std::min)(tree_delay()[team], step);
        tree_delay()[team] = subtract(tree_delay()[team], delay);
        step = subtract(step, delay);
    }
    tree->elapsed = add(tree->elapsed, step);
    if (tree->time_limit && tree->elapsed >= tree->time_limit) {
        tree->time_limit = 0;
        return 2;
    }
    if (!tree->states) return primary ? 0 : Endcond_CheckDefaultWinCond(team);
    go_to(tree->states, tree->current);
    auto* state = static_cast<END_STATE*>(data(tree->states));
    if (!state->conditions) return 0;
    first(state->conditions);
    int result = 2;
    while (state->conditions->count >= state->conditions->position && state->conditions->count) {
        const auto* condition = static_cast<const END_CONDITION*>(data(state->conditions));
        const int limit = condition->arguments[2];
        if (!limit || tree->elapsed < limit) {
            switch (Endcond_CheckCriteria(team, condition->criteria, tree_kind)) {
            case 0:
                result = 0;
                break;
            case 1:
                if (state_messages()) {
                    if (condition->description[0]) {
                        ::dk::Display_AddMessage(
                            primary ? original_data::str_005EABE4 : original_data::str_005EAC00, team, tree->current,
                            condition->arguments[0], condition->description);
                    }
                    if (!primary) {
                        GameMsg_TriggerVar(old_state_message(), team, tree->current);
                        GameMsg_TriggerVar(new_state_message(), condition->arguments[0]);
                    }
                }
                if (!condition->arguments[0]) return 1;
                tree->current = condition->arguments[0];
                tree_delay()[team] = add(tree_delay()[team], condition->arguments[1]);
                go_to(tree->states, tree->current);
                Endcond_EnterState(static_cast<END_STATE*>(data(tree->states)), team, tree_kind);
                return 0;
            case 2:
                if (local_team() == team) GameMsg_TriggerStd(condition_alert());
                result = 2;
                break;
            }
        }
        next(state->conditions);
    }
    return result;
}

int Endcond_CheckEndCond(int* team) {
    const int tick = objective_counter_b() = add(objective_counter_b(), 1);
    *team = objective_counter_a();
    if (tick % 4 == 0) {
        if (!process_all_teams() && !teams()[objective_counter_a()].controller) return 0;
        return Endcond_ProcessCondTree(secondary_trees()[objective_counter_a()], objective_counter_a(), 0);
    }
    if (add(tick, 2) % 4 != 0) return 0;
    int result = 0;
    if (process_all_teams() || teams()[objective_counter_a()].controller) {
        result = Endcond_ProcessCondTree(primary_trees()[objective_counter_a()], objective_counter_a(), 1);
    }
    objective_counter_a() = add(objective_counter_a(), 1) % 9;
    return result;
}

void Endcond_GrabCurrentState() {
    std::fill_n(initial_buildings(), 9, 0);
    for (int team = 0; team < 9; ++team) initial_units()[team] = teams()[team].unit_count;
    for (auto* building = building_head(); building; building = building->next) ++initial_buildings()[building->team];
    for (int team = 0; team < 9; ++team) {
        other_initial_units()[team] = 0;
        other_initial_buildings()[team] = 0;
        for (int other = 0; other < 9; ++other) {
            if (other == team) continue;
            other_initial_units()[team] = add(other_initial_units()[team], initial_units()[other]);
            other_initial_buildings()[team] = add(other_initial_buildings()[team], initial_buildings()[other]);
        }
    }
}

void Endcond_InitStates() {
    for (int team = 0; team < 9; ++team) {
        const auto init = [team](END_TREE* const& tree, int tree_kind) {
            if (!tree || !tree->states) return;
            first(tree->states);
            auto* state = static_cast<END_STATE*>(data(tree->states));
            Endcond_EnterState(state, team, tree_kind);
            marked_items() = 0;
            if (state->conditions) GLL_Traverse(state->conditions, visit_item<END_CONDITION*, Endcond_DeadItemCheckCondition>);
        };
        init(secondary_trees()[team], 0);
        init(primary_trees()[team], 1);
    }
}

void Endcond_LoadAIPs() {
    log_level(0x100, 0x9B8, original_data::str_005EACBC, original_data::str_005EACE0);
    for (int team = 0; team < 9; ++team) {
        log_level(0x100, 0x9BC, original_data::str_005EACFC, original_data::str_005EAD20, team);
        const int type = teams()[team].type;
        if ((type != 1 && type != 2) || !primary_trees()[team] || !primary_trees()[team]->states) continue;
        log_level(0x100, 0x9C2, original_data::str_005EAD38, original_data::str_005EAD5C, team);
        aip_team() = team;
        GLL_Traverse(primary_trees()[team]->states, visit_item<END_STATE*, Endcond_LoadAIPForState>);
    }
    log_level(0x100, 0x9C8, original_data::str_005EAD78, original_data::str_005EAD9C);
}

int Endcond_LoadAIPForState(END_STATE* state, int argument) {
    log_level(0x100, 0x9A3, original_data::str_005EAC1C, original_data::str_005EAC40, aip_team(), argument);
    const auto* name = state->aip_name;
    if (*name) {
        auto* aip = ::dk::AI_AIPLoad(aip_team(), name);
        state->aip = aip;
        if (!aip) log(0x9AB, original_data::str_005EAC6C, original_data::str_005EAC90, name, aip_team(), argument);
    }
    return 0;
}

int Endcond_TimeRemaining(int team) {
    const auto* tree = secondary_trees()[team];
    if (!tree || !tree->time_limit) return -1;
    return (std::max)(0, subtract(tree->time_limit, tree->elapsed));
}

const char* Endcond_GetDescription(int team, int kind) {
    if (team >= 0 && team < 9) {
        const auto* tree = kind == 0 ? primary_trees()[team] : kind == 1 ? secondary_trees()[team] : nullptr;
        if (tree && tree->allocated_data) return static_cast<const char*>(tree->allocated_data);
    }
    return original_data::str_005EADB4;
}

char* Endcond_GetName(int team) {
    return objective_names()[team];
}

void Endcond_SetName(int team, const char* name) {
    auto& slot = objective_names()[team];
    if (slot) dk_free(reinterpret_cast<void**>(&slot));
    if (name) slot = dk_strdup(name);
}

const char* Endcond_LoadDescription(int team, int kind, int* borrowed) {
    *borrowed = 0;
    const auto* name = kind ? ::dk::AI_FSMGetName(team, 0)
                            : objective_names()[team];
    if (!name) {
        *borrowed = 1;
        return kind ? original_data::str_005EADB8 : original_data::str_005EADC0;
    }
    char filename[0x104]{};
    if (!::dk::AI_MakeFilename(filename, name)) return nullptr;
    auto* file = ::dk::Textfile_Open(filename, 0);
    if (!file) {
        log_level(2, 0xA60, original_data::str_005EADCC, original_data::str_005EADF0, filename);
        return nullptr;
    }
    char token[0x40]{};
    int index{};
    const auto next_token = &::dk::Textfile_NextToken;
    const auto argument_begin = &::dk::Textfile_GetArgumentBegin;
    const auto argument_end = &::dk::Textfile_GetArgumentEnd;
    const auto parse_header = [&] {
        if (!next_token(file, token, sizeof(token))) return false;
        if (kind) {
            if (std::memcmp(token, original_data::str_005EAE08, 0x11) != 0 || !argument_begin(file)) return false;
        } else {
            if (std::memcmp(token, original_data::str_005EAE1C, 0x12) != 0 || !argument_begin(file)) return false;
            if (!::dk::Textfile_GetInteger(file, token, &index)) return false;
        }
        return argument_end(file) != 0;
    };
    const bool success = parse_header() &&
        ::dk::Textfile_GetBlockBegin(file) &&
        next_token(file, token, sizeof(token)) &&
        std::memcmp(token, original_data::str_005EAE30, 0xC) == 0 &&
        argument_begin(file) &&
        ::dk::Textfile_GetString(file, token, sizeof(token));
    ::dk::Textfile_Close(file);
    return success ? dk_strdup(token) : nullptr;
}

} // namespace dk
