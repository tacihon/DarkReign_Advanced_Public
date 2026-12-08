#include "unitproc.h"
#include "adv_attackmove.h"
#include "ai.h"
#include "build.h"
#include "debug.h"
#include "line.h"
#include "parts.h"
#include "tlog.h"
#include "unitinit.h"
#include "unitmove.h"

#include "buildid.h"
#include "damage.h"
#include "dk_globals.h"
#include "dk_numeric.h"
#include "effects.h"
#include "fog.h"
#include "gamemsg.h"
#include "iterate.h"
#include "mapgrid.h"
#include "random.h"
#include "target.h"
#include "team.h"
#include "unitact.h"
#include "unitid.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "weapon.h"

#include <algorithm>
#include <bit>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <limits>

namespace dk {
namespace {

inline const char*& proc_log_file() noexcept { return ::dk::g_trace_file; }
inline int& proc_log_line() noexcept { return ::dk::g_trace_line; }
inline volatile std::uint32_t& proc_tick() noexcept { return ::dk::g_timer_cycles; }
inline int& proc_viewing_team() noexcept { return ::dk::g_viewing_team; }

template<class... Args>
void log(int level, int line, const char* file, const char* format, Args... args) {
    proc_log_file() = file;
    proc_log_line() = line;
    ::dk::tlog(level, format, args...);
}

constexpr int add(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) + static_cast<unsigned>(right));
}

constexpr int sub(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) - static_cast<unsigned>(right));
}

constexpr int absolute(int value) {
    return value >= 0 ? value : sub(0, value);
}

void set_hitpoints(UNIT* unit, int hp) {
    ::dk::Units_SetHitpoints(unit, hp);
}

bool influence(const UNIT& unit, int own_mask, int ally_mask) {
    return Mapgrid_SpecialInfluenceMaskTeam(own_mask, unit.team, unit.tile_x, unit.tile_y) ||
           Mapgrid_SpecialInfluenceMaskRelation(ally_mask, unit.team, 4, unit.tile_x, unit.tile_y) != -1;
}

void stop_allies(UNIT& target) {
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        const auto& order = unit->current_order;
        const auto& aim = order.data.attack.target;
        if (order.kind == 1 && aim.kind == 2 &&
            aim.unit.pointer == &target && aim.unit.id == target.id &&
            Team_GetLowestCommonRelation(unit->team, target.team) == 4) {
            ::dk::Units_SOrderStop(unit);
        }
    }
}

int random_delay(int span) {
    return (std::max)(1, add(sub(std::bit_cast<int>(Random_Sync(static_cast<unsigned>(span))), span / 2), span));
}

void try_thief(UNIT* unit) {
    if (Units_UpdateSpecialGroupControlThiefRelation(unit, unit->type->ally_control_mask_taken, 4)) return;
    if (Units_UpdateSpecialGroupControlThiefRelation(unit, unit->type->neutral_control_mask_taken, 2)) return;
    Units_UpdateSpecialGroupControlThiefRelation(unit, unit->type->enemy_control_mask_taken, 1);
}

TARGET_POSITION building_center(BUILDING& building) {
    const auto packed = building.type->placement;
    const int width = std::bit_cast<int>(packed << 12) >> 28;
    const int height = std::bit_cast<int>(packed << 8) >> 28;
    return {add(building.tile_x, width / 2), add(building.tile_y, height / 2)};
}

int approach(int coordinate, int destination, int step) {
    if (destination > add(coordinate, step)) return add(coordinate, step);
    if (destination < sub(coordinate, step)) return sub(coordinate, step);
    return coordinate;
}

bool can_attack(UNIT* unit, TARGET* target) {
    const auto range = &::dk::Units_TargetInRange;
    const auto attack = &::dk::Units_CanAttackTarget;
    return !range(unit, target) && attack(unit, target);
}

std::uint32_t performance_ticks() {
    const auto read = &::QueryPerformanceCounter;
    LARGE_INTEGER value{};
    read(&value);
    return value.LowPart;
}

void mono_display(int slot, const char* format, std::uint32_t ticks) {
    ::dk::DiagnosticMonoDisplay(slot, format, ticks);
}

} // namespace

void Units_UpdatePickUp(UNIT* unit) {
    if (unit->current_order.kind != 12 && !Units_ListSize(&unit->targets)) {
        ::dk::Units_SOrderPickUp(unit);
    }
}

void Units_UpdateSpecialGroupLOSUser(UNIT* unit) {
    const bool active = influence(*unit, unit->type->los_mask_required, unit->type->ally_los_mask_required);
    auto& delay = unit->activity_words[1];
    if (unit->flags & 0x40U) {
        if (active) delay = 0;
        else if (!delay) delay = (std::max)(1, unit->type->los_mask_duration);
        else if ((delay = sub(delay, 1)) == 0) {
            unit->flags &= ~0x40U;
            Fog_UnSweep(unit);
        }
    } else if (active) {
        delay = 0;
        unit->flags |= 0x40U;
        Fog_Sweep(unit);
    }
}

void Units_StopAlliesFromAttacking(UNIT* unit) {
    stop_allies(*unit);
}

int Units_UpdateSpecialGroupControlThiefRelation(UNIT* unit, int mask, int relation) {
    auto& thief = unit->activity_words[4];
    auto& delay = unit->activity_words[3];
    if (thief != 9 && Team_GetLowestCommonRelation(unit->team, thief) == relation) {
        if (Mapgrid_SpecialInfluenceMaskTeam(mask, thief, unit->tile_x, unit->tile_y)) {
            if ((delay = sub(delay, 1)) == 0) {
                log(0x100, 0x1E4, original_data::str_005C9848, original_data::str_005C9870,
                    unit->type->description, unit->id, int(unit->team), thief);
                ::dk::AI_UnitRemoveFromSpecialForces(unit);
                ::dk::AI_UnitRemove(unit);
                ::dk::Units_GiveUnitToOtherTeam(unit, thief);
                thief = 9;
                stop_allies(*unit);
            }
            return 1;
        }
        thief = 9;
    }
    const auto team = Mapgrid_SpecialInfluenceMaskRelation(mask, unit->team, relation, unit->tile_x, unit->tile_y);
    if (team == -1) return 0;
    thief = team;
    delay = unit->type->retraining_time;
    return 1;
}

void Units_UpdateSpecialGroupControlThief(UNIT* unit) {
    try_thief(unit);
}

void Units_UpdateSpecialGroupControlWander(UNIT* unit) {
    auto& delay = unit->activity_words[5];
    if (unit->current_order.kind || !delay || teams()[unit->team].type == 2) return;
    if ((delay = sub(delay, 1)) != 0) return;

    auto* building = BuildId_Ptr(&unit->pending_building);
    if (!building) {
        ITERATOR iterator{};
        Iterate_BuildInit(&iterator, unit->team, 0);
        int nearest = (std::numeric_limits<int>::max)();
        while (auto* candidate = Iterate_BuildNext(&iterator)) {
            const auto pos = building_center(*candidate);
            const int distance = (std::min)(absolute(sub(pos.x, unit->tile_x)), absolute(sub(pos.y, unit->tile_y)));
            if (distance < nearest) {
                building = candidate;
                nearest = distance;
            }
        }
    }
    TARGET_POSITION center{};
    if (building) {
        center = building_center(*building);
        const int minimum = unit->type->wander_priorities[4];
        if (absolute(sub(center.x, unit->tile_x)) <= minimum &&
            absolute(sub(center.y, unit->tile_y)) <= minimum) {
            delay = 100;
            return;
        }
    }
    delay = random_delay(unit->type->wander_priorities[3]);
    int x = unit->tile_x;
    int y = unit->tile_y;
    if (building) {
        const int step = unit->type->wander_priorities[1];
        x = approach(x, center.x, step);
        y = approach(y, center.y, step);
    }
    const int spread = unit->type->wander_priorities[2];
    const auto width = static_cast<unsigned>(spread) * 2U + 1U;
    x = add(sub(x, spread), std::bit_cast<int>(Random_Sync(width)));
    y = add(sub(y, spread), std::bit_cast<int>(Random_Sync(width)));
    x = (std::min)((std::max)(x, 1), map_width() - 1);
    y = (std::min)((std::max)(y, 1), map_height() - 1);
    ::dk::Units_SOrderMove(unit, x, y);
}

void Units_UpdateSpecialGroupControlUser(UNIT* unit) {
    const bool active = influence(*unit, unit->type->control_mask_required, unit->type->ally_control_mask_required);
    auto& delay = unit->activity_words[2];
    auto& wander = unit->activity_words[5];
    if (unit->flags & 0x80U) {
        if (active) delay = 0;
        else if (!delay) delay = (std::max)(1, unit->type->control_mask_duration);
        else if ((delay = sub(delay, 1)) == 0) {
            unit->flags &= ~0x80U;
            const auto span = unit->type->wander_priorities[0];
            if (span) wander = random_delay(span);
        }
    } else if (active) {
        delay = wander = 0;
        unit->flags |= 0x80U;
    }
    if (!(unit->flags & 0x80U)) {
        try_thief(unit);
        Units_UpdateSpecialGroupControlWander(unit);
    } else if (unit->activity_words[4] != 9) {
        unit->activity_words[4] = 9;
        unit->activity_words[3] = 0;
    }
}

void Units_UpdateSpecialGroupAggressionUser(UNIT* unit) {
    const auto mask = unit->type->provoked_behavior;
    if ((unit->flags & 0x80U) || mask == -1) unit->flags |= 0x100U;
    else {
        unit->flags &= ~0x100U;
        if (mask && influence(*unit, mask, mask)) unit->flags |= 0x100U;
    }
}

void Units_PreProcessArtillery() {
    const auto enabled = &::dk::AI_IsEnabled;
    for (int team = 0; team < 9; ++team) {
        if (enabled(team)) Units_ListClear(&teams()[team].unit_list);
    }
}

int Units_UnitMaxWeaponRange(UNIT* unit) {
    int range = 0;
    for (auto* part = unit->primary_part; part; part = part->next) {
        const int count = part->type->weapon_count;
        for (int i = 0; i < count; ++i) {
            auto* weapon = part->type->weapons[i].type;
            range = (std::max)(range, weapon->max_range);
        }
    }
    return range;
}

void Units_PostProcessArtillery() {
    const auto enabled = &::dk::AI_IsEnabled;
    const auto attack_position = &::dk::Build_CalcAttackPos;
    const auto attack = &::dk::Units_SOrderAttack;
    for (int team = 0; team < 9; ++team) {
        if (!enabled(team)) continue;
        TARGET cache[20]{};
        unsigned count = 0;
        for (auto* node = teams()[team].unit_list.head; node; node = node->next) {
            auto* unit = UnitId_Ptr(&node->handle);
            if (!unit || unit->current_order.kind) continue;
            TARGET candidate{};
            TARGET* chosen = nullptr;
            for (unsigned i = 0; i < count; ++i) {
                if (can_attack(unit, &cache[i])) {
                    chosen = &cache[i];
                    break;
                }
            }
            if (!chosen) {
                const int range = Units_UnitMaxWeaponRange(unit);
                const int left = sub(unit->tile_x, range);
                const int right = add(unit->tile_x, range);
                const int top = sub(unit->tile_y, range);
                const int bottom = add(unit->tile_y, range);
                ITERATOR iterator{};
                Iterate_UnitInitMapGrid(&iterator, unit->team, 0, 6, left, top, right, bottom);
                while (auto* enemy = Iterate_UnitNextMapGrid(&iterator)) {
                    const auto perceived_team = enemy->known_team[unit->team];
                    if (Team_GetRelation(unit->team, perceived_team) != 1 ||
                        (enemy->action_state[0] == 3 && !enemy->current_order.kind)) continue;
                    Target_Setup(&candidate, 2, enemy, nullptr, 0, 0);
                    if (can_attack(unit, &candidate)) {
                        chosen = &candidate;
                        break;
                    }
                }
                if (!chosen) {
                    Iterate_BuildInitMapGrid(&iterator, unit->team, 1, left, top, right, bottom);
                    while (auto* building = Iterate_BuildNextMapGrid(&iterator)) {
                        int x{}, y{};
                        if (!attack_position(building, unit, &x, &y)) continue;
                        Target_Setup(&candidate, 3, nullptr, building, x, y);
                        if (can_attack(unit, &candidate)) {
                            chosen = &candidate;
                            break;
                        }
                    }
                }
                if (chosen && count < 20) cache[count++] = candidate;
            }
            if (chosen) {
                unit->behavior[0] = 0;
                attack(unit, chosen, unit->tile_x, unit->tile_y, -1, -1);
            }
        }
    }
}

void Units_ProcessAll() {
    const auto start_clear = performance_ticks();
    Units_PreProcessArtillery();
    const auto clear_ticks = performance_ticks() - start_clear;
    const auto start_process = performance_ticks();
    const auto ai_enabled = &::dk::AI_IsEnabled;
    const auto update_order = &::dk::Units_ProcessStandingOrder;
    const auto order_state = &::dk::Units_ProcessOrderState;
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (unit->hp <= 0) {
            ::dk::Units_HoldDropAllCritical(unit);
            if (unit->team == proc_viewing_team()) {
                auto* msg = ::dk::game_message_slots[86];
                GameMsg_TriggerStdXY(msg, unit->tile_x, unit->tile_y);
            }
            ::dk::Units_Delete(unit);
            continue;
        }

        Units_ProcessTerrainDamage(unit);
        auto& cooldown = unit->spy_cooldown;
        auto& control_cooldown = unit->control_cooldown;
        if (cooldown) cooldown = sub(cooldown, 1);
        if (control_cooldown) control_cooldown = sub(control_cooldown, 1);
        Units_UpdateSeen(unit);
        if (!update_order(unit)) continue;
        order_state(unit);
        if (!unit->current_order.kind && (unit->type->flags & 0x08000000U) && ai_enabled(unit->team)) {
            Units_ListAdd(&teams()[unit->team].unit_list, unit, unit->id, unit->team);
        }
        if (unit->type->decoy_mode == 1) {
            auto& lifetime = unit->health_state[1];
            if (!lifetime) set_hitpoints(unit, 0);
            --lifetime;
        }

        auto& building_id = unit->service_building;
        if ((unit->type->flags & 0x400000U) && (unit->flags & 0x20U)) {
            auto& reload_delay = unit->health_state[2];
            if (std::bit_cast<int>(reload_delay) < 0) {
                ::dk::Units_AddAmmo(unit, 100);
                unit->flags &= ~0x20U;
                if (unit->team == proc_viewing_team()) {
                    if (auto* msg = unit->type->charged_message) GameMsg_TriggerStd(msg);
                }
            }
            const int efficiency = BuildId_Valid(&building_id)
                ? ::dk::Build_EfficiencyPercentage(BuildId_Ptr(&building_id)) : 100;
            reload_delay -= static_cast<unsigned>(efficiency);
        }
        if (unit->type->flags & 0x10000U) Units_UpdateShredder(unit);
        if (unit->action_state[3]) Units_UpdateBoost(unit);
        if (unit->action_state[0] == 1) Units_UpdateConvert(unit);
        if (unit->type->flags & 0x1000U) Units_UpdatePickUp(unit);
        if ((unit->type->flags & 0x1000000U) && unit->hp != unit->type->max_hp &&
            std::bit_cast<int>(proc_tick() - unit->last_hit) > unit->type->self_heal_interval) {
            auto recovery = std::bit_cast<float>(unit->combat_state);
            recovery += unit->type->self_heal_amount;
            const int hp = ftol_low_word(recovery);
            if (hp > 0) {
                set_hitpoints(unit, add(unit->hp, hp));
                recovery = static_cast<float>(static_cast<double>(recovery) - hp);
            }
            unit->combat_state = std::bit_cast<unsigned>(recovery);
        }
        if ((unit->type->flags & 0x2C0000U) && (unit->flags & 2U)) {
            auto& influence_ticks = unit->activity_words[0];
            if ((influence_ticks = sub(influence_ticks, 1)) == 0) {
                influence_ticks = unit->type->group_interval;
                if (unit->type->flags & 0x40000U) Units_UpdateSpecialGroupLOSUser(unit);
                if (unit->type->flags & 0x80000U) Units_UpdateSpecialGroupControlUser(unit);
                if (unit->type->flags & 0x200000U) Units_UpdateSpecialGroupAggressionUser(unit);
            }
        }
        if (auto* building = BuildId_Ptr(&building_id)) {
            if (!building_category_actions[0xFC + building->category]) continue;
        }
        for (auto* part = unit->primary_part; part; part = part->next) {
            ::dk::Parts_Process(part);
        }
        ::dk::Units_UpdateShadow(unit);
    }
    mono_display(8, original_data::str_005C9888, performance_ticks() - start_process);
    const auto start_off_map = performance_ticks();
    const auto off_map = &::dk::Units_ProcessStandingOrderOffMap;
    for (auto& team : teams()) {
        for (auto* unit = team.unit_head; unit; unit = unit->next) off_map(unit);
    }
    mono_display(9, original_data::str_005C9894, performance_ticks() - start_off_map);
    const auto start_artillery = performance_ticks();
    Units_PostProcessArtillery();
    mono_display(7, original_data::str_005C98A0, performance_ticks() - start_artillery + clear_ticks);
    adv::AttackMove_Tick();
}

void Units_UpdateSeen(UNIT* unit) {
    const auto set_seen = &::dk::Units_Set_Seen;
    for (int team = 0; team < 9; ++team) {
        bool seen = false;
        const auto& order = unit->current_order;
        if (!(unit->type->flags & 0x10U) || order.kind != 4 ||
            (order.data.spy.command != 2 && order.data.spy.command != 3)) {
            seen = Team_AgreedRelation(unit->team, team, 4) ||
                   teams()[team].shared_vision[unit->team] != 0;
            if (!seen && !::dk::Units_IsTunnelUnit(unit)) {
                seen = unit->category ? Fog_Visible(unit->tile_x, unit->tile_y, team) != 0
                                      : Fog_HiVisible(unit->tile_x, unit->tile_y, team) != 0;
            }
        }
        set_seen(unit, team, seen);
    }
    (unit->visibility[proc_viewing_team()] ? &::dk::Units_DisplayShow : &::dk::Units_DisplayHide)(unit);
}

void Units_UpdateShredder(UNIT* unit) {
    const int left = (std::max)(sub(unit->tile_x, 1), 0);
    const int top = (std::max)(sub(unit->tile_y, 1), 0);
    const int right = (std::min)(add(unit->tile_x, 2), map_width());
    const int bottom = (std::min)(add(unit->tile_y, 2), map_height());
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            if (x != unit->tile_x || y != unit->tile_y) {
                Weapon_DoDamage(x, y, unit->type->special_weapon, unit->team);
            }
        }
    }
}

void Units_UpdateBoost(UNIT* unit) {
    auto& state = unit->action_state[3];
    auto& counter = unit->action_state[4];
    auto& delta = unit->action_state[5];
    if (state == 1) {
        if ((counter = sub(counter, 1)) == 0) state = 2;
    } else if (state == 2) {
        counter = add(counter, delta);
        auto hp = sub(unit->hp, counter >> 8);
        counter &= 0xFF;
        const auto minimum = unit->action_state[6];
        if (hp <= minimum) {
            state = counter = delta = 0;
            hp = minimum;
        }
        set_hitpoints(unit, hp);
        unit->last_hit = proc_tick();
    }
}

void Units_UpdateConvert(UNIT* unit) {
    auto& ticks = unit->action_state[2];
    const auto old_ticks = ticks;
    ticks = add(ticks, 1);
    if (unit->action_state[1] > old_ticks) return;
    unit->action_state[0] = 0;
    if (!unit->type->grab_type) {
        log(1, 0xF6, original_data::str_005C9794, original_data::str_005C97BC, unit->type->name);
        return;
    }
    auto& targets = unit->targets;
    UNIT* target{};
    int id{};
    if (!Units_ListRemoveFirst(&targets, &target, &id) || target->id != id) return;
    auto* converted = ::dk::Units_ChangeUnitType(
        target, unit->type->grab_type, 0);
    if (converted) {
        ::dk::Units_GiveUnitToOtherTeam(converted, unit->team);
        Units_ListAdd(&targets, converted, converted->id, converted->team);
    }
}

void Units_ProcessTerrainDamage(UNIT* unit) {
    if (!unit) ::dk::Debug_Assert(
        0x12B, original_data::str_005C97F8, original_data::str_005C97F4);
    if (!(unit->flags & 2U)) return;
    const auto* cell = ::dk::Line_GetElement(
        unit->tile_x, unit->tile_y, original_data::str_005C9820, 0x132);
    const auto effect = (cell->height_word >> 5) & 31;
    unsigned strength{};
    const int offense = effect == 31
        ? Effects_GetTerrainOffense(cell->tile_variants & 15, (cell->tile_variants >> 6) & 7, &strength)
        : Effects_GetEffectOffense(effect, &strength);
    if (offense == -1) return;
    int immune{};
    auto damage = Damage_ComputeDamage(Damage_GetOffensiveClass(offense), unit->type->defense,
        std::bit_cast<int>(strength), unit->type->damage_scale, 0, 0, &immune);
    if (immune) damage = unit->hp;
    if (damage) {
        set_hitpoints(unit, sub(unit->hp, damage));
        unit->last_hit = proc_tick();
    }
}

} // namespace dk
