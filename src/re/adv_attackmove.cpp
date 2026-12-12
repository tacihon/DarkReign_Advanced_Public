#include "adv_attackmove.h"

#include "build.h"
#include "buildid.h"
#include "fog.h"
#include "iterate.h"
#include "team.h"
#include "unitmove.h"
#include "unitproc.h"
#include "target.h"
#include "unitact.h"
#include "unitid.h"
#include "unitmisc.h"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace dk::adv {
namespace {

struct Entry {
    int id;
    int team;
    int x, y;
    unsigned next_retry_tick = 0;
    int retry_count = 0;
};

std::vector<Entry> entries;
std::vector<Entry> holds;
bool hold_requested[9]{};

bool listed(const std::vector<Entry>& list, const UNIT* unit) {
    return std::any_of(list.begin(), list.end(),
                       [unit](const Entry& entry) { return entry.id == unit->id && entry.team == unit->team; });
}
unsigned tick_counter = 0;
constexpr unsigned kCheckInterval = 2; // game ticks between looks for targets

bool is_healer(const UNIT* unit) { return (unit->type->flags & 0x04000000U) != 0; }

bool attack_now(UNIT* unit, TARGET* target);

int distance2(const UNIT* unit, int x, int y);

// Another healer on attack-move is already treating this friend.
bool being_treated(const UNIT* healer, const UNIT* friend_unit) {
    for (const auto& entry : entries) {
        if (entry.id == healer->id && entry.team == healer->team) continue;
        const auto* other = Units_IdToUnitPtr(entry.id, entry.team);
        if (!other || other->current_order.kind != 1 || !is_healer(other)) continue;
        auto handle = other->current_order.data.attack.target.unit;
        if (other->current_order.data.attack.target.kind == 2 && UnitId_Ptr(&handle) == friend_unit) return true;
    }
    return false;
}

// Medics and repairers on attack-move go for the nearest damaged friend they can
// treat (one not already being treated by another first), whatever their pursuit
// setting, then carry on to their destination.
bool treat_nearby_friend(UNIT* unit) {
    const int reach = unit->type->sight + 4;
    TARGET best{}, candidate{};
    long long best_score = -1;
    ITERATOR iterator{};
    // Relation 4: its own team and its allies.
    Iterate_UnitInitMapGrid(&iterator, unit->team, 4, 6, unit->tile_x - reach, unit->tile_y - reach,
                            unit->tile_x + reach, unit->tile_y + reach);
    while (auto* other = Iterate_UnitNextMapGrid(&iterator)) {
        if (other == unit || other->hp <= 0 || other->hp >= other->type->max_hp) continue;
        if (BuildId_Valid(&other->service_building)) continue; // in a repair bay or hospital
        if (!Units_IsTargetAppropriate(unit, other)) continue;
        Target_Setup(&candidate, 2, other, nullptr, 0, 0);
        if (!Units_CanAttackTarget(unit, &candidate)) continue;
        long long score = distance2(unit, other->tile_x, other->tile_y);
        if (being_treated(unit, other)) score += 1LL << 30;
        if (best_score < 0 || score < best_score) {
            best = candidate;
            best_score = score;
        }
    }
    if (best_score < 0) return false;
    Units_SOrderNone(unit);
    unit->behavior[0] = 2; // go to the friend even with low pursuit (reset by the next order)
    Units_SOrderAttack(unit, &best, unit->tile_x, unit->tile_y, -1, -1);
    return unit->current_order.kind == 1;
}

int distance2(const UNIT* unit, int x, int y) {
    const int dx = x - unit->tile_x, dy = y - unit->tile_y;
    return dx * dx + dy * dy;
}

// An enemy unit or building that this unit sees and can hit from where it
// stands right now (nearest first): attack-move always takes it on.
bool attack_now(UNIT* unit, TARGET* target) {
    // Drop the move first: a moving unit with a turret would otherwise only take a
    // pot shot on the way (stock behaviour with medium independence) and drive on.
    Units_SOrderNone(unit);
    Units_SOrderAttack(unit, target, unit->tile_x, unit->tile_y, -1, -1);
    return unit->current_order.kind == 1; // false: it would not go (low pursuit, out of range)
}

bool engage_enemy_in_range(UNIT* unit, bool buildings = true) {
    const int range = Units_UnitMaxWeaponRange(unit);
    if (range <= 0) return false;
    const int left = unit->tile_x - range - 1, right = unit->tile_x + range + 1;
    const int top = unit->tile_y - range - 1, bottom = unit->tile_y + range + 1;
    TARGET best{}, candidate{};
    int best_distance = -1;
    ITERATOR iterator{};
    // Relation 1: the teams this unit's team is at war with (0 would be its own team).
    Iterate_UnitInitMapGrid(&iterator, unit->team, 1, 6, left, top, right, bottom);
    while (auto* enemy = Iterate_UnitNextMapGrid(&iterator)) {
        if (enemy->hp <= 0 || Team_GetRelation(unit->team, enemy->known_team[unit->team]) != 1) continue;
        if (enemy->action_state[0] == 3 && !enemy->current_order.kind) continue; // morphed, still
        if (!Fog_Visible(enemy->tile_x, enemy->tile_y, unit->team)) continue;
        Target_Setup(&candidate, 2, enemy, nullptr, 0, 0);
        if (!Units_CanAttackTarget(unit, &candidate) || Units_TargetInRange(unit, &candidate) != 0) continue;
        const int distance = distance2(unit, enemy->tile_x, enemy->tile_y);
        if (best_distance < 0 || distance < best_distance) {
            best = candidate;
            best_distance = distance;
        }
    }
    if (best_distance < 0 && buildings) {
        Iterate_BuildInitMapGrid(&iterator, unit->team, 1, left, top, right, bottom);
        while (auto* building = Iterate_BuildNextMapGrid(&iterator)) {
            if (!Fog_Visible(building->tile_x, building->tile_y, unit->team)) continue;
            int x{}, y{};
            if (!Build_CalcAttackPos(building, unit, &x, &y)) continue;
            Target_Setup(&candidate, 3, nullptr, building, x, y);
            if (!Units_CanAttackTarget(unit, &candidate) || Units_TargetInRange(unit, &candidate) != 0) continue;
            const int distance = distance2(unit, x, y);
            if (best_distance < 0 || distance < best_distance) {
                best = candidate;
                best_distance = distance;
            }
        }
    }
    if (best_distance < 0) return false;
    return attack_now(unit, &best);
}

// While the unit fights a building (or the ground), an enemy unit that is within
// its range, or that is attacking one of the unit's side within its sight, becomes
// the target instead.
bool engage_threat(UNIT* unit) {
    if (engage_enemy_in_range(unit, false)) return true;
    const int sight = unit->type->sight;
    TARGET best{}, candidate{};
    int best_distance = -1;
    ITERATOR iterator{};
    Iterate_UnitInitMapGrid(&iterator, unit->team, 1, 6, unit->tile_x - sight, unit->tile_y - sight,
                            unit->tile_x + sight, unit->tile_y + sight);
    while (auto* enemy = Iterate_UnitNextMapGrid(&iterator)) {
        if (enemy->hp <= 0 || enemy->current_order.kind != 1) continue;
        const auto& aim = enemy->current_order.data.attack.target;
        if (aim.kind != 2) continue;
        auto handle = aim.unit;
        const auto* victim = UnitId_Ptr(&handle);
        if (!victim || Team_GetRelation(unit->team, victim->team) != 4) continue;
        if (!Fog_Visible(enemy->tile_x, enemy->tile_y, unit->team)) continue;
        Target_Setup(&candidate, 2, enemy, nullptr, 0, 0);
        if (!Units_CanAttackTarget(unit, &candidate)) continue;
        const int distance = distance2(unit, enemy->tile_x, enemy->tile_y);
        if (best_distance < 0 || distance < best_distance) {
            best = candidate;
            best_distance = distance;
        }
    }
    if (best_distance < 0) return false;
    return attack_now(unit, &best);
}

bool engage_nearby_enemy(UNIT* unit) {
    if (engage_enemy_in_range(unit)) return true;
    TARGET target{};
    if (!unit->behavior[0]) return false; // low pursuit: only what is in range
    Units_Nearby_Enemy(unit, unit->tile_x, unit->tile_y, &target);
    if (!Target_Valid(&target)) return false;
    return attack_now(unit, &target);
}

} // namespace

void AttackMove_Begin(const UNIT_LIST* units) {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, units);
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        if (unit->current_order.kind != 2) continue; // not moving (e.g. could not reach)
        const int x = static_cast<int>(unit->current_order.data.words[0]);
        const int y = static_cast<int>(unit->current_order.data.words[1]);
        const auto same = [unit](const Entry& entry) { return entry.id == unit->id && entry.team == unit->team; };
        std::erase_if(holds, same);
        const auto existing = std::find_if(entries.begin(), entries.end(), same);
        if (existing != entries.end()) {
            existing->x = x;
            existing->y = y;
            existing->next_retry_tick = 0;
            existing->retry_count = 0;
        } else {
            entries.push_back({unit->id, unit->team, x, y, 0, 0});
        }
    }
}

void AttackMove_Cancel(const UNIT_LIST* units) {
    if (entries.empty() && holds.empty()) return;
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, units);
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        const auto same = [unit](const Entry& entry) { return entry.id == unit->id && entry.team == unit->team; };
        std::erase_if(entries, same);
        std::erase_if(holds, same);
    }
}

void AttackMove_Reset() {
    entries.clear();
    holds.clear();
    for (auto& request : hold_requested) request = false;
}

bool AttackMove_Active(const UNIT* unit) { return listed(entries, unit); }

void Hold_Request(int team) {
    if (team >= 0 && team < 9) hold_requested[team] = true;
}

bool Hold_TakeRequest(int team) {
    if (team < 0 || team >= 9 || !hold_requested[team]) return false;
    hold_requested[team] = false;
    return true;
}

void Hold_Begin(const UNIT_LIST* units) {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, units);
    while (auto* unit = Iterate_UnitNextList(&iterator))
        if (!listed(holds, unit)) holds.push_back({unit->id, unit->team, unit->tile_x, unit->tile_y});
}

bool Hold_Active(const UNIT* unit) { return !holds.empty() && listed(holds, unit); }

int Hold_Count() { return static_cast<int>(holds.size()); }
void Hold_Get(int index, int& id, int& team) {
    id = holds[static_cast<std::size_t>(index)].id;
    team = holds[static_cast<std::size_t>(index)].team;
}
void Hold_Add(int id, int team) {
    for (const auto& entry : holds)
        if (entry.id == id && entry.team == team) return;
    holds.push_back({id, team, 0, 0});
}

void AttackMove_Tick() {
    ++tick_counter;
    if (!holds.empty() && tick_counter % 64 == 0)
        std::erase_if(holds, [](const Entry& entry) {
            const auto* unit = Units_IdToUnitPtr(entry.id, entry.team);
            return !unit || unit->hp <= 0;
        });
    if (entries.empty() || tick_counter % kCheckInterval) return;
    std::erase_if(entries, [](Entry& entry) {
        auto* unit = Units_IdToUnitPtr(entry.id, entry.team);
        if (!unit || unit->hp <= 0) return true;
        const auto kind = unit->current_order.kind;
        if (kind == 1) {
            entry.retry_count = 0;
            // Fighting or treating: let it finish - unless it is going after something
            // out of reach while an enemy is within its weapons' range right now.
            if (!is_healer(unit)) {
                TARGET current = unit->current_order.data.attack.target;
                if (!Target_Valid(&current) || Units_TargetInRange(unit, &current) != 0) engage_enemy_in_range(unit);
                else if (current.kind != 2) engage_threat(unit);
            }
            return false;
        }
        if (is_healer(unit) ? treat_nearby_friend(unit) : engage_nearby_enemy(unit)) {
            entry.retry_count = 0;
            return false;
        }
        if (kind == 2) {
            entry.retry_count = 0;
            return false; // still on its way
        }
        if (std::abs(unit->tile_x - entry.x) <= 1 && std::abs(unit->tile_y - entry.y) <= 1) return true;
        if (tick_counter < entry.next_retry_tick) return false;
        if (entry.retry_count >= 5) return true;
        entry.next_retry_tick = tick_counter + 20;
        ++entry.retry_count;
        Units_SOrderMoveOne(unit, entry.x, entry.y, static_cast<int>(Units_AllocGroupId()));
        return false;
    });
}

} // namespace dk::adv
