#include "build.h"
#include "adv_gameplay.h"
#include "dk_data.h"
#include "ai.h"
#include "ai_team.h"
#include "ap.h"
#include "debug.h"
#include "effects.h"
#include "error.h"
#include "igievnt.h"
#include "linklist.h"
#include "orders.h"
#include "pathsrch.h"
#include "prereq.h"
#include "save.h"
#include "saveget.h"
#include "tactics.h"
#include "tlog.h"
#include "unitact.h"
#include "unitid.h"
#include "unitmisc.h"
#include "unitmove.h"

#include "buildid.h"
#include "dk_globals.h"
#include "expl.h"
#include "fog.h"
#include "gamemsg.h"
#include "hlthexpl.h"
#include "id.h"
#include "iterate.h"
#include "key.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "ovl.h"
#include "seemap.h"
#include "sortdisp.h"
#include "sound.h"
#include "sprite.h"
#include "team.h"
#include "unitinit.h"
#include "unitlist.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <initializer_list>

namespace dk {
namespace {

inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }
inline int& local_team() noexcept { return ::dk::g_viewing_team; }
inline auto& health_warning() noexcept { return ::dk::health_thresholds[1]; }
inline auto& health_critical() noexcept { return ::dk::health_thresholds[0]; }
inline int& view_tile_x() noexcept { return ::dk::view_tile_coordinates.x; }
inline int& view_tile_y() noexcept { return ::dk::view_tile_coordinates.y; }
int build_state_storage{};
inline auto& build_state() noexcept { return build_state_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
BUILD_ID& business_cursor() noexcept {
    static BUILD_ID value{nullptr, original_data::business_cursor_initial[1]};
    return value;
}
#else
BUILD_ID business_cursor_storage{nullptr, original_data::business_cursor_initial[1]};
BUILD_ID& business_cursor() noexcept { return business_cursor_storage; }
#endif
int& rearm_step() noexcept { return g_rearm_step; }
int& healing_step() noexcept { return g_healing_step; }
int& healing_cost() noexcept { return g_healing_cost; }
int& repair_cost() noexcept { return g_repair_cost; }
inline auto& ap_active() noexcept { return ::dk::primary_production_queue; }
inline auto& grid_rows() noexcept { return ::dk::g_mapgrid_rows; }
inline auto& grid_width() noexcept { return ::dk::g_mapgrid_width; }
inline auto& grid_height() noexcept { return ::dk::g_mapgrid_height; }
inline auto& grid_extents() noexcept { return ::dk::g_mapgrid_extents; }
inline auto& sold_resource_message() noexcept { return ::dk::game_message_slots[0]; }
inline auto& spy_notice() noexcept { return ::dk::game_message_slots[67]; }
inline auto& enemy_spy_notice() noexcept { return ::dk::game_message_slots[68]; }
inline auto& own_spy_notice() noexcept { return ::dk::game_message_slots[69]; }
inline auto& teleport_notice() noexcept { return ::dk::game_message_slots[12]; }
inline auto& sell_notice() noexcept { return ::dk::game_message_slots[13]; }
inline auto& unit_complete_special() noexcept { return ::dk::game_message_slots[5]; }
inline auto& unit_complete_default() noexcept { return ::dk::game_message_slots[6]; }
inline auto& building_complete_notice() noexcept { return ::dk::game_message_slots[1]; }
inline auto& building_unlock_notice() noexcept { return ::dk::game_message_slots[2]; }
inline auto& unit_unlock_notice() noexcept { return ::dk::game_message_slots[3]; }
inline auto& upgrade_unlock_notice() noexcept { return ::dk::game_message_slots[4]; }
inline auto& building_destroyed_notice() noexcept { return ::dk::game_message_slots[11]; }
inline auto& packing_complete_notice() noexcept { return ::dk::game_message_slots[7]; }
inline auto& unpacking_complete_notice() noexcept { return ::dk::game_message_slots[8]; }
inline auto& power_down_notice() noexcept { return ::dk::game_message_slots[9]; }
inline auto& power_up_notice() noexcept { return ::dk::game_message_slots[10]; }
MINI_BUILDING* mini_head_storage{};
inline auto& mini_head() noexcept { return mini_head_storage; }
MINI_BUILDING* mini_free_storage{};
inline auto& mini_free() noexcept { return mini_free_storage; }
int unit_build_times_storage[200]{};
inline auto& unit_build_times() noexcept { return unit_build_times_storage; }
auto& task_flags() noexcept { return building_category_actions; }

using QueueEntry = BuildingQueueEntry;
using UnitQueue = BuildingUnitQueue;
using ResourceType = BUILDING_TYPE::Resource;


MINI_BUILDING& fields(MINI_BUILDING* node) {
    return *node;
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

template <typename... Args>
void build_error(int level, int line, const char* file, const char* format, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(level, format, args...);
}

void alloc_error(int line, const char* file, const char* format) {
    build_error(3, line, file, format);
}

int add(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) + static_cast<unsigned>(right));
}

constexpr int subtract(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) - static_cast<unsigned>(right));
}

constexpr int multiply(int left, int right) {
    return std::bit_cast<int>(static_cast<unsigned>(left) * static_cast<unsigned>(right));
}

constexpr int sale_revenue(const ResourceType& resource, int stored) {
    const auto gross = multiply(resource.sale_price, stored) / 100;
    const auto fee = stored == resource.capacity ? 0 : resource.sale_cost;
    return fee >= gross ? 0 : subtract(gross, fee);
}

static_assert([] {
    ResourceType resource{};
    resource.capacity = 100;
    resource.sale_price = 150;
    resource.sale_cost = 5;
    return sale_revenue(resource, 100) == 150 && sale_revenue(resource, 50) == 70;
}());

int abs_word(int value) { return value < 0 ? subtract(0, value) : value; }

int signed_bits(unsigned value, unsigned width) {
    const unsigned sign = 1U << (width - 1);
    return std::bit_cast<int>(((value & (2U * sign - 1U)) ^ sign) - sign);
}

int width(const BUILDING_TYPE* type) { return signed_bits(type->placement >> 16, 4); }
int height(const BUILDING_TYPE* type) { return signed_bits(type->placement >> 20, 4); }
int bay_x(const BUILDING* building) { return signed_bits(building->type->bay, 4); }
int bay_y(const BUILDING* building) { return signed_bits(building->type->bay >> 4, 4); }

int health_level(const BUILDING* building) {
    const int hp = building->type->max_hp;
    if (hp <= 0 || multiply(hp, health_warning()) / 100 < building->hp) return 0;
    return 1 + (multiply(hp, health_critical()) / 100 >= building->hp);
}

bool available(const BUILDING* building) {
    require(building != nullptr, 0x206, original_data::str_005FAA34, original_data::str_005FAA30);
    return building->category == 0;
}

int remap(int team) { return teams()[team].colour; }

auto& team_resources(int team) {
    return teams()[team].resources;
}

auto& collected(int team) {
    return teams()[team].resources_collected;
}

auto& resources(BUILDING_TYPE* type) {
    return type->resources;
}

void recalc_efficiency(int team) {
    for (auto* building = teams()[team].building_head; building; building = building->team_next) {
        building->health_flags = ~0U;
    }
}

void update_supply(int team, int resource, int delta) {
    auto& totals = team_resources(team)[resource];
    totals.supply = add(totals.supply, delta);
    totals.efficiency = totals.usage == 0 ? 0 :
        totals.usage <= totals.supply ? 100 : multiply(totals.supply, 100) / totals.usage;
    recalc_efficiency(team);
}

void update_usage(int team, int resource, int delta) {
    auto& totals = team_resources(team)[resource];
    totals.usage = add(totals.usage, delta);
    totals.efficiency = totals.usage == 0 ? 0 :
        totals.usage <= totals.supply ? 100 : multiply(totals.supply, 100) / totals.usage;
    recalc_efficiency(team);
    if (totals.usage < 0) log(1, 0x406, original_data::str_005FAC68, original_data::str_005FAC8C, team, resource, delta, totals.usage);
}

void change_stored(BUILDING* building, int resource, int delta, int track) {
    auto& stored = building->resources[resource].stored;
    if (delta < 0) {
        if (subtract(0, delta) > stored) delta = subtract(0, stored);
        require(delta <= 0, 0x412, original_data::str_005FACB0, original_data::str_005FACA4);
    } else {
        const int capacity = resources(building->type)[resource].capacity;
        if (add(stored, delta) > capacity) delta = subtract(capacity, stored);
        require(delta >= 0, 0x418, original_data::str_005FACE0, original_data::str_005FACD4);
    }
    if (track) collected(building->team)[resource] = add(collected(building->team)[resource], delta);
    stored = add(stored, delta);
    require(stored >= 0, 0x422, original_data::str_005FAD20, original_data::str_005FAD04);
    const auto& type = resources(building->type)[resource];
    require(stored <= type.capacity, 0x423, original_data::str_005FAD84, original_data::str_005FAD44);
    if (type.supplied != -1) {
        update_supply(building->team, type.supplied, multiply(type.supply_scale, delta) / 100);
    }
}

int play_animation(BUILDING* building, int action, int mode) {
    require(building != nullptr, 0x212, original_data::str_005FAA5C, original_data::str_005FAA58);
    require(action >= 0, 0x213, original_data::str_005FAA8C, original_data::str_005FAA80);
    require(action < 8, 0x214, original_data::str_005FAAC8, original_data::str_005FAAB0);
    if (std::bit_cast<int>(building->production_words[0]) == action) return 1;
    const auto frame = building->type->action_frames[action];
    auto* overlay = building->action_overlay;
    if (frame == -1) {
        if (overlay) {
            Ovl_Delete(overlay);
            building->action_overlay = nullptr;
        }
        building->production_words[0] = ~0U;
        return 0;
    }
    building->production_words[0] = static_cast<unsigned>(action);
    if (!overlay) {
        const unsigned extent = building->type->sprite_extent;
        overlay = Ovl_New(-1, -1, remap(building->team), 4, building->type->action_sprite,
            signed_bits(extent, 12), signed_bits(extent >> 12, 12), building->tile_x, building->tile_y);
        building->action_overlay = overlay;
    }
    Ovl_PlayAnimation(overlay, frame, mode);
    return 1;
}

void free_type(BUILDING_TYPE* type) {
    require(type != nullptr, 0xCF, original_data::str_005FA99C, original_data::str_005FA998);
    for (auto*& sprite : type->overlay_sprites) {
        if (sprite) Sprite_Free(sprite);
        sprite = nullptr;
    }
    if (type->damaged_sprite) Sprite_Free(type->damaged_sprite);
    type->damaged_sprite = type->action_sprite = nullptr;
    Healthexpl_FreeList(&type->health_explosions);
}

BUILDING_TYPE* find_type(const char* name, bool name_first) {
    const auto compare = &::_stricmp;
    for (int i = 0; i < native_building_type_count(); ++i) {
        auto* type = &native_building_types()[i];
        const auto* symbol = type->name;
        if ((name_first ? compare(name, symbol) : compare(symbol, name)) == 0) return type;
    }
    return nullptr;
}

void free_pool() {
    while (building_free()) {
        auto* next = building_free()->next;
        ::dk::Debug_ReleaseFree(reinterpret_cast<void**>(&building_free()));
        building_free() = next;
        --building_allocated_count();
    }
}

void restore_empty_building_lists() {
    for (auto* building = building_head(); building;) {
        auto* next = building->next;
        Build_ActuallyDelete(building, 1);
        building = next;
    }
    free_pool();
    building_head() = nullptr;
    native_building_count() = 0;
}

void free_mini_chain(MINI_BUILDING*& head) {
    for (auto* node = head; node;) {
        auto* next = fields(node).next;
        void* allocation = node;
        dk_free(&allocation);
        node = next;
    }
    head = nullptr;
}

void recycle_mini(MINI_BUILDING* node) {
    auto& view = fields(node);
    if (view.previous) fields(view.previous).next = view.next;
    else mini_head() = view.next;
    if (view.next) fields(view.next).previous = view.previous;
    Mapgrid_RemoveMiniBuilding(node);
    view.previous = nullptr;
    view.next = mini_free();
    if (view.next) fields(view.next).previous = node;
    mini_free() = node;
}

BUILDING* building_at_tile(int x, int y, bool solid) {
    BUILDING* result = nullptr;
    if (x < 0 || x >= map_width() || y < 0 || y >= map_height()) return nullptr;
    const auto height_flags = Line_GetElement(x, y, solid ? original_data::str_005FAFAC : original_data::str_005FAF88,
        solid ? 0x742 : 0x726)->height_word & 0x3E0;
    if (solid ? height_flags != 0x60 : height_flags == 0x3E0) return nullptr;
    Mapgrid_IterateBuildingsInTileRect(Build_SetBuildingPtr, &result, x, y, x + 1, y + 1);
    return result;
}

bool prereqs_for_upgrade(const BUILDING* building) {
    if (!building) return false;
    const auto* type = building->type->upgrade;
    if (!type) return false;
    const auto prereqs = &::dk::PREREQ_HavePrereqs;
    const auto plans = &::dk::PREREQ_HavePlans;
    return prereqs(type->prerequisite_id, static_cast<std::uint8_t>(building->team)) &&
        plans(building->type->upgrade->prerequisite_id, static_cast<std::uint8_t>(building->team));
}

int can_upgrade(const BUILDING* building) {
    if (!building || !building->type->upgrade) return 1;
    if (!prereqs_for_upgrade(building)) return 4;
    const int credits = teams()[building->team].credits;
    if (credits < building->type->upgrade->cost) return 3;
    return available(building) ? 0 : 2;
}

UNIT_LIST* held(BUILDING* building) { return &building->held_units; }

UNIT* unit_ptr(UNIT_ID* id) {
    return ::dk::UnitId_Ptr(id);
}

bool eject_held(BUILDING* building, UNIT* unit, int x, int y) {
    if (!unit) return false;
    int target_x{}, target_y{};
    if (!::dk::Units_ClosestLocation(
        unit, x, y, &target_x, &target_y, 3)) return false;
    Units_ListDelete(held(building), unit->id);
    Units_SetUnitPosition(unit, target_x, target_y);
    Units_AddToMap(unit);
    return true;
}

void update_team_totals(int team, const BUILDING_TYPE* type, int direction) {
    auto* owner = &teams()[team];
    const int first = add(owner->command_point_supply, multiply(direction, type->command_point_supply));
    const int second = add(owner->command_point_capacity, multiply(direction, type->command_point_capacity));
    owner->command_point_supply = first;
    owner->command_point_capacity = second;
    owner->command_point_percent = second ? multiply(first, 100) / second : 0;
}

void update_render(BUILDING* building, bool occupants) {
    if (Team_AgreedRelation(building->team, local_team(), 4) &&
        building->category >= 9 && building->category <= 10) {
        Build_SetRenderType(building, 1, 10);
    } else {
        Build_SetRenderType(building, 0, remap(building->team));
    }
    if (!occupants) return;
    const auto update_unit = &::dk::Units_UpdateRenderInfo;
    for (auto& id : building->occupants) {
        if (auto* unit = unit_ptr(&id)) update_unit(unit);
    }
    if (auto* unit = unit_ptr(&building->service_unit)) update_unit(unit);
}

UnitQueue* unit_queue(const BUILDING* building) { return building->waiting_units; }

QueueEntry* queue_entry(UnitQueue* queue, int index) {
    return static_cast<QueueEntry*>(::dk::C_Linked_List_Return_Data_By_Number(
        &queue->overflow, index));
}

void remove_queue_entry(UnitQueue* queue, QueueEntry* entry) {
    ::dk::C_Linked_List_Remove_Data(&queue->overflow, entry);
}

void move_queued_unit(UNIT* unit, int x, int y) {
    const int group = ::dk::Units_AllocGroupId();
    ::dk::Units_OrderMove(unit, x, y, group);
}

void order_queued_unit(BUILDING* building, UNIT* unit, int slot) {
    int x{}, y{};
    Build_UnitQueueGetLocation(building, slot, &x, &y);
    move_queued_unit(unit, x, y);
}

void add_queue_overflow(UnitQueue* queue, UNIT* unit) {
    auto* entry = static_cast<QueueEntry*>(dk_malloc(sizeof(QueueEntry)));
    entry->previous_order = unit->current_order.kind;
    ::dk::UnitId_Setup(&entry->id, unit);
    ::dk::C_Linked_List_Add_Data(&queue->overflow, entry);
}

BUILDING* find_service(int team, std::uint8_t air, int x, int y, bool rearm) {
    BUILDING* best = nullptr;
    int best_queue = 0x7FFFFFFF;
    int best_distance = 0x7FFFFFFF;
    int distance{};
    for (const int relation : {0, 4}) {
        ITERATOR iterator{};
        Iterate_BuildInit(&iterator, team, relation);
        while (auto* building = Iterate_BuildNext(&iterator)) {
            if (!task_flags()[(rearm ? 0xB6 : 0x9A) + building->category]) continue;
            const auto flags = building->type->flags;
            const unsigned mask = rearm ? (air ? 0x20U : 0x10U) : (air ? 0x80U : 8U);
            if (!(flags & mask)) continue;
            auto* queue = unit_queue(building);
            const int length = queue ? add(queue->overflow.count, queue->occupied) : 0;
            // The allied rearm branch reuses the last distance scratch instead of recomputing it.
            if (!rearm || relation == 0) {
                int bay_col{}, bay_row{};
                Build_UnitQueueGetLocation(building, queue ? queue->occupied : 0, &bay_col, &bay_row);
                distance = Line_GetHyps(abs_word(subtract(x, bay_col)), abs_word(subtract(y, bay_row)),
                    rearm ? original_data::str_005FB848 : relation == 0 ? original_data::str_005FB800 : original_data::str_005FB824,
                    rearm ? 0x15AC : relation == 0 ? 0x1545 : 0x1573);
            }
            if (length > best_queue || (length == best_queue && distance >= best_distance)) continue;
            best = building;
            best_queue = length;
            best_distance = distance;
        }
        if (best) break;
    }
    return best;
}

} // namespace

void Build_Init() {
    building_head() = nullptr;
    native_building_count() = 0;
    build_state() = 0;
    ::dk::BuildId_Clear(&business_cursor());
    std::fill_n(unit_build_times(), 200, -1);
    Build_InitTaskTable();
    native_building_types() = static_cast<BUILDING_TYPE*>(dk_calloc(200, sizeof(BUILDING_TYPE)));
    if (!native_building_types()) alloc_error(0x93, original_data::str_005FA91C, original_data::str_005FA940);
    native_building_type_count() = 0;
}

void Build_Close() {
    restore_empty_building_lists();
    free_mini_chain(mini_head());
    free_mini_chain(mini_free());
}

void Build_FreeType(BUILDING_TYPE* type) {
    free_type(type);
}

void Build_InitType(BUILDING_TYPE* type) {
    require(type != nullptr, 0xE9, original_data::str_005FA9C4, original_data::str_005FA9C0);
    type->build_effect = nullptr;
    type->footprint = nullptr;
    type->pack_version = type->unpack_version = type->upgrade_base = type->upgrade = nullptr;
    type->command_point_supply = type->command_point_capacity = type->sell_value = type->spy_effect = 0;
    std::memcpy(type->base_sprite_name, original_data::str_005FA9E8, 5);
    std::memcpy(type->idle_sprite_name, original_data::str_005FA9F0, 5);
    type->shadow_sprite_name[0] = type->damaged_sprite_name[0] = type->name[0] = type->description[0] = '\0';
    type->bay |= 0xFFU;
    type->flags &= 0xFF807FFFU;
    type->sprite_extent |= 0xFF000000U;
    type->sell_rate = 3;
    type->idle_on_frame = type->idle_off_frame = 6;
    type->steal_time = 200;
    Sound_ClearEffect(&type->destruction_sound);
    type->construction_message = type->upgrade_message = nullptr;
    type->transport_unit = nullptr;
    type->health_efficiency = type->resource_efficiency = {{100, 100, 100, 100}, 0, 100};
    for (auto& resource : resources(type)) {
        resource = {};
        resource.supplied = -1;
    }
    type->status_id = type->status_detail_id = -1;
    std::ranges::fill(type->indicator_overlay_ids, -1);
    std::ranges::fill(type->action_frames, -1);
}

BUILDING_TYPE* Build_NewType() {
    const int index = native_building_type_count();
    if (index >= 200) {
        log(1, 0xB7, original_data::str_005FA950, original_data::str_005FA974, index);
        return nullptr;
    }
    auto* type = &native_building_types()[index];
    *type = {};
    type->index = index;
    type->equivalence_index = index;
    ++native_building_type_count();
    Build_InitType(type);
    return type;
}

BUILDING_TYPE* Build_FindType(const char* name) {
    return find_type(name, true);
}

BUILDING* Build_Alloc() {
    if (auto* building = building_free()) {
        building_free() = building->next;
        *building = {};
        return building;
    }
    auto* building = static_cast<BUILDING*>(dk_calloc(1, sizeof(BUILDING)));
    if (!building) alloc_error(0x1A3, original_data::str_005FAA00, original_data::str_005FAA24);
    ++building_allocated_count();
    return building;
}

void Build_Free(BUILDING* building) {
    building->id = -1;
    building->next = building_free();
    building_free() = building;
}

void Build_DeAllocUnused() {
    free_pool();
}

void Build_DeAlloc() {
    restore_empty_building_lists();
}

void Build_DeAllocTypes() {
    for (int i = 0; i < native_building_type_count(); ++i) free_type(&native_building_types()[i]);
    if (native_building_types()) {
        ::dk::Debug_ReleaseFree(reinterpret_cast<void**>(&native_building_types()));
    }
}

int Build_Available(const BUILDING* building) {
    return available(building);
}

int Build_PlayAnimation(BUILDING* building, int action, int mode) {
    return play_animation(building, action, mode);
}

void Build_UpdateActionIndicator(BUILDING* building) {
    require(building != nullptr, 0x248, original_data::str_005FAAF0, original_data::str_005FAAEC);
    int indicator = -1;
    if (building->repairing) {
        indicator = 1;
    } else {
        switch (building->category) {
        case 3:
        case 12:
        case 13: indicator = 0; break;
        case 4: indicator = 4; break;
        case 10: indicator = 2; break;
        case 11: indicator = 3; break;
        }
    }
    if (std::bit_cast<int>(building->production_words[1]) == indicator || building->team != local_team()) return;
    const int overlay_type = indicator == -1 ? -1 : building->type->indicator_overlay_ids[indicator];
    if (auto* overlay = building->upgrade_overlay) {
        Ovl_Delete(overlay);
        building->upgrade_overlay = nullptr;
    }
    if (indicator != -1 && overlay_type != -1) {
        auto* types = overlay_types();
        const auto* type = &types[overlay_type];
        int x{}, y{};
        auto* overlay = building->overlays[1];
        SPRITE* sprite = nullptr;
        if (overlay && overlay->element) {
            sprite = Sortdisp_GetSprite(overlay->element);
        }
        if (sprite) {
            Sortdisp_GetXY(overlay->element, &x, &y);
            SPRITE_HOTSPOT origin{}, hotspot{};
            Sprite_HotspotInfo(sprite, 0, overlay->frame, 0, &origin);
            Sprite_HotspotInfo(sprite, 1, overlay->frame, 0, &hotspot);
            x = add(x, hotspot.x - origin.x);
            y = add(y, hotspot.y - origin.y);
        } else {
            x = multiply(building->tile_x, 24);
            y = multiply(building->tile_y, 24);
        }
        auto* new_overlay = Ovl_NewAtPixelPos(overlay_type, -1, remap(building->team),
            type->display_layer, type->sprite, type->x_extent, type->y_extent, x, y);
        building->upgrade_overlay = new_overlay;
    }
    building->production_words[1] = static_cast<unsigned>(indicator);
}

int Build_HealthLevel(const BUILDING* building) {
    return health_level(building);
}

void Build_SetFrame(BUILDING* building) {
    const int damage = health_level(building);
    const int category = building->category;
    const int frame = category == 2 || category == 12 ? 0 :
        category == 7 || category == 13 ? 3 : damage == 2 ? 2 : (category != 3);
    Ovl_SetFrame(building->overlays[0], frame);
    Ovl_SetFrame(building->overlays[1], frame);
    if (building->extra_overlay) Ovl_SetFrame(building->extra_overlay, frame);
}

int Build_GetFrame(const BUILDING* building) {
    return Ovl_GetFrame(building->overlays[0]);
}

void Build_UpdateAnimation(BUILDING* building) {
    require(building != nullptr, 0x2E4, original_data::str_005FAB18, original_data::str_005FAB14);
    int ready = 1;
    if (auto* overlay = building->action_overlay) {
        if (building->category < 9 || building->category > 10 ||
            !Team_AgreedRelation(building->team, local_team(), 4)) {
            ready = Ovl_UpdateAnimation(overlay);
        } else {
            ready = 0;
        }
    }
    if (!ready) return;
    if (Ovl_GetFrame(building->overlays[0]) == 2) play_animation(building, 2, 1);
    else if (building->category == 2 || building->category == 3) play_animation(building, 0, 1);
    else if (building->category == 7) play_animation(building, 3, 1);
    else play_animation(building, 1, 1);
}

void Build_ToggleRepairing(BUILDING* building) {
    if (building->repairing) building->repairing = 0;
    else if (task_flags()[0xEE + building->category]) building->repairing = 1;
    Build_UpdateActionIndicator(building);
}

void Build_ChangeOrder(BUILDING* building, int category) {
    require(building != nullptr, 0x314, original_data::str_005FAB40, original_data::str_005FAB3C);
    if (static_cast<unsigned>(category) > 13) {
        log(1, 0x341, original_data::str_005FAB64, original_data::str_005FAB88);
    } else if (category >= 2 && category <= 5) {
        if (building->repairing) {
            building->repairing = 0;
            Build_UpdateActionIndicator(building);
        }
        Build_SpyEjectAll(building);
    }
    building->category = category;
    Build_UpdateActionIndicator(building);
    require(building != nullptr, 0x1935, original_data::str_005FBA4C, original_data::str_005FBA48);
    update_render(building, true);
}

void Build_SetupTimer(BUILDING* building, int time) {
    require(building != nullptr, 0x35D, original_data::str_005FABA4, original_data::str_005FABA0);
    building->action_remaining_ticks = building->action_total_ticks = time;
}

void Build_SellResources(BUILDING* building) {
    require(building != nullptr, 0x3B3, original_data::str_005FAC1C, original_data::str_005FAC18);
    for (int resource = 0; resource < 5; ++resource) Build_SellOneResource(building, resource);
}

int Build_SellOneResource(BUILDING* building, int resource) {
    require(building != nullptr, 0x36B, original_data::str_005FABCC, original_data::str_005FABC8);
    const auto& type = resources(building->type)[resource];
    const auto stored = building->resources[resource].stored;
    if (type.sale_price <= 0 || stored <= 0 || !task_flags()[0x10A + building->category]) return 0;
    const auto credits = sale_revenue(type, stored);
    if (!credits) return 0;
    Team_ChangeCredits(building->team, credits);
    ::dk::AI_UnspentCreditAdd(building->team, credits);
    change_stored(building, resource, subtract(0, stored), 0);
    play_animation(building, 6, 2);
    if (!resource && building->team == local_team()) {
        GameMsg_TriggerVarXY(sold_resource_message(), building->tile_x, building->tile_y, credits);
    }
    return 1;
}

void Build_CreateResources(BUILDING* building) {
    require(building != nullptr, 0x3C4, original_data::str_005FAC44, original_data::str_005FAC40);
    for (int i = 0; i < 5; ++i) {
        const auto& type = resources(building->type)[i];
        auto& values = building->resources[i];
        if (type.generation <= 0 || values.stored >= type.capacity) continue;
        if (values.production_percent == -1) values.production_percent = 100;
        const int efficiency = Build_EfficiencyPercentage(building);
        change_stored(building, i, multiply(multiply(efficiency, values.production_percent), type.generation) / 10000, 0);
    }
}

void Build_ChangeResourceSupply(int team, int resource, int delta) {
    update_supply(team, resource, delta);
}

void Build_ChangeResourceUsage(int team, int resource, int delta) {
    update_usage(team, resource, delta);
}

void Build_ChangeStoredResource(BUILDING* building, int resource, int delta, int track) {
    change_stored(building, resource, delta, track);
}

void Build_AdjustResourceDatabase(BUILDING* building, int direction) {
    require(direction == -1 || direction == 1, 0x43D, original_data::str_005FADC0, original_data::str_005FADA8);
    for (int i = 0; i < 5; ++i) {
        const auto& type = resources(building->type)[i];
        if (type.used > 0) update_usage(building->team, i, multiply(direction, type.used));
        const auto& current = resources(building->type)[i];
        if (current.supplied != -1) {
            const int stored = building->resources[i].stored;
            update_supply(building->team, current.supplied,
                multiply(multiply(current.supply_scale, stored), direction) / 100);
        }
    }
}

void Build_SetRenderType(BUILDING* building, int render_type, int team) {
    Ovl_SetRenderType(building->overlays[0], render_type, team);
    Ovl_SetRenderType(building->overlays[1], render_type, team);
    if (auto* overlay = building->action_overlay) Ovl_SetRenderType(overlay, render_type, team);
    if (auto* overlay = building->upgrade_overlay) Ovl_SetRenderType(overlay, render_type, team);
}

BUILDING_TYPE* Build_SymbolToType(const char* name) {
    return find_type(name, false);
}

void Build_SetHitpoints(BUILDING* building, int hp) {
    require(building != nullptr, 0x47A, original_data::str_005FADE8, original_data::str_005FADE4);
    hp = (std::max)(0, (std::min)(hp, building->type->max_hp));
    building->health_flags = ~0U;
    building->hp = hp;
}

void Build_CompleteConstruction(BUILDING* building) {
    auto* type = building->type;
    int id = add(building->id, 1);
    building->operational_flags |= 1U;
    for (int i = 0; i < 5; ++i) {
        const auto& resource = resources(type)[i];
        if (resource.generation > 0) building->resources[i].production_percent = -1;
        building->resources[i].stored = resource.initial_amount;
    }
    Build_AdjustResourceDatabase(building, 1);
    const int remaining_hp = std::bit_cast<int>(building->action_words[0]);
    if (remaining_hp > 0) {
        Build_SetHitpoints(building, add(building->hp, remaining_hp));
        building->action_words[0] = 0;
    }
    const int spent = std::bit_cast<int>(building->action_words[1]);
    if (spent > 0) {
        Team_ChangeCredits(building->team, subtract(0, spent));
        ::dk::AI_SpentCreditRemove(building->team, building, spent);
        building->action_words[1] = 0;
    }
    Build_ChangeOrder(building, 0);
    const auto appeared = &::dk::AI_UnitAppeared;
    const auto unit_id = &::dk::UnitId_Setup;
    const auto build_id = &::dk::BuildId_Setup;
    const auto bx = [&] { return add(building->tile_x, bay_x(building)); };
    const auto by = [&] { return add(building->tile_y, bay_y(building)); };
    if (auto* unit_type = type->associated_unit) {
        UNIT* unit{};
        if (Units_CanCreateNewAt(unit_type, bx(), by())) {
            unit = Units_NewAt(unit_type, building->team, id++, bx(), by());
        } else {
            unit = Units_New(unit_type, building->team, id++);
            int x{}, y{};
            if (::dk::Units_ClosestLocation(
                unit, bx(), by(), &x, &y, 30)) {
                Units_SetUnitPosition(unit, x, y);
                Units_AddToMap(unit);
            } else {
                log(1, 0x4DF, original_data::str_005FAE0C, original_data::str_005FAE30, type->description);
            }
        }
        if (unit) {
            appeared(unit);
            unit_id(&building->service_unit, unit);
            build_id(&unit->pickup_building, building);
            if (unit->type->flags & 0x1000U) ::dk::Units_SOrderPickUp(unit);
            else ::dk::Units_SetupTransportTrail(unit, building);
            if (unit->team == local_team()) {
                auto* message = unit->type->construct_message;
                if (message) GameMsg_TriggerStdXY(message, unit->tile_x, unit->tile_y);
            }
        } else {
            log(1, 0x4FD, original_data::str_005FAE54, original_data::str_005FAE78);
        }
    }
    auto& actives = type->active_parts;
    for (int i = 0; i < 4; ++i) {
        const auto& active = actives[i];
        if (!active.type ||
            !Units_CanCreateNewAt(active.type, add(building->tile_x, active.x / 24), add(building->tile_y, active.y / 24))) continue;
        if (auto* unit = Units_NewAt(active.type, building->team, id++,
            add(building->tile_x, active.x / 24), add(building->tile_y, active.y / 24))) {
            unit->pixel_x = subtract(add(multiply(building->tile_x, 24), active.x), 12);
            unit->pixel_y = subtract(add(multiply(building->tile_y, 24), active.y), 12);
            Units_UpdateDisplay(unit);
            build_id(&unit->service_building, building);
            unit_id(&building->occupants[i], unit);
        }
    }
    ::dk::PREREQ_Add(type->prerequisite_id, static_cast<std::uint8_t>(building->team));
    ::dk::count_completed_building(building->team);
    if (auto* unit = building->builder; unit && (type->flags & 0x1000U)) {
        if (::dk::Units_PlaceOnMapCritical(unit, bx(), by())) {
            ::dk::AI_UnitNotConstructing(unit);
            appeared(unit);
        }
        building->builder = nullptr;
    }
    if (type->flags & 0x800U) {
        ::dk::Tactics_ChangeMiniMapStatus(building->team, 1);
    }
    if (type->flags & 0x40U) {
        if (ap_active()) ::dk::AP_SetPrimaryBuilding(building, 0, 0);
        else {
            Build_ResetPrimaries(building->team, type->prerequisite_id);
            building->primary_maker = 1;
        }
    }
    if (ap_active()) ::dk::AP_AddBuilding(building);
    play_animation(building, 1, 1);
    Build_SetFrame(building);
}

BUILDING* Build_NewAt(BUILDING_TYPE* type, int team, int x, int y) {
    require(type != nullptr, 0x69E, original_data::str_005FAEC4, original_data::str_005FAEC0);
    require(type != nullptr, 0x687, original_data::str_005FAE9C, original_data::str_005FAE98);
    auto* building = Build_Alloc();
    Build_NewPtr(building, type, team, -1, x, y, 0);
    return building;
}

void Build_NewPtr(BUILDING* building, BUILDING_TYPE* type, int team, int id, int x, int y, int completed) {
    const auto extent = type->sprite_extent;
    const int sprite_width = signed_bits(extent, 12), sprite_height = signed_bits(extent >> 12, 12);
    const auto sight = !completed && (type->flags & 0x1000U) ?
        static_cast<std::uint8_t>((std::max)(3, width(type) / 2)) : type->sight;
    building->construction_flags = sight;
    update_team_totals(team, type, 1);
    const auto make_overlay = [&](SPRITE* sprite, int layer) {
        auto* overlay = Ovl_New(-1, -1, remap(team), layer, sprite, sprite_width, sprite_height, x, y);
        Ovl_SetFrame(overlay, 0);
        return overlay;
    };
    building->overlays[0] = make_overlay(type->overlay_sprites[0], 1);
    building->overlays[1] = make_overlay(type->overlay_sprites[1], 3);
    building->extra_overlay = nullptr;
    if (auto* sprite = type->overlay_sprites[2]) {
        building->extra_overlay = make_overlay(sprite, 3);
        if (building->extra_overlay) Ovl_SetRenderType(building->extra_overlay, 2, 0x30);
    }
    building->action_overlay = building->upgrade_overlay = nullptr;
    building->production_words[1] = building->production_words[0] = ~0U;
    if (id == -1) building->id = Id_New();
    else {
        Id_Claim(id);
        building->id = id;
    }
    building->type = type;
    building->team = team;
    building->tile_x = x;
    building->category = 2;
    building->tile_y = y;
    const int bx = add(x, bay_x(building)), by = add(y, bay_y(building));
    building->rally = {(std::max)(1, bx >= map_width() ? x : bx),
                       (std::max)(1, add(by, 3) >= map_height() ? subtract(y, 3) : add(by, 3))};
    building->exit = {(std::max)(1, add(bx, 5) >= map_width() ? subtract(x, 5) : add(bx, 5)),
                      (std::max)(1, by >= map_height() ? y : by)};
    building->builder = nullptr;
    building->operational_flags &= ~0xDU;
    building->primary_maker = building->repairing = building->production_paused = 0;
    building->action_remaining_ticks = building->action_total_ticks = 0;
    building->cluster = {-1, -1};
    const auto clear_id = &::dk::UnitId_Clear;
    clear_id(&building->service_unit);
    for (auto& spy : building->team_units) clear_id(&spy);
    for (auto& occupant : building->occupants) clear_id(&occupant);
    building->hp = 0;
    building->action_words[0] = type->max_hp;
    building->action_words[1] = 0;
    building->disable_flags &= ~0xFFU;
    Units_ListInit(held(building));
    building->health_flags = ~0U;
    Ovl_GetEffects(type->base_sprite_name, x, y);
    building->next = building_head();
    building_head() = building;
    auto& head = teams()[team].building_head;
    building->team_previous = nullptr;
    building->team_next = head;
    head = building;
    if (building->team_next) building->team_next->team_previous = building;
    building->grid_next = building->grid_previous = nullptr;
    Mapgrid_PutBuilding(building, building->tile_x, building->tile_y);
    Seemap_Get(&building->sight_map);
    Fog_UnSweepBuilding(building);
    Fog_SweepBuilding(building);
    building->minimap = Build_AddMiniBuilding(building);
    ++native_building_count();
    Id_Claim(add(building->id, Build_CountActives(building->type)));
    if (completed) Build_CompleteConstruction(building);
    else {
        Build_SetupTimer(building, type->construction_time);
        play_animation(building, 0, 1);
    }
}

BUILDING* Build_NewAtCompleted(BUILDING_TYPE* type, int team, int id, int x, int y) {
    require(type != nullptr, 0x6B4, original_data::str_005FAEEC, original_data::str_005FAEE8);
    require(type != nullptr, 0x687, original_data::str_005FAE9C, original_data::str_005FAE98);
    auto* building = Build_Alloc();
    Build_NewPtr(building, type, team, id, x, y, 1);
    return building;
}

void Build_NewAtCompletedKeepPtr(BUILDING* building, BUILDING_TYPE* type, int team, int id, int x, int y) {
    require(type != nullptr, 0x6CA, original_data::str_005FAF14, original_data::str_005FAF10);
    Build_NewPtr(building, type, team, id, x, y, 1);
}

int Build_ConstructUnit(BUILDING* building, UNIT_TYPE* type) {
    require(building != nullptr, 0x6DA, original_data::str_005FAF3C, original_data::str_005FAF38);
    require(type != nullptr, 0x6DB, original_data::str_005FAF64, original_data::str_005FAF60);
    const auto* maker = building->type;
    if (!available(building)) return 0;
    const auto can_make = &::dk::PREREQ_CanThisMakeThat;
    if (!can_make(maker->prerequisite_id, type->prerequisite_id, building->team)) return 0;
    const int cost = type->material_cost;
    if (teams()[building->team].credits < cost) return 0;
    building->action_words[1] = static_cast<unsigned>(cost);
    building->product = type;
    Build_ChangeOrder(building, 6);
    Build_SetupTimer(building, multiply(type->production_time, 65536));
    if (ap_active()) {
        ::dk::AP_BeginConstructUnit(building, type);
    }
    return 1;
}

void Build_FlagEfficiencyReCalc(int team) {
    recalc_efficiency(team);
}

BUILDING* Build_IsBuildingAtXY(int x, int y) {
    return building_at_tile(add(x, 12) / 24, add(y, 12) / 24, false);
}

BUILDING* Build_TileIsBuilding(int x, int y) {
    return building_at_tile(x, y, false);
}

BUILDING* Build_IsSolidBuildingAtXY(int x, int y) {
    return building_at_tile(add(x, 12) / 24, add(y, 12) / 24, true);
}

int Build_IsBuildingTooClose(int team, const BUILDING_TYPE* type, int x, int y, int unused) {
    (void)unused;
    const int range = type->forbidden_range;
    const int left = (std::max)(0, subtract(subtract(x, range), grid_extents()[0]) / 16);
    const int top = (std::max)(0, subtract(subtract(y, range), grid_extents()[1]) / 16);
    const int right = (std::min)(grid_width(), add(add(x, range) / 16, 1));
    const int bottom = (std::min)(grid_height(), add(add(y, range) / 16, 1));
    for (int row = top; row < bottom; ++row) {
        for (int col = left; col < right; ++col) {
            for (int owner = 0; owner < 8; ++owner) {
                if (Team_GetLowestCommonRelation(team, owner) == 4) continue;
                for (auto* building = grid_rows()[row][col].building_heads[owner];
                     building; building = building->grid_next) {
                    if (building->type->flags & 4U) continue;
                    const int dx = abs_word(subtract(subtract(x, width(building->type) / 2), building->tile_x));
                    if (range < dx) continue;
                    const int dy = abs_word(subtract(subtract(y, height(building->type) / 2), building->tile_y));
                    if (range >= dy) return 1;
                }
            }
        }
    }
    return 0;
}

int Build_OnScreen(const BUILDING* building) {
    return add(building->tile_x, width(building->type)) >= view_tile_x() &&
        add(view_tile_x(), Map_ViewTileXSize()) >= building->tile_x &&
        add(building->tile_y, height(building->type)) >= view_tile_y() &&
        add(view_tile_y(), Map_ViewTileYSize()) >= building->tile_y;
}

void Build_MaybeUnFog(BUILDING* building) {
    Fog_UnSweepBuilding(building);
    Fog_SweepBuilding(building);
}

void Build_MaybeUnFogAll() {
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, 0, 7);
    while (auto* building = Iterate_BuildNext(&iterator)) building->scan_words[1] &= ~0xFFU;
}

void Build_CheckUnitQueues(BUILDING* building) {
    if (building->team == local_team() && !(building->disable_flags & 0xFFU) && available(building)) {
        const int queue = ::dk::Units_GetFromConstructQueue(building);
        if (queue != -1) ::dk::Orders_QueueConstructUnit(local_team(), queue, building);
    }
}

void Build_ProcessHealingEtc(BUILDING* building) {
    const auto* type = building->type;
    const auto unit_at = &::dk::Units_UnitAtMapLevel;
    const auto credits = &::dk::AI_UnspentCredits;
    const auto heal = [&](UNIT* unit, bool mechanical) {
        if (mechanical != ((unit->type->flags & 0x400U) != 0)) return false;
        if (unit->type->max_hp == unit->hp && (!mechanical || !unit->action_state[3])) return false;
        if (credits(building->team) < (mechanical ? repair_cost() : healing_cost()) ||
            !task_flags()[0x8C + building->category]) return false;
        const auto amount = mechanical ? repair_cost() : healing_cost();
        Team_ChangeCredits(building->team, subtract(0, amount));
        ::dk::AI_UnspentCreditRemove(
            building->team, mechanical ? repair_cost() : healing_cost());
        if (mechanical) {
            unit->action_state[3] = unit->action_state[4] = unit->action_state[5] = 0;
        }
        const int step = healing_step();
        const int efficiency = Build_EfficiencyPercentage(building);
        ::dk::Units_SetHitpoints(unit, add(unit->hp, multiply(efficiency, step) / 100));
        play_animation(building, 4, 2);
        return true;
    };
    const auto rearm = [&](UNIT* unit, unsigned flag) {
        if ((unit->type->flags & 0x400000U) || !(type->flags & flag) ||
            !task_flags()[0xA8 + building->category]) return false;
        const int step = rearm_step();
        const int efficiency = Build_EfficiencyPercentage(building);
        ::dk::Units_AddAmmo(unit, multiply(efficiency, step) / 100);
        play_animation(building, 5, 2);
        return true;
    };
    const auto find_unit = [&](int level) {
        const auto bay = type->bay;
        return unit_at(level, add(building->tile_x, signed_bits(bay, 4)),
            add(building->tile_y, signed_bits(bay >> 4, 4)));
    };
    // Advanced: in single player a unit that was simply parked on the bay
    // leaves for the exit once it is whole, so the bay is free for the next.
    const auto leave_when_whole = [&](UNIT* unit) {
        if (!adv::PlayerTeam(unit->team) || unit->hp != unit->type->max_hp || unit->current_order.kind ||
            !::dk::Units_NoOrders(unit)) return;
        ::dk::Units_OrderMove(unit, building->exit.x, building->exit.y, ::dk::Units_AllocGroupId());
    };
    auto* unit = find_unit(1);
    if (unit && Team_AgreedRelation(building->team, unit->team, 4)) {
        const auto flags = type->flags;
        if (flags & 0x80U) {
            if (heal(unit, true)) leave_when_whole(unit);
            return;
        }
        if ((flags & 8U) && !heal(unit, false)) return;
        leave_when_whole(unit);
        if (rearm(unit, 0x10U)) return;
    }
    unit = find_unit(0);
    if (!unit || !Team_AgreedRelation(building->team, unit->team, 4)) return;
    rearm(unit, 0x20U);
    const auto flags = type->flags;
    if (flags & 0x80U) {
        if (heal(unit, true)) leave_when_whole(unit);
    } else if ((flags & 8U) && heal(unit, false)) leave_when_whole(unit);
}

void Build_DoRepairs(BUILDING* building) {
    const auto credits = &::dk::AI_UnspentCredits;
    if (!building->repairing || !task_flags()[0xEE + building->category] || credits(building->team) <= 0) return;
    const auto* type = building->type;
    const int missing = subtract(type->max_hp, building->hp);
    const int rate = type->repair_rate;
    const auto debit = [&](int value) {
        Team_ChangeCredits(building->team, subtract(0, value));
        ::dk::AI_UnspentCreditRemove(building->team, value);
    };
    if (missing > 0 && rate > 0) {
        const int amount = (std::min)(missing, rate);
        const int cost = rate < missing ? type->repair_cost : multiply(type->repair_cost, amount) / rate;
        if (credits(building->team) >= cost) {
            debit(cost);
            Build_DoDamaged(building, add(building->hp, amount));
        } else {
            const int remaining = credits(building->team);
            debit(remaining);
            const int scaled = multiply(type->repair_cost, 256) / type->repair_rate;
            if (scaled > 0) Build_DoDamaged(building, add(building->hp, (remaining / scaled) >> 8));
        }
    } else {
        building->repairing = 0;
        Build_UpdateActionIndicator(building);
    }
    if (building->category == 8 && type->max_hp / 3 < building->hp) {
        Build_ChangeOrder(building, 0);
    }
}

int Build_IsBuildingPackable(const BUILDING* building) {
    return building->type->transport_unit != nullptr;
}

void Build_DoPackBuilding(BUILDING* building) {
    if (!available(building) || !building->type->transport_unit) return;
    Build_ChangeOrder(building, 4);
    Build_SetupTimer(building, building->type->pack_time);
}

BUILDING* Build_DoUnpackBuilding(UNIT* unit, int x, int y) {
    require(unit != nullptr, 0xA18, original_data::str_005FB230, original_data::str_005FB22C);
    require(unit->package != nullptr, 0xA19,
            original_data::str_005FB268, original_data::str_005FB254);
    const int team = unit->team;
    auto* type = &native_building_types()[unit->package->equivalent_type];
    auto* building = Build_NewAt(type, team, x, y);
    if (!building) return nullptr;
    Build_ChangeOrder(building, 5);
    Build_SetupTimer(building, building->type->unpack_time);
    const int percent = multiply(unit->hp, 256) / unit->type->max_hp;
    building->action_words[0] = static_cast<unsigned>(add(multiply(percent, building->type->max_hp), 128) >> 8);
    building->builder = unit->package->retained_unit;
    unit->package->retained_unit = nullptr;
    return building;
}

int Build_ProcessPackingUp(BUILDING* building) {
    const int timer = building->action_remaining_ticks;
    if (timer > 0) {
        if (Units_ListSize(held(building)) > 0) {
            if (auto* unit = Units_ListGetFirst(held(building))) Build_HoldEjectUnit(building, unit->id);
        } else {
            building->action_remaining_ticks = timer - 1;
        }
        return 0;
    }
    require(building->type->transport_unit != nullptr, 0xA3D,
            original_data::str_005FB2AC, original_data::str_005FB28C);
    const int x = add(building->tile_x, bay_x(building));
    const int y = add(building->tile_y, bay_y(building));
    auto* type = building->type->transport_unit;
    if (!Units_CanCreateNewAt(type, x, y)) {
        if (auto* unit = ::dk::Units_UnitAtMapLevel(type->map_level, x, y)) {
            ::dk::Pathsrch_TellUnitToMove(unit, 0);
        }
        return 0;
    }
    auto* unit = Units_NewAt(building->type->transport_unit, building->team, -1, x, y);
    if (!unit) return 0;
    auto* packed = static_cast<BuildingPackage*>(dk_malloc(sizeof(BuildingPackage)));
    if (!packed) alloc_error(0xA66, original_data::str_005FB2D0, original_data::str_005FB2F4);
    packed->equivalent_type = building->type->equivalence_index;
    packed->retained_unit = building->builder;
    building->builder = nullptr;
    unit->package = packed;
    const int scale = multiply(building->hp, 256) / building->type->max_hp;
    unit->hp = add(multiply(scale, unit->type->max_hp), 128) >> 8;
    Build_ActuallyDelete(building, 1);
    return 1;
}

int Build_ProcessConstruction(BUILDING* building) {
    if (building->action_remaining_ticks <= 0) {
        int buildings{}, units{}, upgrades{};
        if (building->team == local_team()) {
            buildings = Build_CountBuildingsAvail(local_team());
            units = Build_CountUnitsAvail(local_team());
            upgrades = Build_CountUpgradesAvail(local_team());
        }
        Build_CompleteConstruction(building);
        ::dk::AI_BuildingCompleted(building);
        if (building->team == local_team()) {
            GameMsg_TriggerStdXY(building_complete_notice(), building->tile_x, building->tile_y);
            if (Build_CountBuildingsAvail(local_team()) > buildings) GameMsg_TriggerStd(building_unlock_notice());
            if (Build_CountUnitsAvail(local_team()) > units) GameMsg_TriggerStd(unit_unlock_notice());
            if (Build_CountUpgradesAvail(local_team()) > upgrades) GameMsg_TriggerStd(upgrade_unlock_notice());
            if (auto* message = building->type->construction_message) {
                GameMsg_TriggerStdXY(message, building->tile_x, building->tile_y);
            }
        }
        building->construction_flags = (building->construction_flags & ~0xFFU) | building->type->sight;
        Fog_UnSweepBuilding(building);
        Fog_SweepBuilding(building);
        return 1;
    }
    const int remaining = std::bit_cast<int>(building->action_words[1]);
    if (remaining > 0 && building->action_total_ticks) {
        const int cost = (std::min)(remaining, building->type->cost / building->action_total_ticks);
        if (teams()[building->team].credits < cost) return 0;
        Team_ChangeCredits(building->team, subtract(0, cost));
        ::dk::AI_SpentCreditRemove(building->team, building, cost);
        building->action_words[1] -= static_cast<unsigned>(cost);
    }
    const int remaining_hp = std::bit_cast<int>(building->action_words[0]);
    if (remaining_hp > 0 && building->action_total_ticks) {
        const int hp = (std::min)(remaining_hp, building->type->max_hp / building->action_total_ticks);
        Build_SetHitpoints(building, add(building->hp, hp));
        building->action_words[0] -= static_cast<unsigned>(hp);
    }
    building->action_remaining_ticks = subtract(building->action_remaining_ticks, 1);
    return 0;
}

int Build_ProcessUnitConstruction(BUILDING* building) {
    const auto charge = [&](int cost) {
        Team_ChangeCredits(building->team, subtract(0, cost));
        ::dk::AI_SpentCreditRemove(building->team, building, cost);
    };
    const int remaining = building->action_remaining_ticks;
    if (remaining > 0) {
        if (Build_IsPaused(building)) return 0;
        const int efficiency = ap_active() ? ::dk::AP_EfficiencyPercentage(building)
            : Build_EfficiencyPercentage(building);
        const int step = (std::min)(remaining, multiply(efficiency, 65536) / 100);
        const int turns = building->action_total_ticks / step;
        const int remaining_cost = std::bit_cast<int>(building->action_words[1]);
        if (remaining_cost > 0 && turns > 0) {
            const int cost = (std::min)(remaining_cost,
                building->product->material_cost / turns);
            if (teams()[building->team].credits < cost) return 0;
            charge(cost);
            building->action_words[1] -= static_cast<unsigned>(cost);
        }
        building->action_remaining_ticks = subtract(building->action_remaining_ticks, step);
        return 0;
    }
    const int remaining_cost = std::bit_cast<int>(building->action_words[1]);
    if (remaining_cost > 0) {
        if (teams()[building->team].credits < remaining_cost) return 0;
        Team_ChangeCredits(building->team, subtract(0, remaining_cost));
        ::dk::AI_SpentCreditRemove(
            building->team, building, remaining_cost);
        building->action_words[1] = 0;
    }
    const int x = add(building->tile_x, bay_x(building)), y = add(building->tile_y, bay_y(building));
    auto* type = building->product;
    if (!Units_CanCreateNewAt(type, x, y)) {
        if (auto* other = ::dk::Units_UnitAtMapLevel(
            type->map_level, x, y)) {
            ::dk::Pathsrch_TellUnitToMove(other, 0);
        }
        return 0;
    }
    auto* unit = Units_NewAt(type, building->team, -1, x, y);
    if (!unit) return 0;
    ::dk::BuildId_Setup(&unit->pending_building, building);
    int rally_x{}, rally_y{};
    if (::dk::Units_ClosestLocation(
        unit, building->rally.x, building->rally.y,
        &rally_x, &rally_y, 30)) {
        ::dk::Units_SOrderMove(unit, rally_x, rally_y);
    }
    ::dk::AI_UnitAdd(unit, building);
    if (ap_active()) {
        ::dk::AP_EndConstructUnit(building, type);
    }
    Build_ChangeOrder(building, 0);
    if (building->team == local_team()) {
        auto* message = unit->type->construct_message;
        if (!message) message = (unit->type->flags & 0x400U) ? unit_complete_special() : unit_complete_default();
        GameMsg_TriggerStdXY(message, x, y);
    }
    return 1;
}

void Build_Business() {
    std::fill_n(unit_build_times(), 200, -1);
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, local_team(), 0);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (building->category != 6) continue;
        const int elapsed = subtract(building->action_total_ticks, building->action_remaining_ticks) >> 16;
        auto& best = unit_build_times()[building->product->index];
        if (best == -1 || best < elapsed) best = elapsed;
    }

    build_state() = add(build_state(), native_building_count() % 20);
    int budget = native_building_count() / 20;
    while (build_state() >= 20) {
        ++budget;
        build_state() = subtract(build_state(), 20);
    }
    budget = (std::min)(budget, native_building_count());
    if (!budget) return;
    if (!BuildId_Valid(&business_cursor())) BuildId_Setup(&business_cursor(), building_head());

    const auto log_spending = &::dk::AI_SpentCreditRemove;
    const auto update_unit = &::dk::Units_UpdateRenderInfo;
    const auto update_occupants = [&](BUILDING* building) {
        for (auto& id : building->occupants) {
            if (auto* unit = unit_ptr(&id)) update_unit(unit);
        }
        if (auto* unit = unit_ptr(&building->service_unit)) update_unit(unit);
    };
    const auto update_overlays = [](BUILDING* building, bool delegate_enemy) {
        require(building != nullptr, 0x1935, original_data::str_005FBA4C, original_data::str_005FBA48);
        const bool allied = Team_AgreedRelation(building->team, local_team(), 4) != 0;
        if (!allied && delegate_enemy) {
            Build_SetRenderType(building, 0, remap(building->team));
            return;
        }
        const bool dark = allied && building->category >= 9 && building->category <= 10;
        const int mode = dark ? 1 : 0;
        const int palette = dark ? 10 : remap(building->team);
        Ovl_SetRenderType(building->overlays[0], mode, palette);
        Ovl_SetRenderType(building->overlays[1], mode, palette);
        if (auto* overlay = building->action_overlay) Ovl_SetRenderType(overlay, mode, palette);
        if (auto* overlay = building->upgrade_overlay) Ovl_SetRenderType(overlay, mode, palette);
    };
    const auto place_builder = [](BUILDING* building, const BUILDING_TYPE* type) {
        if (auto* unit = building->builder) {
            const auto bay = type->bay;
            if (::dk::Units_PlaceOnMapCritical(unit,
                add(building->tile_x, signed_bits(bay, 4)), add(building->tile_y, signed_bits(bay >> 4, 4)))) {
                ::dk::AI_UnitNotConstructing(unit);
                ::dk::AI_UnitAppeared(unit);
            }
            building->builder = nullptr;
        }
    };
    const auto empty_building = [](BUILDING* building) {
        require(building != nullptr, 0x10CB, original_data::str_005FB568, original_data::str_005FB560);
        if (task_flags()[0x38 + building->category]) {
            ITERATOR units{};
            Iterate_UnitInitList(&units, held(building));
            while (auto* unit = Iterate_UnitNextList(&units)) Build_HoldEjectUnit(building, unit->id);
        }
        if (Units_ListSize(held(building))) Build_HoldDeleteAll(building);
        Build_SpyEjectAll(building);
    };
    struct Replacement {
        BUILDING_TYPE* type;
        UNIT* builder;
        int team, id, x, y, rally_x, rally_y, primary, priority;
    };
    const auto save_replacement = [](BUILDING* building) {
        auto* builder = building->builder;
        building->builder = nullptr;
        return Replacement{building->type->upgrade, builder,
            building->team, building->id, building->tile_x, building->tile_y,
            building->rally.x, building->rally.y,
            building->primary_maker, std::bit_cast<int>(building->priority_words[2])};
    };
    const auto replace = [](BUILDING* building, const Replacement& saved, bool cancel) {
        Build_ActuallyDelete(building, 0);
        auto* type = cancel ? saved.type->upgrade_base : saved.type;
        require(type != nullptr, 0x6CA, original_data::str_005FAF14, original_data::str_005FAF10);
        Build_NewPtr(building, type, saved.team, saved.id, saved.x, saved.y, 1);
        require(building != nullptr, cancel ? 0xD25 : 0xC4F,
            cancel ? original_data::str_005FB338 : original_data::str_005FB30C, cancel ? original_data::str_005FB330 : original_data::str_005FB304);
        if (ap_active() && saved.primary) {
            ::dk::AP_SetPrimaryBuilding(building, saved.priority, 0);
        }
        ::dk::IGI_NotifyBuildingChange(saved.id, building);
        building->builder = saved.builder;
        building->rally = {saved.rally_x, saved.rally_y};
    };

    int previous_buildings{}, previous_units{}, previous_upgrades{};
    for (; budget > 0; --budget) {
        auto* building = BuildId_Ptr(&business_cursor());
        if (!building) break;
        if (!(building->scan_words[1] & 0xFFU)) {
            Fog_UnSweepBuilding(building);
            Fog_SweepBuilding(building);
            building->scan_words[1] |= 1U;
        }
        auto* next = building->next;
        const auto* initial_type = building->type;
        Build_DoRepairs(building);
        if (unit_queue(building)) Build_UnitQueueCleanUp(building);
        const int category = building->category;
        const auto notify = [&](GAME_MSG* message) {
            GameMsg_TriggerStdXY(message, building->tile_x, building->tile_y);
        };
        const auto decrement_timer = [&](int remaining) { building->action_remaining_ticks = subtract(remaining, 1); };
        switch (category) {
        case 0: {
            require(building != nullptr, 0x39C, original_data::str_005FABF4, original_data::str_005FABF0);
            for (int resource = 0; resource < 5; ++resource) {
                const auto& type = resources(building->type)[resource];
                if (type.sale_price > 0 && type.capacity == building->resources[resource].stored) {
                    Build_SellOneResource(building, resource);
                }
            }
            Build_CreateResources(building);
            if (initial_type->flags & 0xB8U) Build_ProcessHealingEtc(building);
            if (building->operational_flags & 4U) {
                if (!can_upgrade(building)) {
                    building->upgrade_words[2] = 0;
                    require(building != nullptr, 0x314, original_data::str_005FAB40, original_data::str_005FAB3C);
                    building->category = 7;
                    Build_UpdateActionIndicator(building);
                    Build_UpdateAllRenderInfo(building);
                    play_animation(building, 3, 1);
                    Build_SetFrame(building);
                    Build_SetupTimer(building, building->type->upgrade->construction_time);
                    building->action_words[1] = static_cast<unsigned>(building->type->upgrade->cost);
                }
                building->operational_flags &= ~4U;
            }
            if (building->type->flags & 0x40U) {
                if (ap_active()) ::dk::AP_CheckUnitQueues(building);
                else Build_CheckUnitQueues(building);
            }
            break;
        }
        case 1: {
            const int remaining = building->action_remaining_ticks;
            if (remaining > 0) {
                building->action_remaining_ticks = add(remaining, multiply(Build_EfficiencyPercentage(building), 65536) / -100);
                break;
            }
            require(building != nullptr, 0x314, original_data::str_005FAB40, original_data::str_005FAB3C);
            building->category = 0;
            Build_UpdateActionIndicator(building);
            update_overlays(building, false);
            update_occupants(building);
            building->action_remaining_ticks = 0;
            if (building->team == local_team()) {
                if (auto* message = building->type->upgrade_message) notify(message);
            }
            break;
        }
        case 2:
            Build_ProcessConstruction(building);
            break;
        case 3: {
            const int remaining = building->action_remaining_ticks;
            if (remaining > 0) {
                decrement_timer(remaining);
                break;
            }
            const auto* type = building->type;
            const int max_hp = type->max_hp;
            const int factor = add(100, max_hp ? multiply(building->hp, 100) / max_hp : 0);
            for (; type; type = type->upgrade_base) {
                Team_ChangeCredits(building->team, multiply(multiply(type->sell_value, factor), 3) / 200 / 4);
            }
            place_builder(building, initial_type);
            empty_building(building);
            Build_ActuallyDelete(building, 1);
            break;
        }
        case 4: {
            const int x = building->tile_x, y = building->tile_y;
            if (Build_ProcessPackingUp(building)) GameMsg_TriggerStdXY(packing_complete_notice(), x, y);
            break;
        }
        case 5:
            if (Build_ProcessConstruction(building)) notify(unpacking_complete_notice());
            break;
        case 6:
            Build_ProcessUnitConstruction(building);
            break;
        case 7: {
            const int remaining = building->action_remaining_ticks;
            const int cost = std::bit_cast<int>(building->action_words[1]);
            if (remaining > 0) {
                const int time = building->action_total_ticks;
                if (cost > 0 && time != 0) {
                    const int debit = (std::min)(cost,
                        building->type->upgrade->cost / time);
                    if (teams()[building->team].credits < debit) break;
                    Team_ChangeCredits(building->team, subtract(0, debit));
                    log_spending(building->team, building, debit);
                    building->action_words[1] -= static_cast<unsigned>(debit);
                }
                decrement_timer(building->action_remaining_ticks);
                break;
            }
            if (cost > 0) {
                Team_ChangeCredits(building->team, subtract(0, cost));
                log_spending(building->team, building, std::bit_cast<int>(building->action_words[1]));
                building->action_words[1] = 0;
            }
            if (building->team == local_team()) {
                previous_buildings = Build_CountBuildingsAvail(local_team());
                previous_units = Build_CountUnitsAvail(local_team());
                previous_upgrades = Build_CountUpgradesAvail(local_team());
            }
            empty_building(building);
            const auto saved = save_replacement(building);
            building->upgrade_words[2] = 1;
            replace(building, saved, false);
            if (building->team == local_team()) {
                if (Build_CountBuildingsAvail(local_team()) > previous_buildings) GameMsg_TriggerStd(building_unlock_notice());
                if (Build_CountUnitsAvail(local_team()) > previous_units) GameMsg_TriggerStd(unit_unlock_notice());
                if (Build_CountUpgradesAvail(local_team()) > previous_upgrades) GameMsg_TriggerStd(upgrade_unlock_notice());
            }
            break;
        }
        case 10: {
            const int remaining = building->action_remaining_ticks;
            if (remaining > 0) {
                decrement_timer(remaining);
                break;
            }
            building->category = 0;
            require(building != nullptr, 0x19A3, original_data::str_005FBB1C, original_data::str_005FBB18);
            require(building->category == 0, 0x19A4, original_data::str_005FBB58, original_data::str_005FBB40);
            const auto* type = building->type;
            Build_AdjustResourceDatabase(building, 1);
            ::dk::PREREQ_Add(type->prerequisite_id, static_cast<std::uint8_t>(building->team));
            if (type->flags & 0x800U) {
                ::dk::Tactics_ChangeMiniMapStatus(building->team, 1);
            }
            if (building->type->flags & 0x1000U) {
                building->construction_flags = (building->construction_flags & ~0xFFU) | building->type->sight;
                Fog_UnSweepBuilding(building);
                Fog_SweepBuilding(building);
            }
            building->operational_flags &= ~2U;
            require(building != nullptr, 0x314, original_data::str_005FAB40, original_data::str_005FAB3C);
            building->category = 0;
            Build_UpdateActionIndicator(building);
            Build_UpdateRenderInfo(building);
            update_occupants(building);
            // The inlined power-up path refreshes overlays and occupants a second time.
            update_overlays(building, true);
            update_occupants(building);
            if (building->team == local_team()) notify(power_up_notice());
            break;
        }
        case 11: {
            const int remaining = building->action_remaining_ticks;
            if (remaining > 0) {
                decrement_timer(remaining);
                break;
            }
            building->category = 0;
            Build_PowerDown(building);
            if (building->team == local_team()) notify(power_down_notice());
            break;
        }
        case 12:
        case 13: {
            const int remaining = building->action_remaining_ticks;
            if (remaining > 0) {
                decrement_timer(remaining);
                break;
            }
            const auto* type = category == 12 ? building->type : building->type->upgrade;
            Team_ChangeCredits(building->team, subtract(type->cost, std::bit_cast<int>(building->action_words[1])));
            Replacement saved{};
            if (category == 13) saved = save_replacement(building);
            else place_builder(building, initial_type);
            empty_building(building);
            if (category == 12) Build_ActuallyDelete(building, 1);
            else replace(building, saved, true);
            break;
        }
        default:
            break;
        }
        BuildId_Setup(&business_cursor(), next);
        if (!BuildId_Valid(&business_cursor())) BuildId_Setup(&business_cursor(), building_head());
    }

    for (auto* building = building_head(); building;) {
        auto* next = building->next;
        Build_UpdateAnimation(building);
        building = next;
    }
}

BUILDING* Build_FindNearestSuitableOneOfType(const BUILDING_TYPE* type, int team,
    std::uint8_t neutral, int resource, int x, int y) {
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, neutral ? 8 : team, 0);
    BUILDING* best = nullptr;
    int best_distance{};
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (building->type != type) continue;
        if (!neutral) {
            if (!task_flags()[building->category]) continue;
            const auto& details = resources(building->type)[resource];
            const int stored = building->resources[resource].stored;
            if (stored >= details.capacity && !details.sale_price) continue;
        }
        if (!Fog_VisibleTileRect(building->tile_x, building->tile_y, add(building->tile_x, width(type)),
            add(building->tile_y, height(type)), team)) continue;
        const int distance = Line_GetHyps(abs_word(add(x, subtract(bay_x(building), building->tile_x))),
            abs_word(add(y, subtract(bay_y(building), building->tile_y))),
            neutral ? original_data::str_005FB380 : original_data::str_005FB3A4, neutral ? 0xDFC : 0xE26);
        if (!best || distance < best_distance) {
            best = building;
            best_distance = distance;
        }
    }
    return best;
}

BUILDING* Build_FindNearestOneOfType(const BUILDING_TYPE* type, int team, int x, int y) {
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, team, 0);
    BUILDING* best = nullptr;
    int best_distance{};
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (building->type != type) continue;
        const int distance = Line_GetHyps(abs_word(add(x, subtract(bay_x(building), building->tile_x))),
            abs_word(add(y, subtract(bay_y(building), building->tile_y))), original_data::str_005FB35C, 0xDBD);
        if (!best || distance < best_distance) {
            best = building;
            best_distance = distance;
        }
    }
    return best;
}

void Build_DoDamaged(BUILDING* building, int hp) {
    const int max_hp = building->type->max_hp;
    const int previous = max_hp ? multiply(building->hp, 100) / max_hp : 0;
    require(building != nullptr, 0x47A, original_data::str_005FADE8, original_data::str_005FADE4);
    building->hp = (std::max)(0, (std::min)(hp, max_hp));
    building->health_flags = ~0U;
    const int current = max_hp ? multiply(building->hp, 100) / max_hp : 0;
    auto* explosion = &building->explosion;
    if (std::bit_cast<int>(building->scan_words[0]) < building->hp && Expl_ValidExpl(explosion))
        Expl_TerminateExpl(explosion);
    for (auto* item = Healthexpl_FindFirstCrossing(previous, current,
            building->type->health_explosions); item;
        item = Healthexpl_FindNextCrossing(previous, current, item)) {
        auto* display = building->overlays[1]->element;
        int x{}, y{};
        Sortdisp_GetXY(display, &x, &y);
        const int frame = Sortdisp_GetFrame(display);
        const int orientation = Sortdisp_GetOrientation(display);
        auto* sprite = Sortdisp_GetSprite(display);
        const int team = building->team;
        if (Expl_ValidExpl(explosion)) Expl_TerminateExpl(explosion);
        Expl_MakeExplosion(explosion, item->type, nullptr, team, frame, orientation, x, y, sprite);
        building->scan_words[0] = static_cast<unsigned>(building->hp);
    }
    Build_SetFrame(building);
    if (Ovl_GetFrame(building->overlays[0]) == 2) play_animation(building, 2, 1);
    if (building->hp > 0) return;
    const int crater = (building->type->flags & 0x7F8000U) >> 15;
    if (crater) {
        int x{}, y{};
        Build_GetCentrePosition(building, &x, &y);
        Ovl_CreateCraterAt(x, y, crater);
    }
    int x{}, y{};
    Build_GetCentrePosition(building, &x, &y);
    ::dk::IGI_PlayEffectAtLocation(
        &building->type->destruction_sound, x, y, -1);
    Build_HoldEjectAllCritical(building);
    Build_SpyEjectAll(building);
    if (building->team == local_team()) {
        GameMsg_TriggerStdXY(building_destroyed_notice(), building->tile_x, building->tile_y);
    }
    Build_ActuallyDelete(building, 1);
}

void Build_Delete(BUILDING* building) {
    Build_ActuallyDelete(building, 1);
}

void Build_DeleteKeepPtr(BUILDING* building) {
    Build_ActuallyDelete(building, 0);
}

void Build_ActuallyDelete(BUILDING* building, int reclaim) {
    require(building != nullptr, 0xEC7, original_data::str_005FB3CC, original_data::str_005FB3C8);
    Build_UnitQueueBuildingRemoved(building);
    auto* type = building->type;
    Build_DestroyMiniBuilding(building->minimap);
    if (building->team_next) building->team_next->team_previous = building->team_previous;
    if (building->team_previous) building->team_previous->team_next = building->team_next;
    else teams()[building->team].building_head = building->team_next;
    Mapgrid_RemoveBuilding(building, building->tile_x, building->tile_y);
    auto* explosion = &building->explosion;
    if (Expl_ValidExpl(explosion)) Expl_TerminateExpl(explosion);
    update_team_totals(building->team, type, -1);
    if (reclaim) ::dk::Units_DeleteBuildingFromConstructQueue(building);
    Build_HoldDeleteAll(building);
    Build_SpyDeleteAll(building);
    if (building->operational_flags & 1U) {
        if (building->category != 7) ::dk::AI_BuildingRemove(building);
        else if (building->upgrade_words[2]) ::dk::AI_BuildingUpgradeCompleted(building);
        else ::dk::AI_BuildingRemoveUnderUpgrade(building);
        if (ap_active()) {
            ::dk::AP_RemoveBuilding(building);
        }
        if (!(building->operational_flags & 2U)) {
            ::dk::PREREQ_Remove(
                type->prerequisite_id, static_cast<std::uint8_t>(building->team));
            if (type->flags & 0x800) {
                ::dk::Tactics_ChangeMiniMapStatus(building->team, -1);
            }
            Build_AdjustResourceDatabase(building, -1);
        }
    } else {
        ::dk::AI_BuildingRemoveUnderConstruction(building);
    }
    auto** link = &building_head();
    while (*link && *link != building) link = &(*link)->next;
    if (*link) {
        *link = building->next;
        Ovl_Delete(building->overlays[0]);
        Ovl_Delete(building->overlays[1]);
        if (building->extra_overlay) Ovl_Delete(building->extra_overlay);
        if (auto* overlay = building->upgrade_overlay) Ovl_Delete(overlay);
        if (auto* overlay = building->action_overlay) Ovl_Delete(overlay);
        const auto valid = &::dk::UnitId_Valid;
        for (auto& id : building->occupants) {
            if (valid(&id)) Units_Delete(unit_ptr(&id));
        }
        if (type->flags & 0x400) {
            auto* id = &building->service_unit;
            if (valid(id)) Units_Delete(unit_ptr(id));
        }
        if (auto* unit = building->builder) {
            Units_Delete(unit);
            building->builder = nullptr;
        }
        Fog_UnSweepBuilding(building);
        Seemap_Unget(&building->sight_map);
        Ovl_ReplaceEffects(type->base_sprite_name, building->tile_x, building->tile_y);
        if (reclaim) Build_Free(building);
    } else {
        log(1, 0xF56, original_data::str_005FB3F0, original_data::str_005FB414);
    }
    --native_building_count();
}

BUILDING* Build_GetFreeMaker(int team, std::uint16_t type) {
    const auto* makers = ::dk::PREREQ_GetMakers(type);
    const auto equivalent = &::dk::PREREQ_TestEquivalent;
    BUILDING* last = nullptr;
    for (; *makers; ++makers) {
        for (auto* building = building_head(); building; building = building->next) {
            if (building->team != team || building->category != 0 ||
                !equivalent(*makers, team, building->type->prerequisite_id)) continue;
            if (building->primary_maker) return building;
            last = building;
        }
    }
    return last;
}

void Build_ResetPrimaries(int team, int type) {
    auto* first = building_head();
    BUILDING_TYPE* final_type = nullptr;
    for (int i = 0; i < native_building_type_count(); ++i) {
        auto* current = &native_building_types()[i];
        if (current->prerequisite_id != type) continue;
        final_type = current;
        while (auto* upgrade = final_type->upgrade) final_type = upgrade;
        break;
    }
    if (!building_head()) return;
    for (auto* building = first; building; building = building->next) {
        if (building->team != team) continue;
        const auto code = building->type->prerequisite_id;
        if (code == type) {
            building->primary_maker = 0;
        } else {
            for (auto* current = final_type; current; current = current->upgrade_base) {
                if (current->prerequisite_id != code) continue;
                building->primary_maker = 0;
                break;
            }
        }
    }
}

int Build_TotalResourceCollected(int team, int resource) {
    return collected(team)[resource];
}

int Build_HoldAvailable(BUILDING* building, UNIT* unit) {
    require(building != nullptr, 0xFDA, original_data::str_005FB430, original_data::str_005FB42C);
    require(unit != nullptr, 0xFDB, original_data::str_005FB458, original_data::str_005FB454);
    if (Units_ListSize(held(building)) >= building->type->hold_slots) return 0;
    const int hold_size = ::dk::Units_TotalMass(unit);
    return hold_size <= building->type->hold_mass;
}

int Build_HoldHowMany(BUILDING* building) {
    return Units_ListSize(held(building));
}

void Build_HoldAddUnit(BUILDING* building, UNIT* unit) {
    require(building != nullptr, 0xFFC, original_data::str_005FB484, original_data::str_005FB47C);
    require(unit != nullptr, 0xFFD, original_data::str_005FB4AC, original_data::str_005FB4A8);
    if (unit->flags & 2) Units_RemoveFromMap(unit);
    play_animation(building, 7, 2);
    Units_ListAdd(held(building), unit, unit->id, unit->team);
}

int Build_HoldEjectUnit(BUILDING* building, int id) {
    auto* item = Units_ListFind(held(building), id);
    if (!item) return 1;
    if (!task_flags()[0x38 + building->category]) return 0;
    auto* unit = unit_ptr(&item->handle);
    require(unit != nullptr, 0x101F, original_data::str_005FB4D4, original_data::str_005FB4D0);
    require(item->handle.id == unit->id, 0x1020, original_data::str_005FB510, original_data::str_005FB4F8);
    return eject_held(building, unit, building->tile_x, building->tile_y);
}

void Build_SpyDeleteAll(BUILDING* building) {
    const auto lookup = &::dk::UnitId_Ptr;
    for (auto& id : building->team_units) {
        if (auto* unit = lookup(&id)) Units_Delete(unit);
    }
}

void Build_SpyEjectAll(BUILDING* building) {
    const auto lookup = &::dk::Units_IdToUnitPtrOffMap;
    for (int i = 0; i < 9; ++i) {
        auto* unit = lookup(building->team_units[i].id, i);
        if (!unit || !::dk::Units_SpyEject(unit)) continue;
        ::dk::Units_SOrderUnMorph(unit);
        ::dk::AI_Team_Smash_Spy(building->team, unit);
        const auto* name = building->type->description;
        if (unit->team == local_team()) {
            GameMsg_TriggerStd(spy_notice());
            GameMsg_TriggerVarXY(own_spy_notice(), building->tile_x, building->tile_y, building->team, name);
        } else if (building->team == local_team()) {
            GameMsg_TriggerStd(spy_notice());
            GameMsg_TriggerVarXY(enemy_spy_notice(), building->tile_x, building->tile_y, name);
        }
        unit->spy_cooldown = unit->type->spy_cooldown;
    }
}

int Build_HoldEjectAll(BUILDING* building) {
    if (task_flags()[0x38 + building->category]) {
        ITERATOR iterator{};
        Iterate_UnitInitList(&iterator, held(building));
        while (auto* unit = Iterate_UnitNextList(&iterator)) Build_HoldEjectUnit(building, unit->id);
    }
    return Units_ListSize(held(building)) == 0;
}

void Build_HoldDeleteAll(BUILDING* building) {
    require(building != nullptr, 0x10B5, original_data::str_005FB53C, original_data::str_005FB534);
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, held(building));
    while (auto* unit = Iterate_UnitNextList(&iterator)) Units_Delete(unit);
}

int Build_HoldEjectLast(BUILDING* building) {
    if (auto* unit = Units_ListGetFirst(held(building))) return Build_HoldEjectUnit(building, unit->id);
    return 1;
}

int Build_HoldEjectAllCritical(BUILDING* building) {
    require(building != nullptr, 0x10CB, original_data::str_005FB568, original_data::str_005FB560);
    if (Build_HoldEjectAll(building)) return 1;
    Build_HoldDeleteAll(building);
    return 0;
}

int Build_HoldTeleportUnit(BUILDING* building, int id, int x, int y) {
    auto* item = Units_ListFind(held(building), id);
    if (!item) return 1;
    if (!Map_ValidLocation(x, y)) return 0;
    auto* unit = unit_ptr(&item->handle);
    require(unit != nullptr, 0x1107, original_data::str_005FB590, original_data::str_005FB58C);
    require(item->handle.id == unit->id, 0x1108, original_data::str_005FB5CC, original_data::str_005FB5B4);
    if (!eject_held(building, unit, x, y)) return 0;
    ::dk::Units_PlayExplosion(unit,
        building->type->destruction_explosion);
    return 1;
}

int Build_HoldTeleportAll(BUILDING* building, int x, int y) {
    if (available(building) && Map_ValidLocation(x, y) && Fog_Seen(x, y, building->team)) {
        ITERATOR iterator{};
        Iterate_UnitInitList(&iterator, held(building));
        while (auto* unit = Iterate_UnitNextList(&iterator)) Build_HoldTeleportUnit(building, unit->id, x, y);
        Build_SetupTimer(building, multiply(building->type->idle_delay, 65536));
        Build_ChangeOrder(building, 1);
        if (building->team == local_team()) GameMsg_TriggerStdXY(teleport_notice(), x, y);
    }
    return Units_ListSize(held(building)) == 0;
}

void Build_SellBuilding(BUILDING* building) {
    if (!available(building) && building->category != 9) return;
    if (ap_active() && building->primary_maker) {
        if (auto* replacement = ::dk::AP_FindReplacementPrimary(building)) {
            ::dk::AP_SetReplacementPrimary(building, replacement);
        }
    }
    Build_ChangeOrder(building, 3);
    Build_SetFrame(building);
    play_animation(building, 0, 1);
    Build_SetupTimer(building, building->type->sell_rate);
    if (building->team == local_team()) GameMsg_TriggerStdXY(sell_notice(), building->tile_x, building->tile_y);
}

void Build_CancelBuilding(BUILDING* building) {
    if (building->category != 2 && building->category != 7) return;
    Build_ChangeOrder(building, building->category == 2 ? 12 : 13);
    Build_SetFrame(building);
    play_animation(building, 0, 1);
    const int duration = building->type->sell_rate;
    const int elapsed = subtract(duration, multiply(building->action_remaining_ticks, duration) / building->action_total_ticks);
    Build_SetupTimer(building, elapsed);
}

void Build_UpgradeBuilding(BUILDING* building) {
    if (can_upgrade(building)) return;
    building->upgrade_words[2] = 0;
    Build_ChangeOrder(building, 7);
    play_animation(building, 3, 1);
    Build_SetFrame(building);
    Build_SetupTimer(building, building->type->upgrade->construction_time);
    building->action_words[1] = static_cast<unsigned>(building->type->upgrade->cost);
}

BUILDING* Build_BuildingWithBayAt(int x, int y) {
    for (auto* building = building_head(); building; building = building->next) {
        const unsigned bay = building->type->bay;
        const int bx = signed_bits(bay, 4), by = signed_bits(bay >> 4, 4);
        if (bx >= 0 && by >= 0 && add(building->tile_x, bx) == x && add(building->tile_y, by) == y) return building;
    }
    return nullptr;
}

int Build_EfficiencyPercentage(BUILDING* building) {
    const auto cached = std::bit_cast<int>(building->health_flags);
    if (cached != -1) return cached;
    if (building->operational_flags & 2U) {
        building->health_flags = 0;
        return 0;
    }
    const auto* type = building->type;
    const int max_hp = type->max_hp;
    const int hp_percent = max_hp > 0 ? multiply(building->hp, 100) / max_hp : 100;
    const int health = std::clamp(add(multiply(type->health_efficiency.slope, hp_percent) >> 16,
        type->health_efficiency.intercept), 0, 100);
    int efficiency = 100;
    for (int i = 0; i < 5; ++i) {
        if (!resources(building->type)[i].used) continue;
        const int factor = std::clamp(add(multiply(team_resources(building->team)[i].efficiency,
            type->resource_efficiency.slope) >> 16, type->resource_efficiency.intercept), 0, 100);
        efficiency = multiply(efficiency, factor) / 100;
    }
    efficiency = multiply(efficiency, health) / 100;
    building->health_flags = static_cast<unsigned>(efficiency);
    return efficiency;
}

int Build_EfficiencyAdjust(BUILDING* building, int value) {
    return multiply(Build_EfficiencyPercentage(building), value) / 100;
}

void Build_FindClosestTileOnBuilding(const BUILDING* building, int x, int y,
    int* out_x, int* out_y, int solid) {
    const auto* type = building->type;
    *out_x = building->tile_x;
    *out_y = building->tile_y;
    const auto* footprint = type->footprint;
    if (!footprint) build_error(4, 0x1266, original_data::str_005FB5F0, original_data::str_005FB614, type->base_sprite_name);
    if (footprint->width != width(type) || footprint->height != height(type)) {
        build_error(4, 0x126B, original_data::str_005FB628, original_data::str_005FB64C, type->base_sprite_name);
    }
    auto* tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
    int best = add(abs_word(subtract(*out_x, x)), abs_word(subtract(*out_y, y)));
    const int left = building->tile_x, top = building->tile_y;
    const int right = add(left, width(type)), bottom = add(top, height(type));
    for (int row = top; row < bottom; ++row) {
        for (int col = left; col < right; ++col) {
            const auto tile = (*tiles++)[0];
            if (!Map_ValidLocation(col, row) || (solid ? tile != 3 : tile == 0x1F)) continue;
            const int distance = add(abs_word(subtract(col, x)), abs_word(subtract(row, y)));
            if (distance >= best) continue;
            best = distance;
            *out_x = col;
            *out_y = row;
        }
    }
}

void Build_GetCentrePosition(const BUILDING* building, int* x, int* y) {
    *x = add(building->tile_x, width(building->type) / 2);
    *y = add(building->tile_y, height(building->type) / 2);
}

int Build_CanUpgrade(const BUILDING* building) {
    return can_upgrade(building);
}

int Build_HavePrereqsForUpgrade(const BUILDING* building) {
    return prereqs_for_upgrade(building);
}

MINI_BUILDING* Build_AddMiniBuilding(BUILDING* building) {
    auto* node = mini_free();
    if (node) {
        mini_free() = fields(node).next;
        if (mini_free()) fields(mini_free()).previous = nullptr;
    } else {
        node = static_cast<MINI_BUILDING*>(dk_malloc(sizeof(MINI_BUILDING)));
        require(node != nullptr, 0x12F7, original_data::str_005FB674, original_data::str_005FB66C);
    }
    auto& view = fields(node);
    ::dk::BuildId_Setup(&view.building, building);
    view.x = building->tile_x;
    view.y = building->tile_y;
    view.width = width(building->type);
    view.height = height(building->type);
    view.team = static_cast<std::uint8_t>(building->team);
    view.fogged = 1;
    view.remove_on_reveal = 0;
    view.displayable = 0;
    view.previous = nullptr;
    view.next = mini_head();
    if (view.next) fields(view.next).previous = node;
    mini_head() = node;
    Mapgrid_PutMiniBuilding(node);
    return node;
}

void Build_UpdateMiniBuilding(MINI_BUILDING* node) {
    auto& view = fields(node);
    if (!Fog_VisibleTileRect(view.x, view.y, add(view.x, view.width), add(view.y, view.height), local_team())) {
        view.fogged = 1;
    } else if (view.remove_on_reveal) {
        recycle_mini(node);
    } else {
        view.displayable = 1;
        view.fogged = 0;
    }
}

void Build_IterateDisplayableMiniBuildings(void (* visit)(MINI_BUILDING*)) {
    if (!visit) return;
    for (auto* node = mini_head(); node;) {
        auto* next = fields(node).next;
        if (fields(node).displayable) visit(node);
        node = next;
    }
}

void Build_DestroyMiniBuilding(MINI_BUILDING* node) {
    if (fields(node).fogged) fields(node).remove_on_reveal = 1;
    else recycle_mini(node);
}

void Build_ScanFogForTeam(int team) {
    require(team >= 0 && team < 9, 0x13A8, original_data::str_005FB6B8, original_data::str_005FB698);
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, team, 0);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        Fog_UnSweepBuilding(building);
        Fog_SweepBuilding(building);
    }
}

BUILDING* Build_ID2Pointer(int id) {
    if (id < 0) return nullptr;
    for (auto* building = building_head(); building; building = building->next) {
        if (building->id == id) return building;
    }
    return nullptr;
}

int Build_TogglePowerUse(BUILDING* building) {
    require(building != nullptr, 0x13CE, original_data::str_005FB6E0, original_data::str_005FB6DC);
    if (building->category == 9) {
        Build_SetupTimer(building, building->type->idle_on_frame);
        Build_ChangeOrder(building, 10);
        return 1;
    }
    if (!available(building)) return 0;
    const auto* type = building->type;
    const auto& power = type->resources[2];
    if (!power.used || power.supply_scale > power.used) return 0;
    Build_SetupTimer(building, type->idle_off_frame);
    Build_ChangeOrder(building, 11);
    if (auto* unit = unit_ptr(&building->service_unit); unit && (unit->type->flags & 0x1000U)) {
        ::dk::Units_SOrderPickUp(unit);
    }
    return 1;
}

int Build_IsInBuildingArea(const BUILDING_TYPE* type, int left, int top, int x, int y) {
    const auto* footprint = type->footprint;
    if (!footprint) build_error(4, 0x1408, original_data::str_005FB704, original_data::str_005FB728, type->base_sprite_name);
    const auto* tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
    require(tiles != nullptr, 0x140C, original_data::str_005FB744, original_data::str_005FB73C);
    const int right = add(left, footprint->width), bottom = add(top, footprint->height);
    const auto occupied = [&](int col, int row) {
        return col >= left && col < right && row >= top && row < bottom &&
            tiles[(row - top) * footprint->width + col - left][0] != 0x1F;
    };
    if (occupied(x, y)) return 1;
    if (!(type->flags & 0x2000U) ||
        x < subtract(left, 1) || x > right || y < subtract(top, 1) || y > bottom) return 0;
    for (int row = y - 1; row <= y + 1; ++row) {
        for (int col = x - 1; col <= x + 1; ++col) {
            if (occupied(col, row)) return 1;
        }
    }
    return 0;
}

int Build_CalcAttackPos(BUILDING* building, UNIT* unit, int* x, int* y) {
    require(unit != nullptr, 0x1456, original_data::str_005FB76C, original_data::str_005FB768);
    require(building != nullptr, 0x1457, original_data::str_005FB794, original_data::str_005FB790);
    UNIT* closest = nullptr;
    int best = 0x7FFFFFFF;
    for (auto& id : building->occupants) {
        auto* target = unit_ptr(&id);
        if (!target) continue;
        const int dx = subtract(target->tile_x, unit->tile_x), dy = subtract(target->tile_y, unit->tile_y);
        if (!Fog_Visible(target->tile_x, target->tile_y, unit->team) &&
            ((unit->flags & 0x40) || unit->type->sight < abs_word(dx) ||
                (dy > 0 && unit->type->sight < dy))) continue;
        const int distance = add(multiply(dx, dx), multiply(dy, dy));
        if (distance >= best) continue;
        best = distance;
        closest = target;
    }
    if (closest) {
        *x = closest->tile_x;
        *y = closest->tile_y;
        return 1;
    }
    const int team = (unit->flags & 0x40) ? unit->team : -1;
    return Build_CalcBuildingPos(building->type, building->tile_x, building->tile_y, nullptr,
        unit->tile_x, unit->tile_y, 0, team, x, y);
}

int Build_CalcBuildingPos(const BUILDING_TYPE* type, int left, int top, const UNIT* unit,
    int from_x, int from_y, int outside, int visible_team, int* out_x, int* out_y) {
    const auto* footprint = type->footprint;
    if (!footprint) return 0;
    int best = 0x7FFFFFFF;
    int best_x{}, best_y{};
    const auto passable = [unit](int col, int row) {
        if (!unit) return true;
        if (::dk::Units_IsImpassible(unit->type, col, row)) return false;
        auto* other = ::dk::Units_UnitAtMapLevel(unit->map_level, col, row);
        return !other || other == unit;
    };
    const auto usable_tile = [footprint](int col, int row) {
        const auto* tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
        const auto tile = tiles[row * footprint->width + col][0];
        return tile != 0x1F && tile != 4;
    };
    const auto record = [&](int col, int row) {
        const int distance = add(abs_word(subtract(from_x, col)), abs_word(subtract(from_y, row)));
        if (distance > best) return;
        best = distance;
        best_x = col;
        best_y = row;
    };
    if (outside == 1) {
        const int right = add(left, footprint->width), bottom = add(top, footprint->height);
        const int limit_x = (std::min)(right, subtract(map_width(), 1));
        const int limit_y = (std::min)(bottom, subtract(map_height(), 1));
        for (int row = (std::max)(subtract(top, 1), 1); row <= limit_y; ++row) {
            for (int col = (std::max)(subtract(left, 1), 1); col <= limit_x; ++col) {
                if ((Line_GetElement(col, row, original_data::str_005FB7B8, 0x14C8)->height_word & 0x3E0) != 0x3E0 &&
                    (Line_GetElement(col, row, original_data::str_005FB7DC, 0x14C8)->height_word & 0x3E0) != 0x40) continue;
                if (visible_team != -1 && !Fog_Visible(add(left, col), add(top, row), visible_team)) continue;
                if (!passable(col, row)) continue;
                const int near_left = (std::max)(0, subtract(subtract(col, 1), left));
                const int near_top = (std::max)(0, subtract(subtract(row, 1), top));
                const int near_right = subtract((std::min)(add(col, 1), subtract(right, 1)), left);
                const int near_bottom = subtract((std::min)(add(row, 1), subtract(bottom, 1)), top);
                bool adjacent = false;
                for (int dy = near_top; dy <= near_bottom && !adjacent; ++dy) {
                    for (int dx = near_left; dx <= near_right; ++dx) {
                        if (!usable_tile(dx, dy)) continue;
                        adjacent = true;
                        record(col, row);
                        break;
                    }
                }
            }
        }
    } else {
        for (int dy = 0; dy < footprint->height; ++dy) {
            for (int dx = 0; dx < footprint->width; ++dx) {
                if (!usable_tile(dx, dy)) continue;
                const int col = add(left, dx), row = add(top, dy);
                if (visible_team != -1 && !Fog_Visible(col, row, visible_team)) continue;
                if (passable(col, row)) record(col, row);
            }
        }
    }
    if (best == 0x7FFFFFFF) return 0;
    *out_x = best_x;
    *out_y = best_y;
    return 1;
}

BUILDING* Build_FindRepairBuilding(int team, std::uint8_t air, int x, int y) {
    return find_service(team, air, x, y, false);
}

BUILDING* Build_FindRearmBuilding(int team, std::uint8_t air, int x, int y) {
    return find_service(team, air, x, y, true);
}

void Save_GetBuildings() {
    const auto save = &::dk::Save_Block_;
    Save_RegisterPointerArray(1, &building_head(), 1, 1, 8);
    ::dk::BuildId_Clear(&business_cursor());
    save(1, &native_building_type_count(), 3, 4);
    save(1, &build_state(), 3, 4);
    save(1, &native_building_count(), 3, 4);
    auto* type = native_building_types();
    for (int i = 0; i < native_building_type_count(); ++i) save(3, type++, 0xA, sizeof(BUILDING_TYPE));
    Save_RegisterPointerArray(1, &mini_head(), 1, 1, 0x11);
    for (auto* node = mini_head(); node; node = fields(node).next) {
        save(0, node, 0x11, sizeof(*node));
    }
}

int Build_CountBuildingsAvail(int team) {
    const auto allowed = &::dk::PREREQ_CanMake;
    int count = 0;
    for (int i = 0; i < native_building_type_count(); ++i) {
        if (allowed(native_building_types()[i].prerequisite_id, static_cast<std::uint8_t>(team))) ++count;
    }
    return count;
}

int Build_CountUnitsAvail(int team) {
    const auto allowed = &::dk::PREREQ_CanMake;
    const int total = Units_UnitTypeCount();
    int count = 0;
    for (int i = 0; i < total; ++i) {
        if (allowed(Units_GetTypePtr(i)->prerequisite_id, static_cast<std::uint8_t>(team))) ++count;
    }
    return count;
}

int Build_CountUpgradesAvail(int team) {
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, team, 0);
    int count = 0;
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (!can_upgrade(building)) ++count;
    }
    return count;
}

void Build_PauseConstruction(BUILDING* building) {
    building->production_paused = 1;
}

void Build_UnpauseConstruction(BUILDING* building) {
    building->production_paused = 0;
}

std::uint8_t Build_IsPaused(const BUILDING* building) {
    return static_cast<std::uint8_t>(building->production_paused);
}

void Build_CancelConstruction(BUILDING* building) {
    if (building->category != 6) return;
    const auto* type = building->product;
    Team_ChangeCredits(building->team, subtract(type->material_cost, std::bit_cast<int>(building->action_words[1])));
    building->action_remaining_ticks = 0;
    building->action_words[1] = 0;
    Build_ChangeOrder(building, 0);
    building->production_paused = 0;
}

void Build_BuildTimesProcess() {
    std::fill_n(unit_build_times(), 200, -1);
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, local_team(), 0);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (building->category != 6) continue;
        const int elapsed = subtract(building->action_total_ticks, building->action_remaining_ticks) >> 16;
        auto& time = unit_build_times()[building->product->index];
        if (time == -1 || elapsed > time) time = elapsed;
    }
}

int Build_UnitBuildTimeGet(const UNIT_TYPE* type, int* elapsed, int* total) {
    const int time = unit_build_times()[type->index];
    if (time == -1) {
        *elapsed = 0;
        *total = 0;
        return 0;
    }
    *elapsed = time;
    *total = type->production_time;
    return 1;
}

void Build_UnitQueueGetLocation(BUILDING* building, int slot, int* x, int* y) {
    const int bx = add(building->tile_x, bay_x(building));
    const int by = add(building->tile_y, bay_y(building));
    *x = bx;
    *y = by;
    if (slot == 5) {
        const auto [rally_x, rally_y] = building->cluster;
        if (rally_x != -1 && rally_y != -1) {
            *x = rally_x;
            *y = rally_y;
            return;
        }
    } else if (slot == 0) return;
    const int distance = slot == 5 ? 7 : add(slot, 1);
    if (add(by, 7) < subtract(map_height(), 1)) *y = add(by, distance);
    else if (subtract(by, 7) > 0) *y = subtract(by, distance);
    else if (add(bx, 7) < subtract(map_width(), 1)) *x = add(bx, distance);
    else *x = subtract(bx, distance);
}

void Build_UnitQueueValidateRemoveUnit(BUILDING* building, UNIT* removed) {
    require(building != nullptr, 0x1716, original_data::str_005FB878, original_data::str_005FB86C);
    if (!unit_queue(building)) {
        auto* allocation = static_cast<UnitQueue*>(dk_calloc(1, sizeof(UnitQueue)));
        building->waiting_units = allocation;
        allocation->occupied = 0;
        ::dk::C_Linked_List_Init(&allocation->overflow);
    }
    auto* queue = unit_queue(building);
    require(queue != nullptr, 0x1722, original_data::str_005FB8A4, original_data::str_005FB89C);
    require(queue->occupied >= 0, 0x1723, original_data::str_005FB8E4, original_data::str_005FB8C8);
    require(queue->occupied <= 5, 0x1724, original_data::str_005FB934, original_data::str_005FB908);
    require(queue->occupied == 5 || queue->overflow.count == 0, 0x1726, original_data::str_005FB978, original_data::str_005FB958);
    const auto clear = &::dk::BuildId_Clear;
    for (int i = queue->overflow.count; i-- > 0;) {
        auto* entry = queue_entry(queue, i);
        auto* unit = unit_ptr(&entry->id);
        if (unit && unit != removed && unit->current_order.kind == entry->previous_order) continue;
        if (unit) clear(&unit->home_building);
        remove_queue_entry(queue, entry);
        void* allocation = entry;
        dk_free(&allocation);
    }
    int first_changed = 5;
    for (int i = 0; i < queue->occupied;) {
        auto& entry = queue->front[i];
        auto* unit = unit_ptr(&entry.id);
        if (unit && unit != removed && unit->current_order.kind == entry.previous_order) {
            ++i;
            continue;
        }
        if (unit) clear(&unit->home_building);
        if (first_changed == 5) first_changed = i;
        for (int j = i; j < queue->occupied - 1; ++j) queue->front[j] = queue->front[j + 1];
        if (queue->overflow.count > 0) {
            auto* extra = queue_entry(queue, queue->overflow.count - 1);
            queue->front[4] = *extra;
            remove_queue_entry(queue, extra);
            void* allocation = extra;
            dk_free(&allocation);
        } else {
            --queue->occupied;
        }
    }
    for (int i = first_changed; i < queue->occupied; ++i) {
        auto* unit = unit_ptr(&queue->front[i].id);
        require(unit != nullptr, 0x1785, original_data::str_005FB9A8, original_data::str_005FB99C);
        order_queued_unit(building, unit, i);
        if (i == 0) unit->current_order.data.building.arguments[2] = 1;
    }
}

void Build_UnitQueueAddUnit(BUILDING* building, UNIT* unit) {
    Build_UnitQueueValidateRemoveUnit(building, unit);
    ::dk::BuildId_Setup(&unit->home_building, building);
    auto* queue = unit_queue(building);
    const auto setup = &::dk::UnitId_Setup;
    if (queue->occupied == 5) {
        add_queue_overflow(queue, unit);
        order_queued_unit(building, unit, 5);
    } else {
        if (!queue->occupied) unit->current_order.data.building.arguments[2] = 1;
        setup(&queue->front[queue->occupied].id, unit);
        queue->front[queue->occupied].previous_order = unit->current_order.kind;
        order_queued_unit(building, unit, queue->occupied);
        ++queue->occupied;
    }
}

void Build_UnitQueueRemoveUnit(BUILDING* building, UNIT* unit) {
    Build_UnitQueueValidateRemoveUnit(building, unit);
}

void Build_UnitQueueBuildingRemoved(BUILDING* building) {
    require(building != nullptr, 0x17F1, original_data::str_005FB9D8, original_data::str_005FB9CC);
    if (!unit_queue(building)) return;
    const auto stop = &::dk::Units_SOrderStop;
    for (int i = 0; i < unit_queue(building)->occupied; ++i) {
        if (auto* unit = unit_ptr(&unit_queue(building)->front[i].id)) stop(unit);
    }
    while (auto* queue = unit_queue(building)) {
        if (!queue->overflow.count) break;
        auto* entry = queue_entry(queue, 0);
        remove_queue_entry(unit_queue(building), entry);
        auto* unit = unit_ptr(&entry->id);
        void* allocation = entry;
        dk_free(&allocation);
        if (unit) stop(unit);
    }
    ::dk::Debug_ReleaseFree(reinterpret_cast<void**>(&building->waiting_units));
}

void Build_UnitQueueCleanUp(BUILDING* building) {
    if (!unit_queue(building)) {
        log(2, 0x181B, original_data::str_005FB9FC, original_data::str_005FBA20);
        return;
    }
    Build_UnitQueueValidateRemoveUnit(building, nullptr);
    int retained = 0;
    for (int i = 0; i < unit_queue(building)->occupied; ++i) {
        auto* unit = unit_ptr(&unit_queue(building)->front[i].id);
        if (!unit) continue;
        if (unit->current_order.data.building.arguments[2] == 2) {
            retained = 1;
        } else {
            add_queue_overflow(unit_queue(building), unit);
            unit->current_order.data.building.arguments[2] = 0;
        }
    }
    unit_queue(building)->occupied = retained;
    for (int slot = retained; slot < 5 && unit_queue(building)->overflow.count > 0; ++slot) {
        int x{}, y{};
        Build_UnitQueueGetLocation(building, slot, &x, &y);
        auto* unit = Build_UnitQueueGetClosestUnit(x, y, building);
        if (!unit) continue;
        const int move = unit->movement_order;
        const int state = slot == 0 ? (unit->tile_x == x && unit->tile_y == y && move == 0 ? 2 : 1) : 0;
        unit->current_order.data.building.arguments[2] = static_cast<unsigned>(state);
        if (state != 2) {
            const int distance = (std::max)(abs_word(subtract(unit->tile_x, x)), abs_word(subtract(unit->tile_y, y)));
            const bool moving = move >= 1 && move <= 3;
            bool reissue = false;
            if (distance > 5) reissue = !moving;
            else if (moving) reissue = unit->movement_words[1] != x || unit->movement_words[2] != y;
            else if (move == 0) reissue = unit->tile_x != x || unit->tile_y != y;
            if (reissue) move_queued_unit(unit, x, y);
        }
        auto& front = unit_queue(building)->front[slot];
        ::dk::UnitId_Setup(&front.id, unit);
        front.previous_order = unit->current_order.kind;
        unit_queue(building)->occupied = slot + 1;
        for (int i = unit_queue(building)->overflow.count; i-- > 0;) {
            auto* entry = queue_entry(unit_queue(building), i);
            if (unit_ptr(&entry->id) != unit) continue;
            remove_queue_entry(unit_queue(building), entry);
            void* allocation = entry;
            dk_free(&allocation);
            break;
        }
    }
}

UNIT* Build_UnitQueueGetClosestUnit(int x, int y, BUILDING* building) {
    UNIT* closest = nullptr;
    int distance = 0x7FFFFFFF;
    auto* queue = unit_queue(building);
    if (!queue) return nullptr;
    for (int i = queue->overflow.count; i-- > 0;) {
        auto* item = queue_entry(unit_queue(building), i);
        auto* unit = unit_ptr(&item->id);
        if (!unit || unit->current_order.data.building.arguments[2] == 2) continue;
        const int range = (std::max)(abs_word(subtract(unit->tile_x, x)), abs_word(subtract(unit->tile_y, y)));
        if (distance <= range) continue;
        distance = range;
        closest = unit;
    }
    return closest;
}

void Build_InitTaskTable() {
    auto& flags = task_flags();
    std::fill_n(flags, 0x118, std::uint8_t{});
    for (int i = 0; i < 0x118; i += 0xE) flags[i] = 1;
    for (const int i : {0x1D, 0x39, 0xE1, 0xEF, 0x49, 0x4A, 0x57, 0x58, 0x65, 0x66,
                        7, 0x15, 0x14, 0x23, 0x31, 0x30, 0x3F}) flags[i] = 1;
    for (int i = 2; i <= 5; ++i) {
        flags[0x38 + i] = 1;
        flags[0xE0 + i] = 1;
    }
    for (int i = 0x4C; i <= 0x84; i += 0xE) {
        flags[i] = 1;
        flags[i + 1] = 1;
    }
    for (int i = 0xE6; i <= 0x110; i += 0xE) {
        flags[i] = 1;
        flags[i + 1] = 1;
    }
    for (int i = 0x1C; i <= 0x54; i += 0xE) std::fill_n(flags + i + 8, 4, std::uint8_t{1});
    for (int i = 8; i <= 11; ++i) {
        flags[0xE0 + i] = 1;
        flags[0xEE + i] = 1;
    }
}

void Build_UpdateRenderInfo(BUILDING* building) {
    require(building != nullptr, 0x1935, original_data::str_005FBA4C, original_data::str_005FBA48);
    update_render(building, false);
}

void Build_UpdateRelationRelatedInformationForTeam(int team) {
    require(team >= 0 && team < 9, 0x1954, original_data::str_005FBA90, original_data::str_005FBA70);
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, team, 0);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        update_render(building, true);
        Fog_UnSweepBuilding(building);
        Fog_SweepBuilding(building);
    }
}

void Build_UpdateAllRenderInfo(BUILDING* building) {
    require(building != nullptr, 0x1935, original_data::str_005FBA4C, original_data::str_005FBA48);
    update_render(building, true);
}

void Build_PowerDown(BUILDING* building) {
    require(building != nullptr, 0x197D, original_data::str_005FBAB8, original_data::str_005FBAB4);
    require(building->category == 0, 0x197E, original_data::str_005FBAF4, original_data::str_005FBADC);
    const auto* type = building->type;
    Build_AdjustResourceDatabase(building, -1);
    ::dk::PREREQ_Remove(type->prerequisite_id, static_cast<std::uint8_t>(building->team));
    if (type->flags & 0x800U) {
        ::dk::Tactics_ChangeMiniMapStatus(building->team, -1);
    }
    if (type->flags & 0x1000U) {
        const auto sight = static_cast<std::uint8_t>((std::max)(3, width(type) / 2));
        building->construction_flags = (building->construction_flags & ~0xFFU) | sight;
        Build_MaybeUnFog(building);
    }
    building->operational_flags |= 2U;
    Build_PowerDownActives(building);
    Build_ChangeOrder(building, 9);
    Build_UpdateAllRenderInfo(building);
}

void Build_PowerUp(BUILDING* building) {
    require(building != nullptr, 0x19A3, original_data::str_005FBB1C, original_data::str_005FBB18);
    require(building->category == 0, 0x19A4, original_data::str_005FBB58, original_data::str_005FBB40);
    const auto* type = building->type;
    Build_AdjustResourceDatabase(building, 1);
    ::dk::PREREQ_Add(type->prerequisite_id, static_cast<std::uint8_t>(building->team));
    if (type->flags & 0x800U) {
        ::dk::Tactics_ChangeMiniMapStatus(building->team, 1);
    }
    if (building->type->flags & 0x1000U) {
        building->construction_flags = (building->construction_flags & ~0xFFU) | building->type->sight;
        Build_MaybeUnFog(building);
    }
    building->operational_flags &= ~2U;
    Build_ChangeOrder(building, 0);
    Build_UpdateAllRenderInfo(building);
}

void Build_PowerDownActives(BUILDING* building) {
    require(building != nullptr, 0x1935, original_data::str_005FBA4C, original_data::str_005FBA48);
    update_render(building, false);
    for (auto& id : building->occupants) {
        if (auto* unit = unit_ptr(&id)) ::dk::Units_SOrderStop(unit);
    }
}

int Build_CountActives(const BUILDING_TYPE* type) {
    int count = type->associated_unit != nullptr;
    for (const auto& part : type->active_parts) {
        if (part.type) ++count;
    }
    return count;
}

void Build_SetBuildingPtr(BUILDING* building, void* result) {
    *static_cast<BUILDING**>(result) = building;
}

int Build_CanUnitBuildHere(UNIT* unit, const BUILDING_TYPE* type, int x, int y, std::uint8_t* status) {
    const auto* footprint = type->footprint;
    const auto* name = type->base_sprite_name;
    if (!footprint) build_error(4, 0x7BC, original_data::str_005FAFD0, original_data::str_005FAFF4, name);
    if (footprint->width != width(type) || footprint->height != height(type)) {
        build_error(4, 0x7C2, original_data::str_005FB008, original_data::str_005FB02C, name);
    }

    const auto unit_at = &::dk::Units_UnitAtMapLevel;
    const auto is_bridge = [](const BUILDING_TYPE* candidate) {
        return (candidate->flags & 0x100U) != 0;
    };

    bool allowed = true;
    bool connected = false;
    bool west_has_zero_variant = false;
    int elevation = -1;
    int overall_status = 0;
    const auto probe_bridge_edge = [&](int col, int row, const char* file, int line) {
        if (Line_GetElement(col, row, file, line)->tile_variants & 0xFU) connected = true;
        if (!connected) {
            const auto* candidate = building_at_tile(col, row, false);
            if (candidate && is_bridge(candidate->type)) connected = true;
        }
    };

    auto* tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
    const auto max_x = add(x, width(type));
    const auto max_y = add(y, height(type));
    for (int row = y; row < max_y && !overall_status; ++row) {
        for (int col = x; col < max_x && !overall_status; ++col) {
            if (!allowed && !status) return 0;
            const auto tile = (*tiles++)[0];
            auto* cell_status = status ? status + (row - y) * width(type) + (col - x) : nullptr;
            const auto mark = [cell_status](std::uint8_t code) {
                if (cell_status) *cell_status = code;
            };
            if (!Map_ValidLocation(col, row)) {
                overall_status = 2;
                break;
            }
            if (tile == 0x1F) {
                mark(0);
                continue;
            }
            if (const auto* occupant = unit_at(1, col, row); occupant && occupant != unit) {
                mark(3);
                allowed = false;
                continue;
            }
            if (unit && !Fog_Seen(col, row, unit->team)) {
                mark(4);
                allowed = false;
                continue;
            }
            if (const auto* occupant = unit_at(2, col, row); occupant && occupant != unit && (occupant->flags & 8U)) {
                mark(5);
                allowed = false;
                continue;
            }

            if (is_bridge(type)) {
                const bool first = elevation == -1;
                const int here = Line_GetElement(col, row, first ? original_data::str_005FB04C : original_data::str_005FB070,
                                                 first ? 0x814 : 0x817)->height_word & 0x1F;
                if (first) elevation = here;
                else if (here != elevation) {
                    mark(7);
                    allowed = false;
                    continue;
                }
                if (!west_has_zero_variant) {
                    west_has_zero_variant =
                        (Line_GetElement(add(col, -1), row, original_data::str_005FB094, 0x823)
                            ->tile_variants & 0xFU) == 0;
                }
                if (!connected) {
                    if (col == x) probe_bridge_edge(add(col, -1), row, original_data::str_005FB0B8, 0x82F);
                    else if (col == max_x - 1) probe_bridge_edge(add(col, 1), row, original_data::str_005FB0DC, 0x837);
                    if (row == y) probe_bridge_edge(col, add(row, -1), original_data::str_005FB100, 0x83F);
                    else if (row == max_y - 1) probe_bridge_edge(col, add(row, 1), original_data::str_005FB124, 0x847);
                }
            } else {
                if (!(Line_GetElement(col, row, original_data::str_005FB148, 0x852)->tile_variants & 0xFU)) {
                    mark(6);
                    allowed = false;
                    continue;
                }
                const bool first = elevation == -1;
                const int here = Line_GetElement(col, row, first ? original_data::str_005FB190 : original_data::str_005FB16C,
                                                 first ? 0x865 : 0x85C)->height_word & 0x1F;
                if (first) elevation = here;
                else if (here != elevation) {
                    mark(7);
                    allowed = false;
                    continue;
                }
            }
            if ((Line_GetElement(col, row, original_data::str_005FB1B4, 0x86A)->height_word & 0x3E0U) != 0x3E0U) {
                mark(8);
                allowed = false;
            } else {
                mark(1);
            }
        }
    }

    if (is_bridge(type) && (!connected || !west_has_zero_variant)) {
        if (Key_Pressed(0x36)) log(8, 0x87A, original_data::str_005FB1D8, original_data::str_005FB1FC);
        overall_status = 9;
    }
    if (overall_status) {
        if (status) {
            tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
            for (int row = y; row < max_y; ++row) {
                for (int col = x; col < max_x; ++col) {
                    if ((*tiles++)[0] != 0x1F) {
                        status[(row - y) * width(type) + col - x] = static_cast<std::uint8_t>(overall_status);
                    }
                }
            }
        }
        return 0;
    }
    if (allowed && type->forbidden_range && unit) {
        if (Build_IsBuildingTooClose(unit->team, type, add(x, width(type) / 2), add(y, height(type) / 2), 0)) {
            if (status) {
                for (int row = 0; row < height(type); ++row) {
                    for (int col = 0; col < width(type); ++col) status[row * width(type) + col] = 10;
                }
            }
            return 0;
        }
    }
    return allowed;
}

int Build_CanBuildHere(const BUILDING_TYPE* type, int x, int y, std::uint8_t* status, BUILDING* existing) {
    const auto* name = type->base_sprite_name;
    const auto* footprint = ::dk::Effects_FindOvlEffect(name);
    if (!footprint) {
        log(1, 0x19FB, original_data::str_005FBB7C, original_data::str_005FBBA0, name);
        return 0;
    }
    if (footprint->width != width(type) || footprint->height != height(type)) {
        log(1, 0x1A01, original_data::str_005FBBB4, original_data::str_005FBBD8, name);
        return 0;
    }
    const auto valid = &::dk::UnitId_Valid;
    const auto unit_at = &::dk::Units_UnitAtMapLevel;
    bool allowed = true, outside = false;
    auto* tiles = static_cast<const std::uint8_t (*)[2]>(footprint->cells);
    for (int row = y; row < add(y, height(type)); ++row) {
        for (int col = x; col < add(x, width(type)); ++col) {
            if (!status && !allowed) return 0;
            const auto tile = (*tiles++)[0];
            auto* cell_status = status ? status + (row - y) * width(type) + col - x : nullptr;
            if (!outside && !Map_ValidLocation(col, row)) outside = true;
            const auto set_status = [cell_status](std::uint8_t code) { if (cell_status) *cell_status = code; };
            if (tile == 0x1F) {
                set_status(0);
            } else if (outside) {
                set_status(2);
            } else if (!(type->flags & 0x100U) &&
                !(Line_GetElement(col, row, original_data::str_005FBBF0, 0x1A35)->tile_variants & 0xFU) && tile != 2) {
                allowed = false;
                set_status(6);
            } else if ((Line_GetElement(col, row, original_data::str_005FBC14, 0x1A41)->height_word & 0x3E0) != 0x3E0) {
                allowed = false;
                set_status(8);
            } else {
                auto* unit = unit_at(1, col, row);
                if (existing) {
                    auto* id = &existing->service_unit;
                    if (valid(id) && id->pointer == unit) unit = nullptr;
                    for (auto& occupant : existing->occupants) {
                        if (!unit) break;
                        if (valid(&occupant) && occupant.pointer == unit) unit = nullptr;
                    }
                }
                if (unit && tile != 2) {
                    allowed = false;
                    set_status(6);
                } else {
                    set_status(1);
                }
            }
        }
    }
    return allowed && !outside;
}

} // namespace dk
