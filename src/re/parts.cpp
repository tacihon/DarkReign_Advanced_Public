#include "parts.h"
#include "adv_gameplay.h"
#include "build.h"
#include "buildid.h"
#include "debug.h"
#include "error.h"
#include "save.h"
#include "textfile.h"
#include "tlog.h"

#include "dk_globals.h"
#include "expl.h"
#include "geom.h"
#include "hlthexpl.h"
#include "id.h"
#include "sortdisp.h"
#include "sprite.h"
#include "unitmisc.h"
#include "target.h"
#include "weapon.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <type_traits>

namespace dk {
namespace {

inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
inline auto& skip_render_type() noexcept { return ::dk::g_editing_flags; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }

const PART_TYPE& fields(const PART_TYPE* type) {
    return *type;
}

PART_TYPE& fields(PART_TYPE* type) {
    return *type;
}

const PART& fields(const PART* part) {
    return *part;
}

PART& fields(PART* part) {
    return *part;
}


void require(bool condition, int line, const char* file, const char* expression) {
    if (!condition) {
        ::dk::Debug_Assert(
            line, file, expression);
    }
}

template <typename... Args>
void log(int level, int line, const char* file, const char* format, Args... args) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(level, format, args...);
}


bool self_destructs(const WEAPON_TYPE* type) {
    return type->self_destruct != 0;
}

WEAPON_TYPE* first_usable_weapon(const PART* part, TARGET* target) {
    for (int i = 0; i < fields(part->type).weapon_count; ++i) {
        auto* weapon = fields(part->type).weapons[i].type;
        if (std::bit_cast<int>(fields(part).ammo[i].remaining) > 0 && Weapon_CanShoot(weapon, target)) {
            return weapon;
        }
    }
    return nullptr;
}

int display_team(const PART* part) {
    require(part != nullptr, 0x11E, original_data::str_005E3F58, original_data::str_005E3F54);
    require(part->element != nullptr, 0x11F, original_data::str_005E3F88, original_data::str_005E3F7C);
    return Sortdisp_GetTeam(part->element);
}

int display_frame(const PART* part) {
    require(part != nullptr, 0x104, original_data::str_005E3EA0, original_data::str_005E3E9C);
    require(part->sprite != nullptr, 0x105, original_data::str_005E3ED4, original_data::str_005E3EC4);
    const int frame = fields(part).frame_fixed >> 16;
    const int frames = Sprite_Frames(part->sprite);
    return (std::min)((std::max)(frame, 0), frames - 1);
}

int display_orientation(const PART* part) {
    require(part != nullptr, 0x114, original_data::str_005E3EFC, original_data::str_005E3EF8);
    require(part->sprite != nullptr, 0x115, original_data::str_005E3F30, original_data::str_005E3F20);
    const int rotations = Sprite_Rotations(part->sprite);
    return Geom_OrientationScale(fields(part).angle, rotations);
}

SPRITE* display_sprite(const PART* part) {
    require(part != nullptr, 0x149, original_data::str_005E4004, original_data::str_005E4000);
    return part->sprite;
}

void set_remap(PART* part, unsigned remap) {
    require(part != nullptr, 0x169, original_data::str_005E4084, original_data::str_005E4080);
    require(part->element != nullptr, 0x16A, original_data::str_005E40B4, original_data::str_005E40A8);
    Sortdisp_UpdateTeam(part->element, remap);
}

void update_rotation(PART* part) {
    require(part != nullptr, 0x192, original_data::str_005E415C, original_data::str_005E4158);
    const int orientation = display_orientation(part);
    Sortdisp_UpdateOrientation(part->element, orientation);
}

void flush_pool() {
    while (part_free()) {
        auto* next = part_free()->next;
        ::dk::Debug_ReleaseFree(reinterpret_cast<void**>(&part_free()));
        part_free() = next;
        --part_allocated_count();
    }
}

void reset_parts() {
    for (int i = 0; i < part_type_count(); ++i) {
        auto& type = part_types()[i];
        Sprite_Free(type.sprite);
        Healthexpl_FreeList(&fields(&type).health_explosions);
    }
    part_type_count() = 0;
    flush_pool();
}

unsigned clamp_relative(unsigned relative, unsigned limit) {
    constexpr unsigned mask = 0xFFFFFF;
    const unsigned negative = (0U - limit) & mask;
    return relative >= 0x800000 ? (std::max)(relative, negative) : (std::min)(relative, limit);
}

void rotate_by(PART* part, unsigned delta) {
    constexpr unsigned turn_mask = 0xFFFFFF;
    if (!delta) return;
    for (; part; part = part->next) {
        auto& view = fields(part);
        unsigned angle = view.angle + delta;
        if (auto* previous = part->previous) {
            const unsigned limit = fields(part->type).rotation_limit & turn_mask;
            const unsigned parent_angle = fields(previous).angle;
            unsigned relative = (angle - parent_angle) & turn_mask;
            relative = limit ? clamp_relative(relative, limit) : 0;
            angle = (parent_angle + relative) & turn_mask;
            view.relative_angle = relative;
            delta = (angle - view.angle) & turn_mask;
        }
        view.angle = angle & turn_mask;
        view.rotation_time = timer_cycles();
        update_rotation(part);
    }
}

void update_display_all(PART* part) {
    require(part != nullptr, 0x1AB, original_data::str_005E41DC, original_data::str_005E41D8);
    int xy[2]{};
    Parts_GetDisplayPos(part, xy);
    Sortdisp_UpdateXY(part->element, xy[0], xy[1]);
    const int frame = display_frame(part);
    Sortdisp_UpdateFrame(part->element, frame);
    const int orientation = display_orientation(part);
    Sortdisp_UpdateOrientation(part->element, orientation);
    auto* sprite = display_sprite(part);
    Sortdisp_UpdateSprite(part->element, sprite);
}

void copy_display_info(PART& part, const PartDisplayInfo& info) {
    part.sprite = info.sprite;
    part.base_animation = info.base_animation;
    part.stop_animation = info.stop_animation;
    part.firing_animation = info.firing_animation;
}

PartDisplayInfo type_display_info(const PART_TYPE& type) {
    const auto& view = fields(&type);
    return {view.sprite, view.base_animation, view.stop_animation, view.firing_animation};
}

void set_display_info(PART* part, const PartDisplayInfo& info) {
    require(part != nullptr, 0x1B7, original_data::str_005E4204, original_data::str_005E4200);
    copy_display_info(*part, info);
    fields(part).restored_display = 0;
    Parts_StopAnimation(part);
    update_display_all(part);
}

int fixed_frame(int frame) {
    return std::bit_cast<int>(static_cast<unsigned>(frame) << 16);
}

PartState& fire_state(PART* part) {
    return part->active;
}

void advance_order(PART* part) {
    auto& view = fields(part);
    view.active = view.pending;
    view.pending.mode = 0;
    view.scan_countdown = 0;
}

unsigned firing_angle(PART* part, PartState& fire) {
    require(fire.mode == 2, 0x4C0, original_data::str_005E4700, original_data::str_005E46E4);
    require(part->owner != nullptr, 0x4C1, original_data::str_005E472C, original_data::str_005E4724);
    const int x = part->owner->pixel_x, y = part->owner->pixel_y;
    TARGET_POSITION position{};
    Target_GetPosition(&fire.target, &position);
    if (position.x == x && position.y == y) return 0;
    const auto difference = [](int a, int b) {
        return static_cast<float>(std::bit_cast<int>(static_cast<unsigned>(a) - static_cast<unsigned>(b)));
    };
    const VECTOR2 direction{difference(position.x, x), difference(position.y, y)};
    return Geom_VectorToAngle(&direction);
}

bool animation_done(const PART& view) {
    return view.animation_mode == 1 || view.animation_mode == 0 || view.stop_animation == view.animation;
}

void clear_health_explosions(PART* part) {
    auto* ref = &fields(part).explosion;
    if (Expl_ValidExpl(ref) && ref->pointer->attached) Expl_TerminateExpl(ref);
}

void order_fire(PART* part, TARGET* target, int once, int log_line, const char* file,
    const char* format) {
    auto& view = fields(part);
    switch (view.active.mode) {
    case 0:
    case 4:
        Parts_SetupFireState(&view.active, part, target, once);
        view.pending.mode = 0;
        break;
    case 1:
    case 2:
    case 3:
        Parts_SetupFireState(&view.pending, part, target, once);
        break;
    default:
        log(1, log_line, file, format);
        break;
    }
}

} // namespace

PART_TYPE* Parts_NewPartType() {
    if (part_type_count() >= 600) {
        log(4, 0x39, original_data::str_005E3C14, original_data::str_005E3C38);
        return nullptr;
    }
    auto* type = &part_types()[part_type_count()++];
    *type = {};
    auto& view = fields(type);
    view.stop_animation = -1;
    view.firing_animation = 1;
    for (auto& weapon : view.weapons) weapon.animation = 1;
    view.rotation_speed = 0x1000000;
    view.rotation_limit = 0x800000;
    return type;
}

int Parts_IsValidType(const PART_TYPE* type) {
    require(type != nullptr, 0x5D, original_data::str_005E3C60, original_data::str_005E3C5C);
    const auto& view = fields(type);
    if (!view.name[0]) {
        log(1, 0x61, original_data::str_005E3C84, original_data::str_005E3CA8);
        return 0;
    }
    if (!type->sprite) {
        log(1, 0x67, original_data::str_005E3CC4, original_data::str_005E3CE8);
        return 0;
    }
    if (view.weapon_count < 0 || view.weapon_count > 4) {
        log(1, 0x6D, original_data::str_005E3D00, original_data::str_005E3D24, view.weapon_count);
        return 0;
    }
    for (int i = 0; i < view.weapon_count; ++i) {
        if (!view.weapons[i].type) {
            log(1, 0x75, original_data::str_005E3D44, original_data::str_005E3D68, i);
            return 0;
        }
        if (view.weapons[i].fire_frame < 0) {
            log(1, 0x7B, original_data::str_005E3D8C, original_data::str_005E3DB0, view.weapons[i].fire_frame, i);
            return 0;
        }
    }
    const int limit = std::bit_cast<int>(view.rotation_limit);
    if (limit < 0) {
        log(1, 0x82, original_data::str_005E3DD0, original_data::str_005E3DF4, limit);
        return 0;
    }
    if (view.scan_delay < 0) {
        log(1, 0x88, original_data::str_005E3E10, original_data::str_005E3E34, view.scan_delay);
        return 0;
    }
    return 1;
}

int Parts_CanTypeSelfDestruct(const PART_TYPE* type) {
    const auto& view = fields(type);
    for (int i = 0; i < view.weapon_count; ++i) {
        if (self_destructs(view.weapons[i].type)) return 1;
    }
    return 0;
}

int Parts_CanTypeHeal(const PART_TYPE* type) {
    const auto& view = fields(type);
    for (int i = 0; i < view.weapon_count; ++i) {
        const auto* weapon = view.weapons[i].type;
        if (weapon->alternate_damage < 0 || weapon->offense.base < 0) return 1;
    }
    return 0;
}

void Parts_FlushAvailList() {
    flush_pool();
}

int Parts_GetDisplayFrame(const PART* part) {
    return display_frame(part);
}

int Parts_GetDisplayOrientation(const PART* part) {
    return display_orientation(part);
}

int Parts_GetDisplayTeam(const PART* part) {
    return display_team(part);
}

void Parts_GetDisplayPos(const PART* part, int* xy) {
    require(part != nullptr, 0x129, original_data::str_005E3FB0, original_data::str_005E3FAC);
    require(part->owner != nullptr, 0x12A, original_data::str_005E3FDC, original_data::str_005E3FD4);
    xy[0] = part->owner->pixel_x;
    xy[1] = part->owner->pixel_y;
    for (auto* parent = part->owner->primary_part; parent && parent != part; parent = parent->next) {
        const auto* sprite = parent->sprite;
        const int frame = display_frame(parent);
        const int rotation = display_orientation(parent);
        SPRITE_HOTSPOT origin{}, joint{};
        Sprite_HotspotInfo(sprite, 0, frame, rotation, &origin);
        Sprite_HotspotInfo(sprite, 1, frame, rotation, &joint);
        xy[0] += joint.x - origin.x;
        xy[1] += joint.y - origin.y;
    }
}

SPRITE* Parts_GetDisplaySprite(const PART* part) {
    return display_sprite(part);
}

void Parts_DisplayShow(PART* part) {
    Sortdisp_TurnOn(part->element);
}

void Parts_DisplayHide(PART* part) {
    Sortdisp_TurnOff(part->element);
}

void Parts_DisplaySetRenderType(PART* part, unsigned type) {
    require(part != nullptr, 0x15D, original_data::str_005E402C, original_data::str_005E4028);
    require(part->element != nullptr, 0x15E, original_data::str_005E405C, original_data::str_005E4050);
    if (!skip_render_type()) Sortdisp_UpdateRenderType(part->element, type);
}

void Parts_DisplaySetRemap(PART* part, unsigned remap) {
    set_remap(part, remap);
}

void Parts_DisplaySetTeam(PART* part, int team) {
    set_remap(part, static_cast<unsigned>(teams()[team].colour));
}

void Parts_DisplaySetUnitLayer(UNIT* unit, unsigned layer) {
    require(unit != nullptr, 0x17B, original_data::str_005E40DC, original_data::str_005E40D8);
    for (auto* part = unit->primary_part; part; part = part->next) {
        Sortdisp_UpdateLayer(part->element, layer);
    }
}

void Parts_UpdateDisplayPos(PART* part) {
    require(part != nullptr, 0x188, original_data::str_005E4104, original_data::str_005E4100);
    require(part->element != nullptr, 0x189, original_data::str_005E4134, original_data::str_005E4128);
    int xy[2]{};
    Parts_GetDisplayPos(part, xy);
    Sortdisp_UpdateXY(part->element, xy[0], xy[1]);
}

void Parts_UpdateDisplayRotation(PART* part) {
    update_rotation(part);
}

void Parts_UpdateDisplayAll(PART* part) {
    update_display_all(part);
}

void Parts_SetDisplayInfo(PART* part, const PartDisplayInfo& info) {
    set_display_info(part, info);
}

void Parts_RestoreDisplayInfo(PART* part) {
    require(part != nullptr, 0x1C2, original_data::str_005E422C, original_data::str_005E4228);
    set_display_info(part, type_display_info(*part->type));
    fields(part).restored_display = 1;
}

PART* Parts_New(PART_TYPE* type, UNIT* owner, PART* previous, unsigned orientation, int team) {
    require(type != nullptr, 0x1FA, original_data::str_005E4280, original_data::str_005E4278);
    require(owner != nullptr, 0x1FB, original_data::str_005E42AC, original_data::str_005E42A4);
    auto* part = part_free();
    if (part) {
        part_free() = part->next;
    } else {
        part = static_cast<PART*>(dk_malloc(sizeof(PART)));
        if (!part) {
            error_file() = original_data::str_005E3E48;
            error_line() = 0xD9;
            ::dk::_error(3, original_data::str_005E3E6C);
        }
        ++part_allocated_count();
    }
    *part = {};
    part->type = type;
    part->id = Id_New();
    copy_display_info(*part, type_display_info(*type));
    auto& view = fields(part);
    view.restored_display = 1;
    const bool alternate = view.stop_animation != -1;
    SPRITE_SECTION section{};
    Sprite_SectionInfo(part->sprite, alternate ? view.stop_animation : view.base_animation, &section);
    view.animation = alternate ? view.stop_animation : view.base_animation;
    view.frame_fixed = fixed_frame(section.x);
    view.animation_rate = section.scale;
    view.animation_mode = alternate;
    view.angle = (orientation & 0xFFU) << 16;
    view.relative_angle = previous ? (view.angle - fields(previous).angle) & 0xFFFFFFU : 0;
    auto* related = previous ? previous->element : nullptr;
    require(part != nullptr, 0x114, original_data::str_005E3EFC, original_data::str_005E3EF8);
    require(part->sprite != nullptr, 0x115, original_data::str_005E3F30, original_data::str_005E3F20);
    const int frame = display_frame(part);
    auto* sprite = part->sprite;
    const unsigned layer = ::dk::Units_GetDisplayLayer(owner);
    const int x = owner->pixel_x, y = owner->pixel_y;
    const int rotation = Geom_OrientationScale(view.angle, Sprite_Rotations(sprite));
    part->element = Sortdisp_AddElement(sprite, related, teams()[team].colour,
        frame, rotation, x, y, layer, 0);
    const auto& type_view = fields(type);
    for (int i = 0; i < type_view.weapon_count; ++i) {
        view.ammo[i].remaining = (std::max)(1, type_view.weapons[i].type->ammo);
        view.ammo[i].field_04 = timer_cycles();
    }
    part->owner = owner;
    part->previous = previous;
    if (previous) previous->next = part;
    view.explosion_health = 100;
    view.explosion.pointer = nullptr;
    require(part != nullptr, 0x1D1, original_data::str_005E4254, original_data::str_005E4250);
    if (part->previous) {
        view.relative_angle = clamp_relative(view.relative_angle, type_view.rotation_limit & 0xFFFFFFU);
        view.angle = (fields(part->previous).angle + view.relative_angle) & 0xFFFFFFU;
    }
    return part;
}

void Parts_Delete(PART* part) {
    require(part != nullptr, 0x25B, original_data::str_005E42D4, original_data::str_005E42D0);
    if (part->element) {
        Sortdisp_DeleteElement(part->element);
        part->element = nullptr;
    }
    require(part != nullptr, 0xE5, original_data::str_005E3E78, original_data::str_005E3E74);
    part->id = -1;
    part->next = part_free();
    part_free() = part;
}

void Parts_Init() {
    reset_parts();
}

void Parts_Close() {
    reset_parts();
    if (part_allocated_count()) log(4, 0x27E, original_data::str_005E42F8, original_data::str_005E431C, part_allocated_count());
}

int Parts_CanAttackTarget(const PART* part, TARGET* target) {
    require(part != nullptr, 0x3F2, original_data::str_005E4410, original_data::str_005E440C);
    require(part->type != nullptr, 0x3F3, original_data::str_005E443C, original_data::str_005E4434);
    require(target != nullptr, 0x3F4, original_data::str_005E4468, original_data::str_005E4460);
    return Target_Valid(target) && first_usable_weapon(part, target);
}

int Parts_TargetInRange(const PART* part, TARGET* target, int allowance) {
    require(part != nullptr, 0x418, original_data::str_005E4490, original_data::str_005E448C);
    require(part->type != nullptr, 0x419, original_data::str_005E44BC, original_data::str_005E44B4);
    require(target != nullptr, 0x41A, original_data::str_005E44E8, original_data::str_005E44E0);
    if (!Target_Valid(target)) return 1;
    auto* weapon = first_usable_weapon(part, target);
    return weapon ? Weapon_TargetInRange(part->owner, weapon, target, allowance) : 5;
}

int Parts_WeaponRange(const PART* part, TARGET* target) {
    require(part != nullptr, 0x43E, original_data::str_005E4510, original_data::str_005E450C);
    require(part->type != nullptr, 0x43F, original_data::str_005E453C, original_data::str_005E4534);
    if (!Target_Valid(target)) return -1;
    const auto* weapon = first_usable_weapon(part, target);
    return weapon ? weapon->max_range : -1;
}

int Parts_CanTypeFireIndirect(const PART_TYPE* type) {
    require(type != nullptr, 0x45D, original_data::str_005E4568, original_data::str_005E4560);
    const auto& view = fields(type);
    for (int i = 0; i < view.weapon_count; ++i) {
        if (view.weapons[i].type->ignore_line_if_visible) return 1;
    }
    return 0;
}

void Parts_AddAmmo(PART* part, int percent) {
    require(part != nullptr, 0x5BA, original_data::str_005E4910, original_data::str_005E490C);
    require(part->type != nullptr, 0x5BB, original_data::str_005E493C, original_data::str_005E4934);
    auto& view = fields(part);
    const auto& type = fields(part->type);
    for (int i = type.weapon_count; i-- > 0;) {
        const unsigned maximum = static_cast<unsigned>(type.weapons[i].type->ammo);
        const int increase = (std::max)(1, std::bit_cast<int>(static_cast<unsigned>(percent) * maximum) / 100);
        const int updated = std::bit_cast<int>(view.ammo[i].remaining + static_cast<unsigned>(increase));
        view.ammo[i].remaining = (std::max)(0, (std::min)(updated, std::bit_cast<int>(maximum)));
    }
}

void Parts_OrderRotate(PART* part, unsigned orientation) {
    require(part != nullptr, 0x604, original_data::str_005E4990, original_data::str_005E498C);
    auto& view = fields(part);
    const unsigned angle = (orientation & 0xFFU) << 16;
    switch (view.active.mode) {
    case 0:
    case 1:
    case 3:
    case 4:
        view.active.mode = 1;
        view.active.target_angle = angle;
        view.pending.mode = 0;
        if (view.angle == angle) advance_order(part);
        break;
    case 2:
        view.pending.mode = 1;
        view.pending.target_angle = angle;
        break;
    default:
        log(1, 0x618, original_data::str_005E49B4, original_data::str_005E49D8);
        break;
    }
}

void Parts_OrderFire(PART* part, TARGET* target) {
    require(part != nullptr, 0x623, original_data::str_005E49EC, original_data::str_005E49E8);
    order_fire(part, target, 0, 0x634, original_data::str_005E4A10, original_data::str_005E4A34);
}

int Parts_SetupFireState(PartState* state, PART* part, TARGET* target, int once) {
    require(state != nullptr, 0x47C, original_data::str_005E4594, original_data::str_005E458C);
    require(part != nullptr, 0x47D, original_data::str_005E45C0, original_data::str_005E45B8);
    require(target != nullptr, 0x47E, original_data::str_005E45EC, original_data::str_005E45E4);
    const auto& type = fields(part->type);
    if (type.weapon_count <= 0) return 0;
    if (target->kind <= 0 || target->kind >= 4) {
        log(1, 0x489, original_data::str_005E4610, original_data::str_005E4634, target->kind);
        return 0;
    }
    if (!Target_Valid(target)) return 0;
    for (int i = 0; i < type.weapon_count; ++i) {
        auto* weapon = type.weapons[i].type;
        if (!Weapon_CanShoot(weapon, target) || Weapon_TargetInRange(part->owner, weapon, target, 0)) continue;
        auto* fire = state;
        fire->mode = 2;
        fire->target = *target;
        fire->weapon = i;
        fire->once = once;
        fire->tick = -1;
        return 1;
    }
    return 0;
}

void Parts_OrderFireOnce(PART* part, TARGET* target) {
    require(part != nullptr, 0x63F, original_data::str_005E4A48, original_data::str_005E4A44);
    order_fire(part, target, 1, 0x650, original_data::str_005E4A6C, original_data::str_005E4A90);
}

void Parts_OrderStop(PART* part) {
    require(part != nullptr, 0x657, original_data::str_005E4AA4, original_data::str_005E4AA0);
    auto& view = fields(part);
    switch (view.active.mode) {
    case 1:
    case 2:
    case 3:
        view.pending.mode = 4;
        break;
    case 0:
    case 4:
        break;
    default:
        log(1, 0x665, original_data::str_005E4AC8, original_data::str_005E4AEC);
        break;
    }
}

void Parts_OrderMoveAndRotate(PART* part, unsigned orientation) {
    require(part != nullptr, 0x670, original_data::str_005E4B00, original_data::str_005E4AFC);
    auto& view = fields(part);
    const unsigned angle = (orientation & 0xFFU) << 16;
    switch (view.active.mode) {
    case 0:
    case 1:
    case 3:
    case 4:
        view.active.mode = 3;
        view.pending.mode = 0;
        view.active.target_angle = angle;
        break;
    case 2:
        view.pending.mode = 3;
        view.pending.target_angle = angle;
        break;
    default:
        log(1, 0x680, original_data::str_005E4B24, original_data::str_005E4B48);
        break;
    }
}

void Parts_SetAnimation(PART* part, int animation, int rate, int mode) {
    require(part != nullptr, 0x693, original_data::str_005E4B5C, original_data::str_005E4B58);
    require(part->type != nullptr, 0x694, original_data::str_005E4B88, original_data::str_005E4B80);
    require(part->element != nullptr, 0x695, original_data::str_005E4BB8, original_data::str_005E4BAC);
    auto& view = fields(part);
    SPRITE_SECTION section{};
    Sprite_SectionInfo(part->sprite, animation, &section);
    if (mode == 0 || mode == 2 || (mode == 1 && view.animation != animation)) {
        view.frame_fixed = fixed_frame(section.x);
    } else if (mode == 3) {
        view.frame_fixed = fixed_frame(section.y);
    }
    view.animation = animation;
    view.animation_mode = mode;
    view.animation_rate = std::bit_cast<int>(
        static_cast<unsigned>(rate >> 8) * static_cast<unsigned>(section.scale >> 8));
    const int frame = display_frame(part);
    Sortdisp_UpdateFrame(part->element, frame);
}

void Parts_StopAnimation(PART* part) {
    require(part != nullptr, 0x6BF, original_data::str_005E4BE0, original_data::str_005E4BDC);
    require(part->type != nullptr, 0x6C0, original_data::str_005E4C0C, original_data::str_005E4C04);
    const int animation = fields(part).stop_animation;
    Parts_SetAnimation(
        part, animation == -1 ? fields(part).base_animation : animation, 0x10000, animation != -1);
}

int Parts_AnimationDone(const PART* part) {
    const auto& view = fields(part);
    if (view.animation_mode == 1) return 2;
    return animation_done(view);
}

void Parts_Process(PART* part) {
    require(part != nullptr, 0x717, original_data::str_005E4CB8, original_data::str_005E4CB4);
    Parts_UpdateAnimation(part);
    auto& view = fields(part);
    switch (view.active.mode) {
    case 0:
        if (std::bit_cast<int>(--view.scan_countdown) <= 0) view.scan_countdown = fields(part->type).scan_delay;
        break;
    case 1:
    case 3:
        require(part->type != nullptr, 0x3BE, original_data::str_005E43E8, original_data::str_005E43E0);
        if ((view.active.mode == 1 && view.angle == view.active.target_angle && view.rotation_time < timer_cycles() - 1U)
            || view.pending.mode != 0) {
            if (view.active.mode == 1) Parts_StopAnimation(part);
            advance_order(part);
        } else {
            if (view.active.mode == 1) Parts_SetAnimation(part, view.base_animation, 0x10000, 1);
            Parts_RotateTowards(part, view.active.target_angle);
        }
        break;
    case 2:
        Parts_ProcessFiringState(part);
        break;
    case 4:
        advance_order(part);
        break;
    default:
        log(1, 0x733, original_data::str_005E4CDC, original_data::str_005E4D00);
        break;
    }
    require(part != nullptr, 0x19C, original_data::str_005E4184, original_data::str_005E4180);
    require(part->element != nullptr, 0x19D, original_data::str_005E41B4, original_data::str_005E41A8);
    const int frame = display_frame(part);
    int xy[2]{};
    Parts_GetDisplayPos(part, xy);
    Sortdisp_UpdateFrame(part->element, frame);
    Sortdisp_UpdateXY(part->element, xy[0], xy[1]);
}

int Parts_RotateTowards(PART* part, unsigned target) {
    require(part != nullptr, 0x326, original_data::str_005E433C, original_data::str_005E4338);
    require(part->type != nullptr, 0x327, original_data::str_005E4368, original_data::str_005E4360);
    constexpr unsigned mask = 0xFFFFFF, half = 0x800000;
    const auto positive = [=](unsigned difference) { return (difference & mask) < half; };
    const auto signed_angle = [=](unsigned angle) {
        return std::bit_cast<int>((angle & mask) >= half ? (angle & mask) - (mask + 1) : angle & mask);
    };
    const auto& view = fields(part);
    const auto& type = fields(part->type);
    const bool forward = positive(target - view.angle);
    unsigned speed = type.rotation_speed;
    // Advanced: in single player, hulls and infantry bodies (no parent part)
    // turn faster, so move orders do not wait for a slow turn on the spot.
    if (!part->previous && adv::SinglePlayer())
        speed = (std::min)(speed * adv::kTurnSpeedMultiplier, 0x7FFFFFu);
    unsigned angle = forward ? view.angle + speed : view.angle - speed;
    if (positive(target - angle) != forward) angle = target;
    if (auto* previous = part->previous) {
        const int relative = signed_angle(angle - fields(previous).angle);
        const unsigned limit = type.rotation_limit & mask;
        const bool too_low = relative < signed_angle(0U - limit);
        if (too_low || relative > static_cast<int>(limit)) {
            for (auto* ancestor = previous; ancestor; ancestor = ancestor->previous) {
                const auto& ancestor_view = fields(ancestor);
                const auto& ancestor_type = fields(ancestor->type);
                const unsigned current = ancestor_view.angle;
                unsigned next = too_low ? current - ancestor_type.rotation_speed : current + ancestor_type.rotation_speed;
                if (positive(target - next) == too_low) next = target;
                if (ancestor_view.active.mode != 0 || ancestor_view.pending.mode != 0) continue;
                if (ancestor->previous) {
                    const unsigned relative_limit = ancestor_type.rotation_limit & mask;
                    const unsigned candidate = (next - fields(ancestor->previous).angle) & mask;
                    if (ancestor_view.relative_angle == (relative_limit ? clamp_relative(candidate, relative_limit) : 0)) {
                        continue;
                    }
                }
                rotate_by(ancestor, next - current);
                break;
            }
        }
        angle = (fields(previous).angle + static_cast<unsigned>(relative)) & mask;
        if (positive(target - angle) != forward) angle = target;
    }
    const unsigned delta = angle - view.angle;
    rotate_by(part, delta);
    return std::bit_cast<int>(delta);
}

void Parts_RotateBy(PART* part, unsigned delta) {
    rotate_by(part, delta);
}

void Parts_ProcessFiringState(PART* part) {
    require(part != nullptr, 0x54E, original_data::str_005E48E8, original_data::str_005E48E4);
    auto& view = fields(part);
    auto& fire = fire_state(part);
    const int weapon_index = fire.weapon;
    auto& ammo = view.ammo[weapon_index];
    if (std::bit_cast<int>(ammo.remaining) <= 0) {
        advance_order(part);
        return;
    }
    if (Target_Valid(&fire.target)) {
        require(view.active.mode == 2, 0x4EA, original_data::str_005E47BC, original_data::str_005E47A0);
        const auto angle = firing_angle(part, fire);
        if (view.angle != angle) Parts_RotateTowards(part, angle);
    }
    const int tick = fire.tick;
    if (tick >= 0) {
        fire.tick = std::bit_cast<int>(static_cast<unsigned>(tick) + 1U);
        if (fields(part->type).weapons[weapon_index].fire_frame == tick) {
            require(view.active.mode == 2, 0x510, original_data::str_005E48C0, original_data::str_005E48A4);
            if (Target_Valid(&fire.target)) {
                auto* weapon = fields(part->type).weapons[weapon_index].type;
                if (!Weapon_CanShoot(weapon, &fire.target)) {
                    Target_Clear(&fire.target);
                } else {
                    PROJECTILE_ID id{};
                    if (Weapon_MakeProjectile(&id, weapon, &fire.target, part)) {
                        weapon = fields(part->type).weapons[weapon_index].type;
                        if (weapon->ammo > 0) --ammo.remaining;
                        if (!ammo.remaining && (part->owner->type->flags & 0x400000U)) {
                            part->owner->flags |= 0x20U;
                            const auto reload = part->owner->type->weapon_charge_time;
                            part->owner->health_state[2] = reload;
                        }
                        if (auto* building = BuildId_Ptr(&part->owner->service_building)) {
                            const int efficiency = (std::max)(1,
                                ::dk::Build_EfficiencyPercentage(building));
                            weapon = fields(part->type).weapons[weapon_index].type;
                            const int delay = std::bit_cast<int>(static_cast<unsigned>(weapon->reload_time) * 100U);
                            ammo.field_04 = timer_cycles() + static_cast<unsigned>(delay / efficiency);
                        } else {
                            ammo.field_04 = static_cast<unsigned>(weapon->reload_time) + timer_cycles();
                        }
                    }
                }
            }
            if (fire.once) Target_Clear(&fire.target);
        }
        if (fields(part->type).weapons[weapon_index].fire_frame < fire.tick && animation_done(view)) fire.tick = -1;
        return;
    }
    if (view.pending.mode != 0 || !Target_Valid(&fire.target)) {
        advance_order(part);
        return;
    }
    if (ammo.field_04 > timer_cycles()) return;
    if (view.angle != firing_angle(part, fire)) return;
    require(part->type != nullptr, 0x4FE, original_data::str_005E4810, original_data::str_005E4808);
    require(weapon_index >= 0 && weapon_index < fields(part->type).weapon_count,
        0x4FF, original_data::str_005E4858, original_data::str_005E4834);
    auto* weapon = fields(part->type).weapons[weapon_index].type;
    if (Weapon_TargetInRange(part->owner, weapon, &fire.target, 0)) {
        advance_order(part);
        return;
    }
    const int animation = view.restored_display ?
        fields(part->type).weapons[weapon_index].animation : view.firing_animation;
    Parts_SetAnimation(part, animation, 0x10000, 2);
    fire.tick = 0;
}

void Parts_UpdateAnimation(PART* part) {
    require(part != nullptr, 0x6D1, original_data::str_005E4C34, original_data::str_005E4C30);
    require(part->type != nullptr, 0x6D2, original_data::str_005E4C60, original_data::str_005E4C58);
    require(part->element != nullptr, 0x6D3, original_data::str_005E4C90, original_data::str_005E4C84);
    auto& view = fields(part);
    SPRITE_SECTION section{};
    Sprite_SectionInfo(part->sprite, view.animation, &section);
    if (view.animation_mode == 1 || view.animation_mode == 2) {
        view.frame_fixed = std::bit_cast<int>(static_cast<unsigned>(view.frame_fixed) +
            static_cast<unsigned>(view.animation_rate));
        const int end = fixed_frame(section.y + 1);
        if (view.frame_fixed >= end) {
            if (view.animation_mode == 2) {
                Parts_StopAnimation(part);
                return;
            }
            view.frame_fixed = std::bit_cast<int>(static_cast<unsigned>(view.frame_fixed) +
                static_cast<unsigned>(fixed_frame(section.x - section.y - 1)));
            if (view.frame_fixed >= end) view.frame_fixed = fixed_frame(section.x);
        }
    } else if (view.animation_mode == 3) {
        view.frame_fixed = std::bit_cast<int>(static_cast<unsigned>(view.frame_fixed) -
            static_cast<unsigned>(view.animation_rate));
        if (view.frame_fixed < fixed_frame(section.x)) {
            Parts_StopAnimation(part);
            return;
        }
    }
    const int frame = display_frame(part);
    Sortdisp_UpdateFrame(part->element, frame);
}

void Parts_SetOrientation(PART* part, unsigned orientation) {
    rotate_by(part, (orientation << 16) - fields(part).angle);
    auto& view = fields(part);
    if (view.active.mode == 1 || view.active.mode == 3) view.active.target_angle = view.angle;
}

void Parts_ClearHealthExplosions(PART* part) {
    clear_health_explosions(part);
}

void Parts_TriggerHealthExplosions(PART* part, int previous, int current) {
    auto& view = fields(part);
    if (view.explosion_health < current) clear_health_explosions(part);
    for (auto* node = Healthexpl_FindFirstCrossing(previous, current, fields(part->type).health_explosions);
         node; node = Healthexpl_FindNextCrossing(previous, current, node)) {
        clear_health_explosions(part);
        int xy[2]{};
        Parts_GetDisplayPos(part, xy);
        auto* attached = static_cast<unsigned>(node->flags) >= 1U ? part : nullptr;
        auto* sprite = display_sprite(part);
        require(part != nullptr, 0x11E, original_data::str_005E3F58, original_data::str_005E3F54);
        require(part->element != nullptr, 0x11F, original_data::str_005E3F88, original_data::str_005E3F7C);
        require(part != nullptr, 0x114, original_data::str_005E3EFC, original_data::str_005E3EF8);
        require(part->sprite != nullptr, 0x115, original_data::str_005E3F30, original_data::str_005E3F20);
        const int frame = display_frame(part);
        const int rotations = Sprite_Rotations(sprite);
        const int orientation = Geom_OrientationScale(view.angle, rotations);
        const int team = Sortdisp_GetTeam(part->element);
        Expl_MakeExplosion(&view.explosion, node->type, attached, team, frame, orientation, xy[0], xy[1], sprite);
        view.explosion_health = current;
    }
}

int Parts_AvailablePart(const PART* part) {
    return part->active.mode == 0 && part->pending.mode == 0;
}

int Parts_RotationDone(const PART* part) {
    const auto& view = fields(part);
    return (view.active.mode != 1 && view.active.mode != 3) || view.angle == view.active.target_angle;
}

int Parts_AmmoMax(const PART* part) {
    require(part != nullptr, 0x7B4, original_data::str_005E4D14, original_data::str_005E4D10);
    require(part->type != nullptr, 0x7B5, original_data::str_005E4D40, original_data::str_005E4D38);
    const auto& type = fields(part->type);
    unsigned sum = 0;
    for (int i = 0; i < type.weapon_count; ++i) {
        sum += static_cast<unsigned>(type.weapons[i].type->ammo);
    }
    return std::bit_cast<int>(sum);
}

int Parts_AmmoLeft(const PART* part) {
    require(part != nullptr, 0x7C6, original_data::str_005E4D68, original_data::str_005E4D64);
    require(part->type != nullptr, 0x7C7, original_data::str_005E4D94, original_data::str_005E4D8C);
    unsigned sum = 0;
    for (int i = 0; i < fields(part->type).weapon_count; ++i) {
        sum += fields(part).ammo[i].remaining;
    }
    return std::bit_cast<int>(sum);
}

int Parts_RotatingIsLarks(const PART* part) {
    require(part != nullptr, 0x7D4, original_data::str_005E4DBC, original_data::str_005E4DB8);
    const auto& view = fields(part);
    return view.active.mode == 3 && view.angle == view.active.target_angle;
}

int Parts_SelfDestruct(PART* part) {
    require(part != nullptr, 0x7E2, original_data::str_005E4DE4, original_data::str_005E4DE0);
    require(part->type != nullptr, 0x7E3, original_data::str_005E4E10, original_data::str_005E4E08);
    const auto& type = fields(part->type);
    for (int i = 0; i < type.weapon_count; ++i) {
        auto* weapon = type.weapons[i].type;
        if (!self_destructs(weapon)) continue;
        TARGET target{};
        PROJECTILE_ID id{};
        Target_Setup(&target, 2, part->owner, nullptr, -1, -1);
        Weapon_MakeProjectile(&id, type.weapons[i].type, &target, part);
        return 1;
    }
    return 0;
}

void Parts_ReloadPartSprites(void (* progress)(const char*)) {
    for (int i = 0; i < part_type_count(); ++i) {
        ::dk::Textfile_ReloadSprite(reinterpret_cast<dk::TextfileSprite*>(part_types()[i].sprite));
        if (progress) progress(original_data::str_005E4E34);
    }
}

void Save_GetParts() {
    auto save = &::dk::Save_Block_;
    save(1, &part_allocated_count(), 3, 4);
    save(1, &part_type_count(), 3, 4);
    for (int i = 0; i < part_type_count(); ++i) {
        save(3, &part_types()[i], 0x17, sizeof(PART_TYPE));
    }
}

int Parts_PartTypeCount() {
    return part_type_count();
}

} // namespace dk
