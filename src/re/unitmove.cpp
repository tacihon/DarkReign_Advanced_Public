#include "unitmove.h"
#include "adv_gameplay.h"
#include "dk_data.h"
#include "build.h"
#include "buildid.h"
#include "debug.h"
#include "endcond.h"
#include "line.h"
#include "map.h"
#include "phaseeff.h"
#include "prereq.h"
#include "save.h"
#include "target.h"
#include "tlog.h"
#include "unitid.h"

#include "dk_globals.h"
#include "dk_numeric.h"
#include "gamemsg.h"
#include "igievnt.h"
#include "parts.h"
#include "path.h"
#include "pathsrch.h"
#include "pathsrch_queue.h"
#include "team.h"
#include "unitact.h"
#include "unitinit.h"
#include "unitmisc.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "dk_platform_posix.h"
#endif

#include <algorithm>
#include <bit>
#include <cstring>

namespace dk {
namespace {

// Stock units wait until the hull faces the next step exactly. Advanced, in
// single player: infantry move off at once and turn on the way; vehicles move
// off once the hull is within kTurnGoAngle and keep turning while they drive.
bool ready_to_move_off(UNIT* unit) {
    PART* part = unit->primary_part;
    if (!adv::SinglePlayer() || !part) return ::dk::Parts_RotatingIsLarks(part) != 0;
    if (part->active.mode != 3) return false;
    if (unit->type && (unit->type->flags & 0x400U)) return true; // IsHuman
    std::uint32_t difference = (part->angle - part->active.target_angle) & 0xFFFFFFu;
    if (difference >= 0x800000u) difference = (0u - difference) & 0xFFFFFFu;
    return difference <= adv::kTurnGoAngle;
}


struct MovementState {
    int& mode;
    std::uint8_t (&display_teams)[9];
    int &standing_order, &hit_points;
    std::uint32_t &tactics, &attack_policy;
    int &morph, &morph_team, &morph_attachment;
    BUILD_ID& service_building;
    int &order, &deferred_order, &deferred_phase;
    DeferredUnitOrder& deferred;
    PATH& path;
    int &group, &destination_x, &destination_y, &goal_x, &goal_y;
    std::uint8_t &path_step, &path_fraction, &path_remainder;
    std::uint8_t &orientation_base, &next_orientation, &negate_x, &negate_y, &swap_xy;
    const std::int8_t*& position_samples;
    std::uint32_t& deadline;
    std::uint8_t& path_ready;
};
struct PixelData { std::uint8_t bytes[3]; };

inline const char*& movement_log_file() noexcept { return ::dk::g_trace_file; }
inline int& movement_log_line() noexcept { return ::dk::g_trace_line; }
inline int& move_viewing_team() noexcept { return ::dk::g_viewing_team; }
inline auto phase_messages() noexcept { return std::span<GAME_MSG*, 2>(::dk::game_message_slots + 84, 2); }
struct sample_shape_array_layout { const std::uint8_t values[16]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& sample_shape() noexcept {
    static auto value = std::bit_cast<sample_shape_array_layout>(original_data::movement_sample_shape);
    return value.values;
}
#else
auto sample_shape_storage = std::bit_cast<sample_shape_array_layout>(original_data::movement_sample_shape);
inline auto& sample_shape() noexcept { return sample_shape_storage.values; }
#endif
struct sample_orientation_array_layout { const std::uint8_t values[16]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& sample_orientation() noexcept {
    static auto value = std::bit_cast<sample_orientation_array_layout>(original_data::movement_sample_orientation);
    return value.values;
}
#else
auto sample_orientation_storage = std::bit_cast<sample_orientation_array_layout>(original_data::movement_sample_orientation);
inline auto& sample_orientation() noexcept { return sample_orientation_storage.values; }
#endif
struct sample_transform_array_layout { PixelData values[4]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& sample_transform() noexcept {
    static auto value = std::bit_cast<sample_transform_array_layout>(original_data::movement_sample_transform);
    return value.values;
}
#else
auto sample_transform_storage = std::bit_cast<sample_transform_array_layout>(original_data::movement_sample_transform);
inline auto& sample_transform() noexcept { return sample_transform_storage.values; }
#endif
struct detour_routes_array_layout { const std::uint8_t values[256]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& detour_routes() noexcept {
    static auto value = std::bit_cast<detour_routes_array_layout>(original_data::movement_detour_routes);
    return value.values;
}
#else
auto detour_routes_storage = std::bit_cast<detour_routes_array_layout>(original_data::movement_detour_routes);
inline auto& detour_routes() noexcept { return detour_routes_storage.values; }
#endif
inline auto& suppress_relation_message() noexcept { return ::dk::game_rule_flags[4]; }

MovementState movement_state(UNIT* unit) {
    auto& motion = unit->movement_words;
    auto& step = unit->interpolation_words;
    return {unit->category, unit->known_team, unit->current_order.kind, unit->hp,
        unit->behavior[0], unit->behavior[1], unit->action_state[0], unit->action_state[1],
        unit->action_state[2], unit->service_building, unit->movement_order, unit->deferred_order.kind,
        unit->deferred_order.phase, unit->deferred_order, unit->path, motion[0], motion[1], motion[2],
        motion[5], motion[6], step[0], step[1], step[2], step[3], step[4], step[5], step[6], step[7],
        unit->position_samples, unit->movement_deadline, unit->path_ready};
}
const UNIT_TYPE& move_type(const UNIT_TYPE* type) { return *type; }

void assert_native(bool condition, int line, const char* file, const char* expression) {
    if (!condition) ::dk::Debug_Assert(
        line, file, expression);
}

MAPCELL* cell(int x, int y, const char* file, int line) {
    return ::dk::Line_GetElement(x, y, file, line);
}

int wrapping_add(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) + std::uint32_t(b)); }
int wrapping_mul(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) * std::uint32_t(b)); }
int absolute_difference(int a, int b) {
    const auto difference = std::uint32_t(a) - std::uint32_t(b);
    return std::bit_cast<int>(std::bit_cast<int>(difference) < 0 ? 0U - difference : difference);
}
constexpr int vector_dx[] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int vector_dy[] = {0, -1, -1, -1, 0, 1, 1, 1};

void apply_vector(int direction, int x, int y, int* out_x, int* out_y, int sign) {
    if (static_cast<unsigned>(direction) >= 8U) return;
    *out_x = wrapping_add(x, sign * vector_dx[direction]);
    *out_y = wrapping_add(y, sign * vector_dy[direction]);
}

using PartTarget = decltype(&Parts_CanAttackTarget);

bool on_bay_or_exit(UNIT* unit) {
    assert_native(unit != nullptr, 0x1AA, original_data::str_005D578C, original_data::str_005D5788);
    if (!(unit->flags & 2U) || unit->map_level != 1) return false;
    const int effect = (cell(unit->tile_x, unit->tile_y, original_data::str_005D57B4, 0x1AD)->height_word & 0x3E0U) >> 5;
    return effect == 5 || effect == 2;
}

bool defers_orders(UNIT* unit) { return unit->movement_order == 1 || (unit->flags & 8U); }
void stop_part(PART* part) { ::dk::Parts_OrderStop(part); }
void update_render(UNIT* unit) { ::dk::Units_UpdateRenderInfo(unit); }
void wait_for_obstacle(UNIT* unit) {
    unit->movement_order = 2;
    // Advanced: the player's units give up waiting sooner and look for another way.
    unit->movement_deadline = timer_cycles() + (adv::PlayerTeam(unit->team) ? adv::kBlockedWait : 100U);
}

void order_fire(UNIT* unit, TARGET* target, bool once) {
    const auto movement = movement_state(unit);
    if (defers_orders(unit)) {
        movement.deferred_order = once ? 6 : 5;
        std::memcpy(&movement.deferred.target, target, sizeof(*target));
        return;
    }
    stop_part(unit->primary_part);
    const auto fire = (once ? &::dk::Parts_OrderFireOnce : &::dk::Parts_OrderFire);
    for (auto* part = unit->primary_part; part; part = part->next) fire(part, target);
    movement.order = once ? 7 : 6;
    update_render(unit);
}

bool can_start_morph(UNIT* unit) {
    const int status = unit->action_state[0];
    return status == 0 || status == 2 || status == 3;
}

void announce_phase(UNIT* unit) {
    if (unit->team != move_viewing_team()) return;
    for (auto* message : phase_messages()) GameMsg_TriggerStd(message);
}

void enter_phase(UNIT* unit) {
    assert_native(unit != nullptr, 0x556, original_data::str_005D59E8, original_data::str_005D59E4);
    assert_native(unit->type != nullptr, 0x557, original_data::str_005D5A18, original_data::str_005D5A10);
    Units_SOrderNone(unit);
    if (!Units_ChangeMoveMode(unit, 4)) {
        unit->movement_order = 0;
        return;
    }
    unit->flags |= 8U;
    ::dk::PhaseEff_Add(unit);
    ::dk::Units_PlayAnimation(unit, move_type(unit->type).phase_animation, 2);
    unit->movement_order = 8;
    announce_phase(unit);
}

void reset_destination(UNIT* unit) {
    const auto movement = movement_state(unit);
    movement.destination_x = unit->tile_x;
    movement.destination_y = unit->tile_y;
    assert_native(movement.destination_x > 0, 0x317, original_data::str_005D57F4, original_data::str_005D57DC);
    assert_native(movement.destination_y > 0, 0x318, original_data::str_005D5834, original_data::str_005D581C);
    assert_native(movement.destination_x < map_width(), 0x319, original_data::str_005D587C, original_data::str_005D585C);
    assert_native(movement.destination_y < map_height(), 0x31A, original_data::str_005D58C4, original_data::str_005D58A4);
}

void stop_path_at_tile(UNIT* unit) {
    Path_Clear(&unit->path);
    Units_StopAtTile(unit);
    reset_destination(unit);
    Units_DoUNS(unit);
}

GAME_MSG* move_message(std::size_t index) {
    return game_message_slots[index];
}

int phase_prerequisites(UNIT* unit, const BUILDING_TYPE* reference) {
    return ::dk::PREREQ_HowMany(reference->prerequisite_id, unit->team);
}

int move_animation(PART* part) {
    return part->base_animation;
}

void advance_progress(const MovementState& movement) {
    int speed = movement.path_step;
    const int target = movement.path_fraction;
    if (speed < target) speed = speed + 3 < target ? speed + 3 : target;
    else if (speed > target) speed = speed - 3 > target ? speed - 3 : target;
    movement.path_step = static_cast<std::uint8_t>(speed);
    movement.path_remainder = static_cast<std::uint8_t>(movement.path_remainder + speed);
}

} // namespace

int Units_GetVectorDir(int x, int y, int to_x, int to_y) {
    if (x == to_x && y == to_y) {
        movement_log_file() = original_data::str_005D5588;
        movement_log_line() = 0x5B;
        ::dk::tlog(
            1, original_data::str_005D55B0, x, y, to_x, to_y);
        return 0;
    }
    if (x == to_x) return to_y > y ? 6 : 2;
    if (y == to_y) return to_x > x ? 0 : 4;
    if (to_x > x) return to_y > y ? 7 : 1;
    return to_y > y ? 5 : 3;
}

void Units_AddVectorDir(int direction, int x, int y, int* out_x, int* out_y) {
    assert_native(direction >= 0, 0x73, original_data::str_005D55F8, original_data::str_005D55EC);
    assert_native(direction <= 7, 0x74, original_data::str_005D562C, original_data::str_005D5620);
    apply_vector(direction, x, y, out_x, out_y, 1);
}

void Units_SubtractVectorDir(int direction, int x, int y, int* out_x, int* out_y) {
    assert_native(direction >= 0, 0xA7, original_data::str_005D5660, original_data::str_005D5654);
    assert_native(direction <= 7, 0xA8, original_data::str_005D5694, original_data::str_005D5688);
    apply_vector(direction, x, y, out_x, out_y, -1);
}

float Units_ComputeInverseRelativeSpeed(UNIT* unit, int x, int y, int to_x, int to_y) {
    const auto* to = cell(to_x, to_y, original_data::str_005D56BC, 0xE9);
    const auto* from = cell(x, y, original_data::str_005D56E4, 0xEA);
    int scale = 100;
    if (const auto* effects = unit->type->movement_effects) {
        unsigned effect = (to->height_word >> 5) & 31U;
        unsigned group = EFFECT_TYPE::first_overlay_row;
        if (effect == 31) {
            group = to->tile_variants & 15U;
            effect = (to->tile_variants >> 6) & 7U;
        }
        const auto row = group + effect / EFFECT_TYPE::variants_per_row;
        const auto column = effect % EFFECT_TYPE::variants_per_row;
        scale = effects->passable[row][column];
    }
    int slope = 0;
    const int mode = unit->category;
    if (mode != 4 && mode != 0) {
        slope = (to->height_word & 31) - (from->height_word & 31);
        if (slope < 0) slope = -slope;
    }
    constexpr int max_slope = static_cast<int>(std::size(inverse_speed_rows)) - 1;
    return inverse_speed_rows[std::min(slope, max_slope)][scale];
}

int Units_ComputeSpeed(UNIT* unit, int x, int y, int to_x, int to_y, int* terrain_speed) {
    assert_native(unit != nullptr, 0x11D, original_data::str_005D5710, original_data::str_005D570C);
    int height_limit{};
    ::dk::Units_GetTileEffects(unit->type, to_x, to_y, terrain_speed, &height_limit);
    int speed = wrapping_mul(wrapping_mul(move_type(unit->type).speed, *terrain_speed), 200);
    const int mode = unit->category;
    if (mode != 4 && mode != 0) {
        const int to_z = cell(to_x, to_y, original_data::str_005D5738, 0x125)->height_word & 31;
        const int from_z = cell(x, y, original_data::str_005D5760, 0x125)->height_word & 31;
        int slope = to_z - from_z;
        if (slope < 0) slope = -slope;
        speed = ftol_low_word(double(17 - slope) * 0x1.e1e1e2p-5F * speed);
    }
    speed /= 20000;
    return speed < 1 ? 1 : speed > 59 ? 59 : speed;
}

namespace {

template<class Part, class Range>
constexpr int aggregate_part_range(Part* part, Range range) {
    int first = 5;
    int last = 5;
    for (; part; part = part->next) {
        last = range(part);
        if (!last) return 0;
        if (first == 5 && (last == 2 || last == 3)) first = last;
    }
    return first == 5 ? last : first;
}

static_assert([] {
    struct TestPart { int result; const TestPart* next; };
    constexpr auto range = [](const TestPart* part) { return part->result; };
    const TestPart four{4, nullptr}, five{5, nullptr}, zero{0, nullptr};
    const TestPart five_then_four{5, &four}, four_then_five{4, &five};
    const TestPart two{2, &four}, three_then_zero{3, &zero};
    return aggregate_part_range(&four, range) == 4 &&
           aggregate_part_range(&five_then_four, range) == 4 &&
           aggregate_part_range(&four_then_five, range) == 5 &&
           aggregate_part_range(&two, range) == 2 &&
           aggregate_part_range(&three_then_zero, range) == 0;
}());

} // namespace

int Units_TargetInSubRange(UNIT* unit, TARGET* target, int allowance) {
    if (unit->type->flags & 0x10001U) return 3;
    const auto range = &::dk::Parts_TargetInRange;
    return aggregate_part_range(unit->primary_part, [&](PART* part) { return range(part, target, allowance); });
}

int Units_TargetInRange(UNIT* unit, TARGET* target) {
    return Units_TargetInSubRange(unit, target, 0);
}

int Units_WeaponRange(UNIT* unit, TARGET* target) {
    for (auto* part = unit->primary_part; part; part = part->next) {
        const int result = ::dk::Parts_WeaponRange(part, target);
        if (result != -1) return result;
    }
    return -1;
}

int Units_CanAttackTarget(UNIT* unit, TARGET* target) {
    if (!::dk::Target_Valid(target) || !(unit->flags & 0x100U)) return 0;
    for (auto* part = unit->primary_part; part; part = part->next) {
        if (::dk::Parts_CanAttackTarget(part, target)) return 1;
    }
    if (target->kind != 2) return 0;
    auto* victim = ::dk::UnitId_Ptr(&target->unit);
    return victim && (victim->type->flags & 0x400U) && (unit->type->flags & 0x10001U);
}

int Units_UnitOnBuildingBayOrExit(UNIT* unit) {
    return on_bay_or_exit(unit);
}

int Units_UnitHasMovementPriority(UNIT* unit, UNIT* other) {
    if (!unit->type->transport_count ||
        !Team_AgreedRelation(other->team, unit->team, 4)) return 0;
    if (on_bay_or_exit(unit) && other->movement_order == 0 && other->current_order.kind == 0) return 1;
    if (on_bay_or_exit(other) && other->movement_order == 0 && other->current_order.kind == 0) return 1;
    const auto* building = Build_BuildingWithBayAt(unit->tile_x, unit->tile_y);
    if (!building || unit->current_order.kind != 9) return 0;
    for (const auto& resource : building->type->resources) {
        if (resource.generation > 0) return 1;
    }
    return 0;
}

int Units_CanTravel(UNIT* unit, int x, int y, int to_x, int to_y) {
    if (to_x <= 0 || to_x >= map_width() || to_y <= 0 || to_y >= map_height()) return 0;
    int from_speed{}, from_limit{}, to_speed{}, to_limit{};
    const auto effects = &::dk::Units_GetTileEffects;
    effects(unit->type, x, y, &from_speed, &from_limit);
    effects(unit->type, to_x, to_y, &to_speed, &to_limit);
    const int from_z = cell(x, y, original_data::str_005D5968, 0x51D)->height_word & 31;
    const int to_z = cell(to_x, to_y, original_data::str_005D5990, 0x51D)->height_word & 31;
    const int slope = from_z >= to_z ? from_z - to_z : to_z - from_z;
    return slope <= from_limit && slope <= to_limit && to_speed != 0;
}

int Units_ChangeMoveMode(UNIT* unit, int mode) {
    assert_native(unit != nullptr, 0x52B, original_data::str_005D59BC, original_data::str_005D59B8);
    if (unit->category == mode) return 1;
    const int level = ::dk::Units_GetMapLevel(mode);
    const bool on_map = (unit->flags & 2U) != 0;
    if (on_map) {
        if (::dk::Units_UnitAtMapLevel(level, unit->tile_x, unit->tile_y)) return 0;
        ::dk::Units_RemoveFromMap(unit);
    }
    unit->category = mode;
    unit->map_level = level;
    if (on_map) ::dk::Units_AddToMap(unit);
    return 1;
}

void Units_DoWaitForObstacle(UNIT* unit) {
    wait_for_obstacle(unit);
}

int Units_AbleToPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x5B3, original_data::str_005D5AA0, original_data::str_005D5A9C);
    assert_native(unit->type != nullptr, 0x5B4, original_data::str_005D5AD0, original_data::str_005D5AC8);
    if (!(unit->flags & 2U) || !(unit->type->flags & 0x20000000U) || (unit->flags & 8U)) return 0;
    const auto& type = move_type(unit->type);
    if (wrapping_mul(unit->hp, 100) / type.max_hp < type.phase_min_health ||
        !type.phase_prerequisite) return 0;
    if (phase_prerequisites(unit, type.phase_prerequisite) <= 0 ||
        ::dk::Units_UnitAtMapLevel(2, unit->tile_x, unit->tile_y)) return 0;
    const auto id = ::dk::Map_TileId(unit->tile_x, unit->tile_y);
    return (id & 0x000FU) && (id & 0x00F0U) && (id & 0x0F00U) && (id & 0xF000U);
}

int Units_CanMorphUnit(UNIT* unit, UNIT_TYPE* type) {
    return can_start_morph(unit) && (unit->type->flags & 4U) && (type->flags & 8U) &&
           unit->type->part_count == type->part_count;
}

int Units_CanMorphOverlay(UNIT* unit, OVERLAY_TYPE* type) {
    return can_start_morph(unit) && (unit->type->flags & 2U) && (type->flags & 1U);
}

void Units_DoMorphUnit(UNIT* unit, UNIT_TYPE* type, int team) {
    assert_native(unit != nullptr, 0x69C, original_data::str_005D5C18, original_data::str_005D5C14);
    assert_native(type != nullptr, 0x69D, original_data::str_005D5C4C, original_data::str_005D5C40);
    assert_native(team >= 0 && team < 9, 0x69E, original_data::str_005D5CA0, original_data::str_005D5C74);
    const auto u = movement_state(unit);
    for (int i = 0; i < 9; ++i) {
        if (i != unit->team && !Team_AgreedRelation(unit->team, i, 4) && !unit->visibility[i]) {
            u.display_teams[i] = static_cast<std::uint8_t>(team);
        } else {
            u.display_teams[i] = unit->team;
        }
    }
    assert_native(unit->type->part_count == type->part_count, 0x666, original_data::str_005D5BEC, original_data::str_005D5BB0);
    auto* part_type = type->part_types;
    for (auto* part = unit->primary_part; part; part = part->next) {
        ::dk::Parts_DisplaySetTeam(part, team);
        ::dk::Parts_SetDisplayInfo(
            part, {(*part_type)->sprite, (*part_type)->base_animation, (*part_type)->stop_animation,
                   (*part_type)->firing_animation});
        ++part_type;
    }
    ::dk::Units_UpdateShadow(unit);
    u.morph = 2;
    u.morph_team = team;
}

void Units_DoMorphOverlay(UNIT* unit, OVERLAY_TYPE* type) {
    assert_native(unit != nullptr, 0x6AF, original_data::str_005D5CCC, original_data::str_005D5CC8);
    assert_native(type != nullptr, 0x6B0, original_data::str_005D5D00, original_data::str_005D5CF4);
    const PartDisplayInfo info{type->sprite, -1, -1, -1};
    auto* part = unit->primary_part;
    ::dk::Parts_SetDisplayInfo(part, info);
    for (part = part->next; part; part = part->next) {
        ::dk::Parts_DisplayHide(part);
    }
    unit->action_state[0] = 3;
}

void Units_DoUnMorph(UNIT* unit) {
    assert_native(unit != nullptr, 0x6BD, original_data::str_005D5D2C, original_data::str_005D5D28);
    const auto u = movement_state(unit);
    if (u.morph != 2 && u.morph != 3) return;
    for (auto& team : u.display_teams) team = unit->team;
    for (auto* part = unit->primary_part; part; part = part->next) {
        ::dk::Parts_DisplaySetTeam(part, unit->team);
        ::dk::Parts_RestoreDisplayInfo(part);
        ::dk::Parts_DisplayShow(part);
    }
    ::dk::Units_UpdateShadow(unit);
    u.morph = 0;
}

void Units_OrderMove(UNIT* unit, int x, int y, int group) {
    assert_native(unit != nullptr, 0x7FD, original_data::str_005D5F90, original_data::str_005D5F8C);
    assert_native(x > 0, 0x7FE, original_data::str_005D5FC0, original_data::str_005D5FB8);
    assert_native(y > 0, 0x7FF, original_data::str_005D5FF0, original_data::str_005D5FE8);
    assert_native(x < map_width(), 0x800, original_data::str_005D6028, original_data::str_005D6018);
    assert_native(y < map_height(), 0x801, original_data::str_005D6060, original_data::str_005D6050);
    if (defers_orders(unit)) {
        const auto u = movement_state(unit);
        u.deferred.move.x = x;
        u.deferred.move.y = y;
        u.deferred_order = 3;
        u.deferred.move.group = group;
        return;
    }
    stop_part(unit->primary_part);
    Units_DoUNSMove(unit, x, y, group);
}

void Units_DoUNSMove(UNIT* unit, int x, int y, int group) {
    assert_native(x > 0, 0x6F5, original_data::str_005D5DB4, original_data::str_005D5DAC);
    assert_native(y > 0, 0x6F6, original_data::str_005D5DE4, original_data::str_005D5DDC);
    assert_native(x < map_width(), 0x6F7, original_data::str_005D5E1C, original_data::str_005D5E0C);
    assert_native(y < map_height(), 0x6F8, original_data::str_005D5E54, original_data::str_005D5E44);
    const auto u = movement_state(unit);
    if (u.mode == 2) {
        u.destination_x = unit->tile_x;
        u.destination_y = unit->tile_y;
        assert_native(u.destination_x > 0, 0x6FF, original_data::str_005D5E94, original_data::str_005D5E7C);
        assert_native(u.destination_y > 0, 0x700, original_data::str_005D5ED4, original_data::str_005D5EBC);
        assert_native(u.destination_x < map_width(), 0x701, original_data::str_005D5F1C, original_data::str_005D5EFC);
        assert_native(u.destination_y < map_height(), 0x702, original_data::str_005D5F64, original_data::str_005D5F44);
        u.order = 0;
        u.group = group;
    } else {
        u.destination_x = x;
        u.destination_y = y;
        u.group = group;
        if (x == unit->tile_x && y == unit->tile_y) u.order = 0;
        else Pathsrch_PrepareLine(unit);
    }
    update_render(unit);
}

void Units_OrderWaitForObstacle(UNIT* unit) {
    if (defers_orders(unit)) {
        unit->deferred_order.kind = 7;
        return;
    }
    stop_part(unit->primary_part);
    wait_for_obstacle(unit);
    update_render(unit);
}

void Units_OrderRotate(UNIT* unit, int angle) {
    if (defers_orders(unit)) {
        unit->deferred_order.kind = 4;
        unit->deferred_order.value = angle;
        return;
    }
    stop_part(unit->primary_part);
    for (auto* part = unit->primary_part; part; part = part->next) {
        ::dk::Parts_OrderRotate(part, angle);
    }
    unit->movement_order = 0;
    update_render(unit);
}

void Units_OrderFire(UNIT* unit, TARGET* target) {
    order_fire(unit, target, false);
}

void Units_OrderFireOnce(UNIT* unit, TARGET* target) {
    order_fire(unit, target, true);
}

void Units_SelfDestruct(UNIT* unit) {
    assert_native(unit != nullptr, 0x85D, original_data::str_005D608C, original_data::str_005D6088);
    assert_native(unit->type != nullptr, 0x85E, original_data::str_005D60BC, original_data::str_005D60B4);
    if (!(unit->type->flags & 0x2000000U)) return;
    for (auto* part = unit->primary_part; part; part = part->next) {
        if (::dk::Parts_SelfDestruct(part)) break;
    }
}

void Units_OrderPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x873, original_data::str_005D60E8, original_data::str_005D60E4);
    if (!Units_AbleToPhase(unit)) return;
    const auto movement = movement_state(unit);
    if (defers_orders(unit)) {
        movement.deferred_order = 8;
        return;
    }
    stop_part(unit->primary_part);
    enter_phase(unit);
    update_render(unit);
}

void Units_OrderUnPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x889, original_data::str_005D6114, original_data::str_005D6110);
    if (unit->movement_order == 8) {
        unit->deferred_order.phase = 0;
        unit->deferred_order.kind = 9;
    }
}

void Units_OrderWait(UNIT* unit, int duration) {
    const auto movement = movement_state(unit);
    if (defers_orders(unit)) {
        movement.deferred_order = 2;
        movement.deferred.value = duration;
        return;
    }
    stop_part(unit->primary_part);
    const auto now = timer_cycles();
    movement.order = 4;
    movement.deadline = now + std::uint32_t(duration);
    update_render(unit);
}

void Units_OrderStop(UNIT* unit) {
    if (defers_orders(unit)) {
        unit->deferred_order.kind = 1;
        return;
    }
    stop_part(unit->primary_part);
    unit->movement_order = 0;
    for (auto* part = unit->primary_part; part; part = part->next) stop_part(part);
    update_render(unit);
}

int Units_NoOrders(UNIT* unit) {
    return unit->movement_order == 0;
}

void Units_ProcessOrderState(UNIT* unit) {
    const auto movement = movement_state(unit);
    if (unit->flags & 0x10U) {
        if (::dk::Units_AnimationDone(unit) && movement.order == 8) {
            update_render(unit);
            ::dk::Units_UpdateDisplayLayer(unit);
        }
        return;
    }
    const auto* service = BuildId_Ptr(&movement.service_building);
    if (service && !building_category_actions[0xFC + service->category]) {
        return;
    }
    const auto occupant_at = &::dk::Units_UnitAtMapLevel;
    const auto part_available = &::dk::Parts_AvailablePart;
    const auto hovers = &::dk::Units_IsHoverUnit;
    const auto flies = &::dk::Units_IsFlyUnit;
    switch (movement.order) {
    case 0:
        if (movement.deferred_order) Units_DoUNS(unit);
        break;
    case 1: {
        if (!hovers(unit) && !part_available(unit->primary_part) &&
            !ready_to_move_off(unit) && !flies(unit)) break;
        if (movement.path_remainder && movement.path_remainder < 100) {
            Units_UpdateUnitPosition(unit);
            advance_progress(movement);
            break;
        }
        const auto count = Path_Count(&movement.path);
        if (movement.deferred_order) {
            stop_path_at_tile(unit);
        } else if (count) {
            if (!Units_SetupRotation(unit)) {
                Units_StopAtTile(unit);
                Parts_SetAnimation(unit->primary_part, move_animation(unit->primary_part), 65536, 1);
            } else if (Units_InitiateMove(unit)) {
                if (movement.path_remainder >= 100) {
                    movement.path_remainder -= 100;
                    Units_UpdateUnitPosition(unit);
                }
                advance_progress(movement);
            }
        } else {
            const bool flight_orientation = flies(unit) || hovers(unit);
            (flight_orientation ? &::dk::Parts_OrderMoveAndRotate : &::dk::Parts_SetOrientation)(
                unit->primary_part, movement.next_orientation);
            Units_StopAtTile(unit);
            if (movement.order == 1 &&
                (absolute_difference(unit->tile_x, movement.destination_x) > 4 ||
                 absolute_difference(unit->tile_y, movement.destination_y) > 4)) {
                Pathsrch_PrepareLine(unit);
                break;
            }
            Path_Clear(&movement.path);
            Units_StopAtTile(unit);
            reset_destination(unit);
            Units_DoUNS(unit);
            if (unit->team == move_viewing_team() && unit->type->hold_slots &&
                unit->type->default_category == 4 && unit->type->map_level == 2) {
                auto* building = Build_BuildingWithBayAt(unit->tile_x, wrapping_add(unit->tile_y, -1));
                if (building && UnitId_Ptr(&building->service_unit) == unit &&
                    movement.standing_order == 12) {
                    GameMsg_TriggerStdXY(move_message(83), unit->tile_x, unit->tile_y);
                }
            }
        }
        break;
    }
    case 2: {
        int x{}, y{};
        bool has_path = Path_Peek(&movement.path, &x, &y, 0) != 0;
        UNIT* obstacle = nullptr;
        bool stop_wait = false;
        if (has_path) {
            obstacle = occupant_at(unit->map_level, x, y);
            if (obstacle) {
                const auto other = movement_state(obstacle);
                // Advanced, for the player's units in single player: a unit blocked by
                // others looks for another way round instead of giving up, unless the
                // blocked step is its destination (then it stops next to it).
                const bool reroute = adv::PlayerTeam(unit->team) &&
                    (x != movement.destination_x || y != movement.destination_y);
                if (!other.order) {
                    if (!other.standing_order) {
                        stop_wait = Pathsrch_TellUnitToMove(obstacle, 0) == 0;
                        if (stop_wait && reroute) {
                            stop_wait = false;
                            has_path = false;
                        }
                    } else if (movement.destination_x != obstacle->tile_x || movement.destination_y != obstacle->tile_y) {
                        has_path = false;
                    } else if (adv::PlayerTeam(unit->team)) {
                        stop_wait = true; // its destination is taken for good: stop here
                    }
                } else if (unit->type->transport_count) {
                    movement.deadline = timer_cycles() + 2U;
                } else {
                    int other_x{}, other_y{};
                    stop_wait = Path_Peek(&other.path, &other_x, &other_y, 0) &&
                        other_x == unit->tile_x && other_y == unit->tile_y;
                    if (stop_wait && reroute) {
                        // Head on: the unit with the lower id steps round, the other waits.
                        stop_wait = false;
                        if (unit->id < obstacle->id) has_path = false;
                    }
                    if (!stop_wait && std::bit_cast<int>(movement.deadline) <=
                        std::bit_cast<int>(std::uint32_t(timer_cycles()))) has_path = false;
                }
            }
        }
        if (stop_wait || movement.deferred_order) {
            Units_DoUNS(unit);
        } else if (!has_path) {
            const int group = ::dk::Units_AllocGroupId();
            Units_OrderMove(unit, movement.destination_x, movement.destination_y, group);
        } else if (!obstacle) {
            movement.order = 1;
            assert_native(movement.destination_x > 0, 0x944, original_data::str_005D6154, original_data::str_005D613C);
            assert_native(movement.destination_y > 0, 0x945, original_data::str_005D6194, original_data::str_005D617C);
            assert_native(movement.destination_x < map_width(), 0x946, original_data::str_005D61DC, original_data::str_005D61BC);
            assert_native(movement.destination_y < map_height(), 0x947, original_data::str_005D6224, original_data::str_005D6204);
        }
        break;
    }
    case 3:
        if (movement.deferred_order) {
            movement.group = 0;
            Units_DoUNS(unit);
        } else if (movement.path_ready) {
            movement.group = 0;
            movement.order = 1;
        }
        break;
    case 4:
        if (movement.deferred_order) {
            Units_DoUNS(unit);
        } else if (std::bit_cast<int>(movement.deadline) <= std::bit_cast<int>(std::uint32_t(timer_cycles()))) {
            movement.order = Path_Count(&movement.path) != 0;
            if (movement.order) {
                assert_native(movement.destination_x > 0, 0x965, original_data::str_005D6264, original_data::str_005D624C);
                assert_native(movement.destination_y > 0, 0x966, original_data::str_005D62A4, original_data::str_005D628C);
                assert_native(movement.destination_x < map_width(), 0x967, original_data::str_005D62EC, original_data::str_005D62CC);
                assert_native(movement.destination_y < map_height(), 0x968, original_data::str_005D6334, original_data::str_005D6314);
            }
        }
        break;
    case 5:
    case 6:
    case 7: {
        int available = 1;
        for (auto* part = unit->primary_part; part && available; part = part->next) available = part_available(part);
        if (static_cast<std::uint8_t>(available) || movement.deferred_order) Units_DoUNS(unit);
        break;
    }
    case 8: {
        const auto unphase = [&](int deferred) {
            movement.deferred_phase = deferred;
            movement.deferred_order = 9;
            Units_DoUNS(unit);
        };
        if (movement.standing_order == 1 || movement.standing_order == 2) {
            unphase(movement.deferred_order);
            break;
        }
        if (movement.deferred_order == 9) {
            unphase(0);
            break;
        }
        assert_native(unit != nullptr, 0x5EB, original_data::str_005D5AFC, original_data::str_005D5AF8);
        assert_native(unit->type != nullptr, 0x5EC, original_data::str_005D5B2C, original_data::str_005D5B24);
        const auto& type = move_type(unit->type);
        if ((unit->flags & 8U) && wrapping_mul(unit->hp, 100) / type.max_hp < type.phase_min_health) {
            unphase(0);
            break;
        }
        assert_native(unit != nullptr, 0x5FF, original_data::str_005D5B58, original_data::str_005D5B54);
        assert_native(unit->type != nullptr, 0x600, original_data::str_005D5B88, original_data::str_005D5B80);
        if ((unit->flags & 8U) && (!type.phase_prerequisite || phase_prerequisites(unit, type.phase_prerequisite) <= 0)) {
            assert_native(unit != nullptr, 0x6E1, original_data::str_005D5D84, original_data::str_005D5D80);
            const int level = unit->map_level;
            if ((level == 1 || level == 2) && occupant_at(level - 1, unit->tile_x, unit->tile_y)) {
                ::dk::Units_SetHitpoints(unit, 0);
            } else {
                unphase(0);
            }
        }
        break;
    }
    case 9: {
        assert_native(unit != nullptr, 0x6CC, original_data::str_005D5D58, original_data::str_005D5D54);
        UNIT* obstacle = nullptr;
        if (unit->map_level == 2) obstacle = occupant_at(1, unit->tile_x, unit->tile_y);
        if (!obstacle && (unit->map_level == 1 || unit->map_level == 2)) {
            obstacle = occupant_at(0, unit->tile_x, unit->tile_y);
        }
        if (obstacle) {
            if (!obstacle->movement_order) Pathsrch_TellUnitToMove(obstacle, 0);
        } else {
            const int deferred = movement.deferred_phase;
            Units_DoUnPhase(unit);
            if (deferred) movement.deferred_order = deferred;
            Units_DoUNS(unit);
        }
        break;
    }
    default:
        break;
    }
}

void Units_UpdateUnitPosition(UNIT* unit) {
    const auto u = movement_state(unit);
    const auto* sample = u.position_samples + u.path_remainder * 3;
    int x = sample[0], y = sample[1];
    if (u.negate_x) x = -x;
    if (u.negate_y) y = -y;
    if (u.swap_xy) {
        const int tmp = x;
        x = y;
        y = tmp;
    }
    unit->pixel_x = wrapping_add(wrapping_mul(u.goal_x, 24), x);
    unit->pixel_y = wrapping_add(wrapping_mul(u.goal_y, 24), y);
    const int orientation = (sample[2] + u.orientation_base) & 255;
    const auto predicate = &::dk::Units_IsFlyUnit;
    const bool flying = predicate(unit) || ::dk::Units_IsHoverUnit(unit);
    (flying ? &::dk::Parts_OrderMoveAndRotate : &::dk::Parts_SetOrientation)(
        unit->primary_part, orientation);
}

int Units_SetupRotation(UNIT* unit) {
    const auto movement = movement_state(unit);
    const auto flies = &::dk::Units_IsFlyUnit;
    const auto hovers = &::dk::Units_IsHoverUnit;
    if (movement.path_remainder > 100 && !flies(unit) && !hovers(unit)) {
        ::dk::Parts_SetOrientation(unit->primary_part, movement.next_orientation);
    }
    int x{}, y{};
    if (!Path_Peek(&movement.path, &x, &y, 0)) {
        return 0;
    }
    movement.next_orientation = static_cast<std::uint8_t>(Units_GetVectorDir(unit->tile_x, unit->tile_y, x, y) * 32);
    ::dk::Parts_OrderMoveAndRotate(unit->primary_part, movement.next_orientation);
    return hovers(unit) || ready_to_move_off(unit) || flies(unit);
}

void Units_StopAtTile(UNIT* unit) {
    const auto movement = movement_state(unit);
    movement.path_fraction = movement.path_remainder = movement.path_step = 0;
    unit->pixel_x = wrapping_mul(unit->tile_x, 24);
    unit->pixel_y = wrapping_mul(unit->tile_y, 24);
    movement.goal_x = unit->tile_x;
    movement.goal_y = unit->tile_y;
    ::dk::Parts_StopAnimation(unit->primary_part);
}

int Units_InitiateMove(UNIT* unit) {
    const auto movement = movement_state(unit);
    int x{}, y{};
    if (!Path_Pop(&movement.path, &x, &y)) return 1;
    if (!Units_TileBoundaryActions(unit, x, y)) return 0;

    auto* occupant = ::dk::Units_UnitAtMapLevel(unit->map_level, x, y);
    if (occupant && occupant != unit) {
        Units_StopAtTile(unit);
        Units_AvoidObstacle(unit, x, y);
        return 0;
    }
    if (::dk::Units_IsImpassible(unit->type, x, y) ||
        !Units_CanTravel(unit, unit->tile_x, unit->tile_y, x, y)) {
        Units_AvoidObstacle(unit, x, y);
        return 0;
    }

    const int direction = Units_GetVectorDir(unit->tile_x, unit->tile_y, x, y);
    int peek_x{}, peek_y{};
    const int following = Path_Peek(&movement.path, &peek_x, &peek_y, 0)
        ? Units_GetVectorDir(x, y, peek_x, peek_y) : direction;
    if (x <= 0 || y <= 0 || x >= map_width() || y >= map_height()) {
        movement_log_file() = original_data::str_005D5914;
        movement_log_line() = 0x45A;
        ::dk::tlog(1, original_data::str_005D593C);
        Path_Clear(&movement.path);
        Units_StopAtTile(unit);
        reset_destination(unit);
        Units_DoUNS(unit);
        Units_SOrderStop(unit);
        return 0;
    }

    Units_UnClaimTile(unit);
    movement.goal_x = unit->tile_x;
    movement.goal_y = unit->tile_y;
    unit->tile_x = x;
    unit->tile_y = y;
    Units_ClaimTile(unit);
    const auto& transform = sample_transform()[direction / 2];
    movement.negate_x = transform.bytes[0];
    movement.negate_y = transform.bytes[1];
    movement.swap_xy = transform.bytes[2];
    movement.orientation_base = static_cast<std::uint8_t>((direction & 6) * 32);
    const int shape_index = ((following - (direction & ~1)) & 7) + (direction & 1) * 8;
    movement.position_samples = reinterpret_cast<const std::int8_t*>(
        original_data::movement_footprints.data() + 300U * sample_shape()[shape_index]);
    movement.next_orientation = static_cast<std::uint8_t>(sample_orientation()[shape_index] + movement.orientation_base);
    int terrain_speed{};
    movement.path_fraction = static_cast<std::uint8_t>(Units_ComputeSpeed(
        unit, movement.goal_x, movement.goal_y, unit->tile_x, unit->tile_y, &terrain_speed));
    Parts_SetAnimation(unit->primary_part, move_animation(unit->primary_part), wrapping_mul(terrain_speed, 65536) / 150, 1);
    ::dk::Parts_OrderMoveAndRotate(unit->primary_part, direction * 32);
    return 1;
}

std::uint8_t Units_TileBoundaryActions(UNIT* unit, int x, int y) {
    const auto movement = movement_state(unit);
    auto* occupant = ::dk::Units_UnitAtMapLevel(unit->map_level, x, y);
    const auto relation = &::dk::Team_GetRelation;
    const auto hold_available = &::dk::Units_HoldAvailable;
    switch (movement.standing_order) {
    case 1: {
        auto& attack = unit->current_order.data.attack;
        auto* target = &attack.target;
        if (unit->type->flags & 1U) {
            if (target->kind != 2) break;
            auto* victim = ::dk::UnitId_Ptr(&target->unit);
            if (!victim || victim != occupant) break;
            if (!hold_available(unit, victim) && !movement.morph) {
                Units_HoldDropLast(unit);
            }
            if (hold_available(unit, victim) && !movement.morph) {
                ::dk::Units_HoldAddUnit(unit, victim);
                occupant = nullptr;
                movement.morph = 1;
                movement.morph_team = move_type(unit->type).grab_ticks;
                movement.morph_attachment = 0;
                if (unit->team < 8 && victim->team < 8) {
                    const auto set_relation = &::dk::Team_SetRelation;
                    bool announced = false;
                    if (relation(unit->team, victim->team) == 2) {
                        set_relation(unit->team, victim->team, 1);
                        if (victim->team == move_viewing_team() && !suppress_relation_message()) {
                            announced = true;
                            GameMsg_TriggerStd(move_message(55));
                        }
                    }
                    if (relation(victim->team, unit->team) == 2) {
                        set_relation(victim->team, unit->team, 1);
                        if (unit->team == move_viewing_team() && !announced && !suppress_relation_message()) {
                            GameMsg_TriggerStd(move_message(55));
                        }
                    }
                }
                if (unit->team == move_viewing_team()) {
                    GameMsg_TriggerStdXY(move_message(82), unit->tile_x, unit->tile_y);
                }
            }
            Units_SOrderNone(unit);
            break;
        }
        const auto valid = &::dk::Target_Valid;
        if (!valid(target) || !Units_CanAttackTarget(unit, target)) {
            stop_path_at_tile(unit);
            return 0;
        }
        const int range = Units_TargetInSubRange(unit, target, std::bit_cast<int>(attack.sub_range));
        if (!range || ((unit->type->flags & 0x08000000U) && attack.passes > 0 && range == 4)) {
            stop_path_at_tile(unit);
            return 0;
        }
        if (movement.tactics == 1) {
            const int distance = ::dk::Line_GetHyps(
                absolute_difference(x, std::bit_cast<int>(attack.origin_x)),
                absolute_difference(y, std::bit_cast<int>(attack.origin_y)),
                original_data::str_005D58EC, 0x3B9);
            if (std::uint32_t(distance) > 100U * unit->type->sight) {
                Units_SOrderMove(unit, std::bit_cast<int>(attack.origin_x), std::bit_cast<int>(attack.origin_y));
                return 0;
            }
        }
        break;
    }
    case 2:
    case 9:
        if (movement.attack_policy == 1) {
            if (Units_FindAndAttackValidTarget(unit, unit->tile_x, unit->tile_y, movement.destination_x, movement.destination_y)) return 0;
        } else if (movement.attack_policy && Units_FindAndAttackValidTarget(unit, unit->tile_x, unit->tile_y, -1, -1)) {
            return 0;
        }
        break;
    case 10: {
        auto* carrier = UnitId_Ptr(&unit->current_order.data.unit.handle);
        if (!carrier) {
            stop_path_at_tile(unit);
            return 0;
        }
        const auto carrier_move = movement_state(carrier);
        int to_x{}, to_y{};
        if (carrier_move.order == 1) {
            to_x = carrier_move.destination_x;
            to_y = carrier_move.destination_y;
        } else {
            if (unit->map_level == carrier->map_level && absolute_difference(unit->tile_x, carrier->tile_x) <= 1 &&
                absolute_difference(unit->tile_y, carrier->tile_y) <= 1) {
                stop_path_at_tile(unit);
                break;
            }
            to_x = carrier->tile_x;
            to_y = carrier->tile_y;
        }
        if (movement.destination_x != to_x || movement.destination_y != to_y) {
            const int group = ::dk::Units_AllocGroupId();
            Units_OrderMove(unit, to_x, to_y, group);
            return 0;
        }
        break;
    }
    case 19:
    case 20: {
        const int order = movement.standing_order;
        stop_path_at_tile(unit);
        if (order == 19) Units_DoAlternateState(unit);
        else Units_VeteranToNewUnit(unit);
        Units_SOrderNone(unit);
        return 0;
    }
    default:
        break;
    }
    if (occupant && move_type(unit->type).crush_strength > move_type(occupant->type).crush_resistance &&
        relation(unit->team, occupant->team) == 1) {
    ::dk::IGI_PlayEffectAtLocation(
            &move_type(occupant->type).crush_sound, unit->tile_x, unit->tile_y, unit->id);
        ::dk::Team_Stats_UnitKill(
            unit->team, occupant->team, unit->tile_x, unit->tile_y);
        if (unit->flags & 0x200U) {
            ::dk::Endcond_DeadItemAdd(occupant->id, unit->team);
        }
        ::dk::Units_SetHitpoints(occupant, 0);
    }
    return 1;
}

void Units_AvoidObstacle(UNIT* unit, int x, int y) {
    const auto movement = movement_state(unit);
    const auto occupant_at = &::dk::Units_UnitAtMapLevel;
    auto* obstacle = occupant_at(unit->map_level, x, y);
    const auto wait = [&] {
        Path_Push(&movement.path, x, y);
        wait_for_obstacle(unit);
    };
    int next_x{}, next_y{};
    if (obstacle) {
        const auto other = movement_state(obstacle);
    if (Team_AgreedRelation(obstacle->team, unit->team, 4) && unit->type->transport_count &&
            movement.destination_x == obstacle->tile_x && movement.destination_y == obstacle->tile_y &&
            Units_CanTravel(unit, unit->tile_x, unit->tile_y, x, y) && on_bay_or_exit(obstacle)) {
            if (!other.order && !other.standing_order) Pathsrch_TellUnitToMove(obstacle, 0);
            wait();
            return;
        }
        if (!other.order && Team_AgreedRelation(obstacle->team, unit->team, 4) &&
            Units_CanTravel(unit, unit->tile_x, unit->tile_y, x, y) &&
            on_bay_or_exit(unit) && Pathsrch_TellUnitToMove(obstacle, 0)) {
            wait();
            return;
        }
        // Advanced: the player's units wait only for a unit that is really stepping
        // away (and not long); one that is itself stuck waiting is gone round at once.
        const bool player = adv::PlayerTeam(unit->team);
        if ((player ? other.order == 1 : (other.order == 1 || other.order == 2)) &&
            Path_Peek(&other.path, &next_x, &next_y, 0) &&
            (next_x != unit->tile_x || next_y != unit->tile_y)) {
            wait();
            if (player) movement.deadline = timer_cycles() + adv::kBlockedWaitForMover;
            return;
        }
    }
    if (!Path_Peek(&movement.path, &next_x, &next_y, 0)) {
        Path_Clear(&movement.path);
        Units_StopAtTile(unit);
        reset_destination(unit);
        Units_DoUNS(unit);
        return;
    }
    const int direction = Units_GetVectorDir(unit->tile_x, unit->tile_y, x, y);
    const int following = Units_GetVectorDir(x, y, next_x, next_y);
    const int base = direction & ~1;
    const int index = ((following - base) & 7) * 16 + (direction & 1) * 128;
    const auto* route = &detour_routes()[index];
    for (; *route != 9; ++route) {
        const auto* start = route;
        int from_x = unit->tile_x;
        int from_y = unit->tile_y;
        bool blocked = false;
        while (*route != 8 && *route != 9) {
            int to_x{}, to_y{};
            Units_AddVectorDir((*route + base) & 7, from_x, from_y, &to_x, &to_y);
            if (!Units_CanTravel(unit, from_x, from_y, to_x, to_y) || occupant_at(unit->map_level, to_x, to_y)) {
                blocked = true;
                while (*route != 8 && *route != 9) ++route;
                break;
            }
            from_x = to_x;
            from_y = to_y;
            ++route;
        }
        if (!blocked) {
            while (route != start) {
                Path_Push(&movement.path, from_x, from_y);
                --route;
                int prior_x{}, prior_y{};
                Units_SubtractVectorDir((*route + base) & 7, from_x, from_y, &prior_x, &prior_y);
                from_x = prior_x;
                from_y = prior_y;
            }
            return;
        }
        if (*route == 9) break;
    }
    Pathsrch_PrepareLine(unit);
}

int Units_DoUnPhase(UNIT* unit) {
    assert_native(unit != nullptr, 0x58C, original_data::str_005D5A44, original_data::str_005D5A40);
    assert_native(unit->type != nullptr, 0x58D, original_data::str_005D5A74, original_data::str_005D5A6C);
    if (!Units_ChangeMoveMode(unit, unit->type->default_category)) return 0;
    unit->flags &= ~8U;
    ::dk::PhaseEff_Delete(unit->id);
    update_render(unit);
    ::dk::Units_UpdateDisplayLayer(unit);
    ::dk::Units_PlayAnimation(unit, move_type(unit->type).phase_animation, 3);
    const int order = unit->current_order.kind;
    if (order != 2 && order != 1) Units_SOrderNone(unit);
    announce_phase(unit);
    return 1;
}

void Units_DoUNS(UNIT* unit) {
    const auto movement = movement_state(unit);
    stop_part(unit->primary_part);
    bool update_before_clear = true;
    switch (movement.deferred_order) {
    case 0:
        movement.order = 0;
        update_before_clear = false;
        break;
    case 1:
        movement.order = 0;
        for (auto* part = unit->primary_part; part; part = part->next) stop_part(part);
        break;
    case 2:
        movement.order = 4;
        movement.deadline = timer_cycles() + std::uint32_t(movement.deferred.value);
        break;
    case 3:
        Units_DoUNSMove(unit, movement.deferred.move.x, movement.deferred.move.y, movement.deferred.move.group);
        update_before_clear = false;
        break;
    case 4: {
        const int angle = movement.deferred.value;
        for (auto* part = unit->primary_part; part; part = part->next) {
            ::dk::Parts_OrderRotate(part, angle);
        }
        movement.order = 0;
        break;
    }
    case 5:
    case 6: {
        const bool once = movement.deferred_order == 6;
        const auto fire = (once ? &::dk::Parts_OrderFireOnce : &::dk::Parts_OrderFire);
        for (auto* part = unit->primary_part; part; part = part->next) fire(part, &movement.deferred.target);
        movement.order = once ? 7 : 6;
        break;
    }
    case 7:
        wait_for_obstacle(unit);
        break;
    case 8:
        enter_phase(unit);
        break;
    case 9:
        movement.order = 9;
        break;
    default:
        update_before_clear = false;
        break;
    }
    if (update_before_clear) update_render(unit);
    movement.deferred_order = 0;
    update_render(unit);
}

void Save_GetPixeldata() {
    const auto save = &::dk::Save_Block_;
    const auto& samples = original_data::movement_footprints;
    for (std::size_t offset = 0; offset < samples.size(); offset += 3)
        save(3, const_cast<std::uint8_t*>(samples.data() + offset), 0x2A, 3);
}

} // namespace dk
