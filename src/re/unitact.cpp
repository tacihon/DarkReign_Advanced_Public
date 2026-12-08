#include "unitact.h"
#include "adv_attackmove.h"
#include "adv_gameplay.h"
#include "ai.h"
#include "ai_team.h"
#include "aibuild.h"
#include "buildid.h"
#include "damage.h"
#include "debug.h"
#include "error.h"
#include "fog.h"
#include "geom.h"
#include "iterate.h"
#include "line.h"
#include "map.h"
#include "ovl.h"
#include "parts.h"
#include "prereq.h"
#include "random.h"
#include "tlog.h"
#include "unitid.h"
#include "unitinit.h"
#include "unitlist.h"
#include "weapon.h"

#include "build.h"
#include "dk_globals.h"
#include "dk_numeric.h"
#include "expl.h"
#include "gamemsg.h"
#include "igievnt.h"
#include "target.h"
#include "team.h"
#include "trail.h"
#include "unitmisc.h"
#include "unitmove.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <charconv>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <cstring>

namespace dk {
namespace {

struct UnitActions {
    std::uint32_t& idle_delay;
    BUILD_ID* home_building;
    std::uint8_t (&display_team)[9];
    TRAIL*& local_trail;
    StandingOrder &current, &next;
    std::uint32_t (&behavior)[3], (&default_behavior)[3];
    UNIT_TYPE*& alternate_type;
    int &morph, &heal_state, &spy_state;
    std::uint16_t (&stolen_plans)[4];
    int& spy_cooldown;
    BUILD_ID *pickup_building, *service_building;
    int &movement_order, &deferred_order, &destination_x, &destination_y;
    std::uint8_t& path_progress;
    int& spike_cooldown;
};
inline int& action_viewing_team() noexcept { return ::dk::g_viewing_team; }
inline auto& auto_heal_threshold() noexcept { return ::dk::health_thresholds; }
const AI_TEAM* tactical_ai(int team) noexcept {
    const auto* map = strategy_map();
    return map ? map->teams[team] : nullptr;
}
inline const char*& action_error_file() noexcept { return ::dk::g_error_file; }
inline int& action_error_line() noexcept { return ::dk::g_error_line; }
inline const char*& action_log_file() noexcept { return ::dk::g_trace_file; }
inline int& action_log_line() noexcept { return ::dk::g_trace_line; }
inline auto construction_messages() noexcept { return std::span<GAME_MSG*, 2>(::dk::game_message_slots + 63, 2); }
inline auto& construction_error_message() noexcept { return ::dk::game_message_slots[25]; }
inline auto& max_spy_tech() noexcept { return ::dk::g_game_tech_level; }

UnitActions act(UNIT* unit) {
    return {unit->idle_delay, &unit->home_building, unit->known_team, unit->local_trail,
        unit->current_order, unit->next_order, unit->behavior, unit->default_behavior,
        unit->alternate_type, unit->action_state[0], unit->action_state[3], unit->action_state[7],
        unit->stolen_plans, unit->spy_cooldown, &unit->pickup_building, &unit->service_building,
        unit->movement_order, unit->deferred_order.kind, unit->movement_words[1], unit->movement_words[2],
        unit->interpolation_words[2], unit->control_cooldown};
}
UNIT_TYPE& effects(UNIT* unit) { return *unit->type; }

void assert_native(bool condition, int line, const char* file, const char* expr) {
    if (!condition) ::dk::Debug_Assert(
        line, file, expr);
}
void service_self(UNIT* unit, BUILDING* building, int kind, bool state_first) {
    assert_native(unit != nullptr, 0xA3, original_data::str_005F6050, original_data::str_005F6048);
    assert_native(building != nullptr, 0xA4, original_data::str_005F6080, original_data::str_005F6074);
    auto& order = act(unit).current;
    if (state_first) {
        order.data.building.arguments[2] = 0;
        order.kind = kind;
    }
    order.data.building.arguments[0] = static_cast<std::uint32_t>(unit->tile_x);
    order.data.building.arguments[1] = static_cast<std::uint32_t>(unit->tile_y);
    if (!state_first) {
        order.kind = kind;
        order.data.building.arguments[2] = 0;
    }
    BuildId_Setup(&order.data.building.handle, building);
    ::dk::Build_UnitQueueAddUnit(building, unit);
}
void stamp(UNIT* unit) { act(unit).current.time = timer_cycles(); }
int dec(int value) { return std::bit_cast<int>(std::uint32_t(value) - 1U); }
int delta(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) - std::uint32_t(b)); }
int sum(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) + std::uint32_t(b)); }
int product(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) * std::uint32_t(b)); }
int native_abs(int value) { return value < 0 ? delta(0, value) : value; }
int signed_nibble(unsigned value) { return static_cast<int>((value & 15U) ^ 8U) - 8; }
int next_group() { return ::dk::Units_AllocGroupId(); }

void move_to(UNIT* unit, int x, int y) { Units_OrderMove(unit, x, y, next_group()); }

void set_unit_target(TARGET* target, UNIT* unit, int coordinate_default) {
    ::dk::Target_Setup(
        target, 2, unit, nullptr, coordinate_default, coordinate_default);
}

int target_distance(int x, int y, int to_x, int to_y, const char* file, int line) {
    return ::dk::Line_GetHyps(
        native_abs(delta(x, to_x)), native_abs(delta(y, to_y)), file, line);
}

void trigger_message(std::size_t index) {
    GameMsg_TriggerStd(game_message_slots[index]);
}

void trigger_message_at(std::size_t index, int x, int y) {
    GameMsg_TriggerStdXY(game_message_slots[index], x, y);
}

bool building_approach(UNIT* unit, const BUILDING& building, int& x, int& y) {
    return ::dk::Build_CalcBuildingPos(building.type, building.tile_x, building.tile_y, unit, unit->tile_x, unit->tile_y,
                     1, -1, &x, &y) != 0;
}

bool building_category(std::size_t offset, const BUILDING& building) {
    return building_category_actions[offset + building.category] != 0;
}

bool emp_reaches(UNIT* unit, const BUILDING& building) {
    const std::uint32_t dimensions = building.type->placement;
    const int x = sum(building.tile_x, signed_nibble(dimensions >> 16) / 2);
    const int y = sum(building.tile_y, signed_nibble(dimensions >> 20) / 2);
    const int radius = effects(unit).emp_radius;
    return native_abs(delta(x, unit->tile_x)) <= radius && native_abs(delta(y, unit->tile_y)) <= radius;
}

TARGET* support_target(UNIT* unit, TARGET* target, bool heal) {
    const int x = unit->tile_x, y = unit->tile_y, sight = unit->type->sight;
    int shortest = sight * 100;
    UNIT* closest = nullptr;
    const auto init = &::dk::Iterate_UnitInitMapGrid;
    const auto next = &::dk::Iterate_UnitNextMapGrid;
    for (int team = 0; team < 9; ++team) {
        ITERATOR iter{};
        init(&iter, team, 0, 6, x - sight, y - sight, x + sight, y + sight);
        while (auto* other = next(&iter)) {
            const auto state = act(other);
            if (::dk::Team_GetRelation(unit->team, state.display_team[unit->team]) != 4 ||
                (state.morph == 3 && (heal || !state.current.kind)) || other == unit) continue;
            if (heal) {
                if (other->hp >= other->type->max_hp && !state.heal_state) continue;
            } else if (other->hp >= other->type->max_hp / 3) {
                continue;
            }
            if (BuildId_Valid(state.service_building)) continue;
            set_unit_target(target, other, 0);
            if (!Units_CanAttackTarget(unit, target)) continue;
            if (!Units_TargetInRange(unit, target)) return target;
            const int distance = target_distance(x, y, other->tile_x, other->tile_y,
                heal ? original_data::str_005F66CC : original_data::str_005F66A8, heal ? 0xE15 : 0xDC2);
            if (distance < shortest) {
                shortest = distance;
                closest = other;
            }
        }
    }
    if (!closest || !act(unit).behavior[0]) return nullptr;
    set_unit_target(target, closest, 0);
    return target;
}

WEAPON_TYPE* weapon_used(UNIT_TYPE* type, TARGET* target) {
    assert_native(type != nullptr, 0xC0F, original_data::str_005F65EC, original_data::str_005F65E8);
    for (int i = 0; i < type->part_count; ++i) {
        const auto* part = type->part_types[i];
        for (int j = 0; j < part->weapon_count; ++j) {
            auto* weapon = part->weapons[j].type;
            if (weapon && (!target || ::dk::Weapon_CanShoot(weapon, target))) {
                return weapon;
            }
        }
    }
    return nullptr;
}

void play_explosion(UNIT* unit, void* explosion) {
    ::dk::Units_PlayExplosion(unit, static_cast<EXPLOSION_TYPE*>(explosion));
}
void morph_message(UNIT* unit) {
    if (unit->team == action_viewing_team()) {
        auto* message = ::dk::game_message_slots[62];
        ::dk::GameMsg_TriggerStdXY(message, unit->tile_x, unit->tile_y);
    }
}
void follow_trail(UNIT* unit, TRAIL* trail) {
    auto& order = act(unit).current;
    order.data.trail.trail = trail;
    order.data.trail.waypoint = ::dk::Trail_PeekFirst(trail, nullptr, nullptr, nullptr, nullptr);
    order.data.trail.starting = 1;
    Units_OrderStop(unit);
    stamp(unit);
}

bool trace_patrol(const UNIT& unit) {
    static const int selected_unit = [] {
        char buffer[16]{};
        const auto length = GetEnvironmentVariableA("DARKREIGN_TRACE_PATROL_UNIT", buffer, sizeof(buffer));
        if (!length || length >= sizeof(buffer)) return -1;
        int id{};
        const auto result = std::from_chars(buffer, buffer + length, id);
        return result.ec == std::errc{} && result.ptr == buffer + length && id >= 0 ? id : -1;
    }();
    return selected_unit >= 0 && unit.id == selected_unit;
}

} // namespace

int Units_CapableOfGrabbing(UNIT* unit, UNIT* target) {
    return (unit->type->flags & 1U) && (target->type->flags & 0x400U) &&
           ::dk::Units_HoldAvailable(unit, target) &&
           ::dk::Team_GetRelation(unit->team, target->team) != 4;
}

void Units_SOrderNone(UNIT* unit) {
    if (!(unit->flags & 0x10U)) ::dk::Parts_StopAnimation(unit->primary_part);
    if (unit->type->flags & 0x40000000U) ::dk::Units_ResetIdleDelay(unit);
    const auto state = act(unit);
    if (unit->type->transport_count && state.current.kind) {
        auto* building = ::dk::Build_BuildingWithBayAt(unit->tile_x, unit->tile_y);
        if (building && (unit->team == building->team || building->team >= 8) &&
            ::dk::Units_SetupTransportTrail(unit, building)) return;
    }
    state.current.kind = 0;
    stamp(unit);
    std::memcpy(state.behavior, state.default_behavior, sizeof(state.behavior));
}

void Units_SOrderStop(UNIT* unit) {
    Units_OrderStop(unit);
    Units_SOrderNone(unit);
}

void Units_SOrderServiceSelf(UNIT* unit, BUILDING* building, int order) {
    service_self(unit, building, order, true);
}

void Units_SOrderRepairSelf(UNIT* unit, BUILDING* building) {
    if (!BuildId_Ptr(act(unit).home_building)) {
        service_self(unit, building, 13, false);
    }
}

void Units_SOrderRearmSelf(UNIT* unit, BUILDING* building) {
    if (!BuildId_Ptr(act(unit).home_building)) {
        service_self(unit, building, 14, false);
    }
}

void Units_TakePotshot(UNIT* unit, TARGET* target) {
    for (auto* part = unit->primary_part; part; part = part->next) {
        if (::dk::Parts_AvailablePart(part)) {
            ::dk::Parts_OrderFire(part, target);
        }
    }
}

void Units_SOrderAttack(UNIT* unit, TARGET* target, int first, int second, int third, int fourth) {
    const auto state = act(unit);
    if (state.behavior[1] == 1 && state.current.kind != 0 && state.current.kind != 1 &&
        unit->type->part_count > 1) {
        Units_TakePotshot(unit, target);
        return;
    }
    if (!Units_TargetInRange(unit, target)) {
        Units_OrderFire(unit, target);
    } else {
        Units_OrderStop(unit);
        // Advanced: a holding unit does not go after a target out of range.
        if (!state.behavior[0] || adv::Hold_Active(unit)) {
            Units_SOrderNone(unit);
            return;
        }
    }
    auto& order = state.current;
    order.kind = 1;
    order.data.attack.target = *target;
    stamp(unit);
    order.data.attack.origin_x = first;
    order.data.attack.origin_y = second;
    order.data.attack.flags1 = third;
    order.data.attack.flags2 = fourth;
    order.data.attack.sub_range = (unit->type->flags & 0x08000000U)
        ? ::dk::Random_Sync(4) : 0;
    order.data.attack.passes = 0;
    ::dk::Units_ArtilleryAttack(unit->team, target);
}

void Units_SOrderSelfDestruct(UNIT* unit) {
    assert_native(unit != nullptr, 0x119, original_data::str_005F60A8, original_data::str_005F60A4);
    Units_SelfDestruct(unit);
    stamp(unit);
}

void Units_SOrderPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x128, original_data::str_005F60D0, original_data::str_005F60CC);
    Units_OrderPhase(unit);
    Units_SOrderNone(unit);
    stamp(unit);
}

void Units_SOrderUnPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x138, original_data::str_005F60F8, original_data::str_005F60F4);
    Units_OrderUnPhase(unit);
    Units_SOrderNone(unit);
    stamp(unit);
}

void Units_SOrderMorphUnit(UNIT* unit, UNIT_TYPE* type, int team) {
    assert_native(unit != nullptr, 0x147, original_data::str_005F6120, original_data::str_005F611C);
    assert_native(type != nullptr, 0x148, original_data::str_005F6150, original_data::str_005F6144);
    assert_native(team >= 0 && team < 9, 0x149, original_data::str_005F61A0, original_data::str_005F6174);
    if (Units_CanMorphUnit(unit, type)) {
        play_explosion(unit, effects(unit).unit_morph_explosion);
        morph_message(unit);
        auto& order = act(unit).current;
        order.kind = 16;
        order.data.morph_unit.delay = effects(unit).unit_morph_ticks;
        order.data.morph_unit.type = type;
        order.data.morph_unit.team = team;
    } else {
        Units_SOrderNone(unit);
    }
    stamp(unit);
}

void Units_SOrderMorphOverlay(UNIT* unit, OVERLAY_TYPE* type) {
    assert_native(unit != nullptr, 0x16D, original_data::str_005F61C8, original_data::str_005F61C4);
    assert_native(type != nullptr, 0x16E, original_data::str_005F61F8, original_data::str_005F61EC);
    if (Units_CanMorphOverlay(unit, type)) {
        play_explosion(unit, effects(unit).overlay_morph_explosion);
        morph_message(unit);
        auto& order = act(unit).current;
        order.kind = 15;
        order.data.morph_overlay.delay = effects(unit).overlay_morph_ticks;
        order.data.morph_overlay.type = type;
    } else {
        Units_SOrderNone(unit);
    }
    stamp(unit);
}

void Units_SOrderUnMorph(UNIT* unit) {
    assert_native(unit != nullptr, 0x190, original_data::str_005F6220, original_data::str_005F621C);
    const auto state = act(unit);
    if (state.morph == 2) {
        play_explosion(unit, effects(unit).unit_morph_explosion);
        state.current.kind = 17;
        state.current.data.words[0] = effects(unit).unit_morph_ticks;
    } else if (state.morph == 3) {
        play_explosion(unit, effects(unit).overlay_morph_explosion);
        state.current.kind = 17;
        state.current.data.words[0] = effects(unit).overlay_morph_ticks;
    } else {
        Units_SOrderNone(unit);
    }
    stamp(unit);
}

void Units_SOrderMove(UNIT* unit, int x, int y) {
    assert_native(unit != nullptr, 0x1EB, original_data::str_005F6248, original_data::str_005F6244);
    assert_native(x > 0, 0x1EC, original_data::str_005F6278, original_data::str_005F626C);
    assert_native(y > 0, 0x1ED, original_data::str_005F62A8, original_data::str_005F629C);
    assert_native(x < map_width(), 0x1EE, original_data::str_005F62E0, original_data::str_005F62CC);
    assert_native(y < map_height(), 0x1EF, original_data::str_005F6318, original_data::str_005F6304);
    const int group = ::dk::Units_AllocGroupId();
    Units_SOrderMoveOne(unit, x, y, group);
}

void Units_SOrderMoveGroup(UNIT_LIST* units, int x, int y, int formation, int team) {
    assert_native(x > 0, 0x209, original_data::str_005F6348, original_data::str_005F633C);
    assert_native(y > 0, 0x20A, original_data::str_005F6378, original_data::str_005F636C);
    assert_native(x < map_width(), 0x20B, original_data::str_005F63B0, original_data::str_005F639C);
    assert_native(y < map_height(), 0x20C, original_data::str_005F63E8, original_data::str_005F63D4);
    const int group = next_group();
    ::dk::Units_ListValidateTeam(units, team);
    UNIT_LIST reordered{};
    ::dk::Units_ListInit(&reordered);
    ITERATOR iter{};
    const auto init = &::dk::Iterate_UnitInitList;
    const auto next = &::dk::Iterate_UnitNextList;
    init(&iter, units);
    bool attacking = false;
    int index = 0;
    while (auto* unit = next(&iter)) {
        if ((index++ & 1) != 0) {
            ::dk::Units_ListAdd(
                &reordered, unit, unit->id, unit->team);
        } else {
            ::dk::Units_ListAppend(&reordered, unit, unit->id);
        }
        if (act(unit).current.kind == 1) attacking = true;
    }
    int center_x{}, center_y{}, count{}, spread{};
    init(&iter, &reordered);
    while (auto* unit = next(&iter)) {
        center_x = sum(center_x, unit->tile_x);
        center_y = sum(center_y, unit->tile_y);
        ++count;
    }
    if (count > 0) {
        center_x /= count;
        center_y /= count;
        spread = ftol_low_word(std::sqrt(static_cast<double>(count)));
    }
    const auto random = &::dk::Random_Sync;
    const auto impassable = &::dk::Units_IsImpassible;
    init(&iter, &reordered);
    while (auto* unit = next(&iter)) {
        int to_x{}, to_y{};
        if (formation) {
            to_x = sum(x, delta(unit->tile_x, center_x));
            to_y = sum(y, delta(unit->tile_y, center_y));
        } else {
            to_x = sum(x, delta(random(spread), spread / 2));
            to_y = sum(y, delta(random(spread), spread / 2));
        }
        to_x = (std::min)((std::max)(1, to_x), map_width() - 1);
        to_y = (std::min)((std::max)(1, to_y), map_height() - 1);
        const auto state = act(unit);
        const auto* building = BuildId_Ptr(state.pickup_building);
        if (building && (building->type->flags & 0x400U) &&
            !building_category(0xFC, *building)) {
            continue;
        }
        if (impassable(unit->type, to_x, to_y)) {
            if (((unit->type->flags & 0x2000U) &&
                 !impassable(unit->type->alternate_type, to_x, to_y)) ||
                (state.alternate_type && !impassable(state.alternate_type, to_x, to_y))) {
                Units_DoAlternateState(unit);
            }
        }
        if (attacking) state.behavior[1] = 1;
        else if (state.next.kind != 18) state.next.kind = 0;
        Units_SOrderMoveOne(unit, to_x, to_y, group);
    }
    ::dk::Units_ListClose(&reordered);
}

void Units_SOrderConstruct(UNIT* unit, int type, int x, int y) {
    Units_OrderStop(unit);
    auto& order = act(unit).current;
    order.data.words[1] = type;
    order.data.words[2] = x;
    order.data.words[3] = y;
    order.kind = 3;
    order.data.words[0] = 0;
    stamp(unit);
}

int Units_SpyEject(UNIT* unit) {
    auto& order = act(unit).current;
    auto& spy = order.data.spy;
    auto* building = BuildId_Ptr(&spy.building);
    if (!building) return 0;
    int x{}, y{};
    if (!::dk::Units_ClosestLocation(
            unit, spy.eject_x, spy.eject_y, &x, &y, 4)) {
        return 0;
    }
    ::dk::Units_SetUnitPosition(unit, x, y);
    ::dk::Units_AddToMap(unit);
    Units_SOrderNone(unit);
    UnitId_Clear(&building->team_units[unit->team]);
    building->scan_words[1] &= ~0xFFU;
    const auto* type = building->type;
    if (type->spy_effect == 2) {
        ::dk::Team_DecSeeResource(unit->team, building->team);
    }
    if (type->spy_effect == 1) {
        auto& count = teams()[unit->team].shared_vision[building->team];
        count = dec(count);
        ::dk::Units_UpdateRelationRelatedInformationForTeam(building->team);
        ::dk::Build_UpdateRelationRelatedInformationForTeam(building->team);
    }
    return 1;
}

void Units_SOrderSpy(int id, int team, BUILDING* building, int command, int prerequisite) {
    assert_native(building != nullptr, 0x2ED, original_data::str_005F6414, original_data::str_005F640C);
    if (command == 5) {
        ::dk::Build_SpyEjectAll(building);
        return;
    }
    if (command != 0 && command != 1 && command != 3 && command != 4) {
        action_error_file() = original_data::str_005F6438;
        action_error_line() = 0x307;
        ::dk::_error(4, original_data::str_005F645C, command);
        return;
    }
    auto* unit = (command < 2 ? &::dk::Units_IdToUnitPtr : &::dk::Units_IdToUnitPtrOffMap)(id, team);
    if (!unit) return;
    const auto state = act(unit);
    auto& order = state.current;
    const auto setup = [&] {
        BuildId_Setup(&order.data.spy.building, building);
        order.data.spy.command = command;
        order.data.spy.prerequisite = static_cast<std::uint16_t>(prerequisite);
        order.kind = 4;
        stamp(unit);
        order.data.spy.attempts = 0;
    };
    if (command == 3) {
        if (state.spy_state == 4) return;
        const auto key = static_cast<std::uint16_t>(prerequisite);
        int duration{};
        if (::dk::PREREQ_IsBuilding(key)) {
            const auto* built = PREREQ_BuildingTypePtr(key);
            if (!built) return;
            if (std::bit_cast<int>((built->placement & 0xFFFFFF00U) << 16) > 0x03000000 &&
                !teams()[unit->team].expansion_units) return;
            duration = built->steal_time;
        } else {
            const auto* built = ::dk::PREREQ_UnitTypePtr(key);
            if (!built) return;
            if ((built->side > 3 || (built->special_flags & 1U)) && !teams()[unit->team].expansion_units) return;
            duration = built->steal_time;
        }
        setup();
        order.data.spy.duration = duration;
        order.data.spy.remaining = duration;
        return;
    }
    setup();
    const auto* target = BuildId_Ptr(&order.data.spy.building);
    if (!target) return;
    if (command == 0) {
        if (building_approach(unit, *target, order.data.spy.x, order.data.spy.y)) {
            const int group = next_group();
            Units_OrderMove(unit, order.data.spy.x, order.data.spy.y, group);
        }
    } else if (command == 1) {
        order.data.spy.x = target->tile_x + signed_nibble(target->type->bay);
        order.data.spy.y = target->tile_y + signed_nibble(target->type->bay >> 4);
        move_to(unit, order.data.spy.x, order.data.spy.y);
    } else if (building_category(0x54, *target) &&
               !Units_SpyEject(unit)) {
        order.data.spy.eject_delay = 10;
    }
}

void Units_SOrderSabotageBuilding(UNIT* unit, BUILDING* building) {
    Units_OrderStop(unit);
    auto& order = act(unit).current;
    UnitId_Clear(&order.data.sabotage.spare_unit);
    BuildId_Setup(&order.data.sabotage.building, building);
    order.data.sabotage.attempts = 0;
    const auto ticks = effects(unit).sabotage_ticks;
    order.kind = 5;
    order.data.sabotage.ticks = ticks;
    stamp(unit);
}

void Units_SOrderPowerSpike(UNIT* unit, BUILDING* building) {
    Units_OrderStop(unit);
    auto& order = act(unit).current;
    BuildId_Setup(&order.data.building.handle, building);
    order.data.building.arguments[1] = 0;
    order.data.building.arguments[0] = 0;
    order.kind = 7;
    stamp(unit);
}

void Units_SOrderEmpPulse(UNIT* unit, BUILDING* building) {
    Units_OrderStop(unit);
    auto& order = act(unit).current;
    if (building) {
        BuildId_Setup(&order.data.building.handle, building);
    } else {
        BuildId_Clear(&order.data.building.handle);
    }
    order.data.building.arguments[0] = 0;
    order.kind = 8;
    const auto now = timer_cycles();
    order.data.building.arguments[1] = 0xFFFFFFFFU;
    order.time = now;
}

void Units_SOrderTerraform(UNIT* unit) {
    Units_OrderStop(unit);
    act(unit).current.kind = 6;
    stamp(unit);
    ::dk::Units_PlayAnimation(unit, effects(unit).terraform_anim, 2);
    ::dk::IGI_PlayEffectAtLocation(
        &effects(unit).terraform_sound, unit->tile_x, unit->tile_y, unit->id);
}

void Units_SOrderFollowLocalTrail(UNIT* unit, int value) {
    auto& order = act(unit).current;
    order.data.trail.value = value;
    order.kind = 9;
    order.data.trail.mode = 0;
    follow_trail(unit, act(unit).local_trail);
    if (trace_patrol(*unit) && order.data.trail.trail) {
        unsigned count = 0;
        for (auto* point = order.data.trail.trail->head; point && count < 65536; point = point->next) ++count;
        char message[112]{};
        std::snprintf(message, sizeof(message), "Patrol %d attached: %u waypoints, position (%d,%d), option %d, orientation %d",
            unit->id, count, unit->tile_x, unit->tile_y, value, order.data.trail.mode);
        standalone_startup_stage(message);
    }
}

void Units_SOrderFollowGlobalTrail(UNIT* unit, int value, int trail_index) {
    auto& order = act(unit).current;
    order.data.trail.value = value;
    order.kind = 9;
    order.data.trail.mode = 0;
    follow_trail(unit, &teams()[unit->team].trails[trail_index]);
}

void Units_SOrderRotate(UNIT* unit, int x, int y) {
    const VECTOR2 direction{static_cast<float>(delta(x, unit->tile_x)), static_cast<float>(delta(y, unit->tile_y))};
    const int angle = ::dk::Geom_VectorToAngle(&direction);
    Units_OrderRotate(unit, angle >> 16);
    Units_SOrderNone(unit);
    stamp(unit);
}

void Units_SOrderBoard(UNIT* unit, UNIT* carrier) {
    if (!::dk::Units_HoldAvailable(carrier, unit)) return;
    Units_OrderStop(unit);
    auto& order = act(unit).current;
    order.kind = 10;
    UnitId_Setup(&order.data.unit.handle, carrier);
    order.data.unit.attempts = 0;
    stamp(unit);
}

void Units_SOrderBoardBuilding(UNIT* unit, BUILDING* building) {
    Units_OrderStop(unit);
    if (!::dk::Units_CanBoardBuilding(unit, building)) {
        Units_SOrderNone(unit);
        return;
    }
    auto& order = act(unit).current;
    order.kind = 11;
    BuildId_Setup(&order.data.building.handle, building);
    order.data.building.arguments[0] = 0;
    stamp(unit);
}

void Units_SOrderPickUp(UNIT* unit) {
    assert_native(unit != nullptr, 0x48C, original_data::str_005F647C, original_data::str_005F6478);
    const auto state = act(unit);
    if (!BuildId_Valid(state.pickup_building)) return;
    Units_OrderStop(unit);
    state.current.kind = 12;
    state.current.data.words[0] = 0;
    stamp(unit);
}

void Units_SOrderAutomove(UNIT* unit, int mode) {
    assert_native(unit != nullptr, 0x4A5, original_data::str_005F64A4, original_data::str_005F64A0);
    Units_OrderStop(unit);
    const auto state = act(unit);
    state.current.data.words[0] = mode;
    state.behavior[1] = mode;
    state.current.kind = 18;
    state.current.data.words[1] = 0;
    state.behavior[0] = 2;
}

void Units_SOrderAlternateState(UNIT* unit) {
    assert_native(unit != nullptr, 0x4B7, original_data::str_005F64CC, original_data::str_005F64C8);
    Units_OrderStop(unit);
    act(unit).current.kind = 19;
}

void Units_SOrderVeteran(UNIT* unit) {
    assert_native(unit != nullptr, 0x4C3, original_data::str_005F64F4, original_data::str_005F64F0);
    Units_OrderStop(unit);
    act(unit).current.kind = 20;
}

void Units_ProcessSOSpy(UNIT* unit) {
    if (!Units_NoOrders(unit)) return;
    const auto state = act(unit);
    auto& order = state.current;
    auto& spy = order.data.spy;
    if (static_cast<unsigned>(spy.command) > 4U) return;
    const auto resolve = [&] { return BuildId_Ptr(&spy.building); };
    if (spy.command == 0) {
        auto* building = resolve();
        if (!building) return;
        if (unit->tile_x != spy.x || unit->tile_y != spy.y) {
            Units_SOrderNone(unit);
            return;
        }
        if (!building_category(0x2A, *building)) return;
        Units_SOrderNone(unit);
        auto& handle = building->team_units[unit->team];
        if (UnitId_Valid(&handle)) return;
        const auto* type = building->type;
        if (!type->spy_effect) return;
        spy.eject_x = unit->tile_x;
        spy.eject_y = unit->tile_y;
        UnitId_Setup(&handle, unit);
        building->scan_words[1] &= ~0xFFU;
        ::dk::Units_RemoveFromMap(unit);
        if (type->spy_effect == 2) ::dk::count_resource_visibility(unit->team, building->team);
        if (type->spy_effect == 1) {
            auto& count = teams()[unit->team].shared_vision[building->team];
            count = sum(count, 1);
            ::dk::Units_UpdateRelationRelatedInformationForTeam(building->team);
            ::dk::Build_UpdateRelationRelatedInformationForTeam(building->team);
        }
        order.kind = 4;
        spy.command = 2;
        const int first = effects(unit).spy_min_delay;
        spy.eject_delay = sum(first, ::dk::Random_Sync(
            delta(effects(unit).spy_max_delay, first)));
        if (unit->team == action_viewing_team() && ::dk::IGI_SelUnitsJustOne() &&
            ::dk::IGI_SelUnitsFind(unit)) {
            ::dk::IGI_SelBuildSelect(building);
        }
        return;
    }
    if (spy.command == 1) {
        const auto* building = resolve();
        if (!building) return;
        if (native_abs(delta(unit->tile_x, spy.x)) > 1 || native_abs(delta(unit->tile_y, spy.y)) > 1) {
            if (spy.attempts <= 5) {
                move_to(unit, spy.x, spy.y);
                spy.attempts = sum(spy.attempts, 1);
            } else {
                Units_SOrderNone(unit);
            }
            return;
        }
        if (!building_category(0x70, *building)) return;
        const auto steal = &::dk::PREREQ_StolePlans;
        const auto is_building = &::dk::PREREQ_IsBuilding;
        const auto get_type = [](int index) {
            return ::dk::Units_GetTypePtr(index);
        };
        const auto get_makers = &::dk::PREREQ_GetMakers;
        for (int plan = 0; plan < state.spy_state; ++plan) {
            const auto prerequisite = state.stolen_plans[plan];
            steal(prerequisite, unit->team);
            if (!is_building(prerequisite)) continue;
            const int count = ::dk::Units_UnitTypeCount();
            for (int i = 0; i < count; ++i) {
                const auto* type = get_type(i);
                if (type->tech_level > max_spy_tech()) continue;
                for (auto* makers = get_makers(type->prerequisite_id); *makers; ++makers) {
                    if (*makers != prerequisite) continue;
                    steal(type->prerequisite_id, unit->team);
                    break;
                }
            }
        }
        state.spy_state = 0;
        Units_SOrderNone(unit);
        int x{}, y{};
        const int bay_x = building->tile_x + signed_nibble(building->type->bay);
        const int bay_y = building->tile_y + signed_nibble(building->type->bay >> 4);
        if (::dk::Units_ClosestLocation(unit, bay_x, bay_y + 3, &x, &y, 4)) {
            move_to(unit, x, y);
        }
        if (unit->team == action_viewing_team()) {
            trigger_message_at(65, unit->tile_x, unit->tile_y);
            ::dk::IGI_TriggerInterfaceEvent(1);
        }
        return;
    }
    if (spy.command == 4) {
        const auto* building = resolve();
        if (building && building_category(0x54, *building) && !Units_SpyEject(unit)) spy.eject_delay = 10;
        return;
    }
    if (spy.command == 3) {
        if (spy.duration <= 0) {
            assert_native(state.spy_state < 4, 0x711, original_data::str_005F6578, original_data::str_005F6554);
            state.stolen_plans[state.spy_state] = spy.prerequisite;
            const int count = state.spy_state;
            spy.command = 2;
            state.spy_state = sum(count, 1);
            if (unit->team == action_viewing_team()) trigger_message(66);
        } else {
            const auto* building = resolve();
            if (building && building_category(0x62, *building)) spy.duration = dec(spy.duration);
        }
    }
    const auto* building = resolve();
    if (building && spy.eject_delay <= 0) {
        if (!building_category(0x46, *building) || !Units_SpyEject(unit)) {
            spy.eject_delay = 10;
        } else {
            Units_SOrderUnMorph(unit);
            const auto trigger = GameMsg_TriggerVarXY;
            const auto* name = building->type->description;
            if (building->team == action_viewing_team()) {
                trigger_message(67);
                trigger(::dk::game_message_slots[68], building->tile_x, building->tile_y, name);
            }
            if (unit->team == action_viewing_team()) {
                trigger_message(67);
                trigger(::dk::game_message_slots[69], building->tile_x, building->tile_y,
                        building->team, name);
            }
            state.spy_cooldown = effects(unit).spy_cooldown;
        }
    }
    spy.eject_delay = dec(spy.eject_delay);
}

void Units_ProcessSOTerraformRun(int y, int first_x, int last_x, int texture) {
    if (y < 0 || last_x < 0 || y >= map_height() || first_x >= map_width()) return;
    if (first_x < 0) first_x = 0;
    if (last_x >= map_width()) last_x = map_width() - 1;
    for (int x = first_x; x <= last_x; ++x) {
        const auto* cell = ::dk::Line_GetElement(
            x, y, original_data::str_005F65C4, 0x9FD);
        const auto kind = cell->tile_variants & 15U;
        if (kind == 0 || kind >= 10) continue;
        ::dk::Map_SetTileTexture(x, y, texture);
        auto* overlay = ::dk::Ovl_IsThingAbsolute(x * 24 + 12, y * 24 + 12);
        if (!overlay) continue;
        if (overlay_types()[overlay->type].flags & 2U) {
            ::dk::Ovl_DoDamage(overlay, overlay->health);
        }
    }
    ::dk::Map_DirtyArea(first_x, y, last_x, y);
}

void Units_ProcessSOTerraform(UNIT* unit) {
    if (!::dk::Units_AnimationDone(unit)) return;
    constexpr std::uint32_t factor_bits[] = {
        0x3F800000U, 0x3F800000U, 0x3F7D70A4U, 0x3F7D70A4U, 0x3F7AE148U, 0x3F7851ECU,
        0x3F733333U, 0x3F70A3D7U, 0x3F6B851FU, 0x3F63D70AU, 0x3F5EB852U, 0x3F570A3DU,
        0x3F4CCCCDU, 0x3F428F5CU, 0x3F35C28FU, 0x3F28F5C3U, 0x3F19999AU, 0x3F07AE14U,
        0x3EE147AEU, 0x3E9EB852U, 0,
    };
    const int x = unit->tile_x, y = unit->tile_y;
    const auto& type = effects(unit);
    const int radius = type.terraform_radius;
    const int texture = type.terraform_texture;
    const float fp_radius = static_cast<float>(radius);
    Units_ProcessSOTerraformRun(y, x - radius, x + radius, texture);
    for (int row = 1; row <= radius; ++row) {
        const int factor = ftol_low_word(((row - 0.5) / fp_radius) * 20.0 + 0.5);
        const int width = ftol_low_word(double(std::bit_cast<float>(factor_bits[factor])) * fp_radius + 0.5);
        Units_ProcessSOTerraformRun(y - row, x - width, x + width, texture);
        Units_ProcessSOTerraformRun(y + row, x - width, x + width, texture);
    }
    EXPLOSION_REF explosion{};
    Expl_MakeExplosion(&explosion, type.terraform_explosion, nullptr, unit->team, 0, 0,
                       unit->pixel_x, unit->pixel_y, nullptr);
    ::dk::Units_SetHitpoints(unit, 0);
}

WEAPON_TYPE* Units_Weapon_Used(UNIT_TYPE* type, TARGET* target) {
    return weapon_used(type, target);
}

int Units_Tactical_Compute_Strength(UNIT_TYPE* type, UNIT* opponent) {
    assert_native(type != nullptr, 0xC47, original_data::str_005F6618, original_data::str_005F6610);
    int weight = 100;
    const auto* ai = opponent ? tactical_ai(opponent->team) : nullptr;
    if (ai && ai->profile && ai->constructor_argument) {
        weight = ftol_low_word(static_cast<double>(ai->profile->force_weight[type->index]) * 100.0);
    }
    TARGET target{};
    if (opponent) set_unit_target(&target, opponent, 0);
    const auto* weapon = weapon_used(type, opponent ? &target : nullptr);
    if (!weapon) return 30;
    int amount = weapon->offense.base;
    if (opponent && weapon->reload_time) {
        int scratch{};
        amount = ::dk::Damage_ComputeDamage(
            weapon->offense.category, opponent->type->defense, amount, opponent->type->damage_scale,
            weapon->offense.radius, 0, &scratch);
    }
    int strength = std::bit_cast<int>(std::uint32_t(amount) * std::uint32_t(weight));
    if (opponent && weapon->reload_time) strength /= weapon->reload_time;
    return strength < 30 ? 30 : strength;
}

TARGET* Units_FindValidUnitTargetToBoost(UNIT* unit, TARGET* target) {
    return support_target(unit, target, false);
}

TARGET* Units_FindValidUnitTarget(UNIT* unit, TARGET* target) {
    auto* type = unit->type;
    const int sight = type->sight;
    const int x = unit->tile_x, y = unit->tile_y;
    const auto* weapon = weapon_used(type, nullptr);
    const int radius = weapon ? ftol_low_word(double(weapon->offense.radius) * 1.2 * 0x1.5555555555555p-5) : 0;
    UNIT* best = nullptr;
    int best_score = 0;
    int best_distance = sight * 100;
    const auto init = &::dk::Iterate_UnitInitMapGrid;
    const auto next = &::dk::Iterate_UnitNextMapGrid;
    const auto get_relation = &::dk::Team_GetRelation;
    const auto valid = &::dk::BuildId_Valid;
    for (int team = 0; team < 9; ++team) {
        if (team == unit->team) continue;
        ITERATOR iter{};
        init(&iter, team, 0, 6, x - sight, y - sight, x + sight, y + sight);
        while (auto* other = next(&iter)) {
            const auto state = act(other);
            if (get_relation(unit->team, state.display_team[unit->team]) != 1 ||
                (state.morph == 3 && !state.current.kind) || valid(state.service_building)) continue;
            if ((unit->type->flags & 0x200U) && product(other->type->max_hp, 2) / 3 > other->hp) continue;
            set_unit_target(target, other, 0);
            if (!Units_CanAttackTarget(unit, target)) continue;
            int mode = 2;
            if (teams()[unit->team].type == 2) {
                const auto* ai = tactical_ai(unit->team);
                mode = ai && ai->profile ? ai->profile->tactical_ai : 0;
            }
            if (mode != 2) {
                const int distance = target_distance(x, y, other->tile_x, other->tile_y, original_data::str_005F6684, 0xD62);
                if (distance < best_distance) {
                    best_distance = distance;
                    best = other;
                }
                continue;
            }
            const int distance = target_distance(x, y, other->tile_x, other->tile_y, original_data::str_005F663C, 0xD00);
            if (other->hp <= 0) continue;
            auto* other_type = other->type;
            if (other_type->decoy_mode == 1 && other_type->decoy_type) other_type = other_type->decoy_type;
            int score = product(other->type->max_hp, Units_Tactical_Compute_Strength(other_type, unit)) / other->hp;
            score = sum(score, product(sight * 100 - distance, 50) / 100);
            if (radius) {
                const int other_x = other->tile_x, other_y = other->tile_y;
                for (int nearby_team = 0; nearby_team < 9; ++nearby_team) {
                    ITERATOR nearby{};
                    init(&nearby, nearby_team, 0, 6, other_x - radius, other_y - radius,
                         other_x + radius, other_y + radius);
                    while (auto* neighbor = next(&nearby)) {
                        const int separation = target_distance(other->tile_x, other->tile_y, neighbor->tile_x,
                            neighbor->tile_y, original_data::str_005F6660, 0xD29);
                        const bool enemy = nearby_team != unit->team &&
                            get_relation(unit->team, act(neighbor).display_team[unit->team]) == 1;
                        if (enemy && act(neighbor).morph == 3) continue;
                        const int contribution = separation ? (enemy ? 300 : -300) / (separation / 100)
                                                            : (enemy ? 300 : -300);
                        score = sum(score, contribution);
                    }
                }
            }
            if (score < 0) score = 0;
            else if (!Units_TargetInRange(unit, target)) score = sum(score, 1000);
            if (distance < sight * 100 && score > best_score) {
                best_score = score;
                best = other;
            }
        }
    }
    if (!best) return nullptr;
    set_unit_target(target, best, 0);
    if (!act(unit).behavior[0] && Units_TargetInRange(unit, target)) return nullptr;
    return target;
}

TARGET* Units_FindValidUnitTargetToHeal(UNIT* unit, TARGET* target) {
    return support_target(unit, target, true);
}

TARGET* Units_FindValidBuildingTarget(UNIT* unit, TARGET* target) {
    const int x = unit->tile_x, y = unit->tile_y, sight = unit->type->sight;
    int shortest = sight * 100;
    BUILDING* closest = nullptr;
    int closest_x{}, closest_y{};
    ITERATOR iter{};
    ::dk::Iterate_BuildInitMapGrid(
        &iter, unit->team, 1, x - sight, y - sight, x + sight, y + sight);
    const auto next = &Iterate_BuildNextMapGrid;
    const auto setup = &::dk::Target_Setup;
    while (auto* building = next(&iter)) {
        bool has_bay = false;
        for (const auto& resource : building->type->resources)
            if (resource.generation > 0) has_bay = true;
        if (has_bay) continue;
        setup(target, 3, nullptr, building, 0, 0);
        if (!Units_CanAttackTarget(unit, target)) continue;
        int attack_x{}, attack_y{};
        if (!Build_CalcAttackPos(building, unit, &attack_x, &attack_y)) continue;
        setup(target, 3, nullptr, building, attack_x, attack_y);
        if (!Units_TargetInRange(unit, target)) return target;
        const int distance = target_distance(x, y, attack_x, attack_y, original_data::str_005F66F0, 0xE6C);
        if (distance < shortest) {
            shortest = distance;
            closest = building;
            closest_x = attack_x;
            closest_y = attack_y;
        }
    }
    if (!closest || !act(unit).behavior[0]) return nullptr;
    setup(target, 3, nullptr, closest, closest_x, closest_y);
    return target;
}

int Units_Nearby_Enemy(UNIT* unit, int x, int y, TARGET* target) {
    const int original_x = unit->tile_x;
    const int original_y = unit->tile_y;
    unit->tile_x = x;
    unit->tile_y = y;
    TARGET self{};
    set_unit_target(&self, unit, -1);
    const int sight = unit->type->sight;
    int shortest = 100 * (sight + 1);
    ::dk::Target_Clear(target);
    int enemies = 0;
    const auto init = &::dk::Iterate_UnitInitMapGrid;
    const auto next = &::dk::Iterate_UnitNextMapGrid;
    for (int team = 0; team < 9; ++team) {
        if (team == unit->team) continue;
        ITERATOR iter{};
        init(&iter, team, 0, 6, original_x - sight, original_y - sight, original_x + sight, original_y + sight);
        while (auto* other = next(&iter)) {
            const int relation = ::dk::Team_GetRelation(
                unit->team, act(other).display_team[unit->team]);
            if (relation != 1 || (act(other).morph == 3 && !act(other).current.kind) ||
                !::dk::Fog_Visible(other->tile_x, other->tile_y, unit->team)) {
                continue;
            }
            if (act(unit).morph == 3) {
                ++enemies;
                continue;
            }
            TARGET opponent{};
            set_unit_target(&opponent, other, -1);
            if (Units_CanAttackTarget(other, &self) && !Units_TargetInRange(other, &self)) ++enemies;
            if (!Units_CanAttackTarget(unit, &opponent)) continue;
            const bool out_of_range = Units_TargetInRange(unit, &opponent) != 0;
            const auto kind = act(unit).current.data.words[0];
            if (kind != 2 && (kind != 1 || out_of_range)) continue;
            const int distance = ::dk::Line_GetHyps(
                native_abs(delta(x, other->tile_x)), native_abs(delta(y, other->tile_y)), original_data::str_005F6714, 0xEED);
            if (distance < shortest) {
                shortest = distance;
                set_unit_target(target, other, -1);
            }
        }
    }
    unit->tile_x = original_x;
    unit->tile_y = original_y;
    return enemies;
}

int Units_FindAndAttackValidTarget(UNIT* unit, int x, int y, int destination_x, int destination_y) {
    if (!(unit->flags & 0x100U)) return 0;
    const auto state = act(unit);
    if (!::dk::AI_IsEnabled(unit->team) && state.next.kind) return 0;
    if ((unit->type->flags & 0x10000000U) && state.behavior[1] != 2) return 0;
    if (state.current.kind == 2 && Units_UnitOnBuildingBayOrExit(unit)) return 0;
    const auto flags = unit->type->flags;
    TARGET target{};
    if (flags & (0x04000000U | 0x200U)) {
        if (state.current.kind && state.behavior[1] != 2) return 0;
        const auto select = (flags & 0x04000000U) ? Units_FindValidUnitTargetToHeal : Units_FindValidUnitTargetToBoost;
        if (!select(unit, &target)) return 0;
        if (!state.next.kind) std::memcpy(&state.next, &state.current, sizeof(StandingOrder));
        Units_SOrderAttack(unit, &target, x, y, destination_x, destination_y);
        return 1;
    }
    const auto has_available_secondary = [&] {
        if (state.behavior[1] != 1 || unit->type->part_count <= 1) return false;
        return unit->primary_part->next->active.mode != 2;
    };
    const auto attack = [&] {
        StandingOrder saved{};
        std::memcpy(&saved, &state.current, sizeof(saved));
        Units_SOrderAttack(unit, &target, x, y, destination_x, destination_y);
        if (state.current.kind != 1) return 0;
        if (!state.next.kind) std::memcpy(&state.next, &saved, sizeof(saved));
        return 1;
    };
    if (!state.current.kind || state.behavior[1] == 2 || has_available_secondary()) {
        if (Units_FindValidUnitTarget(unit, &target)) return attack();
    }
    const int policy = std::bit_cast<int>(state.behavior[1]);
    if ((!state.current.kind && policy > 0) || policy == 2 || has_available_secondary()) {
        if (Units_FindValidBuildingTarget(unit, &target)) return attack();
    }
    return 0;
}

void Units_FinishAttackSOrder(UNIT* unit) {
    Units_SOrderNone(unit);
    const auto state = act(unit);
    const int x = std::bit_cast<int>(state.current.data.attack.origin_x);
    const int y = std::bit_cast<int>(state.current.data.attack.origin_y);
    if (Units_FindAndAttackValidTarget(unit, x, y, -1, -1)) return;
    if (state.behavior[0] == 1 && !state.next.kind && (unit->tile_x != x || unit->tile_y != y)) {
        Units_SOrderMove(unit, x, y);
    } else {
        Units_SOrderStop(unit);
    }
}

void Units_Tactical_Hit_Response(UNIT* unit, UNIT* attacker, int damage) {
    if (!attacker || !unit || unit->type->default_category == 2) return;
    const auto state = act(unit);
    if (!state.behavior[0] && !state.behavior[1]) return;
    if (adv::Hold_Active(unit)) return; // Advanced: holding units do not react by moving
    TARGET target{};
    ::dk::Target_Setup(
        &target, 2, attacker, nullptr, attacker->tile_x, attacker->tile_y);
    if (!::dk::Target_Valid(&target)) return;
    const auto* weapon = weapon_used(unit->type, nullptr);
    const bool can_return_fire = Units_CanAttackTarget(unit, &target) && weapon && weapon->offense.base >= 0 &&
        (unit->flags & 0x100U);
    // Advanced, in single player: with pursuit "low" a unit that can fire back
    // does so from where it stands instead of stepping towards the attacker.
    // Only the player's units: AI units answer as in the stock game, or an AI unit
    // set to low pursuit would stand still under fire from out of its range.
    if (adv::PlayerTeam(unit->team) && !state.behavior[0] && can_return_fire) return;
    const int policy = std::bit_cast<int>(state.behavior[1]);
    if (!policy) return;
    auto& order = state.current;
    if (order.kind == 1) {
        const auto& current_target = order.data.attack.target;
        if (current_target.kind == 2 || policy < 2 || !can_return_fire) return;
        if (current_target.kind == 3) {
            auto handle = current_target.building;
            if (const auto* building = BuildId_Ptr(&handle)) {
                for (const auto& slot : building->type->active_parts) {
                    if (slot.type && weapon_used(slot.type, nullptr)) return;
                }
            }
        }
    } else if (order.kind) {
        return;
    }
    if (!state.next.kind) {
        if (!order.kind) {
            if (std::bit_cast<int>(state.behavior[0]) < 2 && (unit->flags & 0x100U)) {
                Units_SOrderMove(unit, unit->tile_x, unit->tile_y);
                std::memcpy(&state.next, &order, sizeof(order));
            } else {
                state.next.kind = 21;
            }
        } else {
            std::memcpy(&state.next, &order, sizeof(order));
        }
    }
    int offset{};
    if (can_return_fire) {
        offset = g_retaliation_range;
        state.behavior[1] = 2;
    } else {
        if (damage <= 0) return;
        offset = -unit->type->sight;
    }
    const int x = unit->tile_x, y = unit->tile_y;
    const int dx = delta(attacker->tile_x, x), dy = delta(attacker->tile_y, y);
    const auto distance = target_distance(x, y, attacker->tile_x, attacker->tile_y, original_data::str_005F6738, 0x10CC);
    const double scale = static_cast<double>(offset) / (static_cast<double>(distance) * 0.01F);
    int step_x = ftol_low_word(dx * scale), step_y = ftol_low_word(dy * scale);
    const auto random = &::dk::Random_Sync;
    for (int tries = 0;; ++tries) {
        const int to_x = sum(x, step_x), to_y = sum(y, step_y);
        if (::dk::Map_ValidLocation(to_x, to_y) &&
            ::dk::Units_Can_Reach_X_Y(unit, to_x, to_y)) {
            Units_SOrderMove(unit, to_x, to_y);
            return;
        }
        const int sight_x = unit->type->sight;
        step_x = random(sight_x * 2 + 1) - sight_x;
        const int sight_y = unit->type->sight;
        step_y = random(sight_y * 2 + 1) - sight_y;
        if (tries >= 3) return;
    }
}

void Units_Automove_Generate(UNIT* unit) {
    TARGET target{};
    int x = unit->tile_x;
    int y = unit->tile_y;
    int count = Units_Nearby_Enemy(unit, x, y, &target);
    const auto random = &::dk::Random_Sync;
    if (!count) {
        const auto sample = [&] {
            x = random(map_width() - 1) + 1;
            y = random(map_height() - 1) + 1;
        };
        sample();
        const auto seen = &::dk::Fog_Seen;
        const auto visible = &::dk::Fog_Visible;
        for (int tries = 0; seen(x, y, unit->team) && tries < 3; ++tries) sample();
        for (int tries = 0; visible(x, y, unit->team) && tries < 3; ++tries) sample();
        unit->current_order.data.words[1] = 0;
    } else {
        const int sight = unit->type->sight;
        for (int tries = 0; count && tries < 3; ++tries) {
            const int candidate_x = random(sight * 2 + 1) - sight + unit->tile_x;
            const int candidate_y = random(sight * 2 + 1) - sight + unit->tile_y;
            if (!::dk::Map_ValidLocation(candidate_x, candidate_y) ||
                !::dk::Units_Can_Reach_X_Y(unit, candidate_x, candidate_y)) {
                continue;
            }
            const int candidate_count = Units_Nearby_Enemy(unit, candidate_x, candidate_y, &target);
            if (candidate_count > count) continue;
            x = candidate_x;
            y = candidate_y;
            count = candidate_count;
        }
        unit->current_order.data.words[1] = 1;
    }
    move_to(unit, x, y);
}

int Units_ProcessAutoHeal(UNIT* unit) {
    const int percent = std::bit_cast<int>(std::uint32_t(unit->hp) * 100U) / unit->type->max_hp;
    const auto& state = act(unit);
    const auto policy = state.behavior[2];
    // Damage tolerance: 2 low (66%), 1 medium (33%), 0 high (stock: never).
    // Advanced, in single player: high tolerance also pulls back, at 10%.
    int threshold = -1;
    if (policy == 1 || policy == 2) threshold = auto_heal_threshold()[policy - 1];
    else if (policy == 0 && adv::PlayerTeam(unit->team)) threshold = adv::kHighToleranceRetreatPercent;
    if (threshold < 0 || threshold < percent || state.heal_state == 1 || adv::Hold_Active(unit)) {
        return 0;
    }
    const std::uint8_t flag = (unit->type->flags & 0x400U) ? 0xFF : 0;
    auto* building = ::dk::Build_FindRepairBuilding(
        unit->team, flag, unit->tile_x, unit->tile_y);
    if (!building) return 0;
    Units_SOrderRepairSelf(unit, building);
    return 1;
}

int Units_ProcessAutoRearm(UNIT* unit) {
    if (::dk::Units_AmmoLeft(unit) ||
        !::dk::Units_AmmoMax(unit) || (unit->type->flags & 0x400000U)) return 0;
    const std::uint8_t air = unit->category == 0;
    auto* building = ::dk::Build_FindRearmBuilding(
        unit->team, air, unit->tile_x, unit->tile_y);
    if (!building) return 0;
    Units_SOrderRearmSelf(unit, building);
    return 1;
}

void Units_ProcessSONone(UNIT* unit) {
    const auto now = timer_cycles();
    const auto state = act(unit);
    const auto* timing = unit->type;
    state.current.time = now + std::uint32_t(timing->tick_interval);
    if (unit->type->flags & 0x40000000U) {
        state.idle_delay -= static_cast<unsigned>(timing->tick_interval);
        if (std::bit_cast<int>(state.idle_delay) <= 0 && Units_NoOrders(unit)) {
            timing = unit->type;
            const int first = timing->idle_animation_min;
            const int offset = ::dk::Random_Sync(
                sum(delta(timing->idle_animation_max, first), 1));
            ::dk::Units_PlayAnimation(unit, sum(first, offset), 2);
            ::dk::Units_ResetIdleDelay(unit);
            return;
        }
    }
    if (Units_ProcessAutoHeal(unit) || Units_ProcessAutoRearm(unit)) return;
    if ((unit->type->flags & 1U) && ::dk::Units_HoldHowMany(unit) && !state.morph) {
        Units_HoldDropAll(unit);
    }
    if ((unit->flags & 0x100U) && Units_FindAndAttackValidTarget(unit, unit->tile_x, unit->tile_y, -1, -1)) return;
    const auto* building = Build_TileIsBuilding(unit->tile_x, unit->tile_y);
    if (!building || !(building->type->flags & 0xB8U) || state.movement_order || state.current.kind ||
        !Team_AgreedRelation(unit->team, building->team, 4)) return;
    int x{}, y{};
    if (::dk::Units_ClosestNonBayLocation(
            unit, unit->tile_x, unit->tile_y, &x, &y, 6)) {
        Units_SOrderMove(unit, x, y);
    }
}

void Units_ProcessSOServiceSelf(UNIT* unit, int kind) {
    assert_native(kind == 13 || kind == 14, 0x1202, original_data::str_005F67A0, original_data::str_005F675C);
    assert_native(unit != nullptr, 0x1205, original_data::str_005F67CC, original_data::str_005F67C4);
    const auto state = act(unit);
    auto& order = state.current;
    auto& service = order.data.building;
    const auto resolve = [&] { return BuildId_Ptr(&service.handle); };
    const auto valid = &::dk::BuildId_Valid;
    const auto leave = [&](const BUILDING& building) {
        if (::dk::AI_IsAITeam(unit->team)) {
            move_to(unit, std::bit_cast<int>(service.arguments[0]), std::bit_cast<int>(service.arguments[1]));
        } else {
            move_to(unit, building.exit.x, building.exit.y);
        }
    };
    switch (service.arguments[2]) {
    case 0:
        break;
    case 1: {
        assert_native(valid(&service.handle) != 0, 0x121D, original_data::str_005F681C, original_data::str_005F67F0);
        const auto* building = resolve();
        if (building && Units_NoOrders(unit) && unit->tile_x == building->tile_x + signed_nibble(building->type->bay) &&
            unit->tile_y == building->tile_y + signed_nibble(building->type->bay >> 4) &&
            !state.movement_order) {
            service.arguments[2] = 2;
        }
        break;
    }
    case 2: {
        assert_native(valid(&service.handle) != 0, 0x1244, original_data::str_005F686C, original_data::str_005F6840);
        auto* building = resolve();
        if (!building) break;
        bool done;
        if (kind == 14) {
            const int max_ammo = ::dk::Units_AmmoMax(unit);
            done = max_ammo <= ::dk::Units_AmmoLeft(unit);
        } else {
            done = unit->type->max_hp == unit->hp;
        }
        if (done) {
            Build_UnitQueueRemoveUnit(building, unit);
            leave(*building);
            service.arguments[2] = 3;
            break;
        }
        const int x = building->tile_x + signed_nibble(building->type->bay);
        const int y = building->tile_y + signed_nibble(building->type->bay >> 4);
        const bool there = unit->tile_x == x && unit->tile_y == y;
        const int movement = state.movement_order;
        if (there && movement == 0) break;
        service.arguments[2] = 1;
        const bool moving = movement == 1 || movement == 2 || movement == 3;
        if (native_abs(delta(unit->tile_x, x)) > 5 || native_abs(delta(unit->tile_y, y)) > 5) {
            if (!moving) move_to(unit, x, y);
        } else if ((moving && (state.destination_x != x || state.destination_y != y)) || (!movement && !there)) {
            move_to(unit, x, y);
        }
        break;
    }
    case 3:
        if (Units_NoOrders(unit)) {
            const auto* building = resolve();
            if (building && unit->tile_x == building->tile_x + signed_nibble(building->type->bay) &&
                unit->tile_y == building->tile_y + signed_nibble(building->type->bay >> 4)) {
                leave(*building);
            } else {
                Units_SOrderStop(unit);
            }
        }
        break;
    default:
        action_error_file() = original_data::str_005F6890;
        action_error_line() = 0x12D2;
        ::dk::_error(4, original_data::str_005F68B4);
        break;
    }
}

void Units_ProcessSORepairSelf(UNIT* unit) {
    Units_ProcessSOServiceSelf(unit, 13);
}

void Units_ProcessSORearmSelf(UNIT* unit) {
    Units_ProcessSOServiceSelf(unit, 14);
}

void Units_ProcessSOMove(UNIT* unit) {
    const auto state = act(unit);
    auto& order = state.current;
    const int x = std::bit_cast<int>(order.data.words[0]);
    const int y = std::bit_cast<int>(order.data.words[1]);
    if (state.movement_order == 3 || state.movement_order == 4) {
        Units_FindAndAttackValidTarget(unit, unit->tile_x, unit->tile_y, x, y);
    } else if (Units_NoOrders(unit)) {
        const int tries = std::bit_cast<int>(order.data.words[3]++);
        if (tries < 10 &&
            (native_abs(delta(unit->tile_x, x)) > 3 || native_abs(delta(unit->tile_y, y)) > 3)) {
            Units_OrderMove(unit, x, y, ::dk::Units_AllocGroupId());
            order.time = timer_cycles() + 50U;
        } else {
            Units_SOrderNone(unit);
        }
    }
}

void Units_ProcessSOMorphUnit(UNIT* unit) {
    auto& args = act(unit).current.data.morph_unit;
    const int remaining = args.delay;
    args.delay = dec(remaining);
    if (remaining > 0) return;
    Units_DoUnMorph(unit);
    Units_DoMorphUnit(unit, args.type, args.team);
    Units_SOrderNone(unit);
}

void Units_ProcessSOMorphOvl(UNIT* unit) {
    auto& args = act(unit).current.data.morph_overlay;
    const int remaining = args.delay;
    args.delay = dec(remaining);
    if (remaining > 0) return;
    Units_DoUnMorph(unit);
    Units_DoMorphOverlay(unit, args.type);
    Units_SOrderNone(unit);
}

void Units_ProcessSOUnMorph(UNIT* unit) {
    auto& word = unit->current_order.data.words[0];
    const int remaining = std::bit_cast<int>(word);
    word -= 1U;
    if (remaining > 0) return;
    Units_DoUnMorph(unit);
    Units_SOrderNone(unit);
}

void Units_ProcessSODummy(UNIT* unit) {
    Units_OrderStop(unit);
    Units_SOrderNone(unit);
}

void Units_ProcessSOAutomove(UNIT* unit) {
    const auto state = act(unit);
    auto& order = state.current;
    const int move = state.movement_order;
    if (move == 6 || move == 7 || move == 4) return;
    std::memcpy(&state.next, &order, sizeof(order));
    if (Units_NoOrders(unit)) {
        if (!Units_ProcessAutoHeal(unit) && !Units_ProcessAutoRearm(unit)) Units_Automove_Generate(unit);
        return;
    }
    if (order.data.words[1]) return;
    TARGET target{};
    if (Units_Nearby_Enemy(unit, unit->tile_x, unit->tile_y, &target)) {
        if (state.morph != 3) Units_OrderStop(unit);
        else if (state.deferred_order != 2) Units_OrderWait(unit, 2400);
    }
    if (!::dk::Target_Valid(&target)) return;
    if (order.data.words[0] == 1) {
        if (unit->type->part_count > 1) Units_TakePotshot(unit, &target);
        else Units_OrderFireOnce(unit, &target);
    } else if (order.data.words[0] == 2) {
        const int range = Units_TargetInRange(unit, &target);
        if (range == 0 || range == 2 || range == 3) {
            Units_SOrderAttack(unit, &target, unit->tile_x, unit->tile_y, -1, -1);
        }
    }
}

void Units_ProcessSOAlternateState(UNIT* unit) {
    const auto progress = act(unit).path_progress;
    if (progress != 0 && progress != 100) return;
    Units_DoAlternateState(unit);
    Units_SOrderNone(unit);
}

void Units_ProcessSOVeteran(UNIT* unit) {
    const auto progress = act(unit).path_progress;
    if (progress != 0 && progress != 100) return;
    ::dk::Units_VeteranToNewUnit(unit);
    Units_SOrderNone(unit);
}

void Units_RestoreNextSOrder(UNIT* unit) {
    const auto state = act(unit);
    std::memcpy(&state.current, &state.next, sizeof(StandingOrder));
    state.next.kind = 0;
    if (state.current.kind == 18) {
        state.behavior[0] = 2;
        state.behavior[1] = state.current.data.words[0];
    }
}

int Units_ProcessStandingOrder(UNIT* unit) {
    const auto state = act(unit);
    auto& order = state.current;
    if ((unit->flags & 8U) || std::bit_cast<int>(order.time) > std::bit_cast<int>(std::uint32_t(timer_cycles()))) {
        return 1;
    }
    if (!order.kind && state.next.kind) Units_RestoreNextSOrder(unit);
    switch (order.kind) {
    case 0: Units_ProcessSONone(unit); break;
    case 1: Units_ProcessSOAttack(unit); break;
    case 2: Units_ProcessSOMove(unit); break;
    case 3: return Units_ProcessSOConstruct(unit);
    case 4: Units_ProcessSOSpy(unit); break;
    case 5: Units_ProcessSOSabotageBuilding(unit); break;
    case 6: Units_ProcessSOTerraform(unit); break;
    case 7: Units_ProcessSOPowerSpike(unit); break;
    case 8: Units_ProcessSOEmpPulse(unit); break;
    case 9: {
        if (!Units_NoOrders(unit)) break;
        if (unit->type->transport_count && ::dk::Trail_FindWaypoint(state.local_trail, static_cast<std::uint16_t>(unit->tile_x),
                             static_cast<std::uint16_t>(unit->tile_y))) {
            auto* building = ::dk::Build_BuildingWithBayAt(unit->tile_x, unit->tile_y);
            if (building) {
                if (!::dk::Units_UnitTransportActions(unit, building)) break;
            } else if (state.local_trail->head->next == state.local_trail->tail) {
                ::dk::Units_ClearUnitTrails(unit);
                Units_SOrderStop(unit);
                break;
            }
        }
        auto& trail = order.data.trail;
        if (!trail.waypoint) break;
        if (trail.starting && trail.waypoint->delay) {
            trail.starting = 0;
            Units_OrderWait(unit, trail.waypoint->delay);
        } else {
            Units_ExpandOrder(unit);
            if (!trail.waypoint) Units_SOrderNone(unit);
        }
        break;
    }
    case 10: {
        if (!Units_NoOrders(unit)) break;
        auto* carrier = UnitId_Ptr(&order.data.unit.handle);
        if (!carrier) {
            Units_SOrderNone(unit);
        } else if (unit->map_level == carrier->map_level &&
                   native_abs(delta(unit->tile_x, carrier->tile_x)) <= 1 &&
                   native_abs(delta(unit->tile_y, carrier->tile_y)) <= 1) {
            Units_SOrderNone(unit);
            if (::dk::Units_HoldAvailable(carrier, unit)) {
                ::dk::Units_HoldAddUnit(carrier, unit);
            }
        } else if (order.data.unit.attempts <= 5) {
            const int group = next_group();
            Units_OrderMove(unit, carrier->tile_x, carrier->tile_y, group);
            ++order.data.unit.attempts;
        } else {
            Units_SOrderNone(unit);
        }
        break;
    }
    case 11: Units_ProcessSOBoardBuilding(unit); break;
    case 12: Units_ProcessSOPickUp(unit); break;
    case 13:
    case 14: Units_ProcessSOServiceSelf(unit, order.kind); break;
    case 15: Units_ProcessSOMorphOvl(unit); break;
    case 16: Units_ProcessSOMorphUnit(unit); break;
    case 17: Units_ProcessSOUnMorph(unit); break;
    case 18: Units_ProcessSOAutomove(unit); break;
    case 19: Units_ProcessSOAlternateState(unit); break;
    case 20: Units_ProcessSOVeteran(unit); break;
    case 21: Units_ProcessSODummy(unit); break;
    default: break;
    }
    return 1;
}

void Units_ExpandOrder(UNIT* unit) {
    auto& order = act(unit).current;
    auto& trail = order.data.trail;
    auto* waypoint = trail.waypoint;
    if (!waypoint) return;
    auto* const initial = waypoint;
    bool advanced = false;
    const auto next = [&] {
        return ::dk::Trail_NextWaypoint(
            trail.trail, trail.waypoint, trail.value, &trail.mode);
    };
    const auto at_waypoint = [&](const WAYPOINT& point) { return unit->tile_x == point.x && unit->tile_y == point.y; };
    const auto reached_move = [&](const WAYPOINT& point) {
        if (unit->type->transport_count) {
            if (at_waypoint(point)) return true;
            if (::dk::Build_BuildingWithBayAt(point.x, point.y)) return false;
        }
        return native_abs(delta(point.x, unit->tile_x)) <= 3 && native_abs(delta(point.y, unit->tile_y)) <= 3;
    };
    for (;;) {
        while (waypoint && !waypoint->action && reached_move(*waypoint)) {
            if (waypoint == initial && advanced) break;
            if (trace_patrol(*unit)) {
                char message[112]{};
                std::snprintf(message, sizeof(message), "Patrol %d reached (%d,%d) from tile (%d,%d)",
                    unit->id, waypoint->x, waypoint->y, unit->tile_x, unit->tile_y);
                standalone_startup_stage(message);
            }
            waypoint = trail.waypoint = next();
            advanced = true;
        }
        if (advanced && (!waypoint || waypoint == initial)) {
            trail.waypoint = nullptr;
            return;
        }
        if (waypoint->x == 0xFFFF || waypoint->y == 0xFFFF) {
            action_log_file() = original_data::str_005F6518;
            action_log_line() = 0x512;
            ::dk::tlog(
                2, original_data::str_005F653C, waypoint->x, waypoint->y);
            trail.waypoint = nullptr;
            return;
        }
        if (!waypoint->action) {
            trail.starting = 0;
            move_to(unit, waypoint->x, waypoint->y);
            return;
        }
        const auto* previous = waypoint;
        while (previous && previous->action) previous = previous->previous;
        if (previous && !at_waypoint(*previous)) {
            trail.starting = 0;
            move_to(unit, previous->x, previous->y);
            return;
        }
        const bool fires = waypoint->action == 1;
        if (fires) {
            trail.starting = 0;
            TARGET target{};
            ::dk::Target_Setup(
                &target, 1, nullptr, nullptr, waypoint->x, waypoint->y);
            if (!Units_TargetInRange(unit, &target) && Units_CanAttackTarget(unit, &target)) {
                Units_OrderFireOnce(unit, &target);
            }
        }
        trail.waypoint = next();
        if (waypoint == initial || fires) return;
    }
}

int Units_ProcessSOConstruct(UNIT* unit) {
    if (!Units_NoOrders(unit)) return 1;
    auto& order = act(unit).current;
    auto* type = &native_building_types()[std::bit_cast<int>(order.data.words[1])];
    const int x = std::bit_cast<int>(order.data.words[2]);
    const int y = std::bit_cast<int>(order.data.words[3]);
    const auto stalled = [&] {
        Units_SOrderNone(unit);
        ::dk::AI_BuildingStalled(unit);
    };
    const auto announce = [](int tile_x, int tile_y) {
        GameMsg_TriggerStdXY(construction_messages()[0], tile_x, tile_y);
        GameMsg_TriggerStd(construction_messages()[1]);
    };
    if (!Build_IsInBuildingArea(type, x, y, unit->tile_x, unit->tile_y)) {
        int move_x{}, move_y{};
        if (std::bit_cast<int>(order.data.words[0]) >= 5) {
            stalled();
        } else {
            ++order.data.words[0];
            if (::dk::Build_CalcBuildingPos(type, x, y, unit, unit->tile_x, unit->tile_y,
                                                   (type->flags >> 13) & 1U, -1, &move_x, &move_y)) {
                move_to(unit, move_x, move_y);
            } else {
                stalled();
            }
        }
        return 1;
    }
    if (!Build_CanUnitBuildHere(unit, type, x, y, nullptr)) {
        stalled();
        if (unit->team == action_viewing_team()) {
            GameMsg_TriggerStdXY(construction_error_message(), std::bit_cast<int>(order.data.words[2]),
                                 std::bit_cast<int>(order.data.words[3]));
        }
        return 1;
    }
    if (::dk::Units_HasBuildingPackage(unit)) {
        if (::dk::Build_DoUnpackBuilding(unit, x, y) &&
            unit->team == action_viewing_team()) {
            announce(std::bit_cast<int>(order.data.words[2]), std::bit_cast<int>(order.data.words[3]));
        }
        ::dk::Units_Delete(unit);
        return 0;
    }
    if (teams()[unit->team].credits < type->cost) {
        stalled();
        return 1;
    }
    auto* building = Build_NewAt(type, unit->team, x, y);
    for (int team = 0; team < 9; ++team) {
        if (teams()[unit->team].relations[team] != 1) continue;
        const int build_x = std::bit_cast<int>(order.data.words[2]);
        const int build_y = std::bit_cast<int>(order.data.words[3]);
        ::dk::AI_Team_Trigger_Rapid_Base_Defense(
            team, build_x, build_y, 1, build_x, build_y);
    }
    if (building) {
        building->action_words[1] = static_cast<unsigned>(type->cost);
        ::dk::AI_BuildingCommenced(building, unit);
        ::dk::AI_UnitConstructing(unit);
        ::dk::Units_RemoveFromMap(unit);
        Units_SOrderNone(unit);
        building->builder = unit;
        if (unit->team == action_viewing_team()) announce(building->tile_x, building->tile_y);
    }
    return 1;
}

void Units_ProcessSOAttack(UNIT* unit) {
    const auto state = act(unit);
    auto& order = state.current;
    auto* target = &order.data.attack.target;
    if (!::dk::Target_Valid(target)) {
        Units_FinishAttackSOrder(unit);
        return;
    }
    if (state.movement_order != 0) {
        if (state.movement_order != 6) return;
        order.time = timer_cycles() + 5U;
        if (!Units_CanAttackTarget(unit, target)) {
            Units_FinishAttackSOrder(unit);
        } else if (const int range = Units_TargetInSubRange(unit, target, std::bit_cast<int>(order.data.attack.sub_range))) {
            if ((unit->type->flags & 0x08000000U) && range == 4) Units_FinishAttackSOrder(unit);
            else Units_OrderStop(unit);
        }
        return;
    }
    if (!Units_CanAttackTarget(unit, target)) {
        Units_FinishAttackSOrder(unit);
        return;
    }
    const int range = Units_TargetInSubRange(unit, target, std::bit_cast<int>(order.data.attack.sub_range));
    if (!range) {
        Units_OrderFire(unit, target);
        return;
    }
    if (adv::Hold_Active(unit)) { // Advanced: a holding unit never follows a target out of range
        Units_FinishAttackSOrder(unit);
        return;
    }
    if (unit->category == 2) {
        Units_SOrderStop(unit);
        return;
    }
    if (!state.behavior[0]) {
        Units_FinishAttackSOrder(unit);
        return;
    }
    const int passes = std::bit_cast<int>(order.data.attack.passes++);
    if (passes > 0 && (unit->type->flags & 0x08000000U) && range == 4) {
        Units_FinishAttackSOrder(unit);
        return;
    }
    TARGET_POSITION position{};
    Target_GetTilePosition(target, &position);
    const int altitude = ::dk::Units_GetAltitude(unit);
    const int target_altitude = ::dk::Target_GetAltitude(target);
    const bool visible = ::dk::Fog_VisibleTileRect(
        position.x, position.y, sum(position.x, 2), sum(position.y, 2), unit->team) != 0;
    // Advanced: the player's units keep going for a spot on the ground under the fog.
    const bool ground_order = target->kind == 1 && adv::PlayerTeam(unit->team);
    if (!visible && !ground_order && ((unit->flags & 0x40U) ||
        native_abs(delta(unit->tile_x, position.x)) > unit->type->sight ||
        native_abs(delta(unit->tile_y, position.y)) > unit->type->sight ||
        !::dk::Line_Seen(
            unit->tile_x, unit->tile_y, altitude, position.x, position.y, target_altitude))) {
        Units_FinishAttackSOrder(unit);
        return;
    }
    if (range == 2) {
        position.x = delta(product(unit->tile_x, 2), position.x);
        position.y = delta(product(unit->tile_y, 2), position.y);
    } else if (range == 3 || range == 4) {
        const int weapon_range = (std::max)(Units_WeaponRange(unit, target), 0);
        if (!(unit->type->flags & 0x08000000U) &&
            (native_abs(delta(unit->tile_x, position.x)) > weapon_range ||
             native_abs(delta(unit->tile_y, position.y)) > weapon_range)) {
            const auto random = &::dk::Random_Sync;
            const int limit = sum(product(weapon_range, 2), 1);
            position.x = sum(position.x, delta(random(limit), weapon_range));
            position.y = sum(position.y, delta(random(limit), weapon_range));
        }
    } else {
        Units_FinishAttackSOrder(unit);
        return;
    }
    position.x = (std::min)((std::max)(position.x, 1), map_width() - 1);
    position.y = (std::min)((std::max)(position.y, 1), map_height() - 1);
    move_to(unit, position.x, position.y);
}

void Units_SOrderMoveOne(UNIT* unit, int x, int y, int group) {
    for (auto* part = unit->primary_part; part; part = part->next) {
        ::dk::Parts_OrderStop(part);
    }
    Units_OrderMove(unit, x, y, group);
    auto& order = act(unit).current;
    order.kind = 2;
    stamp(unit);
    order.data.words[0] = x;
    order.data.words[1] = y;
    order.data.words[2] = group;
    order.data.words[3] = 0;
}

void Units_ProcessSOBoardBuilding(UNIT* unit) {
    if (!Units_NoOrders(unit)) return;
    auto& order = act(unit).current;
    auto* building = BuildId_Ptr(&order.data.building.handle);
    if (!building) {
        Units_SOrderNone(unit);
        return;
    }
    const int x = building->tile_x + signed_nibble(building->type->bay);
    const int y = building->tile_y + signed_nibble(building->type->bay >> 4);
    if (unit->map_level != 1 || unit->tile_x != x || unit->tile_y != y) {
        if (order.data.building.arguments[0] > 5) {
            Units_SOrderNone(unit);
        } else {
            move_to(unit, x, y);
            ++order.data.building.arguments[0];
        }
        return;
    }
    const auto ally = Team_AgreedRelation(unit->team, building->team, 4);
    if (!building_category(ally ? 0x1C : 0x2A, *building)) return;
    Units_SOrderNone(unit);
    if (Build_HoldAvailable(building, unit)) {
        Build_HoldAddUnit(building, unit);
    } else {
        int alternative_x{}, alternative_y{};
        if (::dk::Units_ClosestLocation(
                unit, x, y + 4, &alternative_x, &alternative_y, 4)) {
            move_to(unit, alternative_x, alternative_y);
        }
    }
}

void Units_ProcessSOPickUp(UNIT* unit) {
    assert_native(unit != nullptr, 0x90F, original_data::str_005F65A0, original_data::str_005F659C);
    if (!Units_NoOrders(unit)) return;
    const auto state = act(unit);
    auto* building = BuildId_Ptr(state.pickup_building);
    if (!building) {
        Units_SOrderNone(unit);
        return;
    }
    const int x = building->tile_x + signed_nibble(building->type->bay);
    const int y = building->tile_y + signed_nibble(building->type->bay >> 4);
    if (unit->tile_x == x && unit->tile_y == y + 1) {
        ITERATOR iter{};
        ::dk::Iterate_UnitInitList(&iter, &building->held_units);
        const auto next = &::dk::Iterate_UnitNextList;
        while (auto* passenger = next(&iter)) {
            if (!::dk::Units_HoldAvailable(unit, passenger)) continue;
            Units_ListDelete(&building->held_units, passenger->id);
            ::dk::Units_HoldAddUnit(unit, passenger);
            break;
        }
        state.current.time = timer_cycles() + 30U;
    } else if (std::bit_cast<int>(state.current.data.words[0]) <= 10) {
        move_to(unit, x, y + 1);
        ++state.current.data.words[0];
    } else {
        Units_SOrderNone(unit);
    }
}

void Units_ProcessSOSabotageBuilding(UNIT* unit) {
    if (!Units_NoOrders(unit)) return;
    auto& order = act(unit).current;
    auto& sabotage = order.data.sabotage;
    auto* building = BuildId_Ptr(&sabotage.building);
    if (!building) {
        Units_SOrderNone(unit);
        return;
    }
    int x{}, y{};
    if (!building_approach(unit, *building, x, y)) return;
    if (unit->map_level != 1 || unit->tile_x != x || unit->tile_y != y) {
        if (sabotage.attempts <= 5) {
            move_to(unit, x, y);
            ++sabotage.attempts;
        } else {
            Units_SOrderNone(unit);
        }
        return;
    }
    ::dk::Units_PlayAnimation(unit, effects(unit).sabotage_animation, 1);
    if (--sabotage.ticks != 0) return;
    Units_SOrderNone(unit);
    auto* message = ::dk::game_message_slots[70];
    GameMsg_TriggerStdXY(message, unit->tile_x, unit->tile_y);
    const int half_hp = std::bit_cast<int>(std::uint32_t(building->type->max_hp) + 1U) >> 1;
    Build_DoDamaged(building, half_hp < building->hp ? half_hp : building->hp);
    ::dk::Parts_StopAnimation(unit->primary_part);
}

void Units_ProcessSOPowerSpike(UNIT* unit) {
    const auto state = act(unit);
    auto& order = state.current;
    auto& spike = order.data.building;
    auto* building = BuildId_Ptr(&spike.handle);
    if (!building) {
        state.spike_cooldown = spike.arguments[0] ? effects(unit).spike_cooldown : 0;
        Units_SOrderNone(unit);
        return;
    }
    if (!spike.arguments[0]) {
        int x{}, y{};
        if (!Units_NoOrders(unit) || !building_approach(unit, *building, x, y)) return;
        if (unit->map_level == 1 && unit->tile_x == x && unit->tile_y == y) {
            ::dk::Units_PlayAnimation(unit, effects(unit).spike_animation, 1);
            trigger_message_at(75, building->tile_x, building->tile_y);
            const int ticks = effects(unit).spike_arm_ticks;
            spike.arguments[0] = ticks < 1 ? 1 : ticks;
        } else if (spike.arguments[1] <= 5) {
            move_to(unit, x, y);
            ++spike.arguments[1];
        } else {
            Units_SOrderNone(unit);
        }
        return;
    }
    if (--spike.arguments[0] != 0) return;
    ::dk::Parts_StopAnimation(unit->primary_part);
    Units_SOrderNone(unit);
    state.spike_cooldown = effects(unit).spike_cooldown;
    if (teams()[building->team].power_spike) return;
    const int target_team = building->team;
    const int unit_team = unit->team;
    ITERATOR iter{};
    ::dk::Iterate_BuildInit(&iter, target_team, 0);
    const auto next = &Iterate_BuildNext;
    while (auto* affected = next(&iter)) {
        if (affected->category == 10) {
            affected->category = 0;
            Build_PowerUp(affected);
        } else if (affected->category == 6) {
            const int team = affected->team;
            const int controller = teams()[team].type;
            const auto* construction = affected->product;
            if (controller == 2) {
                ::dk::AIBuild_ConstructionEnd(team, construction->prerequisite_id);
            } else if (controller == 1) {
                auto& funds = teams()[team].credits;
                funds = std::bit_cast<int>(std::uint32_t(funds) + construction->material_cost - affected->action_words[1]);
            }
            affected->category = 0;
        } else if (affected->category == 11) {
            affected->category = 0;
        }
        if (!affected->category) Build_PowerDown(affected);
    }
    if (action_viewing_team() == target_team) {
        trigger_message(78);
        trigger_message(77);
    }
    if (action_viewing_team() == unit_team) trigger_message(76);
    teams()[building->team].power_spike = effects(unit).spike_duration;
}

void Units_ProcessSOEmpPulse(UNIT* unit) {
    auto& order = act(unit).current;
    auto& emp = order.data.building;
    const int target_team = std::bit_cast<int>(emp.arguments[1]);
    if (target_team != -1) {
        if (!::dk::Units_AnimationDone(unit)) return;
        EXPLOSION_REF explosion{};
        Expl_MakeExplosion(&explosion, effects(unit).emp_explosion, nullptr, unit->team, 0, 0,
                           unit->pixel_x, unit->pixel_y, nullptr);
        bool apply[9]{};
        const int team = target_team;
        if (team >= 0 && !teams()[team].emp_next) apply[team] = true;
        const auto init = &::dk::Iterate_BuildInit;
        const auto next = &Iterate_BuildNext;
        for (int victim = 0; victim < 9; ++victim) {
            if (victim == unit->team || teams()[victim].emp_next) continue;
            ITERATOR iter{};
            init(&iter, victim, 0);
            while (!apply[victim]) {
                const auto* building = next(&iter);
                if (!building) break;
                if ((building->type->flags & 0x800U) && emp_reaches(unit, *building)) apply[victim] = true;
            }
        }
        bool affected = false;
        for (int victim = 0; victim < 9; ++victim) {
            if (!apply[victim]) continue;
            teams()[victim].emp_active = effects(unit).emp_ticks;
            teams()[victim].emp_cooldown = effects(unit).emp_power;
            teams()[victim].emp_next = effects(unit).emp_cooldown;
            affected = true;
        }
        trigger_message_at(71, unit->tile_x, unit->tile_y);
        if (affected && unit->team == action_viewing_team()) trigger_message(72);
        ::dk::Units_SetHitpoints(unit, 0);
        return;
    }
    BUILDING* building = nullptr;
    if (emp.handle.pointer) {
        building = BuildId_Ptr(&emp.handle);
        if (!building) {
            Units_SOrderNone(unit);
            return;
        }
        if (!emp_reaches(unit, *building)) {
            if (!Units_NoOrders(unit)) return;
            int x{}, y{};
            if (emp.arguments[0] <= 5 && building_approach(unit, *building, x, y)) {
                move_to(unit, x, y);
                ++emp.arguments[0];
            } else {
                Units_SOrderNone(unit);
            }
            return;
        }
    }
    emp.arguments[1] = building ? std::uint32_t(building->team) : 0xFFFFFFFEU;
    ::dk::Units_PlayAnimation(unit, effects(unit).emp_animation, 2);
    ::dk::IGI_PlayEffectAtLocation(
        &effects(unit).emp_sound, unit->tile_x, unit->tile_y, unit->id);
}

int Units_ProcessStandingOrderOffMap(UNIT* unit) {
    const auto& order = act(unit).current;
    if (std::bit_cast<int>(order.time) <= std::bit_cast<int>(std::uint32_t(timer_cycles())) && order.kind == 4) {
        Units_ProcessSOSpy(unit);
    }
    return 1;
}

} // namespace dk
