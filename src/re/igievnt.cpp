#include "igievnt.h"
#include "adv_settings.h"
#include "adv_help.h"
#include "adv_selection.h"
#include "adv_gameplay.h"
#include "sortdisp.h"
#include "adv_attackmove.h"
#include "adv_controls.h"
#ifdef DARKREIGN_PORTMASTER
#include "handheld_input.h"
#include "sdl_input.h"
#include <tuple>
#include <utility>
#include <vector>
#endif
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <cctype>
#include <cstdlib>
#include <ctime>
#ifdef _WIN32
#include <io.h>
#include <mmsystem.h>
#endif
#include "deb_cons.h"
#include "debug.h"
#include "error.h"
#include "net.h"
#include "net_round.h"
#include "net_slot.h"
#include "tactics.h"
#include "tlog.h"

#include "ai.h"
#include "ap.h"
#include "backbuf.h"
#include "blip.h"
#include "buildid.h"
#include "build.h"
#include "crc32.h"
#include "display.h"
#include "dk_globals.h"
#include "edit.h"
#include "event.h"
#include "fog.h"
#include "font.h"
#include "gamemsg.h"
#include "gameplay_layout.h"
#include "genllist.h"
#include "graph.h"
#include "igidisp.h"
#include "igizone.h"
#include "iterate.h"
#include "key.h"
#include "line.h"
#include "map.h"
#include "mlstring.h"
#include "mouse.h"
#include "orders.h"
#include "ovl.h"
#include "prereq.h"
#include "random.h"
#include "save.h"
#include "slist.h"
#include "sound.h"
#include "str.h"
#include "team.h"
#include "timer.h"
#include "trail.h"
#include "unitid.h"
#include "unitinit.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "unitmove.h"
#include "utils.h"
#include "video.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dk {
namespace {

char igi_edit_backup[0x108]{};
char igi_debug_input[0x104]{};
char igi_text_window_input[0x104]{};
char igi_save_path[0x104]{};
int igi_screenshot_sequence{}, igi_text_window_input_length{}, igi_command_month{};
std::uint32_t igi_first_quit_request_tick{}, igi_command_checksums[24]{};
std::array<std::array<std::uint16_t, 4>, std::size(igi_zones_storage)> base_zone_bounds{};

inline auto& selected_units() noexcept { return ::dk::g_selected_units; }
inline auto& unit_groups() noexcept { return ::dk::g_unit_groups; }
inline auto& first_selected_unit() noexcept { return ::dk::igi_shared.first_unit; }
inline auto& selected_building() noexcept { return ::dk::igi_shared.building; }
inline auto& selected_building_id() noexcept { return ::dk::g_selected_building; }
inline int& view_team() noexcept { return ::dk::g_viewing_team; }
inline auto& action_mode() noexcept { return ::dk::g_igi_action_mode; }
inline auto& current_operation() noexcept { return ::dk::igi_shared.current_operation; }
inline auto& pending_operation() noexcept { return ::dk::igi_shared.pending_operation; }
int mouse_event_flags_storage{};
inline auto& mouse_event_flags() noexcept { return mouse_event_flags_storage; }
inline auto& saved_games() noexcept { return ::dk::igi_shared.saved_games; }
inline auto& editing_trail() noexcept { return ::dk::g_editing_trail; }

void require(bool valid, int line, const char* file, const char* condition) {
    if (!valid) ::dk::Debug_Assert(line, file, condition);
}

void zone_update(int zone) { ::dk::IGI_ZoneUpdateOn(zone); }
void draw_misc(int zone) { ::dk::IGI_DispMiscZone(zone); }
std::uint8_t zone_enabled(int zone) { return ::dk::IGI_ZoneEnabled(zone); }
void change_enabled(int zone, int state) { ::dk::IGI_ChangeZoneEnabled(zone, state); }
void std_message(std::size_t index) { ::dk::GameMsg_TriggerStd(game_message_slots[index]); }


void recache_selection() { first_selected_unit() = Units_ListGetFirst(&selected_units()); }

int add_selected(UNIT* unit) {
    require(unit != nullptr, 0x163, original_data::str_005F8658, original_data::str_005F8654);
    Units_ListAdd(&selected_units(), unit, unit->id, unit->team);
    recache_selection();
    return 1;
}

int add_selected_unique(UNIT* unit) {
    require(unit != nullptr, 0x179, original_data::str_005F8680, original_data::str_005F867C);
    return Units_ListFind(&selected_units(), unit->id) ? 1 : add_selected(unit);
}

void delete_selected(UNIT* unit) {
    require(unit != nullptr, 0x190, original_data::str_005F86D0, original_data::str_005F86CC);
    Units_ListDelete(&selected_units(), unit->id);
    recache_selection();
}

void group_add(int group, UNIT* unit) {
    require(group >= 0, 0x1D2, original_data::str_005F8750, original_data::str_005F8744);
    require(group < 10, 0x1D3, original_data::str_005F878C, original_data::str_005F8774);
    if (group < 0 || group >= 10) return;
    Units_ListAdd(&unit_groups()[group], unit, unit->id, unit->team);
    unit->group_flags[group] = 1;
}

void group_remove(int group, UNIT* unit, int id) {
    require(group >= 0, 0x1DE, original_data::str_005F87BC, original_data::str_005F87B0);
    require(group < 10, 0x1DF, original_data::str_005F87F8, original_data::str_005F87E0);
    if (group < 0 || group >= 10) return;
    if (!unit) {
        auto* node = Units_ListFind(&unit_groups()[group], id);
        if (!node) return;
        unit = node->handle.pointer;
        require(unit != nullptr, 0x1EE, original_data::str_005F8820, original_data::str_005F881C);
    }
    Units_ListDelete(&unit_groups()[group], id);
    unit->group_flags[group] = 0;
}

bool idle() { return !current_operation() && !pending_operation(); }

int wrapped_difference(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) - static_cast<unsigned>(b));
}

int wrapped_product(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) * static_cast<unsigned>(b));
}

int signed_magnitude(int value) {
    return value < 0 ? wrapped_difference(0, value) : value;
}

void popup_requested(int zone, int requested) {
    require(zone >= 0 && zone < 99, 0x3E7, original_data::str_005F8A64, original_data::str_005F8A4C);
    auto& item = igi_zones()[zone];
    require(item.kind == 3, 0x3E8, original_data::str_005F8AB0, original_data::str_005F8A88);
    item.value = requested;
}

int toggle_popup(int zone, bool check_index) {
    if (check_index) require(zone >= 0 && zone < 99, 0x3F3, original_data::str_005F8AEC, original_data::str_005F8AD4);
    require(igi_zones()[zone].kind == 3, 0x3F4, original_data::str_005F8B38, original_data::str_005F8B10);
    if (zone_enabled(zone)) change_enabled(zone, 0);
    else if (idle()) {
        popup_requested(zone, 0);
        change_enabled(zone, 1);
    } else popup_requested(zone, 1);
    return zone_enabled(zone);
}

void set_button(int zone, bool state) {
    auto& item = igi_zones()[zone];
    if (state) {
        require(zone >= 0 && zone < 99, 0x5B6, original_data::str_005F8E2C, original_data::str_005F8E14);
        require(item.kind == 0, 0x5B7, original_data::str_005F8E78, original_data::str_005F8E50);
    } else {
        require(zone >= 0 && zone < 99, 0x5C6, original_data::str_005F8EB4, original_data::str_005F8E9C);
        require(item.kind == 0, 0x5C7, original_data::str_005F8F00, original_data::str_005F8ED8);
    }
    auto& value = item.value;
    if (value != static_cast<int>(state)) {
        value = state;
        zone_update(zone);
    }
}

void queue_behavior(void (* routine)(int, const UNIT_LIST*, int), int value) {
    if (first_selected_unit())
        routine(view_team(), &selected_units(), std::clamp(value, 0, 2));
    else std_message(20);
}

void page_save_list(int event, bool up) {
    if (event == 0) {
        const int zone = up ? 10 : 11;
        zone_update(zone);
        draw_misc(zone);
    } else if (event == 2 && mouse_event_flags() == 0x200) {
        const int height = igi_zones()[9].bottom - igi_zones()[9].top;
        SList_Scroll(saved_games(), 0, up ? -height - 1 : height + 1);
    }
}

void slider_event(int zone, int event) {
    if (event == 0) draw_misc(zone);
    else if (event == 1 || event == 2) IGI_SliderEventAndUpdate(zone, event);
}

IgiSlider& slider(int zone) { return igi_zones()[zone].slider; }

constexpr std::array<int, 4> kGameSpeedTiers{13, 18, 22, 26};

int game_speed_to_tier(int speed) noexcept {
    if (speed <= 15) return 0; // Slow (13 TPS / 76 ms)
    if (speed <= 20) return 1; // Normal (18 TPS / 55 ms)
    if (speed <= 24) return 2; // Fast (22 TPS / 45 ms)
    return 3;                  // Very Fast (26 TPS / 38 ms)
}

int tier_to_game_speed(int tier) noexcept {
    return kGameSpeedTiers[std::clamp(tier, 0, 3)];
}

void update_slider(IgiSlider& item) {
    // Mouse_SetBounds clamps mouse_x to [left, right] (span - 1), so scale against span - 1 and round.
    if (item.span > 1) {
        const std::uint32_t denom = static_cast<std::uint32_t>(item.span - 1);
        const std::uint32_t clamped_offset = (std::min<std::uint32_t>)(item.offset, denom);
        item.value = static_cast<std::uint16_t>(
            (std::min<std::uint32_t>)(item.maximum, (wrapped_product(item.maximum, clamped_offset) + denom / 2U) / denom));
    } else {
        item.value = 0;
    }
    if (item.callback) item.callback(item.value);
}

int button_event(int zone, int event, int mode) {
    return IGI_StdBtnHnd(zone, event, mode);
}

void refresh_save_list() {
    const int scroll = saved_games()->scroll_y;
    SList_Clear(saved_games());
    SList_ReadDirStructureSave(saved_games(), ::dk::tactics_save_state.saves_directory);
    SList_Scroll(saved_games(), 0, scroll);
    zone_update(9);
}

void prepare_save_name(std::size_t message) {
    Units_ListClear(&selected_units());
    recache_selection();
    BuildId_Clear(&selected_building_id());
    selected_building() = nullptr;
    ::dk::GameMsg_TriggerVar(game_message_slots[message], ::dk::igi_dialogs.save_name);
    ::dk::IGI_UpdateDisplay();
}

void make_save_path(char* path, const char* part1, const char* part2, const char* suffix) {
    auto* name = ::dk::igi_dialogs.save_name;
    while (*name && *name != '.') ++name;
    if (*name == '.') *name = '\0';
    Utils_MakeFN(path, ::dk::tactics_save_state.saves_directory, part1, part2, ::dk::igi_dialogs.save_name, suffix);
}

using Confirm = void (*)(int);
using Okay = void (*)();

void trigger_ok(Okay callback, const char* first, const char* second) {
    ::dk::igi_dialogs.notice_action = callback;
    strmcpy(::dk::igi_dialogs.notice_first, first ? first : original_data::str_005F8B5C, 0xFF);
    strmcpy(::dk::igi_dialogs.notice_second, second ? second : original_data::str_005F8B60, 0xFF);
    if (!zone_enabled(14)) toggle_popup(14, false);
}

void trigger_confirm(Confirm callback, const char* message) {
    ::dk::igi_dialogs.confirm_action = callback;
    strmcpy(::dk::igi_dialogs.confirmation, message ? message : original_data::str_005F8B64, 0xFF);
    if (!zone_enabled(17)) toggle_popup(17, false);
}

void save_current_file() {
    if (Save_WriteGame(::dk::igi_save_path, 0)) std_message(34);
#ifdef DARKREIGN_PORTMASTER
    else trigger_ok(nullptr, "Could not save game. See log.txt.", nullptr);
#else
    else trigger_ok(nullptr, ::dk::igi_localized_labels[57], nullptr);
#endif
    toggle_popup(12, false);
}

void free_scroll_lists() {
    if (!::dk::g_latin_fonts) SList_Destroy(igi_zones()[4].list);
    SList_Destroy(::dk::igi_dialogs.mission_list);
    SList_Destroy(igi_shared.saved_games);
    SList_Destroy(igi_trail_panel.list);
    for (int i = 3; i >= 0; --i) SList_Destroy(igi_build_panel.lists[i]);
}

void set_action(int action) { IGI_SetActionMode(action); }
void change_mfd(int mode) { IGI_ChangeMfdMode(mode); }
bool left_down(int event) { return event == 2 && mouse_event_flags() == 0x200; }

void action_button(int event, int zone, int action) {
    if (event == 0) ::dk::IGI_DispTopBtn(zone);
    else if (left_down(event)) set_action(action);
}

void panel_button(int event, int zone, int mode) {
    if (event == 0) ::dk::IGI_DispMfdBtn(zone);
    else if (left_down(event)) {
        std_message(95);
        change_mfd(mode);
    }
}

void confirm_button(int event, int button, int answer) {
    zone_update(button);
    if (button_event(button, event, 0) != 1) return;
    change_enabled(17, 0);
    if (const auto callback = ::dk::igi_dialogs.confirm_action) callback(answer);
}

void advanced_panel(int event, std::uint8_t& panel, int state) {
    if (!left_down(event)) return;
    panel = static_cast<std::uint8_t>(state);
    change_mfd(::dk::igi_shared.mfd_mode);
}

void mode_button(int event, int zone, int mode) {
    if (event == 0) ::dk::IGI_DispTopBtn(zone);
    else if (left_down(event)) set_action(first_selected_unit() ? mode : 0);
}

void page_build_list(int event, int zone, int delta) {
    if (event == 0) draw_misc(zone);
    else if (left_down(event)) {
        auto** lists = igi_build_panel.lists;
        SList_Scroll(lists[::dk::igi_build_panel.mode], 0, delta);
    }
}

void orders_button(int event, int zone, int mode) {
    if (button_event(zone, event, 0) != 1) return;
    if (!first_selected_unit()) std_message(20);
    else if (::dk::igi_shared.mfd_tab == mode)
        ::dk::Orders_QueueAutoMoveOff(view_team(), &selected_units());
    else ::dk::Orders_QueueAutoMoveOn(view_team(), &selected_units(), mode);
}

bool multiplayer() { return ::dk::NET_multiplay() != 0; }

int process_pause(const char* name, int state, bool multi) {
    auto& queued = ::dk::igi_sound_queue.count;
    auto& paused = reinterpret_cast<std::int8_t&>(::dk::tactics_run_options.paused);
    const auto next = static_cast<std::int8_t>(state);
    if (!multi) {
        paused = next;
        return 0;
    }
    if (paused == state) return queued;
    if (!queued) ::dk::GameMsg_TriggerVar(
        ::dk::game_message_slots[state ? 47 : 48], name);
    if (idle()) {
        paused = next;
        return 0;
    }
    ::dk::igi_sound_queue.state = static_cast<std::uint8_t>(state);
    ::dk::igi_sound_queue.name = name;
    paused = next;
    return 1;
}

void clear_selected() {
    Units_ListClear(&selected_units());
    recache_selection();
}

void clear_building() {
    BuildId_Clear(&selected_building_id());
    selected_building() = nullptr;
    adv::g_extra_buildings.clear();
}

// Advanced: run a building command for the selected building and then for
// each extra selected building, as if each had been selected alone.
template <class Command>
void for_each_selected_building(Command command) {
    command();
    auto* const primary = selected_building();
    if (!primary || adv::g_extra_buildings.empty()) return;
    std::vector<BUILDING*> others;
    adv::ForEachExtraBuilding(view_team(), [&](BUILDING* building) {
        if (building != primary) others.push_back(building);
    });
    for (auto* building : others) {
        selected_building() = building;
        command();
    }
    selected_building() = primary;
}

void add_extra_building(BUILDING* building) {
    if (!building || building == selected_building()) return;
    bool present = false;
    adv::ForEachExtraBuilding(view_team(), [&](BUILDING* other) { present = present || other == building; });
    if (present) return;
    BUILD_ID handle{};
    BuildId_Setup(&handle, building);
    adv::g_extra_buildings.push_back(handle);
}


// Every own building of the same kind in view joins the selection.
void select_building_set(const std::vector<BUILDING*>& buildings);

void select_buildings_of_type_on_screen(BUILDING* clicked) {
    // The grid holds buildings by their corner tile: look a few tiles beyond the view.
    const int x = ::dk::view_tile_coordinates.x;
    const int y = ::dk::view_tile_coordinates.y;
    std::vector<BUILDING*> buildings{clicked};
    ITERATOR iterator{};
    Iterate_BuildInitMapGrid(&iterator, view_team(), 0, x - 4, y - 4, x + Map_ViewTileXSize() + 1, y + Map_ViewTileYSize() + 1);
    while (auto* building = Iterate_BuildNextMapGrid(&iterator))
        if (building != clicked && building->type == clicked->type && building->team == view_team())
            buildings.push_back(building);
    select_building_set(buildings);
}

void clear_action_modes() {
    const unsigned index = static_cast<unsigned>(action_mode()) - 6;
    if (index < 10 && index != 4) set_action(0);
}

template <bool Response = false>
void play_unit_sound(UNIT* unit) {
    if (unit && unit->type) {
        const auto count = Response ? unit->type->response_sound_count : unit->type->select_sound_count;
        auto& sounds = Response ? unit->type->response_sounds : unit->type->select_sounds;
        const int owner = unit->id;
        if (count <= 0) return;
        require(count <= 4, 0x96, original_data::str_005F8598, original_data::str_005F8578);
        const int index = std::bit_cast<int>(Random_NonSync(count));
        require(index >= 0 && index < count, 0x98, original_data::str_005F85E0, original_data::str_005F85BC);
        Sound_VoiceEffect(&sounds[index], owner);
    }
}

void actions_on_select() {
    if (Units_ListSize(&selected_units()) == 1 && (first_selected_unit()->type->flags & 0x100))
        change_mfd(1);
    play_unit_sound(first_selected_unit());
}

void select_building_set(const std::vector<BUILDING*>& buildings);

void box_select_buildings(int left, int top, int right, int bottom, std::vector<BUILDING*> buildings = {}) {
    if (right < left) std::swap(left, right);
    if (bottom < top) std::swap(top, bottom);
    // The grid holds a building by its corner tile, so big ones (the headquarters)
    // are looked for well up and left of the box; a building counts when its picture
    // overlaps the box.
    constexpr int kReach = 8;
    ITERATOR iterator{};
    Iterate_BuildInitMapGrid(&iterator, view_team(), 0, (std::max)(0, left / 24 - kReach), (std::max)(0, top / 24 - kReach),
                             right / 24 + 1, bottom / 24 + 1);
    while (auto* building = Iterate_BuildNextMapGrid(&iterator)) {
        if (building->team != view_team() || !building->overlays[0] || !building->overlays[0]->element) continue;
        int x0{}, y0{}, x1{}, y1{};
        Sortdisp_GetExtent(building->overlays[0]->element, &x0, &y0, &x1, &y1);
        x1 = x0 + building->overlays[0]->x_extent;
        y1 = y0 + building->overlays[0]->y_extent;
        if (x1 < left || x0 > right || y1 < top || y0 > bottom) continue;
        if (std::find(buildings.begin(), buildings.end(), building) == buildings.end()) buildings.push_back(building);
    }
    select_building_set(buildings);
}

// Advanced: select several own buildings at once - the first is the primary one,
// the rest extra. When turrets are among them their gun crews are selected
// instead (as clicking a single turret does).
void select_building_set(const std::vector<BUILDING*>& buildings) {
    if (buildings.empty()) return;
    bool turrets = false;
    for (auto* building : buildings)
        for (auto& handle : building->occupants) turrets = turrets || UnitId_Ptr(&handle);
    clear_building();
    if (turrets) {
        clear_selected();
        for (auto* building : buildings)
            for (auto& handle : building->occupants)
                if (auto* unit = UnitId_Ptr(&handle)) add_selected_unique(unit);
        IGI_SelUnitsValidate();
        play_unit_sound(first_selected_unit());
        return;
    }
    clear_selected();
    BuildId_Setup(&selected_building_id(), buildings.front());
    selected_building() = BuildId_Ptr(&selected_building_id());
    for (std::size_t i = 1; i < buildings.size(); ++i) add_extra_building(buildings[i]);
    clear_action_modes();
}

void select_building(BUILDING* building) {
    require(building != nullptr, 0x284, original_data::str_005F8974, original_data::str_005F8970);
    clear_building();
    clear_selected();
    bool occupied = false;
    for (auto& handle : building->occupants) {
        if (auto* unit = UnitId_Ptr(&handle)) {
            Units_ListAdd(&selected_units(), unit, unit->id, unit->team);
            occupied = true;
            recache_selection();
        }
    }
    if (occupied) {
        IGI_SelUnitsValidate();
        play_unit_sound(first_selected_unit());
    } else {
        BuildId_Setup(&selected_building_id(), building);
        selected_building() = BuildId_Ptr(&selected_building_id());
    }
}

template<typename InBounds>
void select_units_in(InBounds in_bounds, UNIT_TYPE* type, bool extend) {
    clear_building();
    if (!extend) clear_selected();
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, view_team(), 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (!in_bounds(*unit)) continue;
        if (type && unit->type != type) continue;
        if (BuildId_Valid(&unit->service_building) && !type) continue;
        add_selected_unique(unit);
    }
    clear_action_modes();
    actions_on_select();
}

void group_select(int left, int top, int right, int bottom, UNIT_TYPE* type) {
    if (right < left) {
        const int old_left = left;
        left = right;
        right = static_cast<std::uint16_t>(old_left);
    }
    if (bottom < top) {
        const int old_top = top;
        top = bottom;
        bottom = static_cast<std::uint16_t>(old_top);
    }
    select_units_in([=](const UNIT& unit) {
        return left <= unit.tile_x && unit.tile_x <= right && top <= unit.tile_y && unit.tile_y <= bottom;
    }, type, (::dk::igi_input.modifiers & 3) != 0);
}

bool unit_can_attack(const UNIT& unit) {
    for (const auto* part = unit.primary_part; part; part = part->next) {
        if (!part->type) continue;
        const auto& type = *part->type;
        for (int i = 0; i < std::min(type.weapon_count, static_cast<int>(std::size(type.weapons))); ++i) {
            const auto* weapon = type.weapons[i].type;
            if (weapon && (weapon->ground || weapon->air || weapon->building || weapon->tile) &&
                (weapon->offense.base > 0 || weapon->persistent_offense.base > 0 || weapon->alternate_damage > 0))
                return true;
        }
    }
    return false;
}

void select_visible_units(UNIT_TYPE* type, bool extend, bool attack_only = false) {
    const auto [left, top] = ::dk::view_pixel_origin;
    const int right = left + Map_ViewPixelXSize();
    const int bottom = top + Map_ViewPixelYSize();
    select_units_in([=](const UNIT& unit) {
        return left <= unit.pixel_x && unit.pixel_x < right && top <= unit.pixel_y && unit.pixel_y < bottom &&
               (!attack_only || unit_can_attack(unit));
    }, type, extend);
}

bool spy_has_plan(const UNIT* spy, PrereqId id) {
    if (!spy) return false;
    const auto* plans = spy->stolen_plans;
    const int count = spy->action_state[7];
    for (int i = 0; i < count; ++i)
        if (plans[i] == id) return true;
    return false;
}

void update_unit_list(bool spy) {
    auto* list = igi_build_panel.lists[spy ? 2 : 0];
    if (spy && (!selected_building() || selected_building()->team == view_team() ||
                selected_building()->type->spy_effect != 3)) {
        SList_Clear(list);
        return;
    }
    const int scroll = (spy ? ::dk::igi_build_panel.lists[2] : list)->scroll_y;
    SList_Clear(list);
    const int count = Units_UnitTypeCount();
    for (int i = 0; i < count; ++i) {
        auto* type = Units_GetTypePtr(i);
        if (spy && type->tech_level > ::dk::g_game_tech_level) continue;
        const auto id = type->prerequisite_id;
        if (!PREREQ_HavePlans(id, static_cast<std::uint8_t>(spy ? selected_building()->team : view_team()))) continue;
        const bool upgrade = type->decoy_mode == 1;
        if (spy) {
            if (upgrade || !PREREQ_CanThisMakeThat(selected_building()->type->prerequisite_id, id,
                                                    static_cast<std::uint8_t>(selected_building()->team))) continue;
        } else if (upgrade != (::dk::igi_build_panel.show_upgrades != 0)) continue;
        SList_Add(list, -4, type->name, type, i, 64);
    }
    SList_Scroll(list, 0, scroll);
}

void update_building_list(bool spy) {
    auto* list = igi_build_panel.lists[spy ? 3 : 1];
    if (spy && (!selected_building() || selected_building()->team == view_team() ||
                selected_building()->type->spy_effect != 1)) {
        SList_Clear(list);
        return;
    }
    const int scroll = (spy ? ::dk::igi_build_panel.lists[3] : list)->scroll_y;
    SList_Clear(list);
    for (int i = 0; i < ::dk::g_building_type_count; ++i) {
        auto* type = &building_definitions[i];
        if (spy && type->tech_level > ::dk::g_game_tech_level) continue;
        if (!PREREQ_HavePlans(type->prerequisite_id,
                              static_cast<std::uint8_t>(spy ? selected_building()->team : view_team()))) continue;
        type = &building_definitions[i];
        if (type->upgrade_base) continue;
        const bool upgrade = type->unpack_version != nullptr;
        if (upgrade != (!spy && ::dk::igi_build_panel.show_upgrades != 0)) continue;
        SList_Add(list, -4, type->name, type, i, 64);
    }
    SList_Scroll(list, 0, scroll);
}

void copy_trail_for_editing() {
    if (::dk::igi_trail_panel.selected_trail && !Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr)) {
        Trail_Copy(&editing_trail(), ::dk::igi_trail_panel.selected_trail);
        ::dk::igi_trail_panel.current_waypoint = Trail_PeekLast(&editing_trail(), nullptr, nullptr, nullptr, nullptr);
    }
}

} // namespace

int IGI_PlayEffectAtLocation(const SOUND_EFFECT* effect, int x, int y, int owner) {
    require(effect != nullptr, 0x53, original_data::str_005F84D0, original_data::str_005F84CC);
    require(::dk::tactics_settings.sound_effect_radius != 0, 0x54, original_data::str_005F8508, original_data::str_005F84F4);
    bool visible = false;
    for (int column = x - 1; column <= x + 1 && !visible; ++column) {
        for (int row = y - 1; row <= y + 1; ++row) {
            if (Fog_Visible(column, row, view_team())) {
                visible = true;
                break;
            }
        }
    }
    if (!visible || Sound_IsClearedEffect(effect)) return 0;
    const int width = Map_ViewPixelXSize();
    const int height = Map_ViewPixelYSize();
    const bool stock = width == 448 && height == 448;
    // The terrain cache can be empty for the first tick after a resize.
    const int span_x = (width + 23) / 24;
    const int span_y = (height + 23) / 24;
    const int center_dx = stock ? 10 : (Map_ViewTileXSize() ? Map_ViewTileXSize() : span_x + 1) / 2;
    const int center_dy = stock ? 10 : (Map_ViewTileYSize() ? Map_ViewTileYSize() : span_y + 1) / 2;
    const int horizontal = wrapped_difference(wrapped_difference(x, ::dk::view_tile_coordinates.x), center_dx);
    const int vertical = wrapped_difference(y, ::dk::view_tile_coordinates.y);
    const int vertical_from_center = wrapped_difference(vertical, center_dy);
    const int base_range = ::dk::tactics_settings.sound_effect_radius;
    // Include the corner tile even when the pixel origin is between tiles.
    const int range = stock ? base_range : std::max(base_range, 2 + static_cast<int>(std::ceil(std::hypot(
        std::max(center_dx, span_x - center_dx), std::max(center_dy, span_y - center_dy)))));
    const double measured = stock ? 0.0 : std::hypot(horizontal, vertical_from_center);
    if (!stock && measured >= range) return 0;
    const int distance = stock ? static_cast<int>(static_cast<unsigned>(Line_GetHyps(
        signed_magnitude(horizontal), signed_magnitude(vertical_from_center), original_data::str_005F852C, 100)) / 100)
        : static_cast<int>(measured);
    if (horizontal > range || distance > range) return 0;
    int volume = wrapped_product(effect->volume, wrapped_difference(range, distance)) / range;
    if (!stock && effect->volume > 0) volume = std::max(1, volume);
    int balance = 64;
    // Stock TACTICS.CFG ships with EnablePanning=0 (scroll_inverted); enable stereo panning by default via INI.
    if (::dk::tactics_settings.scroll_inverted || adv::GetInt("Sound", "StereoPanning", 1, 0, 1) == 1) {
        if (stock) {
            balance = wrapped_product(wrapped_difference(horizontal, -range), 127) / wrapped_product(range, 2);
        } else {
            // Normalize pan across the visible screen width rather than diagonal range.
            const int pan_span = std::max(1, center_dx);
            const int clamped_x = std::clamp(horizontal, -pan_span, pan_span);
            balance = 64 + (63 * clamped_x) / pan_span;
        }
    }
    Sound_PlaySoundEffect(effect, owner, volume, vertical, balance);
    return 1;
}

void IGI_SelUnitsRefreshInfo() {
    auto*& type = ::dk::igi_selection_summary.common_type;
    auto& autonomy = ::dk::igi_selection_summary.autonomy;
    auto& preservation = ::dk::igi_selection_summary.preservation;
    auto& tenacity = ::dk::igi_selection_summary.tenacity;
    auto& morph = ::dk::igi_selection_summary.morph;
    auto& non_building = ::dk::igi_shared.bridges_hidden;
    auto& transforming = ::dk::igi_selection_summary.transforming;
    auto& can_phase = ::dk::igi_selection_summary.can_phase;
    auto& some_phased = ::dk::igi_selection_summary.some_phased;
    auto& special = ::dk::igi_selection_summary.special;
    auto& all_phased = ::dk::igi_selection_summary.all_phased;
    auto& order = ::dk::igi_shared.mfd_tab;
    auto* first = first_selected_unit();
    if (!first) {
        type = nullptr;
        autonomy = preservation = tenacity = 3;
        morph = non_building = transforming = can_phase = some_phased = special = all_phased = 0;
        order = 3;
        return;
    }
    type = first->type;
    autonomy = std::bit_cast<int>(first->default_behavior[0]);
    preservation = std::bit_cast<int>(first->default_behavior[1]);
    tenacity = std::bit_cast<int>(first->default_behavior[2]);
    non_building = 0;
    morph = (first->type->flags & 6) != 0;
    transforming = can_phase = some_phased = special = 0;
    first = first_selected_unit();
    all_phased = first->flags & 8 ? 0xFF : 0;
    if (first->current_order.kind == 0x12) order = static_cast<std::uint8_t>(first->current_order.data.words[0]);
    else if (first->next_order.kind == 0x12) order = static_cast<std::uint8_t>(first->next_order.data.words[0]);
    else order = 3;

    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &selected_units());
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        if (unit->type != type) type = nullptr;
        if (std::bit_cast<int>(unit->default_behavior[0]) != autonomy) autonomy = 3;
        if (std::bit_cast<int>(unit->default_behavior[1]) != preservation) preservation = 3;
        if (std::bit_cast<int>(unit->default_behavior[2]) != tenacity) tenacity = 3;
        if (unit->category != 2) non_building = 1;
        if (!(unit->type->flags & 6)) morph = 0;
        const int condition = unit->action_state[0];
        if (condition == 2 || condition == 3) transforming = 1;
        if ((unit->type->flags & 0x20000000U) && ::dk::Units_AbleToPhase(unit)) can_phase = 1;
        if (unit->flags & 8) some_phased = 1;
        if (unit->type->flags & 0x02000000U) special = 1;
        if (!(unit->flags & 8)) all_phased = 0;
        if (unit->current_order.kind == 0x12 && std::bit_cast<int>(unit->current_order.data.words[0]) == order) continue;
        if (unit->next_order.kind != 0x12 || std::bit_cast<int>(unit->next_order.data.words[0]) != order) order = 3;
    }
    if (order != 3) autonomy = preservation = tenacity = 3;
}

int IGI_SelUnitsAdd(UNIT* unit) {
    return add_selected(unit);
}

int IGI_SelUnitsAddCheckDuplicate(UNIT* unit) {
    return add_selected_unique(unit);
}

int IGI_SelUnitsFind(UNIT* unit) {
    require(unit != nullptr, 0x187, original_data::str_005F86A8, original_data::str_005F86A4);
    return Units_ListFind(&selected_units(), unit->id) != nullptr;
}

void IGI_SelUnitsDelete(UNIT* unit) {
    delete_selected(unit);
}

int IGI_SelUnitsToggle(UNIT* unit) {
    require(unit != nullptr, 0x19D, original_data::str_005F86F8, original_data::str_005F86F4);
    if (Units_ListFind(&selected_units(), unit->id)) delete_selected(unit);
    else add_selected(unit);
    return 1;
}

void IGI_SelUnitsClearAll() {
    clear_selected();
}

int IGI_SelUnitsJustOne() {
    return Units_ListSize(&selected_units()) == 1;
}

void IGI_SelUnitsValidate() {
    Units_ListValidateTeamOnMap(&selected_units(), view_team());
    recache_selection();
    IGI_SelUnitsRefreshInfo();
}

void IGI_UnitGroupAdd(int group, UNIT* unit) {
    require(unit != nullptr, 0x1D1, original_data::str_005F8720, original_data::str_005F871C);
    group_add(group, unit);
}

void IGI_UnitGroupRemove(int group, UNIT* unit, int id) {
    group_remove(group, unit, id);
}

void IGI_UnitGroupClear(int group) {
    require(group >= 0, 0x1FC, original_data::str_005F8850, original_data::str_005F8844);
    require(group < 10, 0x1FD, original_data::str_005F888C, original_data::str_005F8874);
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &unit_groups()[group]);
    while (auto* unit = Iterate_UnitNextList(&iterator)) group_remove(group, unit, unit->id);
}

void IGI_UnitGroupAddList(int group, const UNIT_LIST* units) {
    require(group >= 0, 0x20F, original_data::str_005F88BC, original_data::str_005F88B0);
    require(group < 10, 0x210, original_data::str_005F88F8, original_data::str_005F88E0);
    require(units != nullptr, 0x211, original_data::str_005F8920, original_data::str_005F891C);
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, units);
    while (auto* unit = Iterate_UnitNextList(&iterator)) group_add(group, unit);
}

void IGI_CalcGroupsFromUnitData() {
    for (auto& group : unit_groups()) Units_ListClear(&group);
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator))
        for (int group = 0; group < 10; ++group)
            if (unit->group_flags[group]) group_add(group, unit);
}

void IGI_NotifyUnitChange(int id, UNIT* replacement) {
    require(replacement != nullptr, 0x243, original_data::str_005F894C, original_data::str_005F8944);
    if (Units_ListFind(&selected_units(), id)) {
        Units_ListDelete(&selected_units(), id);
        add_selected_unique(replacement);
        IGI_SelUnitsValidate();
    }
    for (int group = 0; group < 10; ++group) {
        if (!Units_ListFind(&unit_groups()[group], id)) continue;
        group_remove(group, nullptr, id);
        require(replacement != nullptr, 0x1D1, original_data::str_005F8720, original_data::str_005F871C);
        group_add(group, replacement);
    }
}
void IGI_SelBuildValidate() {
    selected_building() = BuildId_Ptr(&selected_building_id());
}

void IGI_SelBuildClear() {
    clear_building();
}

void IGI_SelBuildSelect(BUILDING* building) {
    select_building(building);
}

void IGI_NotifyBuildingChange(int id, BUILDING* building) {
    require(building != nullptr, 0x2AA, original_data::str_005F89A0, original_data::str_005F8998);
    if (id == selected_building_id().id) select_building(building);
}

int IGI_GetPlanType(std::uint16_t id, UNIT* spy) {
    // BULIST passes the UNIT* returned by UnitId_Ptr at 0x004B646D/0x004B64F5.
    bool present = spy_has_plan(spy, id);
    if (PREREQ_IsUnit(id) && !present) {
        for (auto* makers = PREREQ_GetMakers(id); *makers && !present; ++makers)
            present = spy_has_plan(spy, *makers);
    }
    if (present) return 0;
    if (PREREQ_HavePlans(id, static_cast<std::uint8_t>(view_team()))) return 2;
    return PREREQ_CanMake(id, static_cast<std::uint8_t>(view_team())) ? 3 : 1;
}

void IGI_SpeedOrders(int) {
    // 0x004AD390 returns immediately without reading ECX.
}

void IGI_DonePauseHandler() {
    // 0x004C03E0 returns immediately without side effects.
}

void IGI_SListBuildUpdateUnits() {
    update_unit_list(false);
}

void IGI_SListBuildUpdateBld() {
    update_building_list(false);
}

void IGI_SListBuildUpdateSpyUnit() {
    update_unit_list(true);
}

void IGI_SListBuildUpdateSpyBld() {
    update_building_list(true);
}

void IGI_UpdateCurrentBuildList() {
    switch (::dk::igi_build_panel.mode) {
    case 0: update_unit_list(false); break;
    case 1: update_building_list(false); break;
    case 2: IGI_SListBuildUpdateSpyUnit(); break;
    case 3: IGI_SListBuildUpdateSpyBld(); break;
    }
    zone_update(0x2C);
}

void IGI_SetActionMode(int mode) {
    require(mode >= 0 && mode < 17, 0x5E6, original_data::str_005F8FD0, original_data::str_005F8FAC);
    if (mode == action_mode()) mode = 0;
    for (const int zone : {0x1B, 0x1C, 0x3B, 0x59, 0x17, 0x18, 0x19}) set_button(zone, false);
    action_mode() = mode;
    switch (mode) {
    case 3: set_button(0x1B, true); break;
    case 4: set_button(0x1C, true); break;
    case 6: set_button(0x3B, true); break;
    case 10: IGI_StdBtnTurnOn(0x59); break;
    case 11: IGI_StdBtnTurnOn(0x17); break;
    case 12: IGI_StdBtnTurnOn(0x18); break;
    case 13: IGI_StdBtnTurnOn(0x19); break;
    }
}

void IGI_SetBuildMfdMode(int mode) {
    auto& current = ::dk::igi_build_panel.mode;
    current = mode;
    ::dk::IGI_DoZoneOperation(0x2C, 1);
    change_enabled(0x2B, 1);
    change_enabled(0x2A, 1);
    if (current >= 2 && current <= 3) {
        change_enabled(0x2B, 0);
        change_enabled(0x2A, 0);
    }
    switch (current) {
    case 0: update_unit_list(false); break;
    case 1: update_building_list(false); break;
    case 2: IGI_SListBuildUpdateSpyUnit(); break;
    case 3: IGI_SListBuildUpdateSpyBld(); break;
    }
    zone_update(0x2C);
    ::dk::IGI_SetUpdateForEntireScreen();
}

std::uint8_t IGI_ChangeMfdMode(int mode) {
    if (pending_operation()) return 0;
    if (IGI_ZoneEnabled(0xC)) {
        require(igi_zones()[0xC].kind == 3, 0x3F4, original_data::str_005F8B38, original_data::str_005F8B10);
        if (IGI_ZoneEnabled(0xC)) change_enabled(0xC, 0);
        else if (idle()) {
            IGI_PopUpSetRequestedState(0xC, 0);
            change_enabled(0xC, 1);
        } else IGI_PopUpSetRequestedState(0xC, 1);
        IGI_ZoneEnabled(0xC);
    }
    if (!(::dk::igi_shared.display_flags & 1) && mode == 4 && !multiplayer()) return 0;
    ::dk::igi_shared.mfd_mode = mode;
    set_action(0);
    int zone{};
    int mask{};
    switch (mode) {
    case 1:
        IGI_DoZoneOperation(0x2C, 1);
        change_enabled(0x2B, 1);
        change_enabled(0x2A, 1);
        if (const int current = ::dk::igi_build_panel.mode; current >= 2 && current <= 3) {
            change_enabled(0x2B, 0);
            change_enabled(0x2A, 0);
        }
        switch (::dk::igi_build_panel.mode) {
        case 0: IGI_SListBuildUpdateUnits(); break;
        case 1: IGI_SListBuildUpdateBld(); break;
        case 2: IGI_SListBuildUpdateSpyUnit(); break;
        case 3: IGI_SListBuildUpdateSpyBld(); break;
        }
        zone_update(0x2C);
        IGI_SetUpdateForEntireScreen();
        zone = 0x1E;
        mask = 2;
        break;
    case 2: zone = 0x1F; mask = ::dk::igi_build_panel.advanced_orders ? 8 : 4; break;
    case 3:
        // Advanced: the merged trail tab is always the advanced page.
        ::dk::igi_trail_panel.advanced = 1;
        zone = 0x20;
        mask = 0x20;
        break;
    case 4: zone = 0x21; mask = 0x40; break;
    case 5: zone = 0x22; mask = 0x80; break;
    case 6: zone = 0x23; mask = 0x100; break;
    default:
        ::dk::g_error_file = original_data::str_005F8FF4;
        ::dk::g_error_line = 0x679;
        ::dk::_error(4, original_data::str_005F9018, mode);
        // The original reads both outputs from an unwritten stack slot here.
        break;
    }
    for (int button = 0x1E; button <= 0x23; ++button) set_button(button, false);
    require(zone >= 0 && zone < 0x62, 0x5B6, original_data::str_005F8E2C, original_data::str_005F8E14);
    IGI_StdBtnTurnOn(zone);
    IGI_UseZoneGroup(mask);
    IGI_SetUpdateForEntireScreen();
    return 1;
}

void IGI_SelectUnitsOnGlobalPath(int index) {
    require(index < 30, 0x4FB, original_data::str_005F8CD8, original_data::str_005F8CB8);
    set_action(0);
    clear_selected();
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, view_team(), 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (unit->current_order.kind != 9) continue;
        const auto* path = &teams()[view_team()].trails[::dk::igi_trail_panel.trail_index];
        if (unit->current_order.data.trail.trail == path) add_selected_unique(unit);
    }
    std_message(first_selected_unit() ? 21 : 22);
}

void IGI_QuitHandler(int answer) {
    if (!answer) return;
    const auto tick_count = &::timeGetTime;
    auto& previous = ::dk::igi_first_quit_request_tick;
    auto& marked = ::dk::igi_dialogs.quit_marked;
    if (!marked) {
        const auto time = tick_count();
        marked = 1;
        previous = time;
    }
    const bool queue = multiplayer() && tick_count() - previous < 1000;
    ::dk::g_trace_file = queue ? original_data::str_005F8B68 : original_data::str_005F8BAC;
    ::dk::g_trace_line = queue ? 0x48C : 0x49A;
    ::dk::tlog(
        4, queue ? original_data::str_005F8B8C : original_data::str_005F8BD0, ::dk::igi_dialogs.quit_destination, ::dk::igi_dialogs.quit_reason);
    if (queue) {
        previous = tick_count();
        Orders_QueueMultiPlayerQuit(view_team(), ::dk::igi_dialogs.quit_destination, ::dk::igi_dialogs.quit_reason);
    } else {
        ::dk::g_video_state = ::dk::igi_dialogs.quit_destination;
    }
}

void IGI_Quit(int first, int second, const char* message) {
    ::dk::igi_dialogs.quit_destination = first;
    ::dk::igi_dialogs.quit_reason = second;
    trigger_confirm(&::dk::IGI_QuitHandler, message);
}

void IGI_ZHandlerMEEXIT(int event) {
    if (button_event(0x58, event, 0) != 1) return;
    IGI_Quit(6, 1, igi_zones()[0x58].caption);
    std_message(35);
}

void IGI_ZHandlerAPPAUS(int event) {
    if (event == 0) {
        zone_update(2);
        draw_misc(2);
        return;
    }
    if (event != 2 || mouse_event_flags() != 0x80 || ::dk::igi_input.scan != 0x1D) return;
    auto** tail = &input_event_tail();
    auto** head = &input_event_head();
    INPUT_EVENT next{};
    if (!Event_PeekEvent(*tail, &next) || next.scan != 0x45) return;
    Event_GetEvent(tail, head, &next);
    if (!idle()) return;
    if (multiplayer()) ::dk::NET_send_pause(0);
    auto& queued = ::dk::igi_sound_queue.count;
    auto& paused = ::dk::tactics_run_options.paused;
    if (multiplayer()) {
        if (paused) {
            const char* name = original_data::str_005F9C3C;
            if (!queued) GameMsg_TriggerVar(::dk::game_message_slots[48], name);
            queued = 0;
            if (!idle()) {
                ::dk::igi_sound_queue.state = 0;
                ::dk::igi_sound_queue.name = name;
                queued = 1;
            }
            paused = 0;
        }
    } else {
        queued = 0;
        paused = 0;
    }
    if (!queued) change_enabled(2, 0);
}

void IGI_SetPrimaryFacility(BUILDING* building) {
    if (::dk::primary_production_queue) {
        ::dk::AP_SetPrimaryBuilding(building, 1, 0);
    } else {
        ::dk::Build_ResetPrimaries(view_team(), building->type->prerequisite_id);
        building->primary_maker = 1;
    }
    ::dk::GameMsg_TriggerStdXY(::dk::game_message_slots[24], building->tile_x, building->tile_y);
    if (::dk::primary_production_queue)
        ::dk::AP_CheckUnitQueues(building);
}

void IGI_ZHandlerBUUPGR(int event) {
    int available{};
    if (auto* building = selected_building(); building && building->team == view_team()) {
        auto* upgrade = building->type->upgrade;
        available = upgrade && PREREQ_HavePlans(upgrade->prerequisite_id, static_cast<std::uint8_t>(view_team()));
    }
    auto& zone = igi_zones()[0x2B];
    require(zone.kind == 0, 0x5A7, original_data::str_005F8DF0, original_data::str_005F8DC8);
    auto& old = zone.available;
    if (old != static_cast<int>(available)) {
        old = available;
        zone_update(0x2B);
    }
    if (button_event(0x2B, event, 0) != 1 || !selected_building() || selected_building()->team != view_team()) return;
    const int result = ::dk::Build_CanUpgrade(selected_building());
    if (result == 0 || result == 2) {
        if (!(selected_building()->operational_flags & 4U))
            ::dk::Orders_QueueUpgradeBuilding(view_team(), selected_building()->id);
    } else if (result == 3) std_message(27);
    else {
        ::dk::igi_hover.force_tooltip = 1;
        std_message(96);
    }
}

void IGI_ZHandlerBUDECO(int event) {
    const bool enabled = ::dk::igi_build_panel.show_upgrades != 0;
    require(igi_zones()[0x2A].kind == 0, 0x5D7, original_data::str_005F8F88, original_data::str_005F8F60);
    set_button(0x2A, enabled);
    const int result = button_event(0x2A, event, 2);
    if (result != 1 && result != 2) return;
    ::dk::igi_build_panel.show_upgrades = result == 1;
    switch (::dk::igi_build_panel.mode) {
    case 0: update_unit_list(false); break;
    case 1:
        if (result == 1) IGI_SListBuildUpdateBld();
        else update_building_list(false);
        break;
    case 2: IGI_SListBuildUpdateSpyUnit(); break;
    case 3: IGI_SListBuildUpdateSpyBld(); break;
    }
    zone_update(0x2C);
}

void IGI_ZHandlerSPPACK(int event) {
    const auto owned_building = [] {
        auto* building = selected_building();
        return building && building->team == view_team() ? building : nullptr;
    };
    const auto packable = &::dk::Build_IsBuildingPackable;
    const bool available = (owned_building() && packable(selected_building())) ||
        (first_selected_unit() && Units_HasBuildingPackage(first_selected_unit()));
    auto& zone = igi_zones()[0x60];
    require(zone.kind == 0, 0x5A7, original_data::str_005F8DF0, original_data::str_005F8DC8);
    auto& old = zone.available;
    if (old != static_cast<int>(available)) {
        old = available;
        zone_update(0x60);
    }
    if (button_event(0x60, event, 0) != 1) return;
    const auto queue = &::dk::Orders_QueuePackBuilding;
    if (owned_building()) {
        if (packable(selected_building())) queue(view_team(), selected_building()->id);
    } else if (first_selected_unit()) {
        if (Units_HasBuildingPackage(first_selected_unit())) {
            set_action(9);
            ::dk::igi_build_panel.selected_type = static_cast<std::uint16_t>(first_selected_unit()->package->equivalent_type);
        } else if (auto* building = IGI_GetFirstActiveBuilding()) queue(view_team(), building->id);
    }
}

void IGI_DoKeypadOperations() {
    const int modifiers = ::dk::igi_input.modifiers;
    const auto key = static_cast<unsigned>(::dk::igi_input.scan) - 0x47;
    constexpr int index_by_key[]{6, 7, 8, -1, 3, 4, 5, -1, 0, 1, 2};
    if (key >= 11 || index_by_key[key] < 0) return;
    if (!(modifiers & 7)) {
        switch (key / 4) {
        case 0: queue_behavior(&::dk::Orders_QueueSetTenacity, static_cast<int>(key)); break;
        case 1: queue_behavior(&::dk::Orders_QueueSetSelfPreservation, 6 - static_cast<int>(key)); break;
        case 2: queue_behavior(&::dk::Orders_QueueSetAutonomy, static_cast<int>(key) - 8); break;
        }
        return;
    }
    auto* bookmark = igi_map_bookmarks + index_by_key[key] * 2;
    if (::dk::igi_input.modifiers & 4) {
        bookmark[0] = ::dk::view_pixel_origin.x;
        bookmark[1] = ::dk::view_pixel_origin.y;
    } else if (bookmark[0] != -1 && bookmark[1] != -1) {
        ::dk::Map_JumpScroll(bookmark[0], bookmark[1]);
        const auto adjust = [](int& position, int edge, int size, int span) {
            if (position > edge) position = edge;
            else if (position + size - span < edge) position = edge - size + span;
        };
        adjust(::dk::igi_shared.minimap_origin_x, ::dk::view_tile_coordinates.x, ::dk::igi_minimap_width, Map_ViewTileXSize());
        adjust(::dk::igi_shared.minimap_origin_y, ::dk::view_tile_coordinates.y, ::dk::igi_minimap_height, Map_ViewTileYSize());
    }
}

std::uint8_t IGI_ProcessEditZoneEvents(int zone) {
    auto& item = igi_zones()[zone];
    auto& editing = item.text.editing;
    auto* editor = &item.text.editor;
    auto* buffer = item.text.buffer;
    auto& capture = ::dk::igi_shared.popup;
    auto* backup = ::dk::igi_edit_backup;
    zone_update(zone);
    if (mouse_event_flags() == 0x80 && editing) {
        const auto native_key = &::dk::EDIT_ZONE_key;
        const int result = native_key(editor, ::dk::igi_input.scan, ::dk::igi_input.key,
                                      ::dk::igi_input.modifiers);
        if (result != 1 && result != 2) return 0;
        capture = 0;
        editing = 0;
#ifdef DARKREIGN_PORTMASTER
        Input_SetTextFocus(false);
#endif
        Mouse_Show();
        IGI_SetFullScreenMouseBounds();
        if (result == 2 || !buffer[0]) std::memmove(buffer, backup, std::strlen(backup) + 1);
        return result == 1;
    }
    if (mouse_event_flags() == 0x200 && !editing) {
        require(!capture, 0xEED, original_data::str_005F99E4, original_data::str_005F99C8);
        capture = zone;
        editing = 1;
        Mouse_Hide();
        Mouse_SetBounds(item.left, item.top, item.right, item.bottom);
        std::memmove(backup, buffer, std::strlen(buffer) + 1);
        const auto native_init = &::dk::EDIT_ZONE_init;
        native_init(editor, item.text.x, item.text.y, item.text.width, 1, buffer, item.text.flags,
                    static_cast<int>(std::strlen(buffer)), 0, item.text.capacity, item.text.font);
#ifdef DARKREIGN_PORTMASTER
        Input_SetTextFocus(true);
#endif
    }
    return 0;
}

namespace {

void apply_order_preset(int tenacity, int self_preservation, int autonomy) {
    if (!first_selected_unit()) {
        std_message(20);
        return;
    }
    queue_behavior(&::dk::Orders_QueueSetTenacity, tenacity);
    queue_behavior(&::dk::Orders_QueueSetSelfPreservation, self_preservation);
    queue_behavior(&::dk::Orders_QueueSetAutonomy, autonomy);
}

void handle_order_choices(int event, int zone, void (* queue)(int, const UNIT_LIST*, int), bool reverse) {
    if (event == 0) {
        zone_update(zone);
        draw_misc(zone);
    } else if (left_down(event)) {
        if (!first_selected_unit()) {
            std_message(20);
            return;
        }
        const int mouse_x = ::dk::igi_input.event_x;
        const int left = igi_zones()[zone].left;
        const int value = reverse ? wrapped_difference(left, mouse_x) / 30 + 2
                                  : wrapped_difference(mouse_x, left) / 30;
        queue_behavior(queue, value);
    }
}

} // namespace

void IGI_ZHandlerORPRE1(int event) {
    if (button_event(0x32, event, 0) == 1) apply_order_preset(0, 0, 2);
}

void IGI_ZHandlerORPRE2(int event) {
    if (button_event(0x33, event, 0) == 1) apply_order_preset(2, 0, 1);
}

void IGI_ZHandlerORPRE3(int event) {
    if (button_event(0x34, event, 0) != 1) return;
    if (!first_selected_unit()) {
        std_message(20);
        return;
    }
    const auto& team = teams()[view_team()];
    queue_behavior(&::dk::Orders_QueueSetTenacity, team.tenacity);
    queue_behavior(&::dk::Orders_QueueSetSelfPreservation, team.self_preservation);
    queue_behavior(&::dk::Orders_QueueSetAutonomy, team.autonomy);
}

void IGI_ZHandlerORSELF(int event) {
    handle_order_choices(event, 0x35, &::dk::Orders_QueueSetSelfPreservation, true);
}

void IGI_ZHandlerORAUTO(int event) {
    handle_order_choices(event, 0x36, &::dk::Orders_QueueSetAutonomy, false);
}

void IGI_ZHandlerORTENA(int event) {
    handle_order_choices(event, 0x37, &::dk::Orders_QueueSetTenacity, false);
}

namespace {

void create_zone(int zone, int kind, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                 std::uint16_t width, std::uint16_t height, std::uint16_t flags) {
    IGI_ZoneCreate(zone, kind, x, y, static_cast<std::uint16_t>(x + width - 1),
                   static_cast<std::uint16_t>(y + height - 1), flags, handler);
}

IGI_ZONE& initialize_button(int zone, int style) {
    auto& item = igi_zones()[zone];
    item.value = 0;
    item.style = style;
    item.available = 1;
    return item;
}

} // namespace

void IGI_ZIStdBtn(int zone, IGI_ZoneHandler handler, const char* label, int style,
                            std::uint16_t x, std::uint16_t y, std::uint16_t flags) {
    require(style >= 0 && style < 4, 0x26F5, original_data::str_005FA064, original_data::str_005FA048);
    const auto& art = igi_button_art[style];
    create_zone(zone, 0, handler, x, y, art.width, art.height, flags);
    auto* caption = initialize_button(zone, style).caption;
    if (!MLString_KeyLookup(label, caption, 30, 1)) strmcpy(caption, label, 30);
}

void IGI_ZICusBtn(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                            std::uint16_t width, std::uint16_t height, std::uint16_t flags) {
    create_zone(zone, 0, handler, x, y, width, height, flags);
    initialize_button(zone, 3);
}

void IGI_ZICustom(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                             std::uint16_t width, std::uint16_t height, std::uint16_t flags) {
    create_zone(zone, 5, handler, x, y, width, height, flags);
    igi_zones()[zone].value = 0;
}

void IGI_ZIPopUp(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                            std::uint16_t width, std::uint16_t height, std::uint16_t flags) {
    create_zone(zone, 3, handler, x, y, width, height, flags);
    igi_zones()[zone].value = 0;
    IGI_SetZoneEnabled(zone, 0);
}

void IGI_ZIText(int zone, IGI_ZoneHandler handler, int x, int y, std::uint16_t width,
                          std::uint16_t height, std::uint16_t x_padding, std::uint16_t y_padding,
                          char* buffer, int capacity, const char* initial, std::uint16_t edit_flags,
                          int font, std::uint16_t flags) {
    const auto left = static_cast<std::uint16_t>(x);
    const auto top = static_cast<std::uint16_t>(y);
    create_zone(zone, 1, handler, left, top, width, height, flags);
    std::memmove(buffer, initial, std::strlen(initial) + 1);
    auto& item = igi_zones()[zone];
    item.text.x = static_cast<std::uint16_t>(left + x_padding);
    item.text.y = static_cast<std::uint16_t>(top + y_padding);
    item.text.width = static_cast<std::uint16_t>(width - 2 * x_padding);
    item.text.buffer = buffer;
    item.text.editing = 0;
    item.text.capacity = capacity;
    item.text.flags = edit_flags;
    item.text.font = font;
}

void IGI_ZISlider(int zone, IGI_ZoneHandler handler, IGI_SliderCallback callback,
                            std::uint8_t live, std::uint16_t x, std::uint16_t y, std::uint16_t width,
                            std::uint16_t height, std::uint16_t maximum, std::uint16_t value,
                            std::uint8_t notify, std::uint16_t flags) {
    create_zone(zone, 2, handler, x, y, width, height, flags);
    auto& item = slider(zone);
    item.dragging = 0;
    item.live_update = live;
    item.callback = callback;
    item.maximum = maximum;
    item.value = 0;
    item.offset = 0;
    item.span = width;
    item.value = (std::min)(maximum, value);
    if (maximum) item.offset = static_cast<std::uint16_t>(wrapped_product(width, item.value) / maximum);
    if (notify) update_slider(item);
    zone_update(zone);
}

namespace {

void special_availability(int zone, int value);

void zone_button(int zone, IGI_ZoneHandler callback, const char* label, int style,
                 std::uint16_t x, std::uint16_t y, std::uint16_t flags) {
    IGI_ZIStdBtn(zone, callback, label, style, x, y, flags);
}

void rectangular_zone(int zone, int kind, IGI_ZoneHandler callback, std::uint16_t flags,
                      std::uint16_t left, std::uint16_t top, std::uint16_t right, std::uint16_t bottom) {
    IGI_ZoneCreate(zone, kind, left, top, right, bottom, flags, callback);
    if (kind == 0) initialize_button(zone, 3);
    else igi_zones()[zone].value = 0;
}

} // namespace

void IGI_SetupZonesBuildMfd() {
    rectangular_zone(0x28, 0, &::dk::IGI_ZHandlerBUPGUP, 2, 0x1C4, 0x13F, 0x1D9, 0x154);
    rectangular_zone(0x29, 0, &::dk::IGI_ZHandlerBUPGDN, 2, 0x1DA, 0x13F, 0x1EF, 0x154);
    rectangular_zone(0x2C, 5, &::dk::IGI_ZHandlerBULIST, 2, 0x1C0, 0x40, 0x27F, 0x139);
    zone_button(0x2B, &::dk::IGI_ZHandlerBUUPGR, original_data::str_005FA0C4, 0, 0x1F0, 0x13E, 2);
    zone_button(0x2A, &::dk::IGI_ZHandlerBUDECO, original_data::str_005FA0D0, 0, 0x238, 0x13E, 2);
}

void IGI_SetupZonesCommsMfd() {
    zone_button(0x47, &::dk::IGI_ZHandlerCOUNIT, original_data::str_005FA0DC, 0, 0x1E0, 0xF2, 0x40);
    zone_button(0x48, &::dk::IGI_ZHandlerCOCASH, original_data::str_005FA0E8, 0, 0x1E0, 0x108, 0x40);
    zone_button(0x4A, &::dk::IGI_CommsSelectAll, original_data::str_005FA0F4, 0, 0x236, 0xDE, 0x40);
    zone_button(0x4B, &::dk::IGI_CommsSelectNone, original_data::str_005FA100, 0, 0x236, 0xF4, 0x40);
    zone_button(0x4C, &::dk::IGI_CommsSelectAllies, original_data::str_005FA10C, 0, 0x236, 0x10A, 0x40);
    zone_button(0x4D, &::dk::IGI_CommsSelectNeutral, original_data::str_005FA118, 0, 0x236, 0x120, 0x40);
    zone_button(0x4E, &::dk::IGI_CommsSelectEnemies, original_data::str_005FA124, 0, 0x236, 0x136, 0x40);
    rectangular_zone(0x44, 5, &::dk::IGI_ZHandlerCOPLAY, 0x40, 0x1D1, 0x5F, 0x22F, 0xDC);
    rectangular_zone(0x45, 5, &::dk::IGI_ZHandlerCOMESS, 0x40, 0x230, 0x5F, 0x23A, 0xDC);
    rectangular_zone(0x46, 5, &::dk::IGI_ZHandlerCORELA, 0x40, 0x23B, 0x5F, 0x27C, 0xDC);
    IGI_ZIText(0x49, &::dk::IGI_ZHandlerCOVALU, 0x1E1, 0x128, 0x43, 0x10, 2, 2,
               ::dk::igi_trail_panel.waypoint_delay, 0xFF, original_data::str_005FA130, 2, 1, 0x40);
    IGI_ZIText(1, &::dk::IGI_ZHandlerCOCHAT, 0xF, 0x190, 0x1A2, 0x21, 0xA, 0xA,
               ::dk::igi_trail_panel.waypoint_target, 0xFF, original_data::str_005FA138, 0xFFFF, 0, 0x40);
    IGI_SetZoneEnabled(1, 0);
}

void IGI_SetupZonesOrdersMfd() {
    rectangular_zone(0x2D, 5, &::dk::IGI_ZHandlerORBASI, 0xC, 0x1C0, 0x40, 0x21F, 0x5F);
    rectangular_zone(0x2E, 5, &::dk::IGI_ZHandlerORADVA, 0xC, 0x220, 0x40, 0x27F, 0x5F);
    zone_button(0x2F, &::dk::IGI_ZHandlerORORD1, original_data::str_005FA1B0, 0, 0x1DE, 0x76, 0xC);
    zone_button(0x30, &::dk::IGI_ZHandlerORORD2, original_data::str_005FA1BC, 0, 0x22F, 0x76, 0xC);
    zone_button(0x31, &::dk::IGI_ZHandlerORORD3, original_data::str_005FA1C8, 1, 0x1F6, 0x8F, 0xC);
    zone_button(0x32, &::dk::IGI_ZHandlerORPRE1, original_data::str_005FA1D4, 0, 0x1DE, 0xBE, 0xC);
    zone_button(0x33, &::dk::IGI_ZHandlerORPRE2, original_data::str_005FA1E0, 0, 0x22F, 0xBE, 0xC);
    zone_button(0x34, &::dk::IGI_ZHandlerORPRE3, original_data::str_005FA1EC, 1, 0x1F6, 0xD7, 0xC);
    rectangular_zone(0x37, 0, &::dk::IGI_ZHandlerORTENA, 8, 0x224, 0xF0, 0x27D, 0x105);
    rectangular_zone(0x35, 0, &::dk::IGI_ZHandlerORSELF, 8, 0x224, 0x10A, 0x27D, 0x11F);
    rectangular_zone(0x36, 0, &::dk::IGI_ZHandlerORAUTO, 8, 0x224, 0x124, 0x27D, 0x139);
    zone_button(0x38, &::dk::IGI_ZHandlerORSETD, original_data::str_005FA1F8, 1, 0x1F6, 0x13D, 8);
}

void IGI_SetupZonesTrailsMfd() {
    rectangular_zone(0x39, 5, &::dk::IGI_ZHandlerTRBASI, 0x30, 0x1C0, 0x40, 0x21F, 0x5F);
    rectangular_zone(0x3A, 5, &::dk::IGI_ZHandlerTRADVA, 0x30, 0x220, 0x40, 0x27F, 0x5F);
    zone_button(0x3B, &::dk::IGI_ZHandlerTRMOVE, original_data::str_005FA204, 1, 0x1F6, 0x64, 0x30);
    zone_button(0x3C, &::dk::IGI_ZHandlerTRDELA, original_data::str_005FA210, 0, 0x1DE, 0x7D, 0x30);
    zone_button(0x3D, &::dk::IGI_ZHandlerTRDELO, original_data::str_005FA21C, 0, 0x22F, 0x7D, 0x30);
    zone_button(0x3E, &::dk::IGI_ZHandlerTREXEC, original_data::str_005FA228, 1, 0x1F6, 0x96, 0x30);
    zone_button(0x43, &::dk::IGI_ZHandlerTRDESE, original_data::str_005FA234, 0, 0x1D4, 0x118, 0x20);
    zone_button(0x40, &::dk::IGI_ZHandlerTRGLOB, original_data::str_005FA240, 0, 0x1D4, 0x131, 0x20);
    rectangular_zone(0x42, 5, &::dk::IGI_ZHandlerTRLIST, 0x20, 0x22B, 0x101, 0x27A, 0x14E);
    rectangular_zone(0x3F, 5, &::dk::IGI_ZHandlerTRMODE, 0x20, 0x1FC, 0xCD, 0x242, 0xE2);
    IGI_ZIText(0x41, &::dk::IGI_ZHandlerTRCURR, 0x1D4, 0x102, 0x50, 0x11, 2, 2,
               ::dk::igi_trail_panel.name, 0xFF, ::dk::igi_localized_labels[51], 0xFFFF, 1, 0x20);
}

void IGI_SetupZonesSpecialMfd() {
    zone_button(0x59, &::dk::IGI_ZHandlerSPMORP, original_data::str_005FA24C, 0, 0x1E2, 0x64, 0x100);
    zone_button(0x5A, &::dk::IGI_ZHandlerSPREVE, original_data::str_005FA258, 0, 0x22F, 0x64, 0x100);
    zone_button(0x5C, &::dk::IGI_ZHandlerSPPHAS, original_data::str_005FA264, 0, 0x1E2, 0x7D, 0x100);
    zone_button(0x5D, &::dk::IGI_ZHandlerSPUNPH, original_data::str_005FA270, 0, 0x22F, 0x7D, 0x100);
    zone_button(0x5B, &::dk::IGI_ZHandlerSPSELF, original_data::str_005FA27C, 1, 0x1F8, 0x96, 0x100);
    zone_button(0x5E, &::dk::IGI_ZHandlerSPFORM, original_data::str_005FA288, 1, 0x1F8, 0xAF, 0x100);
    zone_button(0x5F, &::dk::IGI_ZHandlerSPWATE, original_data::str_005FA294, 1, 0x1F8, 0xFA, 0x100);
    zone_button(0x60, &::dk::IGI_ZHandlerSPPACK, original_data::str_005FA2A0, 1, 0x1F8, 0x113, 0x100);
    zone_button(0x61, &::dk::IGI_ZHandlerSPEXIT, original_data::str_005FA2AC, 1, 0x1F8, 0x12C, 0x100);
}

void IGI_SetupZonesMisc() {
    constexpr std::uint16_t flags = 0x1FE;
    rectangular_zone(0x25, 5, &::dk::IGI_ZHandlerAPGAME, flags, 0, 0x20, 0x1BF, 0x1DF);
    const auto minimap_x = ::dk::igi_shared.minimap_screen_x;
    const auto minimap_y = ::dk::igi_shared.minimap_screen_y;
    rectangular_zone(0x24, 5, &::dk::IGI_ZHandlerAPMINI, flags, minimap_x, minimap_y,
                     static_cast<std::uint16_t>(minimap_x + ::dk::igi_minimap_width - 1),
                     static_cast<std::uint16_t>(minimap_y + ::dk::igi_minimap_height - 1));
    rectangular_zone(3, 5, &::dk::IGI_ZHandlerAPTXTW, flags, 0x31, 0x60, 0x18E, 0x19F);
    IGI_SetZoneEnabled(3, 0);
    rectangular_zone(4, 5, &::dk::IGI_ZHandlerAPJAPC, flags, 0x31, 0x60, 0x18E, 0x19F);
    IGI_SetZoneEnabled(4, 0);
    rectangular_zone(2, 5, &::dk::IGI_ZHandlerAPPAUS, flags, 0xA4, 0xC4, 0x11B, 0xEB);
    IGI_SetZoneEnabled(2, 0);
    rectangular_zone(0x17, 0, &::dk::IGI_ZHandlerAPSELL, flags, 6, 0, 0x36, 0x1F);
    rectangular_zone(0x18, 0, &::dk::IGI_ZHandlerAPPOWE, flags, 0x37, 0, 0x67, 0x1F);
    const auto button = [](int zone, IGI_ZoneHandler callback, std::uint16_t x, std::uint16_t y, std::uint16_t width) {
        IGI_ZICusBtn(zone, callback, x, y, width, 0x20, flags);
    };
    button(0x19, &::dk::IGI_ZHandlerAPREPA, 0x68, 0, 0x31);
    button(0x1B, &::dk::IGI_ZHandlerAPFIRE, 0x126, 0, 0x31);
    button(0x1C, &::dk::IGI_ZHandlerAPNOMV, 0x157, 0, 0x31);
    button(0x1D, &::dk::IGI_ZHandlerAPSTOP, 0x188, 0, 0x31);
    button(0x1E, &::dk::IGI_ZHandlerAPBUIL, 0x1C0, 0, 0x40);
    button(0x21, &::dk::IGI_ZHandlerAPCOMM, 0x200, 0, 0x40);
    button(0x22, &::dk::IGI_ZHandlerAPMENU, 0x240, 0, 0x40);
    button(0x1F, &::dk::IGI_ZHandlerAPORDE, 0x1C0, 0x20, 0x40);
    button(0x20, &::dk::IGI_ZHandlerAPTRAI, 0x200, 0x20, 0x40);
    button(0x23, &::dk::IGI_ZHandlerAPSPEC, 0x240, 0x20, 0x40);
    rectangular_zone(0x1A, 5, &::dk::IGI_ZHandlerAPCRED, flags, 0x99, 0, 0x125, 0x1F);
    rectangular_zone(0x26, 5, &::dk::IGI_ZHandlerAPTEAM, flags, 0x24C, 0x156, 0x27F, 0x177);
    rectangular_zone(0x27, 5, &::dk::IGI_ZHandlerAPBARS, flags, 0x24C, 0x178, 0x27F, 0x1DF);
    rectangular_zone(0x14, 3, &::dk::IGI_ZHandlerKIBACK, flags, 0xDC, 0xB4, 0x171, 0x171);
    IGI_SetZoneEnabled(0x14, 0);
    rectangular_zone(0x12, 5, &::dk::IGI_ZHandlerKILIST, flags, 0xE6, 0xDC, 0x167, 0x149);
    zone_button(0x13, &::dk::IGI_ZHandlerKIDOIT, original_data::str_005FA088, 1, 0xF4, 0x154, flags);
    IGI_SetLinkedZone(0x12, 0x14);
    IGI_SetLinkedZone(0x13, 0x14);
    rectangular_zone(0x16, 3, &::dk::IGI_ZHandlerSIBACK, flags, 0xDC, 0xB4, 0x19B, 0x117);
    IGI_SetZoneEnabled(0x16, 0);
    zone_button(0x15, &::dk::IGI_ZHandlerSIDOIT, original_data::str_005FA094, 1, 0xF4, 0xFA, flags);
    IGI_SetLinkedZone(0x15, 0x16);
    rectangular_zone(0xE, 3, &::dk::IGI_ZHandlerOKBACK, flags, 0x86, 0x82, 0x139, 0xE5);
    IGI_SetZoneEnabled(0xE, 0);
    zone_button(0xD, &::dk::IGI_ZHandlerOKBUTT, original_data::str_005FA0A0, 1, 0xAE, 0xC8, flags);
    IGI_SetLinkedZone(0xD, 0xE);
    rectangular_zone(0x11, 3, &::dk::IGI_ZHandlerCFBACK, flags, 0x86, 0x82, 0x139, 0xE5);
    IGI_SetZoneEnabled(0x11, 0);
    zone_button(0xF, &::dk::IGI_ZHandlerCFBUTY, original_data::str_005FA0AC, 0, 0x90, 0xC8, flags);
    zone_button(0x10, &::dk::IGI_ZHandlerCFBUTN, original_data::str_005FA0B8, 0, 0xEA, 0xC8, flags);
    IGI_SetLinkedZone(0xF, 0x11);
    IGI_SetLinkedZone(0x10, 0x11);
}

void IGI_SetupZonesMenuMfd() {
    constexpr std::uint16_t flags = 0x1FE;
    rectangular_zone(0xC, 3, &::dk::IGI_ZHandlerMEBACK, flags, 0x140, 0x40, 0x1BC, 0x157);
    IGI_SetZoneEnabled(0xC, 0);
    IGI_ZIText(8, &::dk::IGI_ZHandlerMETEXT, 0x14A, 0x4A, 0x6B, 0x12, 2, 2,
               ::dk::igi_dialogs.save_name, 0xFF, original_data::str_005FA13C, 0xB, 1, flags);
    rectangular_zone(9, 5, &::dk::IGI_ZHandlerMELIST, flags, 0x14A, 0x62, 0x1B4, 0xE4);
    rectangular_zone(0xA, 0, &::dk::IGI_ZHandlerMEPGUP, flags, 0x168, 0xEA, 0x17D, 0xFF);
    rectangular_zone(0xB, 0, &::dk::IGI_ZHandlerMEPGDN, flags, 0x17E, 0xEA, 0x193, 0xFF);
    zone_button(5, &::dk::IGI_ZHandlerMELOAD, original_data::str_005FA144, 1, 0x14A, 0x103, flags);
    zone_button(6, &::dk::IGI_ZHandlerMESAVE, original_data::str_005FA150, 1, 0x14A, 0x11C, flags);
    zone_button(7, &::dk::IGI_ZHandlerMEDELE, original_data::str_005FA15C, 1, 0x14A, 0x135, flags);
    for (int zone = 5; zone <= 0xB; ++zone) IGI_SetLinkedZone(zone, 0xC);
    zone_button(0x4F, &::dk::IGI_ZHandlerMEPOPU, original_data::str_005FA168, 2, 0x1DF, 0xCD, 0x80);
    zone_button(0x54, &::dk::IGI_ZHandlerMEOBJE, original_data::str_005FA174, 2, 0x1DF, 0xE7, 0x80);
    zone_button(0x55, &::dk::IGI_MenuRestart, original_data::str_005FA180, 2, 0x1DF, 0x101, 0x80);
    zone_button(0x56, &::dk::IGI_MenuRelinquish, original_data::str_005FA18C, 2, 0x1DF, 0x101, 0x80);
    zone_button(0x57, &::dk::IGI_MenuSurrender, original_data::str_005FA198, 2, 0x1DF, 0x11B, 0x80);
    zone_button(0x58, &::dk::IGI_ZHandlerMEEXIT, original_data::str_005FA1A4, 2, 0x1DF, 0x135, 0x80);
    const auto networked = &::dk::NET_multiplay;
    special_availability(0x4F, static_cast<unsigned>(networked()) < 1);
    IGI_SetZoneEnabled(0x55, static_cast<unsigned>(networked()) < 1);
    IGI_SetZoneEnabled(0x56, networked());
    const auto volume_slider = [](int zone, IGI_ZoneHandler handler, IGI_SliderCallback callback,
                                  std::uint16_t top, std::uint16_t bottom, std::uint16_t maximum,
                                  std::uint16_t value, std::uint8_t notify) {
        IGI_ZoneCreate(zone, 2, 0x210, top, 0x276, bottom, 0x80, handler);
        auto& item = slider(zone);
        item.dragging = 0;
        item.live_update = 1;
        item.offset = 0;
        item.span = 0x67;
        item.callback = callback;
        item.maximum = maximum;
        item.value = 0;
        IGI_SliderSetUserValue(zone, value, notify);
    };
    // Advanced: the sliders start at the volumes playing now (kept across missions,
    // loads and restarts in dkreign_Advanced.ini [Sound]) and change nothing by themselves.
    volume_slider(0x50, &::dk::IGI_ZHandlerMESOUN, &::dk::IGI_ChangeDigitalVolume, 97, 111, 0x7F,
                  static_cast<std::uint16_t>(Sound_GetDigitalVolume()), 0);
    IGI_SetZoneEnabled(0x50, Sound_DigitalOn());
    volume_slider(0x62, &::dk::IGI_ZHandlerMEVOIC, &::dk::IGI_ChangeVoiceVolume, 117, 131, 0x7F,
                  static_cast<std::uint16_t>(Sound_GetVoiceVolume()), 0);
    IGI_SetZoneEnabled(0x62, Sound_DigitalOn());
    volume_slider(0x51, &::dk::IGI_ZHandlerMEMUSI, &::dk::IGI_ChangeMusicVolume, 137, 151, 0x7F,
                  static_cast<std::uint16_t>(Sound_GetCdVolume()), 0);
    IGI_SetZoneEnabled(0x51, Sound_RedbookOn());
    volume_slider(0x52, &::dk::IGI_ZHandlerMEGAME, &::dk::IGI_ChangeGameSpeed, 157, 171, 3,
                  static_cast<std::uint16_t>(game_speed_to_tier(::dk::tactics_settings.speed)), 0);
    IGI_ZISlider(0x53, &::dk::IGI_ZHandlerMESCRL, &::dk::IGI_ChangeScrollSpeed, 1,
                 0x210, 0xB1, 0x67, 0xF, 0x32, ::dk::tactics_settings.scroll_speed, 1, 0x80);
}

void IGI_SetupZones() {
    IGI_SetupZonesMisc();
    IGI_SetupZonesBuildMfd();
    IGI_SetupZonesCommsMfd();
    IGI_SetupZonesMenuMfd();
    IGI_SetupZonesOrdersMfd();
    IGI_SetupZonesTrailsMfd();
    IGI_SetupZonesSpecialMfd();
    const int count = igi_zone_count();
    if (static_cast<unsigned>(count) < 0x61) {
        ::dk::g_error_file = original_data::str_005FA2B8;
        ::dk::g_error_line = 0x2902;
        ::dk::_error(4, original_data::str_005FA2DC, count, 0x61);
    }
}

void IGI_InitScrollLists() {
    const SListDrawCallback draw[]{&::dk::IGI_SListDisplayUnit, &::dk::IGI_SListDisplayBld, &::dk::IGI_SListDisplayUnit, &::dk::IGI_SListDisplayBld};
    for (unsigned index = 0; index < 4; ++index) {
        const auto& zone = igi_zones()[0x2C];
        auto* list = SList_Create(zone.left, zone.top, zone.right, zone.bottom + 1, 0, 50,
                                 draw[index], nullptr);
        igi_build_panel.lists[index] = list;
        SList_SetColumns(list, 3, 64);
    }
    const auto text_list = [](int index) {
        const auto& zone = igi_zones()[index];
        return SList_Create(zone.left + 1, zone.top + 1, zone.right - 1, zone.bottom - 1,
                           0, 12, &::dk::IGI_SListDisplayText, nullptr);
    };
    ::dk::igi_trail_panel.list = text_list(0x42);
    saved_games() = text_list(9);
    ::dk::igi_dialogs.mission_list = text_list(0x12);
    if (!::dk::g_latin_fonts) {
        char filename[260]{};
        Utils_MakeFN(filename, ::dk::tactics_save_state.working_directory, original_data::str_005FA320, original_data::str_005FA31C,
                     original_data::str_005FA310, original_data::str_005FA308);
        igi_zones()[4].list = IGI_CreateSListFromTextFile(4, filename, original_data::str_005FA324);
    }
}

void IGI_ApplyLayout(const GameplayLayout& layout) {
    const auto relocate = [](int index, int left, int top, int right, int bottom) {
        IGI_RelocateZone(index, static_cast<std::uint16_t>(left), static_cast<std::uint16_t>(top),
                         static_cast<std::uint16_t>(right), static_cast<std::uint16_t>(bottom));
    };
    const auto shift = [&](int first, int last, int dx, int dy) {
        for (int index = first; index <= last; ++index) {
            const auto& [left, top, right, bottom] = base_zone_bounds[index];
            relocate(index, left + dx, top + dy, right + dx, bottom + dy);
        }
    };
    relocate(0x25, 0, 32, layout.view_w - 1, layout.frame_h - 1);
    shift(0x17, 0x1D, layout.top_bar_dx, 0);
    shift(0x1E, 0x23, layout.right_dx, 0);
    shift(0x28, 0x2B, layout.right_dx, layout.build_extra_h);
    relocate(0x2C, 448 + layout.right_dx, 64, 639 + layout.right_dx, 64 + layout.build_list_h - 1);
    shift(0x2D, 0x62, layout.right_dx, 0);
    shift(0x26, 0x27, layout.right_dx, layout.bottom_dy);

    const auto& briefing = igi_zones()[3];
    if (auto* list = briefing.list) {
        // The text and BRF constructors use different vertical insets.
        const int dx = base_zone_bounds[3][0] + layout.popup_dx - briefing.left;
        const int dy = base_zone_bounds[3][1] + layout.popup_dy - briefing.top;
        list->left += dx;
        list->right += dx;
        list->top += dy;
        list->bottom += dy;
    }
    shift(0x01, 0x16, layout.popup_dx, layout.popup_dy); // Include the chat box.

    const int width = igi_minimap_width, height = igi_minimap_height;
    const int x = (130 - width) / 2 + 453 + layout.right_dx;
    const int y = (127 - height) / 2 + 348 + layout.bottom_dy;
    relocate(0x24, x, y, x + width - 1, y + height - 1);
    igi_shared.minimap_screen_x = static_cast<std::uint16_t>(x);
    igi_shared.minimap_screen_y = static_cast<std::uint16_t>(y);
    igi_minimap_clip = {x, y, width, height};

    const auto& build = igi_zones()[0x2C];
    for (auto* list : igi_build_panel.lists) {
        list->left = build.left;
        list->top = build.top;
        list->right = build.right;
        list->bottom = build.bottom + 1;
    }
    const auto inset_list = [](SList* list, int index) {
        if (!list) return;
        const auto& zone = igi_zones()[index];
        list->left = zone.left + 1;
        list->top = zone.top + 1;
        list->right = zone.right - 1;
        list->bottom = zone.bottom - 1;
    };
    inset_list(igi_trail_panel.list, 0x42);
    inset_list(igi_shared.saved_games, 0x09);
    inset_list(igi_dialogs.mission_list, 0x12);
    inset_list(igi_zones()[4].list, 0x04);
}

void IGI_InitEvent() {
    IGI_InitEventInfo();
    IGI_SetupZones();
    IGI_InitScrollLists();
    for (int index = 1; index <= 0x62; ++index) {
        const auto& zone = igi_zones()[index];
        base_zone_bounds[index] = {zone.left, zone.top, zone.right, zone.bottom};
    }
    IGI_ChangeMfdMode(1);
    if (::dk::igi_shared.display_flags & 1) IGI_TurnDebugModeOn();
    IGI_CalcGroupsFromUnitData();
    IGI_ApplyLayout(ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize()));
}

void IGI_ScreenShot(int full_map) {
    std::uint8_t palette[1024]{};
    Graph_PaletteGet(palette, 0, 256);
    auto& sequence = ::dk::igi_screenshot_sequence;
    sequence = wrapped_difference(sequence, -1);
    const auto print = &std::sprintf;
    char filename[260]{};
    if (!full_map) {
        print(filename, original_data::str_005F8D30, sequence);
        Graph_PaletteGet(palette, 0, 256);
        Graph_SavePCX(filename, Backbuf_GetBackbuffer(), palette);
        std_message(23);
        return;
    }
    const int span_x = Map_ViewPixelXSize();
    const int span_y = Map_ViewPixelYSize();
    const int width = wrapped_product(map_width(), 24);
    const int height = wrapped_product(map_height(), 24);
    Mouse_Hide();
    TILE_BITMAP bitmap{};
    if (Graph_BmpCreate(&bitmap, width, height, nullptr)) {
        const int remainder_x = width % span_x;
        const int remainder_y = height % span_y;
        const int columns = width / span_x + (remainder_x != 0);
        const int rows = height / span_y + (remainder_y != 0);
        for (int column = 0; column < columns; ++column) {
            const bool last_column = remainder_x && column == columns - 1;
            for (int row = 0; row < rows; ++row) {
                const bool last_row = remainder_y && row == rows - 1;
                const int x = column * span_x;
                const int y = row * span_y;
                Map_JumpScroll(x, y);
                const int source_x = x - view_pixel_origin.x;
                const int source_y = 32 + y - view_pixel_origin.y;
                for (int frame = 0; frame < 5; ++frame) IGI_UpdateDisplay();
                ::dk::Tactics_GamePlay();
                if (x == 0 && y == 0) {
                    char label[260]{};
                    print(label, original_data::str_005F8CFC, ::dk::scenario_paths.name);
                    IGI_BoxedText(20, 42, label);
                }
                Graph_BmpCopy(&bitmap, nullptr, nullptr, x, y, Backbuf_GetBackbuffer(),
                              source_x, source_y,
                              last_column ? remainder_x : span_x, last_row ? remainder_y : span_y);
            }
        }
        print(filename, original_data::str_005F8D20, sequence);
        Graph_SavePCX(filename, &bitmap, palette);
        Graph_BmpDispose(&bitmap);
        std_message(23);
    }
    Mouse_Show();
}

void IGI_ZHandlerMEOBJE(int event) {
    if (button_event(0x54, event, 0) != 1) return;
    char filename[256]{};
    std::sprintf(
        filename, original_data::str_005F9E14, ::dk::tactics_save_state.scenarios_directory, ::dk::scenario_paths.name, ::dk::scenario_paths.name);
    TxtWnd_CreateWindowFromBRFFile(filename, 1);
}

namespace {

void track_scroll_drag(int index, SList* list, bool horizontal, bool narrow_delta) {
    const auto& zone = igi_zones()[index];
    auto& dragging = ::dk::igi_input.dragging;
    auto& origin_x = ::dk::igi_input.drag_x;
    auto& origin_y = ::dk::igi_input.drag_y;
    const int mx = ::dk::igi_input.mouse_x;
    const int my = ::dk::igi_input.mouse_y;
    const int center_x = zone.left + (zone.right - zone.left + 1) / 2;
    const int center_y = zone.top + (zone.bottom - zone.top + 1) / 2;
    if (dragging) {
        int dx = horizontal ? wrapped_difference(mx, center_x) : 0;
        int dy = wrapped_difference(my, center_y);
        if (narrow_delta) {
            dx = static_cast<std::int16_t>(dx);
            dy = static_cast<std::int16_t>(dy);
        }
        SList_Scroll(list, dx, dy);
        Mouse_SetPosition(center_x, center_y);
    } else if (signed_magnitude(wrapped_difference(mx, origin_x)) > 3 ||
               signed_magnitude(wrapped_difference(my, origin_y)) > 3) {
        origin_x = static_cast<std::uint16_t>(mx);
        origin_y = static_cast<std::uint16_t>(my);
        Mouse_Hide();
        Mouse_SetPosition(center_x, center_y);
        dragging = 1;
    }
}

void start_scroll_drag(int index, int& operation, int value) {
    const auto& zone = igi_zones()[index];
    Mouse_SetBounds(zone.left, zone.top, zone.right, zone.bottom);
    ::dk::igi_input.drag_x = static_cast<std::uint16_t>(::dk::igi_input.event_x);
    ::dk::igi_input.drag_y = static_cast<std::uint16_t>(::dk::igi_input.event_y);
    operation = value;
    ::dk::igi_input.dragging = 0;
}

bool scroll_drag_moved() {
    if (!::dk::igi_input.dragging) return false;
    Mouse_SetPosition(::dk::igi_input.drag_x, ::dk::igi_input.drag_y);
    Mouse_Show();
    return true;
}

int scroll_select_at_event(SList* list, int toggle) {
    return SList_SelectAtXY(list, ::dk::igi_input.event_x, ::dk::igi_input.event_y, toggle);
}

} // namespace

void IGI_ZHandlerAPJAPC(int event) {
    auto*& list = igi_zones()[4].list;
    if (event == 0) {
        zone_update(4);
        draw_misc(4);
    } else if (event == 1) {
        if (current_operation() == 6) track_scroll_drag(4, list, true, true);
    } else if (event == 2) {
        switch (mouse_event_flags()) {
        case 0x20:
            if (idle()) start_scroll_drag(4, current_operation(), 6);
            break;
        case 0x200:
            scroll_select_at_event(list, 0);
            break;
        case 0x400:
            if (current_operation() == 6) {
                IGI_SetFullScreenMouseBounds();
                current_operation() = 0;
                scroll_drag_moved();
            }
            break;
        case 0x2000:
            IGI_CloseJapChat(1);
            break;
        }
    } else if (event == 3) SList_Scroll(list, 0, 0);
}

void IGI_ZHandlerMELIST(int event) {
    if (event == 0) {
        zone_update(9);
        draw_misc(9);
    } else if (event == 1) {
        if (pending_operation() == 3) track_scroll_drag(9, saved_games(), false, false);
        SList_SetSelectedIndex(saved_games(), -1);
    } else if (event == 2) {
        switch (mouse_event_flags()) {
        case 0x20:
            if (idle()) start_scroll_drag(9, pending_operation(), 3);
            break;
        case 0x200:
            if (scroll_select_at_event(saved_games(), 1) != -1) {
                char* name{};
                SList_PeekAtXY(saved_games(), ::dk::igi_input.event_x, ::dk::igi_input.event_y, &name, nullptr, nullptr);
                std::memmove(::dk::igi_dialogs.save_name, name, std::strlen(name) + 1);
            }
            break;
        case 0x400:
            if (pending_operation() == 3) {
                IGI_SetFullScreenMouseBounds();
                if (!scroll_drag_moved()) std::memcpy(::dk::igi_dialogs.save_name, original_data::str_005F9E0C, 5);
                pending_operation() = 0;
            }
            break;
        }
    }
}

void IGI_ZHandlerTRLIST(int event) {
    auto*& list = ::dk::igi_trail_panel.list;
    if (event == 0) draw_misc(0x42);
    else if (event == 1) {
        if (pending_operation() == 2) track_scroll_drag(0x42, list, false, false);
    } else if (event == 2) {
        switch (mouse_event_flags()) {
        case 0x20:
            if (idle()) start_scroll_drag(0x42, pending_operation(), 2);
            break;
        case 0x200: {
            const int index = scroll_select_at_event(list, 1);
            IGI_SetSelectedGlobalTrail(index == ::dk::igi_trail_panel.selected_row ? -1 : index);
            break;
        }
        case 0x400:
            if (pending_operation() == 2) {
                IGI_SetFullScreenMouseBounds();
                if (!scroll_drag_moved()) IGI_SetSelectedGlobalTrail(-1);
                pending_operation() = 0;
            }
            break;
        }
    }
}

void IGI_TriggerNetworkEvent(const IGI_NETWORK_EVENT* event) {
    require(event != nullptr, 0x2B0C, original_data::str_005FA378, original_data::str_005FA370);
    const auto trace = &::dk::tlog;
    switch (event->type) {
    case 0: {
        SList_Clear(::dk::igi_dialogs.mission_list);
        const auto slot_start = &::dk::NET_SLOT_get_start;
        for (int slot = 0; slot < 8; ++slot) {
            if (!event->active_slots[slot]) continue;
            ::dk::g_trace_file = original_data::str_005FA39C;
            ::dk::g_trace_line = 0x2B1C;
            const auto* name = Team_GetPlayerNameString(slot_start(slot));
            const int start = slot_start(slot);
            trace(0x1000, original_data::str_005FA3C0, slot, start, name);
            const auto& zone = igi_zones()[0x12];
            const int width = zone.right - zone.left + 1;
            name = Team_GetPlayerNameString(slot_start(slot));
            SList_Add(::dk::igi_dialogs.mission_list, -4, name, nullptr, slot, width);
        }
        if (!zone_enabled(0x14)) toggle_popup(0x14, false);
        break;
    }
    case 1:
        if (!zone_enabled(0x16)) toggle_popup(0x16, false);
        break;
    case 2:
        if (zone_enabled(0x14)) toggle_popup(0x14, false);
        if (zone_enabled(0x16)) toggle_popup(0x16, false);
        break;
    default:
        ::dk::g_trace_file = original_data::str_005FA3E8;
        ::dk::g_trace_line = 0x2B48;
        trace(1, original_data::str_005FA40C, event->type);
        break;
    }
}

void IGI_ZHandlerAPTXTW(int event) {
    auto& length = ::dk::igi_text_window_input_length;
    auto* buffer = ::dk::igi_text_window_input;
    auto*& list = igi_zones()[3].list;
    if (event == 0) {
        zone_update(3);
        draw_misc(3);
        return;
    }
    if (event == 1) {
        if (current_operation() != 5) return;
        const auto& zone = igi_zones()[3];
        const int center_x = zone.left + (zone.right - zone.left + 1) / 2;
        const int center_y = zone.top + (zone.bottom - zone.top + 1) / 2;
        const int mx = ::dk::igi_input.mouse_x;
        const int my = ::dk::igi_input.mouse_y;
        auto& dragging = ::dk::igi_input.dragging;
        auto& origin_x = ::dk::igi_input.drag_x;
        auto& origin_y = ::dk::igi_input.drag_y;
        if (dragging) {
            SList_Scroll(list, static_cast<std::int16_t>(wrapped_difference(mx, center_x)),
                         static_cast<std::int16_t>(wrapped_difference(my, center_y)));
            Mouse_SetPosition(center_x, center_y);
        } else if (signed_magnitude(wrapped_difference(mx, origin_x)) > 3 ||
                   signed_magnitude(wrapped_difference(my, origin_y)) > 3) {
            origin_x = static_cast<std::uint16_t>(mx);
            origin_y = static_cast<std::uint16_t>(my);
            Mouse_Hide();
            Mouse_SetPosition(center_x, center_y);
            dragging = 1;
        }
        return;
    }
    if (event == 3) {
        length = 0;
        return;
    }
    if (event != 2) return;
    switch (mouse_event_flags()) {
    case 0x20:
        if (idle()) start_scroll_drag(3, current_operation(), 5);
        break;
    case 0x80:
        switch (::dk::igi_input.scan) {
        case 0x1: TxtWnd_CloseWindow(0); break;
        case 0x1C:
            if (length > 0) {
                const char* description{};
                switch (CRC32_buff(buffer, length)) {
                case 0x0ECA450EU: description = original_data::str_005F9A28; break;
                case 0x25C1BD9CU: case 0x5BEF7213U: case 0x79B68915U:
                case 0xE02AE50CU: case 0xFD3BFB68U: description = original_data::str_005F9B88; break;
                case 0x330A4A84U: description = original_data::str_005F9A08; break;
                case 0x426DB3B5U: description = original_data::str_005F9B28; break;
                case 0x5484085CU: description = original_data::str_005F9B58; break;
                case 0x7B970C60U: description = original_data::str_005F9BC4; break;
                case 0x93AC1D96U: description = original_data::str_005F9BA0; break;
                case 0xCA8E42E6U: description = original_data::str_005F9B00; break;
                case 0xCE7166C5U: description = original_data::str_005F9ABC; break;
                case 0xD54FD0DDU: description = original_data::str_005F9BF8; break;
                case 0xD7F73AF1U: description = original_data::str_005F9A88; break;
                case 0xDB7121CDU: description = original_data::str_005F9A5C; break;
                }
                if (description) Display_AddMessage(description);
                length = 0;
            }
            TxtWnd_CloseWindow(0);
            break;
        case 0xC7: SList_Scroll(list, 0, -50000); break;
        case 0xC8: SList_Scroll(list, 0, -Font_Height(0)); break;
        case 0xC9: SList_Scroll(list, 0, -16 * Font_Height(0)); break;
        case 0xCF: SList_Scroll(list, 0, 50000); break;
        case 0xD0: SList_Scroll(list, 0, Font_Height(0)); break;
        case 0xD1: SList_Scroll(list, 0, 16 * Font_Height(0)); break;
        default:
            if (const int index = length; index < 0x103) {
                const auto lower = static_cast<int(*)(int)>(static_cast<int(*)(int)>(&std::toupper));
                buffer[index] = static_cast<char>(lower(::dk::igi_input.key));
                buffer[++length] = '\0';
            }
            break;
        }
        break;
    case 0x200: {
        const auto& zone = igi_zones()[3];
        const int x = ::dk::igi_input.mouse_x, y = ::dk::igi_input.mouse_y;
        const bool close = x > zone.right - 20 && x < zone.right - 4 && y > zone.top + 4 && y < zone.top + 20;
        if (close || x < zone.left || x > zone.right || y < zone.top || y > zone.bottom)
            TxtWnd_CloseWindow(0);
        break;
    }
    case 0x400:
        if (current_operation() == 5) {
            IGI_SetFullScreenMouseBounds();
            current_operation() = 0;
            scroll_drag_moved();
        }
        break;
    }
}

namespace {

void trigger_interface_event(int event, int team) {
    switch (event) {
    case 0:
        IGI_SliderSetUserValue(0x52, static_cast<std::uint16_t>(game_speed_to_tier(::dk::tactics_settings.speed)), 0);
        if (multiplayer()) {
            const int slot = ::dk::NET_SLOT_team2slot(team);
            const auto* name = ::dk::NET_SLOT_get_name(slot);
            GameMsg_TriggerVar(::dk::game_message_slots[97], name);
        }
        break;
    case 1:
        IGI_UpdateCurrentBuildList();
        break;
    case 2:
        zone_update(0x44);
        zone_update(0x45);
        zone_update(0x46);
        break;
    default:
        ::dk::g_trace_file = original_data::str_005FA334;
        ::dk::g_trace_line = 0x299E;
        ::dk::tlog(1, original_data::str_005FA358, event);
        break;
    }
}

} // namespace

void IGI_TriggerInterfaceEvent(int event) {
    trigger_interface_event(event, 0);
}

void IGI_TriggerInterfaceEventEx(int event, int team) {
    trigger_interface_event(event, team);
}

namespace {

template<class Entity>
Entity* validate_event_entity(Entity* entity, const char* source,
                              int line, const char* format) {
    if (!entity || entity->id != -1) return entity;
    ::dk::g_trace_file = source;
    ::dk::g_trace_line = line;
    ::dk::tlog(
        1, format, entity->type->description);
    return nullptr;
}

std::uint32_t event_unit_flags(const UNIT* unit) {
    return unit->type->flags;
}

std::uint32_t event_build_flags(const BUILDING* building) {
    return building->type->flags;
}

bool event_build_category(const BUILDING* building, std::size_t offset) {
    return building_category_actions[offset + static_cast<unsigned>(building->category)] != 0;
}

UNIT_ID* event_spy_handle(BUILDING* building, int team) {
    return &building->team_units[team];
}

bool event_unit_can_leave(UNIT* unit) {
    auto* building = BuildId_Ptr(&unit->pickup_building);
    return !building || !(event_build_flags(building) & 0x400) || event_build_category(building, 0xFC);
}

int event_relation_action(int team) {
    const int relation = Team_GetRelation(view_team(), team);
    if (relation == 1) return 4;
    if (relation == 2) return 0x2C;
    return 0;
}

bool selected_healer(UNIT* unit, UNIT* target) {
    return unit != target && (event_unit_flags(unit) & 0x04000000U) && Units_IsTargetAppropriate(unit, target);
}

bool any_selected_healer(UNIT* target) {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &selected_units());
    while (auto* unit = Iterate_UnitNextList(&iterator))
        if (selected_healer(unit, target)) return true;
    return false;
}

int event_default_action(UNIT* target, BUILDING* building, WAYPOINT* waypoint, UNIT* unit,
                         BUILDING* selected, int x, int y, int modifiers) {
    if (waypoint) return 0x28;
    if (target && target->visibility[view_team()]) {
        if (target->team == view_team()) {
            if (unit && unit != target && (event_unit_flags(unit) & 0x04000000U) &&
                target->type->max_hp > target->hp && Units_ListSize(&selected_units()) == 1 &&
                Units_IsTargetAppropriate(unit, target))
                return (event_unit_flags(target) & 0x400) ? 0x17 : 0x16;
            // Advanced: medics or repairers inside a larger selection still treat
            // a damaged friendly unit; the rest of the selection stays put.
            if (target->type->max_hp > target->hp && Units_ListSize(&selected_units()) > 1 &&
                any_selected_healer(target))
                return (event_unit_flags(target) & 0x400) ? 0x17 : 0x16;
            if (target->type->hold_slots) {
                ITERATOR iterator{};
                Iterate_UnitInitList(&iterator, &selected_units());
                bool can_board{};
                while (auto* candidate = Iterate_UnitNextList(&iterator)) {
                    if (candidate != target && !(event_unit_flags(target) & 1) &&
                        candidate->map_level == target->map_level && Units_HoldAvailable(target, candidate))
                        can_board = true;
                }
                if (can_board) return 7;
                if (Units_HoldHowMany(target) > 0) {
                    require(target != nullptr, 0x187, original_data::str_005F86A8, original_data::str_005F86A4);
                    if (Units_ListFind(&selected_units(), target->id) && event_unit_can_leave(target)) return 8;
                }
            } else if (unit && (event_unit_flags(unit) & 0x200) && (event_unit_flags(target) & 0x400) &&
                       Units_ListSize(&selected_units()) == 1) return 0x19;
            return 0;
        }
        if (!unit) return 0;
        if (::dk::igi_selection_summary.common_type && (event_unit_flags(unit) & 0x04000000U) &&
            Team_AgreedRelation(view_team(), target->team, 4) &&
            (target->type->max_hp > target->hp || target->action_state[3]) &&
            Units_ListSize(&selected_units()) == 1 && Units_IsTargetAppropriate(unit, target))
            return (event_unit_flags(target) & 0x400) ? 0x17 : 0x16;
        if (modifiers & 4) return 4;
        return ::dk::tactics_settings.allow_fire ? event_relation_action(target->team) : 0;
    }
    if (building) {
        // Advanced: with an own building already selected, Shift+click adds to the
        // selection (action 0x25) instead of making a primary facility.
        if ((modifiers & 3) && building->team == view_team() && (event_build_flags(building) & 0x40) &&
            event_build_category(building, 0x0E) && !(selected && selected->team == view_team() && !unit))
            return 0x24;
        if (unit) {
            if (Team_GetRelation(unit->team, building->team) != 1 &&
                Units_MatchedTransportPair(unit, building->type) &&
                event_build_category(building, 0)) return 0x18;
            if (Team_GetRelation(view_team(), building->team) != 4)
                return ::dk::tactics_settings.allow_fire ? event_relation_action(building->team) : 0;
            if (building->team == view_team() && unit->map_level == 1 && Units_CanBoardBuilding(unit, building) &&
                event_build_category(building, 0x1C)) return 9;
            const auto unit_flags = event_unit_flags(unit);
            const bool air = (unit_flags & 0x400) != 0;
            if ((event_build_flags(building) & (air ? 0x80U : 8U)) &&
                event_build_category(building, 0x9A)) return air ? 0x14 : 0x13;
            if ((event_build_flags(building) & (unit->category ? 0x10U : 0x20U)) &&
                !(unit_flags & 0x400000) && event_build_category(building, 0xB6)) return 0x15;
            return 0;
        }
        if (building != selected) return 0;
        if (building->team != view_team()) {
            return UnitId_Valid(event_spy_handle(building, view_team())) &&
                   event_build_category(building, 0x54) ? 0x22 : 0;
        }
        if (Build_HoldHowMany(building) > 0 && event_build_category(building, 0x38)) return 0x21;
        if (building->type->spy_effect && event_build_category(building, 0x46)) {
            for (int team = 0; team < 9; ++team)
                if (UnitId_Valid(event_spy_handle(building, team))) return 0x23;
        }
        return 0;
    }
    if (selected && (event_build_flags(selected) & 0x200) && selected->team == view_team() &&
        Build_Available(selected) && Build_HoldHowMany(selected) > 0) {
        return event_build_category(selected, 0xD2) && Fog_Seen(x, y, view_team()) ? 0x1F : 0x20;
    }
    if (selected && !unit && selected->team == view_team() && (event_build_flags(selected) & 0xD8U)) {
        return 0x26;
    }
    return unit && unit->category != 2 && ::dk::tactics_settings.allow_move ? 1 : 0;
}

int event_build_overrides(int action, UNIT* unit, BUILDING* building) {
    if (!unit || !building || !::dk::igi_selection_summary.common_type) return action;
    const auto flags = event_unit_flags(unit);
    if (flags & 0x10U) {
        if (unit->action_state[7] > 0 && building->team == view_team() &&
            building->type->spy_effect == 1 && event_build_category(building, 0x7E)) return 0x12;
        if (action == 4 && building->team != view_team() &&
            Team_GetRelation(building->team, view_team()) == 1 && Team_GetRelation(view_team(), building->team) == 1 &&
            !UnitId_Valid(event_spy_handle(building, view_team())) && building->type->spy_effect &&
            event_build_category(building, 0x2A) && !unit->spy_cooldown) return 0x11;
        return action;
    }
    if ((flags & 0x80U) && action == 4)
        return (wrapped_difference(building->type->max_hp, -1) >> 1) < building->hp ? 0xB : 5;
    if ((flags & 0x20U) && !unit->control_cooldown && building->category == 0 &&
        building->type->resources[1].supply_scale == 2 && action == 4) return 0xC;
    if ((flags & 0x40U) && (building->category == 0 || building->category == 6 || building->category == 7) &&
        (event_build_flags(building) & 0x800) && action == 4) return 0xD;
    return action;
}

int event_move_action(int action, UNIT* unit, int x, int y) {
    const bool visible = Fog_Visible(x, y, view_team()) != 0;
    if (!unit) return 2;
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &selected_units());
    while (auto* candidate = Iterate_UnitNextList(&iterator)) {
        if (visible && Units_IsImpassible(candidate->type, x, y)) {
            auto* alternate = candidate->type->alternate_type;
            auto* previous = candidate->alternate_type;
            if (!(event_unit_flags(candidate) & 0x2000U) || Units_IsImpassible(alternate, x, y)) {
                if (!previous || Units_IsImpassible(previous, x, y)) continue;
            }
        }
        if (event_unit_can_leave(candidate)) return action;
    }
    return 2;
}

int event_fire_action(UNIT* unit, UNIT* target, BUILDING* building, int x, int y) {
    if (!unit) return 4;
    const bool fire_at_unit = target && !(target->flags & 8);
    // Advanced: A (attack-move) and Shift+A (fire at the ground) also work on ground under
    // the fog, with the attack cursor shown there.
    ITERATOR iterator{};
    if (!fire_at_unit && !building && action_mode() == 3 && adv::SinglePlayer()) {
        Iterate_UnitInitList(&iterator, &selected_units());
        while (auto* candidate = Iterate_UnitNextList(&iterator))
            if (event_unit_can_leave(candidate)) return 4;
        return 5;
    }
    Iterate_UnitInitList(&iterator, &selected_units());
    while (auto* candidate = Iterate_UnitNextList(&iterator)) {
        const bool can_fire = fire_at_unit ? Units_IsTargetAppropriate(candidate, target) != 0
                            : building ? Units_CanShootBuilding(candidate, building) != 0
                                       : Units_CanShootGround(candidate, x, y) != 0;
        if (can_fire) return 4;
    }
    return 5;
}

int event_morph_action(UNIT* unit, UNIT* target, int x, int y) {
    if (!unit) return 0x10;
    const auto flags = event_unit_flags(unit);
    if ((flags & 4) && target && Units_CanMorphUnit(unit, target->type)) return 0xE;
    if ((event_unit_flags(unit) & 2) && Fog_Visible(x, y, view_team())) {
        if (const auto* overlay = Ovl_IsThingAbsolute(x * 24, y * 24)) {
            auto* type = &overlay_types()[overlay->type];
            if (Units_CanMorphOverlay(unit, type)) return 0xF;
        }
    }
    return 0x10;
}

} // namespace

int IGI_GetEventAction(UNIT* target, BUILDING* building, WAYPOINT* waypoint,
                                 std::uint16_t x, std::uint16_t y, int modifiers) {
    const int mode = action_mode();
    auto* unit = first_selected_unit();
    auto* selected = selected_building();
    target = validate_event_entity(target, original_data::str_005F9098, 0x94D, original_data::str_005F90BC);
    unit = validate_event_entity(unit, original_data::str_005F90D4, 0x951, original_data::str_005F90F8);
    building = validate_event_entity(building, original_data::str_005F910C, 0x955, original_data::str_005F9130);
    selected = validate_event_entity(selected, original_data::str_005F9148, 0x959, original_data::str_005F916C);
    int action{};
    switch (mode) {
    case 0: action = event_default_action(target, building, waypoint, unit, selected, x, y, modifiers); break;
    case 1: action = 1; break;
    case 2: action = 3; break;
    case 3:
    case 4: action = 4; break;
    case 5: action = 6; break;
    case 6: action = waypoint ? 0x28 : 0x29; break;
    case 7: action = waypoint ? 0x28 : 0x2A; break;
    case 8: action = waypoint ? 0x28 : 0x2B; break;
    case 9: action = 0x1E; break;
    case 10: action = event_morph_action(unit, target, x, y); break;
    case 11: action = 0x1B; break;
    case 12: action = 0x1C; break;
    case 13: action = 0x1D; break;
    case 14: action = 0x26; break;
    case 15: action = 0x27; break;
    case 16: action = 0x2D; break;
    default:
        ::dk::g_trace_file = original_data::str_005F9184;
        ::dk::g_trace_line = 0xAE7;
        ::dk::tlog(2, original_data::str_005F91A8);
        return 0;
    }
    action = event_build_overrides(action, unit, building);
    switch (action) {
    case 0: return target && target->team == view_team() ? 0x1A : building ? 0x25 : 0;
    case 1:
    case 3: return event_move_action(action, unit, x, y);
    case 4: return event_fire_action(unit, target, building, x, y);
    default: return action;
    }
}

namespace {

UNIT*& click_unit() { return ::dk::igi_input.clicked_unit; }
BUILDING*& click_building() { return ::dk::igi_input.clicked_building; }
std::uint16_t click_x() { return ::dk::igi_input.click_tile_x; }
std::uint16_t click_y() { return ::dk::igi_input.click_tile_y; }
int click_modifiers() { return ::dk::igi_input.modifiers; }

void click_command_sound() {
    auto* unit = first_selected_unit();
    require(unit != nullptr, 0xA9, original_data::str_005F8630, original_data::str_005F862C);
    play_unit_sound<true>(unit);
}

int click_fire_mode() {
    switch (action_mode()) {
    case 3: return 0;
    case 4: return 1;
    default: return 2;
    }
}

int signed_nibble(std::uint32_t value, unsigned shift) {
    const int part = (value >> shift) & 15;
    return part < 8 ? part : part - 16;
}

// Advanced: a second click on the same kind of unit within this time selects
// every unit of that kind on screen, like Ctrl+click.
constexpr std::uint32_t kDoubleClickMs = 400;
std::uint32_t last_select_click_ms{};
UNIT_TYPE* last_select_click_type{};

void click_select_unit() {
    require(click_unit() != nullptr, 0xD6D, original_data::str_005F97E0, original_data::str_005F97CC);
    require(click_unit()->team == view_team(), 0xD6E, original_data::str_005F9828, original_data::str_005F9804);
    clear_action_modes();
    const std::uint32_t now = Timer_get_ms();
    const bool double_click = !(click_modifiers() & 0x1F) && last_select_click_type == click_unit()->type &&
                              now - last_select_click_ms <= kDoubleClickMs;
    last_select_click_ms = now;
    last_select_click_type = double_click ? nullptr : click_unit()->type;
    if ((click_modifiers() & 0x0C) == 4 || double_click) {
        select_visible_units(click_unit()->type, (click_modifiers() & 3) != 0); // Advanced: the whole view, not 18 tiles
    } else if (click_modifiers() & 3) {
        IGI_SelUnitsToggle(click_unit());
    } else {
        clear_selected();
        auto* target = click_unit();
        require(target != nullptr, 0x163, original_data::str_005F8658, original_data::str_005F8654);
        Units_ListAdd(&selected_units(), target, target->id, target->team);
        recache_selection();
        actions_on_select();
    }
    clear_building();
}

void click_construct() {
    require(first_selected_unit() != nullptr, 0xDC4, original_data::str_005F9860, original_data::str_005F984C);
    if (!(event_unit_flags(first_selected_unit()) & 0x100) && !Units_HasBuildingPackage(first_selected_unit())) return;
    const auto type_index = ::dk::igi_build_panel.selected_type;
    auto* type = &building_definitions[type_index];
    const auto x_origin = [](std::uint32_t shape) { return click_x() - signed_nibble(shape, 16) / 2 + 1; };
    const auto y_origin = [](std::uint32_t shape) { return click_y() - signed_nibble(shape, 20) / 2 + 1; };
    const auto shape = type->placement;
    if (!Build_CanUnitBuildHere(first_selected_unit(), type, x_origin(shape), y_origin(shape), nullptr)) {
        GameMsg_TriggerStdXY(::dk::game_message_slots[25], click_x(), click_y());
        return;
    }
    click_command_sound();
    const bool packaged = Units_HasBuildingPackage(first_selected_unit()) != 0;
    const auto updated_shape = type->placement;
    const int x = x_origin(updated_shape);
    const int y = y_origin(updated_shape);
    if (packaged) Orders_QueueUnpackBuilding(view_team(), first_selected_unit()->id, x, y);
    else Orders_QueueConstructBuilding(view_team(), first_selected_unit()->id, ::dk::igi_build_panel.selected_type, x, y);
    clear_selected();
    set_action(0);
}

} // namespace

namespace {
void process_main_view_click(int action);

// Advanced (StarCraft scheme): what a click would do with nothing selected, so
// a left click only selects and never gives an order.
int selection_only_action() {
    const UNIT_LIST units = selected_units();
    auto* const unit = first_selected_unit();
    auto* const building = selected_building();
    selected_units() = UNIT_LIST{};
    first_selected_unit() = nullptr;
    selected_building() = nullptr;
    const int action = IGI_GetEventAction(click_unit(), click_building(), ::dk::igi_input.clicked_waypoint,
                                          click_x(), click_y(), click_modifiers());
    selected_units() = units;
    first_selected_unit() = unit;
    selected_building() = building;
    return action;
}

void starcraft_left_click() {
    if (action_mode() != 0) {
        IGI_ProcessMainViewLeftClick();
        return;
    }
    if (!click_unit() && !click_building() && !::dk::igi_input.clicked_waypoint) {
        if (!(click_modifiers() & 7)) IGI_RightClickDeselect();
        return;
    }
    if (auto* building = click_building(); building && !click_unit() && building->team == view_team() &&
        (click_modifiers() & 3) && selected_building() && selected_building()->team == view_team() &&
        !first_selected_unit()) {
        add_extra_building(building);
        return;
    }
    process_main_view_click(selection_only_action());
}

// Right button pressed over the game view: give the order at once.
void starcraft_right_click() {
    if (action_mode() != 0) {
        set_action(0);
        return;
    }
    if (!first_selected_unit() && !selected_building()) return;
    const int action = IGI_GetEventAction(click_unit(), click_building(), ::dk::igi_input.clicked_waypoint,
                                          click_x(), click_y(), click_modifiers());
    if (action == 26 || action == 37) return; // selecting stays on the left button
    process_main_view_click(action);
}
} // namespace

void IGI_ProcessMainViewLeftClick() {
    process_main_view_click(IGI_GetEventAction(click_unit(), click_building(), ::dk::igi_input.clicked_waypoint,
                                               click_x(), click_y(), click_modifiers()));
}

namespace {
void process_main_view_click(int action) {
    switch (action) {
    case 0: case 2: case 5: case 16: case 32: case 44:
        set_action(0);
        break;
    case 1: case 3:
        if (auto* unit = first_selected_unit()) {
            play_unit_sound<true>(unit);
            Orders_QueueMove(view_team(), &selected_units(), click_x(), click_y(), action == 3);
        }
        set_action(0);
        break;
    case 4:
        if (auto* unit = first_selected_unit()) {
            play_unit_sound<true>(unit);
            const int fire = click_fire_mode();
            if (auto* target = click_unit()) Orders_QueueFireAtUnit(view_team(), &selected_units(), target->id, fire);
            else if (auto* building = click_building())
                Orders_QueueFireAtBuilding(view_team(), &selected_units(), building->id, fire);
            else if (action_mode() == 3 && adv::SinglePlayer())
                // Advanced: A (attack) on open ground is an attack-move.
                Orders_QueueMove(view_team(), &selected_units(), click_x(), click_y(), adv::kAttackMoveMode);
            else Orders_QueueFireAtGround(view_team(), &selected_units(), click_x(), click_y(), fire);
        }
        set_action(0);
        break;
    case 6:
        require(first_selected_unit() != nullptr, 0xC4D, original_data::str_005F91D0, original_data::str_005F91BC);
        click_command_sound();
        Orders_QueueRotate(view_team(), &selected_units(), click_x(), click_y(), 0);
        set_action(0);
        break;
    case 7: case 8: case 10: case 14: {
        struct Checks { int action, line; const char* selected; const char* selected_check; const char* target; const char* target_check; };
        constexpr Checks checks[]{
            {7, 0xC5A, original_data::str_005F9208, original_data::str_005F91F4, original_data::str_005F9240, original_data::str_005F922C}, {8, 0xC67, original_data::str_005F9278, original_data::str_005F9264, original_data::str_005F92B0, original_data::str_005F929C},
            {10, 0xC81, original_data::str_005F9358, original_data::str_005F9344, original_data::str_005F9390, original_data::str_005F937C}, {14, 0xCB9, original_data::str_005F9518, original_data::str_005F9504, original_data::str_005F9550, original_data::str_005F953C},
        };
        for (const auto& entry : checks) {
            if (entry.action != action) continue;
            require(first_selected_unit() != nullptr, entry.line, entry.selected, entry.selected_check);
            require(click_unit() != nullptr, entry.line + 1, entry.target, entry.target_check);
            break;
        }
        click_command_sound();
        auto* target = click_unit();
        switch (action) {
        case 7: Orders_QueueBoardUnit(view_team(), &selected_units(), target->id); break;
        case 8: Orders_QueueDisembark(view_team(), target->id, !(click_modifiers() & 4)); break;
        case 10: Orders_QueueGrabUnit(view_team(), &selected_units(), target->id); break;
        case 14: Orders_QueueMorphIntoUnit(view_team(), &selected_units(), target->type->index, target->team); break;
        }
        if (action == 10 || action == 14) set_action(0);
        break;
    }
    case 9: case 11: case 12: case 13: case 17: case 18: {
        struct Checks { int action, line; const char* selected; const char* selected_check; const char* target; const char* target_check; };
        constexpr Checks checks[]{
            {9, 0xC74, original_data::str_005F92E8, original_data::str_005F92D4, original_data::str_005F9320, original_data::str_005F930C}, {11, 0xC8F, original_data::str_005F93C8, original_data::str_005F93B4, original_data::str_005F9400, original_data::str_005F93EC},
            {12, 0xC9D, original_data::str_005F9438, original_data::str_005F9424, original_data::str_005F9470, original_data::str_005F945C}, {13, 0xCAB, original_data::str_005F94A8, original_data::str_005F9494, original_data::str_005F94E0, original_data::str_005F94CC},
            {17, 0xCE3, original_data::str_005F95C0, original_data::str_005F95AC, original_data::str_005F95F8, original_data::str_005F95E4}, {18, 0xCF1, original_data::str_005F9630, original_data::str_005F961C, original_data::str_005F9668, original_data::str_005F9654},
        };
        for (const auto& entry : checks) {
            if (entry.action != action) continue;
            require(first_selected_unit() != nullptr, entry.line, entry.selected, entry.selected_check);
            require(click_building() != nullptr, entry.line + 1, entry.target, entry.target_check);
            break;
        }
        click_command_sound();
        const int id = click_building()->id;
        switch (action) {
        case 9: Orders_QueueBoardBuilding(view_team(), &selected_units(), id); break;
        case 11: Orders_QueueSabotageBuilding(view_team(), &selected_units(), id); break;
        case 12: Orders_QueuePowerSpike(view_team(), &selected_units(), id); break;
        case 13: Orders_QueueEmpPulse(view_team(), &selected_units(), id); break;
        case 17: case 18: Orders_QueueSpy(view_team(), first_selected_unit()->id, id, action == 18, 0); break;
        }
        if ((action >= 11 && action <= 13) || action == 17) set_action(0);
        break;
    }
    case 15:
        require(first_selected_unit() != nullptr, 0xCCB, original_data::str_005F9588, original_data::str_005F9574);
        if (const auto* overlay = Ovl_IsThingAbsolute(click_x() * 24, click_y() * 24)) {
            click_command_sound();
            Orders_QueueMorphIntoOvl(view_team(), &selected_units(), overlay->type);
        }
        set_action(0);
        break;
    case 19: case 20: case 21:
        if (action == 21) require(first_selected_unit() != nullptr, 0xD32, original_data::str_005F96D8, original_data::str_005F96C4);
        else require(first_selected_unit() != nullptr, 0xD26, original_data::str_005F96A0, original_data::str_005F968C);
        click_command_sound();
        if (action == 21) Orders_QueueGotoRearm(view_team(), &selected_units(), click_building()->id);
        else Orders_QueueGotoRepair(view_team(), &selected_units(), click_building()->id);
        break;
    case 22: case 23: case 25:
        if (action == 25) require(first_selected_unit() != nullptr, 0xD5E, original_data::str_005F97A8, original_data::str_005F9794);
        else require(first_selected_unit() != nullptr, 0xD3E, original_data::str_005F9710, original_data::str_005F96FC);
        if (action != 25 && Units_ListSize(&selected_units()) > 1) {
            // Advanced: only the medics/repairers of a mixed selection go.
            UNIT_LIST healers{};
            ITERATOR iterator{};
            Iterate_UnitInitList(&iterator, &selected_units());
            UNIT* first{};
            while (auto* unit = Iterate_UnitNextList(&iterator)) {
                if (!selected_healer(unit, click_unit())) continue;
                Units_ListAdd(&healers, unit, unit->id, unit->team);
                if (!first) first = unit;
            }
            if (first) {
                play_unit_sound<true>(first);
                Orders_QueueFireAtUnit(view_team(), &healers, click_unit()->id, 0);
            }
            Units_ListClear(&healers);
            break;
        }
        click_command_sound();
        Orders_QueueFireAtUnit(view_team(), &selected_units(), click_unit()->id, action == 25 ? click_fire_mode() : 0);
        break;
    case 24: {
        auto* building = click_building();
        require(building != nullptr, 0xD4C, original_data::str_005F9738, original_data::str_005F9734);
        require(first_selected_unit() != nullptr, 0xD4D, original_data::str_005F9770, original_data::str_005F975C);
        click_command_sound();
        const auto location = building->type->bay;
        Orders_QueueSetupTransport(view_team(), &selected_units(), building->type->index,
                                   building->tile_x + signed_nibble(location, 0), building->tile_y + signed_nibble(location, 4));
        break;
    }
    case 26:
        click_select_unit();
        break;
    case 27: case 28: case 29:
        if (auto* building = click_building(); building && building->team == view_team()) {
            if (action == 28) Orders_QueuePowerToggle(view_team(), building->id);
            else if (action == 29) Orders_QueueRepairBuilding(view_team(), building->id);
            else if (building->category == 2 || building->category == 7)
                Orders_QueueCancelBuilding(view_team(), building->id);
            else Orders_QueueSellBuilding(view_team(), building->id);
        }
        break;
    case 30:
        click_construct();
        break;
    case 31:
        require(selected_building() != nullptr, 0xDFF, original_data::str_005F9894, original_data::str_005F9884);
        Orders_QueueTeleport(view_team(), selected_building()->id, click_x(), click_y());
        break;
    case 33:
        require(click_building() != nullptr, 0xE0A, original_data::str_005F98CC, original_data::str_005F98B8);
        Orders_QueueDisembarkBld(view_team(), click_building()->id, !(click_modifiers() & 4));
        break;
    case 34:
        require(selected_building() != nullptr, 0xE15, original_data::str_005F9900, original_data::str_005F98F0);
        if (UnitId_Valid(event_spy_handle(selected_building(), view_team()))) {
            auto* spy = UnitId_Ptr(event_spy_handle(selected_building(), view_team()));
            require(spy != nullptr, 0xA9, original_data::str_005F8630, original_data::str_005F862C);
            play_unit_sound<true>(spy);
            const int building_id = selected_building()->id;
            const int spy_id = UnitId_Id(event_spy_handle(selected_building(), view_team()));
            Orders_QueueSpy(view_team(), spy_id, building_id, 4, 0);
        }
        break;
    case 35:
        require(selected_building() != nullptr, 0xE26, original_data::str_005F9934, original_data::str_005F9924);
        Orders_QueueSpy(view_team(), 0, selected_building()->id, 5, 0);
        break;
    case 36:
        require(click_building() != nullptr, 0xE2F, original_data::str_005F996C, original_data::str_005F9958);
        IGI_SetPrimaryFacility(click_building());
        break;
    case 37: {
        require(click_building() != nullptr, 0xE37, original_data::str_005F99A4, original_data::str_005F9990);
        auto* clicked = click_building();
        const bool own = clicked->team == view_team();
        // Advanced: Shift+click adds an own building to the selection; Ctrl+click or a
        // double click selects every own building of that kind on screen.
        static std::uint32_t last_ms{};
        static BUILDING* last_building{};
        const std::uint32_t now = Timer_get_ms();
        const bool double_click = own && clicked == last_building && now - last_ms <= kDoubleClickMs;
        last_ms = now;
        last_building = double_click ? nullptr : clicked;
        auto* current = selected_building();
        if (own && (click_modifiers() & 3) && current && current->team == view_team() && !first_selected_unit()) {
            add_extra_building(clicked);
        } else if (own && ((click_modifiers() & 0x0C) == 4 || double_click)) {
            select_buildings_of_type_on_screen(clicked); // Ctrl + click or a double click
        } else select_building(clicked);
        set_action(0);
        break;
    }
    case 38: case 39:
        for_each_selected_building([action] { // Advanced: every selected building gets the point
            if (auto* building = selected_building(); building && building->team == view_team()) {
                if (action == 38) Orders_QueueSetBldDest(view_team(), building->id, click_x(), click_y());
                else Orders_QueueSetClustDest(view_team(), building->id, click_x(), click_y());
            }
        });
        set_action(0);
        break;
    case 41:
        if (auto* building = click_building()) {
            const auto location = building->type->bay;
            IGI_AddNewMoveWaypoint(building->tile_x + signed_nibble(location, 0), building->tile_y + signed_nibble(location, 4));
        } else IGI_AddNewMoveWaypoint(click_x(), click_y());
        break;
    case 42:
        IGI_AddNewFireWaypoint(click_x(), click_y());
        break;
    case 45:
        Orders_QueueFlagMap(view_team(), 1, click_x(), click_y());
        set_action(0);
        break;
    }
}
} // namespace

namespace {

bool mouse_moved_from_origin(int distance) {
    return signed_magnitude(wrapped_difference(::dk::igi_input.mouse_x, ::dk::igi_input.drag_x)) > distance ||
           signed_magnitude(wrapped_difference(::dk::igi_input.mouse_y, ::dk::igi_input.drag_y)) > distance;
}

void constrain_minimap_frame(bool recheck_bottom = false) {
    const auto constrain = [](int& position, int edge, int size, int span, bool recheck) {
        if (position > edge) {
            position = edge;
            if (!recheck) return;
        }
        if (wrapped_difference(position, span - size) < edge) position = wrapped_difference(edge, size - span);
    };
    constrain(::dk::igi_shared.minimap_origin_x, ::dk::view_tile_coordinates.x,
              ::dk::igi_minimap_width, Map_ViewTileXSize(), false);
    constrain(::dk::igi_shared.minimap_origin_y, ::dk::view_tile_coordinates.y,
              ::dk::igi_minimap_height, Map_ViewTileYSize(), recheck_bottom);
}

} // namespace

namespace {
// Advanced: what a minimap click points at - a visible enemy unit or building on
// that tile, never one of the player's own or an ally's.
UNIT* minimap_enemy_unit() {
    auto* unit = click_unit();
    if (!unit || Team_GetRelation(view_team(), unit->team) != 1) return nullptr;
    return Fog_Visible(unit->tile_x, unit->tile_y, view_team()) ? unit : nullptr;
}
BUILDING* minimap_enemy_building() {
    auto* building = click_building();
    if (!building || Team_GetRelation(view_team(), building->team) != 1) return nullptr;
    return Fog_Visible(building->tile_x, building->tile_y, view_team()) ? building : nullptr;
}
} // namespace

void IGI_ZHandlerAPMINI(int event) {
    auto& operation = current_operation();
    auto& dragging = ::dk::igi_input.dragging;
    if (event == 0) {
        zone_update(0x24);
        draw_misc(0x24);
    } else if (event == 1) {
        if (operation == 3) {
            const auto& zone = igi_zones()[0x24];
            const int cx = zone.left + (zone.right - zone.left + 1) / 2;
            const int cy = zone.top + (zone.bottom - zone.top + 1) / 2;
            const int mx = ::dk::igi_input.mouse_x;
            const int my = ::dk::igi_input.mouse_y;
            if (dragging) {
                auto& min_x = ::dk::igi_shared.minimap_origin_x;
                auto& min_y = ::dk::igi_shared.minimap_origin_y;
                min_x = wrapped_difference(min_x, wrapped_difference(cx, mx));
                min_y = wrapped_difference(min_y, wrapped_difference(cy, my));
                Mouse_SetPosition(cx, cy);
            } else if (mouse_moved_from_origin(2)) {
                ::dk::igi_input.drag_x = static_cast<std::uint16_t>(mx);
                ::dk::igi_input.drag_y = static_cast<std::uint16_t>(my);
                Mouse_Hide();
                Mouse_SetPosition(cx, cy);
                dragging = 1;
            }
        } else if (operation == 4) {
            if (dragging) {
                const int x = (static_cast<std::uint16_t>(IGI_GetMinimapTileX(::dk::igi_input.mouse_x)) - 9) * 24;
                const int y = (static_cast<std::uint16_t>(IGI_GetMMX(::dk::igi_input.mouse_y)) - 9) * 24;
                if (x != ::dk::view_pixel_origin.x || y != ::dk::view_pixel_origin.y) Map_ScrollTo(x, y);
                constrain_minimap_frame();
            } else if (mouse_moved_from_origin(action_mode() ? 8 : 3)) dragging = 1; // an order click may wobble
        }
    } else if (event == 2) {
        switch (mouse_event_flags()) {
        case 0x20:
            if (!idle()) break;
            if (!adv::StarCraftControls() || (click_modifiers() & adv::kMiddleButtonModifier))
                start_scroll_drag(0x24, operation, 3);
            else if (action_mode() != 0) set_action(0);
            else if (auto* unit = first_selected_unit()) {
                // Advanced (StarCraft scheme): right click on the minimap attacks a visible
                // enemy there, otherwise moves.
                play_unit_sound<true>(unit);
                if (auto* target = minimap_enemy_unit())
                    Orders_QueueFireAtUnit(view_team(), &selected_units(), target->id, 0);
                else if (auto* building = minimap_enemy_building())
                    Orders_QueueFireAtBuilding(view_team(), &selected_units(), building->id, 0);
                else Orders_QueueMove(view_team(), &selected_units(), click_x(), click_y(), false);
            }
            break;
        case 0x40:
            if (idle()) {
                start_scroll_drag(0x24, operation, 4);
                if ((click_modifiers() & 3) || (!first_selected_unit() && !action_mode()) ||
                    (adv::StarCraftControls() && !action_mode()))
                    dragging = 1; // StarCraft scheme: left on the minimap only moves the view
            }
            break;
        case 0x200:
            if (operation != 4) break;
            IGI_SetFullScreenMouseBounds();
            operation = 0;
            if (dragging) break;
            switch (action_mode()) {
            case 0: case 1: case 2:
                if (auto* unit = first_selected_unit()) {
                    play_unit_sound<true>(unit);
                    Orders_QueueMove(view_team(), &selected_units(), click_x(), click_y(), action_mode() == 3);
                }
                set_action(0);
                break;
            case 3: case 4:
                if (auto* unit = first_selected_unit()) {
                    play_unit_sound<true>(unit);
                    const int fire = click_fire_mode();
                    // Advanced: only a visible enemy under the minimap click is a target (a
                    // minimap pixel is a whole tile, so own units there are not meant).
                    if (auto* target = minimap_enemy_unit()) Orders_QueueFireAtUnit(view_team(), &selected_units(), target->id, fire);
                    else if (auto* building = minimap_enemy_building())
                        Orders_QueueFireAtBuilding(view_team(), &selected_units(), building->id, fire);
                    else if (action_mode() == 3 && adv::SinglePlayer())
                        Orders_QueueMove(view_team(), &selected_units(), click_x(), click_y(), adv::kAttackMoveMode);
                    else Orders_QueueFireAtGround(view_team(), &selected_units(), click_x(), click_y(), fire);
                }
                set_action(0);
                break;
            case 6: IGI_AddNewMoveWaypoint(click_x(), click_y()); break;
            case 7: IGI_AddNewFireWaypoint(click_x(), click_y()); break;
            }
            break;
        case 0x400:
            if (operation == 3) {
                IGI_SetFullScreenMouseBounds();
                operation = 0;
                if (!scroll_drag_moved()) IGI_RightClickDeselect();
            }
            break;
        }
    }
}

namespace {

struct DragScrollState {
    bool initialized = false;
    std::chrono::steady_clock::time_point last_time{};
    double vel_x = 0.0;
    double vel_y = 0.0;
    double accum_x = 0.0;
    double accum_y = 0.0;
};
DragScrollState drag_scroll_state{};

void game_view_drag() {
    auto& operation = current_operation();
    auto& dragging = ::dk::igi_input.dragging;
    const bool in_view = ::dk::igi_shared.hover_zone == 0x25;
    const auto& zone = igi_zones()[0x25];
    const int cx = zone.left + (zone.right - zone.left + 1) / 2;
    const int cy = zone.top + (zone.bottom - zone.top + 1) / 2;
    if (operation == 2) {
        if (!in_view) {
            IGI_SetFullScreenMouseBounds();
            operation = 0;
            drag_scroll_state = {};
            Video_ClearSubpixelScroll();
            scroll_drag_moved();
            return;
        }
        auto& vx = ::dk::igi_drag_velocity_x;
        auto& vy = ::dk::igi_drag_velocity_y;
        const int mx = ::dk::igi_input.mouse_x;
        const int my = ::dk::igi_input.mouse_y;
        if (dragging) {
            const auto now = std::chrono::steady_clock::now();
            double dt = 0.0;
            if (drag_scroll_state.initialized) {
                dt = std::clamp(std::chrono::duration<double>(now - drag_scroll_state.last_time).count(), 0.0, 0.05);
            } else {
                drag_scroll_state.initialized = true;
            }
            drag_scroll_state.last_time = now;

            const int dx = wrapped_difference(mx, cx);
            const int dy = wrapped_difference(my, cy);
            constexpr double kDragGain = 1.2;
            constexpr double kDecayRate = 18.0; // ~0.55 per 33ms (classic 30 FPS half-life)
            constexpr double kImpulseGain = 10.0;
            constexpr double kMaxGlideSpeed = 2400.0;
            const double decay = std::exp(-kDecayRate * dt);
            const auto step_axis = [dt, decay](double& vel, double& accum, int disp) {
                const double direct = static_cast<double>(disp) * kDragGain;
                if ((vel > 0.0 && direct < 0.0) || (vel < 0.0 && direct > 0.0)) {
                    vel = 0.0;
                    accum = 0.0;
                }
                vel = std::clamp(vel * decay + direct * kImpulseGain, -kMaxGlideSpeed, kMaxGlideSpeed);
                if (std::abs(vel) < 1.0 && disp == 0) vel = 0.0;
                accum += direct + vel * dt;
                const int step = static_cast<int>(std::trunc(accum));
                accum -= static_cast<double>(step);
                return step;
            };

            const int prev_px = ::dk::view_pixel_origin.x;
            const int prev_py = ::dk::view_pixel_origin.y;
            const int step_x = step_axis(drag_scroll_state.vel_x, drag_scroll_state.accum_x, dx);
            const int step_y = step_axis(drag_scroll_state.vel_y, drag_scroll_state.accum_y, dy);
            if (step_x != 0 || step_y != 0) {
                Map_ScrollBy(step_x, step_y);
                if (step_x != 0 && ::dk::view_pixel_origin.x == prev_px) {
                    drag_scroll_state.vel_x = 0.0;
                    drag_scroll_state.accum_x = 0.0;
                }
                if (step_y != 0 && ::dk::view_pixel_origin.y == prev_py) {
                    drag_scroll_state.vel_y = 0.0;
                    drag_scroll_state.accum_y = 0.0;
                }
            }
            vx = static_cast<std::int16_t>(std::clamp(drag_scroll_state.vel_x / 30.0, -32000.0, 32000.0));
            vy = static_cast<std::int16_t>(std::clamp(drag_scroll_state.vel_y / 30.0, -32000.0, 32000.0));
            if (adv::Help_IsOpen()) {
                Video_ClearSubpixelScroll();
            } else {
                const int view_w = Map_ViewPixelXSize();
                const int view_h = Map_ViewPixelYSize();
                const int max_px = (std::max)(0, map_width() * 24 - view_w);
                const int max_py = (std::max)(0, map_height() * 24 - view_h);
                float sub_x = static_cast<float>(drag_scroll_state.accum_x);
                float sub_y = static_cast<float>(drag_scroll_state.accum_y);
                if ((::dk::view_pixel_origin.x <= 0 && sub_x < 0.0f) ||
                    (::dk::view_pixel_origin.x >= max_px && sub_x > 0.0f)) sub_x = 0.0f;
                if ((::dk::view_pixel_origin.y <= 0 && sub_y < 0.0f) ||
                    (::dk::view_pixel_origin.y >= max_py && sub_y > 0.0f)) sub_y = 0.0f;
                Video_SetSubpixelScroll(sub_x, sub_y, 0, 32, view_w, view_h);
            }
            Mouse_SetPosition(cx, cy);
            constrain_minimap_frame();
        } else if (mouse_moved_from_origin(4)) {
            ::dk::igi_input.drag_x = static_cast<std::uint16_t>(mx);
            ::dk::igi_input.drag_y = static_cast<std::uint16_t>(my);
            Mouse_Hide();
            Mouse_SetPosition(cx, cy);
            vx = vy = 0;
            drag_scroll_state = {};
            drag_scroll_state.initialized = true;
            drag_scroll_state.last_time = std::chrono::steady_clock::now();
            dragging = 1;
        }
    } else if (operation == 1) {
        if (!in_view) {
            IGI_SetFullScreenMouseBounds();
            Mouse_Show();
            operation = 0;
        } else if (dragging) IGI_DoEdgeScroll(zone.left, zone.right, zone.top, zone.bottom);
        else if (mouse_moved_from_origin(15)) {
            Mouse_Hide();
            dragging = 1;
        }
    } else if (pending_operation() == 5) {
        if (!in_view || !::dk::igi_trail_panel.current_waypoint) {
            IGI_SetFullScreenMouseBounds();
            Mouse_Show();
            pending_operation() = 0;
        } else if (dragging) {
            IGI_DoEdgeScroll(zone.left, zone.right, zone.top, zone.bottom);
            IGI_MoveEditWaypoint(::dk::igi_trail_panel.current_waypoint, ::dk::igi_hover.tile_x, ::dk::igi_hover.tile_y);
        } else if (mouse_moved_from_origin(3)) {
            Mouse_Hide();
            dragging = 1;
        }
    }
}

void game_view_start_left_drag() {
    start_scroll_drag(0x25, current_operation(), 0);
    if (!::dk::igi_input.clicked_waypoint) {
        ::dk::igi_selection_anchor_x = ::dk::igi_input.click_map_x;
        current_operation() = 1;
        ::dk::igi_selection_anchor_y = ::dk::igi_input.click_map_y;
        return;
    }
    auto*& waypoint = ::dk::igi_trail_panel.current_waypoint;
    if (auto* source = ::dk::igi_trail_panel.selected_trail;
        source && !Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr)) {
        waypoint = Trail_FindWaypoint(source, click_x(), click_y());
        if (!waypoint) {
            pending_operation() = 5;
            return;
        }
        Trail_Copy(&editing_trail(), ::dk::igi_trail_panel.selected_trail);
    }
    waypoint = Trail_FindWaypoint(&editing_trail(), click_x(), click_y());
    pending_operation() = 5;
}

} // namespace

void IGI_ZHandlerAPGAME(int event) {
    if (event == 0) IGI_UpdateGameView();
    else if (event == 1) game_view_drag();
    else if (event == 2) {
        auto& operation = current_operation();
        auto& dragging = ::dk::igi_input.dragging;
        switch (mouse_event_flags()) {
        case 0x20:
            if (!idle()) break;
            if (!adv::StarCraftControls() || (click_modifiers() & adv::kMiddleButtonModifier))
                start_scroll_drag(0x25, operation, 2);
            else starcraft_right_click();
            break;
        case 0x40:
            if (idle()) game_view_start_left_drag();
            break;
        case 0x200:
            if (operation == 1) {
                IGI_SetFullScreenMouseBounds();
                if (dragging) {
                    const auto left = ::dk::igi_selection_anchor_x;
                    const auto top = ::dk::igi_selection_anchor_y;
                    const auto right = static_cast<std::uint16_t>(IGI_ScreenToMapHorizontal(::dk::igi_input.mouse_x));
                    const auto bottom = static_cast<std::uint16_t>(IGI_ScreenToMapX(::dk::igi_input.mouse_y));
                    auto* unit = first_selected_unit();
                    // Advanced: Shift+drag over buildings adds them to the selected buildings.
                    std::vector<BUILDING*> kept;
                    if ((click_modifiers() & 3) && !unit) {
                        if (auto* primary = selected_building(); primary && primary->team == view_team()) {
                            kept.push_back(primary);
                            adv::ForEachExtraBuilding(view_team(), [&](BUILDING* other) {
                                if (other != primary) kept.push_back(other);
                            });
                        }
                    }
                    IGI_GroupSelectUnitsInPixelRect(left, top, right, bottom,
                                                    (click_modifiers() & 8) && unit ? unit->type : nullptr);
                    // Advanced: a box with no units in it picks the own buildings in it
                    // (the gun crews of turrets, when there are turrets among them).
                    if (Units_ListEmpty(&selected_units())) box_select_buildings(left, top, right, bottom, kept);
                    Mouse_Show();
                } else if (adv::StarCraftControls()) starcraft_left_click();
                else IGI_ProcessMainViewLeftClick();
                operation = 0;
            } else if (pending_operation() == 5) {
                IGI_SetFullScreenMouseBounds();
                if (dragging) Mouse_Show();
                pending_operation() = 0;
            }
            break;
        case 0x400:
            if (operation == 2) {
                IGI_SetFullScreenMouseBounds();
                operation = 0;
                drag_scroll_state = {};
                Video_ClearSubpixelScroll();
                if (!scroll_drag_moved() && !adv::StarCraftControls()) IGI_RightClickDeselect();
            }
            break;
        case 0x2000:
            if (!click_unit()) {
                if (auto* building = click_building(); building && building->team == view_team() &&
                    (event_build_flags(building) & 0x40) && event_build_category(building, 0x0E))
                    IGI_SetPrimaryFacility(building);
            } else if (Units_ListSize(&selected_units()) == 1 && first_selected_unit()) {
                if (Units_ListSize(&selected_units()) == 1 && Units_HasBuildingPackage(first_selected_unit())) {
                    set_action(9);
                    ::dk::igi_build_panel.selected_type = static_cast<std::uint16_t>(first_selected_unit()->package->equivalent_type);
                } else if (::dk::igi_selection_summary.morph) set_action(10);
                else if (::dk::igi_selection_summary.all_phased) Orders_QueueUnPhase(view_team(), &selected_units());
                else Orders_QueueUnitSpecFunc(view_team(), &selected_units());
            }
            break;
        }
    }
}

namespace {

int current_credits();

int& build_list_mode() { return ::dk::igi_build_panel.mode; }
SList* build_list() { return igi_build_panel.lists[build_list_mode()]; }
bool auto_construct_queue() { return ::dk::primary_production_queue != 0; }
bool building_constructs(BUILDING* building, const UNIT_TYPE* type) {
    return building && building->category == 6 && building->product == type;
}
bool maker_matches(BUILDING* building, PrereqId product) {
    return PREREQ_CanThisMakeThat(building->type->prerequisite_id, product, view_team());
}

template<class Visitor>
void visit_makers(GLL* list, Visitor visit) {
    GLL_First(list);
    while (list->count >= list->position && list->count) {
        auto* handle = static_cast<BUILD_ID*>(GLL_Get(list));
        visit(BuildId_Ptr(handle), handle);
        GLL_Next(list);
    }
}

void build_list_failure() {
    std_message(96);
    ::dk::igi_hover.force_tooltip = 1;
}

void start_unit_at_maker(int index, UNIT_TYPE* type, BUILDING* building) {
    if (current_credits() < type->material_cost) {
        std_message(27);
        return;
    }
    GameMsg_TriggerStdXY(::dk::game_message_slots[28], building->tile_x, building->tile_y);
    Orders_QueueConstructUnit(view_team(), index, building);
}

void build_list_click_unit(int index) {
    if (click_modifiers() & 3) {
        if (auto_construct_queue()) {
            Units_DecrementConstructQueue(index, selected_building());
            int count{}, paused{};
            AP_QueueStatus(selected_building(), index, &count, &paused);
            if (paused && !count) AP_UnpauseConstructQueue(selected_building(), index);
        } else Units_DeleteUnitTypeFromConstructQueue(index);
        return;
    }
    if (selected_building() && selected_building()->team != view_team()) {
        build_list_failure();
        return;
    }
    auto* type = Units_GetTypePtr(index);
    const auto product = type->prerequisite_id;
    const bool can_make = PREREQ_CanMake(product, static_cast<std::uint8_t>(view_team()));
    auto* maker = selected_building();
    if (!can_make) {
        if (maker && maker->team == view_team() && building_constructs(maker, type) && Build_IsPaused(maker))
            Orders_QueueUnpauseConstruct(view_team(), selected_building()->id);
        else build_list_failure();
        return;
    }
    if (maker && maker->team == view_team()) {
        bool resumed{};
        if (building_constructs(maker, type) && Build_IsPaused(maker)) {
            Orders_QueueUnpauseConstruct(view_team(), selected_building()->id);
            resumed = true;
        }
        if (!maker_matches(selected_building(), product)) return;
        int count{}, paused{};
        if (auto_construct_queue()) AP_QueueStatus(selected_building(), type->index, &count, &paused);
        if (!(selected_building()->disable_flags & 0xFFU) && Build_Available(selected_building())) {
            if (paused && count > 0) AP_UnpauseConstructQueue(selected_building(), type->index);
            else start_unit_at_maker(index, type, selected_building());
        } else if (auto_construct_queue()) {
            const auto* primary = AP_PrimaryMakerOfThisUnitType(view_team(), type->index);
            const bool queue_primary = primary && selected_building()->id == primary->id;
            if (paused) {
                AP_UnpauseConstructQueue(selected_building(), type->index);
                if (count > 0) return;
            }
            if (!resumed) Units_AddToConstructQueue(index, queue_primary ? -1 : selected_building()->id);
        } else Units_AddToConstructQueue(index, selected_building()->id);
        return;
    }
    if (auto_construct_queue()) {
        int resumed{};
        if (auto* list = AP_GetSpecificMakeList(view_team(), index)) {
            visit_makers(list, [&](BUILDING* building, BUILD_ID* handle) {
                if (building_constructs(building, type) && Build_IsPaused(building)) {
                    Orders_QueueUnpauseConstruct(view_team(), handle->id);
                    ++resumed;
                }
            });
        }
        if (AP_IsAnyConstructQueuePaused(type->index)) {
            AP_UnpauseConstructQueue(nullptr, type->index);
            return;
        }
        if (resumed) return;
        maker = AP_PrimaryMakerOfThisUnitType(view_team(), type->index);
        if (maker && !(maker->disable_flags & 0xFFU) && Build_Available(maker)) {
            int total{};
            for (int candidate = 0; candidate < Units_UnitTypeCount(); ++candidate) {
                int count{}, paused{};
                AP_QueueStatus(maker, candidate, &count, &paused);
                total = wrapped_difference(total, -count);
            }
            if (total <= 0) {
                start_unit_at_maker(index, type, maker);
                return;
            }
        }
    } else if ((maker = Build_GetFreeMaker(view_team(), product))) {
        start_unit_at_maker(index, type, maker);
        return;
    }
    Units_AddToConstructQueue(index, -1);
}

void build_list_click_building(int index) {
    require(first_selected_unit() != nullptr, 0x1871, original_data::str_005F9C54, original_data::str_005F9C40);
    require(index <= 200, 0x1872, original_data::str_005F9C90, original_data::str_005F9C78);
    auto* type = &building_definitions[index];
    const auto product = type->prerequisite_id;
    if (PREREQ_CanMake(product, static_cast<std::uint8_t>(view_team())) &&
        PREREQ_CanThisMakeThat(first_selected_unit()->type->prerequisite_id, product, view_team())) {
        if (type->cost <= current_credits()) {
            ::dk::igi_build_panel.selected_type = static_cast<std::uint16_t>(index);
            if (action_mode() != 9) set_action(9);
            return;
        }
        std_message(27);
    }
    build_list_failure();
}

void build_list_click_spy(int index, bool buildings) {
    if (!selected_building()) return;
    auto* unit_type = buildings ? nullptr : Units_GetTypePtr(index);
    auto* spy = UnitId_Ptr(event_spy_handle(selected_building(), view_team()));
    if (!spy) return;
    const auto prerequisite = [&] {
        return buildings ? building_definitions[index].prerequisite_id
                         : unit_type->prerequisite_id;
    };
    const int plan = IGI_GetPlanType(prerequisite(), spy);
    if ((plan == 1 || plan == 3) && spy->action_state[7] != 4)
        Orders_QueueSpy(view_team(), spy->id, selected_building()->id, 3, prerequisite());
}

void build_list_release_cancel() {
    int index{};
    const int row = SList_PeekAtXY(build_list(), ::dk::igi_input.event_x, ::dk::igi_input.event_y, nullptr, nullptr, &index);
    if (build_list_mode() || row == -1) return;
    auto* type = Units_GetTypePtr(index);
    if (click_modifiers() & 3) {
        Units_DeleteUnitTypeFromConstructQueue(index);
        return;
    }
    const auto product = type->prerequisite_id;
    const auto can_make = [product] { return PREREQ_CanMake(product, static_cast<std::uint8_t>(view_team())); };
    if (selected_building()) {
        if (selected_building()->team != view_team()) return;
        // Advanced: with several makers selected each one that makes this product reacts.
        for_each_selected_building([&] {
            auto* building = selected_building();
            if (can_make() && maker_matches(building, product)) AP_PauseConstructQueue(building, index);
            if (building_constructs(building, type)) {
                if (Build_IsPaused(building)) Orders_QueueCancelConstruct(view_team(), building->id);
                else Orders_QueuePauseConstruct(view_team(), building->id);
            }
        });
        return;
    }
    if (can_make()) AP_PauseConstructQueue(nullptr, index);
    auto* list = AP_GetSpecificMakeList(view_team(), index);
    if (!list) return;
    int running{}, paused{};
    visit_makers(list, [&](BUILDING* building, BUILD_ID*) {
        if (building_constructs(building, type) && building->action_remaining_ticks > 0) {
            ++running;
            if (Build_IsPaused(building)) ++paused;
        }
    });
    const bool cancel = running == paused;
    visit_makers(AP_GetSpecificMakeList(view_team(), index), [&](BUILDING* building, BUILD_ID*) {
        if (!building_constructs(building, type)) return;
        if (cancel) Orders_QueueCancelConstruct(view_team(), building->id);
        else if (!Build_IsPaused(building)) Orders_QueuePauseConstruct(view_team(), building->id);
    });
}

void build_list_update() {
    auto& current = build_list_mode();
    if (Units_ListSize(&selected_units()) == 1 && (event_unit_flags(first_selected_unit()) & 0x100)) {
        if (current != 1) IGI_SetBuildMfdMode(1);
    } else if (auto* building = selected_building(); building && building->team != view_team() &&
               UnitId_Valid(event_spy_handle(building, view_team()))) {
        const int factory = selected_building()->type->spy_effect;
        const int preferred = factory == 1 ? 3 : factory == 3 ? 2 : 0;
        auto*& last_spied = ::dk::igi_last_spied_building;
        if (current != preferred || last_spied != selected_building()) {
            last_spied = selected_building();
            IGI_SetBuildMfdMode(preferred);
        }
    } else if (current) IGI_SetBuildMfdMode(0);
    if (pending_operation() != 1) return;
    auto& dragging = ::dk::igi_input.dragging;
    const auto& zone = igi_zones()[0x2C];
    const int center_x = zone.left + (zone.right - zone.left + 1) / 2;
    const int center_y = zone.top + (zone.bottom - zone.top + 1) / 2;
    if (dragging) {
        SList_Scroll(build_list(), 0, wrapped_difference(::dk::igi_input.mouse_y, center_y));
        Mouse_SetPosition(center_x, center_y);
    } else if (mouse_moved_from_origin(3)) {
        ::dk::igi_input.drag_x = static_cast<std::uint16_t>(::dk::igi_input.mouse_x);
        ::dk::igi_input.drag_y = static_cast<std::uint16_t>(::dk::igi_input.mouse_y);
        Mouse_SetPosition(center_x, center_y);
        Mouse_Hide();
        dragging = 1;
    }
}

} // namespace

void IGI_ZHandlerBULIST(int event) {
    if (event == 0) {
        zone_update(0x2C);
        draw_misc(0x2C);
    } else if (event == 1) {
        build_list_update();
        // Advanced: mouse wheel over the build list scrolls it a row per notch.
        const int steps = adv::g_wheel_steps.exchange(0);
        if (steps && ::dk::igi_shared.hover_zone == 0x2C) {
            SList_Scroll(build_list(), 0, -steps * 50);
            zone_update(0x2C);
        }
    } else if (event == 2) {
        switch (mouse_event_flags()) {
        case 0x20:
            if (idle()) start_scroll_drag(0x2C, pending_operation(), 1);
            break;
        case 0x40: {
            int index{};
            const int row = SList_PeekAtXY(build_list(), ::dk::igi_input.event_x, ::dk::igi_input.event_y,
                                           nullptr, nullptr, &index);
            ::dk::igi_pressed_build_index = row == -1 ? -1 : index;
            break;
        }
        case 0x200: case 0x2000: {
            int index{};
            const int row = SList_PeekAtXY(build_list(), ::dk::igi_input.event_x, ::dk::igi_input.event_y,
                                           nullptr, nullptr, &index);
            if (row == -1 || index != ::dk::igi_pressed_build_index) break;
            switch (build_list_mode()) {
            case 0: for_each_selected_building([index] { build_list_click_unit(index); }); break;
            case 1: build_list_click_building(index); break;
            case 2: build_list_click_spy(index, false); break;
            case 3: build_list_click_spy(index, true); break;
            }
            break;
        }
        case 0x400:
            if (pending_operation() == 1) {
                IGI_SetFullScreenMouseBounds();
                if (!scroll_drag_moved()) {
                    if (auto_construct_queue()) for_each_selected_building([] { build_list_release_cancel(); });
                    else IGI_RightClickDeselect();
                }
                pending_operation() = 0;
            }
            break;
        }
    }
}

namespace {

void keyboard_center_on(int x, int y, bool recheck_bottom = false) {
    Map_JumpScroll(wrapped_product(wrapped_difference(x, 9), 24), wrapped_product(wrapped_difference(y, 9), 24));
    constrain_minimap_frame(recheck_bottom);
}

void keyboard_toggle_pause(const char* name, int state) {
    if (!idle()) return;
    if (multiplayer()) ::dk::NET_send_pause(state);
    auto& queued = ::dk::igi_sound_queue.count;
    queued = process_pause(name, state, multiplayer());
    if (!queued) change_enabled(2, state);
}

void keyboard_close_on_enter() {
    if (zone_enabled(0xE)) {
        IGI_SimulateMouseEvent(0xD, 0x200, 1);
        return;
    }
    if (zone_enabled(0x11)) {
        IGI_SimulateMouseEvent(0xF, 0x200, 1);
        return;
    }
    if (!multiplayer() || !idle()) return;
    auto& previous = ::dk::igi_previous_mfd;
    previous = ::dk::igi_shared.mfd_mode;
    if (previous != 4) change_mfd(4);
    if (!::dk::g_latin_fonts && !(click_modifiers() & 4)) {
        if (zone_enabled(4)) IGI_CloseJapChat(1);
        else change_enabled(4, 1);
    } else change_enabled(1, 1);
    IGI_SimulateMouseEvent(1, 0x200, 1);
}

// Advanced: number groups can hold buildings too (Ctrl+number on a selected
// building). They live for the session only; unit groups stay in the units.
std::array<std::vector<BUILD_ID>, 10> building_groups{};

BUILDING* building_group_member(BUILD_ID& handle) {
    auto* building = BuildId_Valid(&handle) ? BuildId_Ptr(&handle) : nullptr;
    return building && building->team == view_team() ? building : nullptr;
}

// A building belongs to one group, like a unit: joining one leaves the others.
void leave_other_building_groups(int group, BUILDING* building) {
    for (int i = 0; i < 10; ++i)
        if (i != group)
            std::erase_if(building_groups[i], [&](BUILD_ID& handle) { return building_group_member(handle) == building; });
}

} // namespace

// Advanced: building groups for the save sidecar (building ids per group).
void IGI_AdvClearBuildingGroups() {
    for (auto& list : building_groups) list.clear();
}
int IGI_AdvBuildingGroupIds(int group, int* ids, int capacity) {
    int count = 0;
    for (auto& handle : building_groups[static_cast<std::size_t>(group)])
        if (auto* building = building_group_member(handle); building && count < capacity) ids[count++] = building->id;
    return count;
}
// The group (0-9) an own building is in, -1 for none, -2 for several.
int IGI_AdvBuildingGroupOf(const BUILDING* building) {
    int found = -1;
    for (int i = 0; i < 10 && found != -2; ++i)
        for (auto& handle : building_groups[static_cast<std::size_t>(i)])
            if (building_group_member(handle) == building) {
                found = found == -1 ? i : -2;
                break;
            }
    return found;
}
void IGI_AdvAddToBuildingGroup(int group, BUILDING* building) {
    if (group < 0 || group >= 10 || !building) return;
    BUILD_ID handle{};
    BuildId_Setup(&handle, building);
    building_groups[static_cast<std::size_t>(group)].push_back(handle);
}

namespace {
bool assign_building_group(int group, int modifiers) {
    auto* building = selected_building();
    if (!building || building->team != view_team()) return false;
    auto& list = building_groups[group];
    if (!(modifiers & 8)) {
        list.clear();
        IGI_UnitGroupClear(group);
        // Advanced: units selected together with the buildings join the group as well.
        ITERATOR units{};
        Iterate_UnitInitList(&units, &selected_units());
        while (auto* unit = Iterate_UnitNextList(&units)) group_add(group, unit);
    }
    const auto add = [&](BUILDING* member) {
        leave_other_building_groups(group, member);
        if (std::any_of(list.begin(), list.end(), [&](BUILD_ID& handle) { return building_group_member(handle) == member; }))
            return;
        BUILD_ID handle{};
        BuildId_Setup(&handle, member);
        list.push_back(handle);
    };
    add(building);
    adv::ForEachExtraBuilding(view_team(), add);
    if (modifiers & 8) {
        auto& units_list = unit_groups()[group];
        ITERATOR units{};
        Iterate_UnitInitList(&units, &selected_units());
        while (auto* unit = Iterate_UnitNextList(&units))
            if (!Units_ListFind(&units_list, unit->id)) group_add(group, unit);
    }
    for (int i = 0; i < 10; ++i) {
        if (i == group || Units_ListEmpty(&unit_groups()[i])) continue;
        ITERATOR units{};
        Iterate_UnitInitList(&units, &selected_units());
        while (auto* unit = Iterate_UnitNextList(&units)) group_remove(i, nullptr, unit->id);
    }
    std_message(36);
    return true;
}

// Advanced: buildings stored in a group recalled for its units are shown as
// selected alongside them (extra buildings without a primary one).
void recall_group_buildings(int group) {
    auto& list = building_groups[group];
    std::erase_if(list, [](BUILD_ID& handle) { return building_group_member(handle) == nullptr; });
    for (auto& handle : list) add_extra_building(building_group_member(handle));
}

bool recall_building_group(int group, int modifiers) {
    auto& list = building_groups[group];
    std::erase_if(list, [](BUILD_ID& handle) { return building_group_member(handle) == nullptr; });
    if (list.empty()) return false;
    auto* building = building_group_member(list.front());
    std::vector<BUILDING*> members;
    for (auto& handle : list) members.push_back(building_group_member(handle));
    select_building_set(members);
    if (modifiers & 3) keyboard_center_on(building->tile_x, building->tile_y);
    GameMsg_TriggerStdXY(::dk::game_message_slots[37 + group], building->tile_x, building->tile_y);
    return true;
}

void apply_unit_group(int group, int modifiers) {
    require(group < 10, 0x266D, original_data::str_005FA024, original_data::str_005FA00C);
    // Advanced: pressing a group's number twice quickly also goes to the group.
    if (!(modifiers & (8 | 4))) {
        static int last_group = -1;
        static std::uint32_t last_ms{};
        const std::uint32_t now = Timer_get_ms();
        if (group == last_group && now - last_ms <= 400) modifiers |= 1;
        last_group = group;
        last_ms = now;
    }
    if ((modifiers & (8 | 4)) && assign_building_group(group, modifiers)) return;
    if (!(modifiers & (8 | 4))) {
        Units_ListValidateTeamOnMap(&unit_groups()[group], view_team());
        if (Units_ListEmpty(&unit_groups()[group]) && recall_building_group(group, modifiers)) return;
    }
    auto& list = unit_groups()[group];
    Units_ListValidateTeamOnMap(&list, view_team());
    if (modifiers & (8 | 4)) {
        if (Units_ListEmpty(&selected_units())) {
            std_message(20);
            return;
        }
        // Advanced: Alt+number adds the selection to the group; Ctrl+number replaces it.
        // Buildings already in the group stay with Alt, and extra buildings shown
        // alongside the units (a recalled mixed group) are kept with Ctrl.
        std::vector<BUILDING*> shown;
        adv::ForEachExtraBuilding(view_team(), [&](BUILDING* building) { shown.push_back(building); });
        if (!(modifiers & 8)) {
            IGI_UnitGroupClear(group);
            building_groups[group].clear();
        }
        for (auto* building : shown) {
            leave_other_building_groups(group, building);
            auto& buildings = building_groups[group];
            if (std::none_of(buildings.begin(), buildings.end(), [&](BUILD_ID& handle) { return building_group_member(handle) == building; })) {
                BUILD_ID handle{};
                BuildId_Setup(&handle, building);
                buildings.push_back(handle);
            }
        }
        ITERATOR added{};
        Iterate_UnitInitList(&added, &selected_units());
        while (auto* unit = Iterate_UnitNextList(&added))
            if (!Units_ListFind(&list, unit->id)) group_add(group, unit);
        {
            // A unit belongs to one group: added units leave their old groups.
            for (int i = 0; i < 10; ++i) {
                if (i == group || Units_ListEmpty(&unit_groups()[i])) continue;
                ITERATOR iterator{};
                Iterate_UnitInitList(&iterator, &selected_units());
                while (auto* unit = Iterate_UnitNextList(&iterator)) group_remove(i, nullptr, unit->id);
            }
        }
        std_message(36);
        return;
    }
    if (Units_ListEmpty(&list)) return;
    clear_building();
    Units_ListClear(&selected_units());
    Units_ListAppendList(&selected_units(), &list);
    Units_ListValidateTeamOnMap(&selected_units(), view_team());
    recall_group_buildings(group);
    recache_selection();
    IGI_SelUnitsRefreshInfo();
    if (const auto* unit = first_selected_unit()) {
        if (modifiers & 3) keyboard_center_on(unit->tile_x, unit->tile_y);
        GameMsg_TriggerStdXY(::dk::game_message_slots[37 + group], unit->tile_x, unit->tile_y);
    }
}

void keyboard_cycle_unit() {
    ITERATOR iterator{};
    auto* selected = first_selected_unit();
    if (!selected) {
        Iterate_UnitInit(&iterator, view_team(), 0, 6);
        selected = Iterate_UnitNext(&iterator);
    }
    Iterate_UnitInit(&iterator, view_team(), 0, 6);
    UNIT* next{};
    if (selected) {
        while (auto* candidate = Iterate_UnitNext(&iterator)) {
            if (candidate != selected) continue;
            bool wrapped{};
            for (;;) {
                auto* unit = Iterate_UnitNext(&iterator);
                if (!unit) {
                    if (wrapped) break;
                    wrapped = true;
                    Iterate_UnitInit(&iterator, view_team(), 0, 6);
                    continue;
                }
                if (first_selected_unit() && BuildId_Valid(&first_selected_unit()->service_building) &&
                    !BuildId_Valid(&unit->service_building)) continue;
                if (BuildId_Valid(&unit->service_building) &&
                    (!first_selected_unit() || !BuildId_Valid(&first_selected_unit()->service_building))) continue;
                if ((click_modifiers() & 8) && first_selected_unit() && unit->type != first_selected_unit()->type) continue;
                next = unit;
                break;
            }
            break;
        }
    }
    if (next) {
        set_action(0);
        clear_building();
        clear_selected();
        add_selected(next);
        actions_on_select();
    }
    if (auto* unit = first_selected_unit()) keyboard_center_on(unit->tile_x, unit->tile_y, true);
}

void keyboard_jump_to_blip() {
    if (!IGI_MiniMapAvailable()) return;
    auto& saved_x = ::dk::igi_blip_jump.return_x;
    auto& saved_y = ::dk::igi_blip_jump.return_y;
    auto& last_x = ::dk::igi_blip_jump.last_x;
    auto& last_y = ::dk::igi_blip_jump.last_y;
    auto& since = ::dk::igi_blip_jump.time;
    if (Timer_get_ms() - since > 10000) saved_x = saved_y = -1;
    int x{}, y{};
    if (Blip_GetLastBlipXY(&x, &y) && (last_x != x || last_y != y)) {
        if (saved_x == -1 && saved_y == -1) {
            saved_x = ::dk::view_pixel_origin.x;
            saved_y = ::dk::view_pixel_origin.y;
            since = Timer_get_ms();
        }
        last_x = x;
        last_y = y;
        keyboard_center_on(x, y, true);
    } else if (saved_x != -1 && saved_y != -1) {
        x = saved_x;
        y = saved_y;
        saved_x = saved_y = -1;
        Map_JumpScroll(x, y);
        constrain_minimap_frame(true);
    }
}

void keyboard_debug_command() {
    auto& length = igi_transfer_length;
    if (length > 0) {
        const auto crc = CRC32_buff(::dk::igi_debug_input, length);
        auto& debug = ::dk::igi_shared.display_flags;
        const auto trace = &::dk::tlog;
        switch (crc) {
        case 0x23831641U: Orders_QueueDumpLists(view_team()); break;
        case 0x2619DD34U:
        case 0x79F1DB0EU:
            if (!multiplayer()) ::dk::Tactics_EnableSkipping(crc == 0x79F1DB0EU);
            break;
        case 0x3034750FU: Orders_QueueSaveGame(); break;
        case 0x313E7E61U: ::dk::Debug_ModuleDumpCurrentUsage(); break;
        case 0x45A970C8U:
            ::dk::g_trace_file = original_data::str_005F9EF0;
            ::dk::g_trace_line = 0x2308;
            trace(0x1000, original_data::str_005F9F14);
            break;
        case 0x47995585U: {
            ::dk::g_trace_file = original_data::str_005F9F24;
            ::dk::g_trace_line = 0x2315;
            trace(1, original_data::str_005F9F48);
            // This diagnostic command deliberately faults with a write to address zero.
            volatile std::uintptr_t fault_address{};
            *reinterpret_cast<volatile int*>(fault_address) = 0;
            break;
        }
        case 0x578F8CBAU:
            ::dk::g_error_file = original_data::str_005F9F58;
            ::dk::g_error_line = 0x231E;
            ::dk::_error(4, original_data::str_005F9F7C);
            break;
        case 0x80352378U: if (!multiplayer()) debug ^= 0x20; break;
        case 0x8EF3B0C4U: IGI_ScreenShot(1); break;
        case 0xCD638462U: if (!multiplayer()) IGI_TurnDebugModeOn(); break;
        case 0xDEE462B2U: debug ^= 0x80; break;
        default:
            if (!multiplayer() &&
                igi_command_checksums[igi_command_month] == crc) {
                for (int team = 0; team < 9; ++team) {
                    const int credits = teams()[team].credits;
                    if (const int increase = wrapped_difference(2000000, credits); increase > 0) {
                        Team_SetCredits(team, 2000000);
                        AI_UnspentCreditAdd(team, increase);
                    }
                }
            }
            break;
        }
    }
    length = -1;
}

void keyboard_debug_input() {
    auto& length = igi_transfer_length;
    if (length >= 0 && length < 0x103) {
        const auto lower = static_cast<int(*)(int)>(static_cast<int(*)(int)>(&std::toupper));
        const int character = lower(::dk::igi_input.key);
        const int allowed = _isctype(character, 0x103);
        if (allowed) {
            const auto byte = static_cast<char>(lower(::dk::igi_input.key));
            auto* input = ::dk::igi_debug_input;
            input[length++] = byte;
            input[length] = '\0';
            return;
        }
    }
    switch (::dk::igi_input.scan) {
    case 0x10:
        ::dk::igi_dialogs.quit_reason = 1;
        ::dk::igi_dialogs.quit_destination = 6;
        IGI_QuitHandler(1);
        break;
    case 0x1C: keyboard_debug_command(); break;
    case 0x20: length = 0; break;
    case 0x2E: GameMsg_TriggerStdXY(GameMsg_SymToData(original_data::str_005F9F88), click_x(), click_y()); break;
    case 0x35: ::dk::igi_shared.display_flags ^= 8; break;
    case 0xB5: ::dk::igi_shared.display_flags ^= 0x40; break;
    default:
        if (::dk::igi_shared.display_flags & 1) IGI_ProcessDebugKeys();
        break;
    }
}

} // namespace

namespace {
// Advanced: hold position for the selected units (H key and the top bar button).
bool hold_selected_units() {
    if (!adv::SinglePlayer() || !first_selected_unit()) return false;
    adv::Hold_Request(view_team());
    click_command_sound();
    Orders_QueueStop(view_team(), &selected_units());
    set_action(0);
    return true;
}

// Advanced: opening the help pauses a single-player game; closing restores it
// and redraws the panels the help covered.
void set_help_open(bool open) {
    static std::int8_t paused_before = 0;
    auto& paused = reinterpret_cast<std::int8_t&>(::dk::tactics_run_options.paused);
    if (open == adv::Help_IsOpen()) return;
    adv::Help_SetOpen(open);
    if (open) {
        paused_before = paused;
        if (!multiplayer()) paused = 1;
        return;
    }
    if (!multiplayer()) paused = paused_before;
    IGI_AdvRedrawAll();
}
} // namespace

void IGI_ProcessKeyboardEvents() {
    if (Key_Pressed(0x1D) && Key_Pressed(0x2A)) {
        keyboard_debug_input();
        return;
    }
    const int scan = ::dk::igi_input.scan;
    if (scan >= 2 && scan <= 0xB) {
        apply_unit_group(scan - 2, click_modifiers());
        return;
    }
    switch (scan) {
    case 1:
        // Advanced: Esc answers "no" to an open confirm box.
        if (zone_enabled(17)) {
            change_enabled(17, 0);
            if (const auto callback = ::dk::igi_dialogs.confirm_action) callback(0);
        } else if (zone_enabled(4)) change_enabled(4, 0);
        else IGI_SimulateMouseEvent(0x22, 0x200, 1);
        break;
    case 0xE:
        if (!(click_modifiers() & 3)) set_action(16);
        else Orders_QueueFlagMap(view_team(), 0, 0, 0);
        break;
    case 0xF:
        if (action_mode() == 6) break;
        if (!first_selected_unit()) std_message(20);
        else {
            ::dk::igi_trail_panel.previous_panel = ::dk::igi_shared.mfd_mode;
            if (!IGI_ChangeMfdMode(3)) break;
            ::dk::igi_trail_panel.editing = 1;
            IGI_SetSelectedGlobalTrail(-1);
            Orders_QueueChangeLocalTrail(view_team(), &selected_units(), nullptr);
            if (Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr)) {
                ::dk::igi_trail_panel.current_waypoint = nullptr;
                Trail_ClearTrail(&editing_trail());
            }
            set_action(6);
        }
        break;
    case 0x10:
        // Advanced: the confirm boxes say what they do, with the text of the
        // in-game menu's own buttons, and Ctrl+Q quits to Windows (stock: the
        // map editor, which this build does not start from a game).
        if (click_modifiers() & 3) {
            IGI_Quit(0, 1, igi_zones()[0x57].caption);
            std_message(35);
        } else if (click_modifiers() & 4) {
            IGI_Quit(6, 1, igi_zones()[0x58].caption);
            std_message(35);
        }
        break;
    case 0x11:
        if (first_selected_unit()) {
            Orders_QueueRearmSelf(view_team(), &selected_units());
            click_command_sound();
        } else std_message(20);
        break;
    case 0x12: {
        const auto type_filter = [] {
            const auto* unit = first_selected_unit();
            return (click_modifiers() & 8) && unit ? unit->type : nullptr;
        };
        if (click_modifiers() & 4) group_select(0, 0, map_width() - 1, map_height() - 1, type_filter());
        else select_visible_units(type_filter(), (click_modifiers() & 3) != 0);
        break;
    }
    case 0x13:
        if (first_selected_unit()) {
            if (BuildId_Valid(&first_selected_unit()->service_building))
                Orders_QueueRepairBuilding(view_team(), BuildId_Id(&first_selected_unit()->service_building));
            Orders_QueueRepairSelf(view_team(), &selected_units());
            click_command_sound();
        } else if (auto* building = selected_building(); building && building->team == view_team()) {
            Orders_QueueRepairBuilding(view_team(), building->id);
            adv::ForEachExtraBuilding(view_team(), [](BUILDING* other) {
                if (other != selected_building()) Orders_QueueRepairBuilding(view_team(), other->id);
            });
        }
        // Advanced: with nothing to repair selected, R picks the repair button.
        else IGI_SimulateMouseEvent(0x19, 0x200, 1);
        break;
    // Advanced: T is the power button (stock: rotate), Y the sell button.
    case 0x14: case 0x15:
        // Advanced: with several own buildings selected, T toggles power and Y sells
        // (or cancels, for one still being built) all of them at once.
        if (auto* building = selected_building(); building && building->team == view_team() &&
            !adv::g_extra_buildings.empty()) {
            const bool power = scan == 0x14;
            for_each_selected_building([power] {
                auto* each = selected_building();
                if (power) Orders_QueuePowerToggle(view_team(), each->id);
                else if (each->category == 2 || each->category == 7) Orders_QueueCancelBuilding(view_team(), each->id);
                else Orders_QueueSellBuilding(view_team(), each->id);
            });
            break;
        }
        IGI_SimulateMouseEvent(scan == 0x14 ? 0x18 : 0x17, 0x200, 1);
        break;
    case 0x16: IGI_SimulateMouseEvent(0x2B, 0x200, 0); break;
    case 0x17:
        if (first_selected_unit()) {
            if (Units_ListSize(&selected_units()) == 1 && Units_HasBuildingPackage(first_selected_unit())) {
                set_action(9);
                ::dk::igi_build_panel.selected_type = static_cast<std::uint16_t>(
                    first_selected_unit()->package->equivalent_type);
            } else if (::dk::igi_selection_summary.morph) set_action(10);
            else if (::dk::igi_selection_summary.all_phased) Orders_QueueUnPhase(view_team(), &selected_units());
            else Orders_QueueUnitSpecFunc(view_team(), &selected_units());
        }
        break;
    case 0x18:
        IGI_SimulateMouseEvent(0x1F, 0x200, 1);
        break;
    case 0x19:
        if (!::dk::g_latin_fonts && (click_modifiers() & 3))
            keyboard_toggle_pause(original_data::str_005F9FC4, ::dk::tactics_run_options.paused == 0);
        else {
            IGI_SimulateMouseEvent(0x20, 0x200, 1);
        }
        break;
    case 0x1C: keyboard_close_on_enter(); break;
    case 0x1D: {
        auto** tail = &input_event_tail();
        auto** head = &input_event_head();
        INPUT_EVENT next{};
        if (Event_PeekEvent(*tail, &next) && next.scan == 0x45) {
            const int state = ::dk::tactics_run_options.paused == 0;
            Event_GetEvent(tail, head, &next);
            keyboard_toggle_pause(original_data::str_005FA008, state);
        }
        break;
    }
    case 0x1E: IGI_SimulateMouseEvent((click_modifiers() & 3) ? 0x1C : 0x1B, 0x200, 1); break;
    case 0x1F: IGI_SimulateMouseEvent(0x1D, 0x200, 1); break;
    case 0x20:
        if (!(click_modifiers() & 3)) IGI_SimulateMouseEvent(0x2A, 0x200, 1);
        else if (::dk::igi_selection_summary.special) Orders_QueueSelfDestruct(view_team(), &selected_units());
        else std_message(96);
        break;
    case 0x21: set_action(2); break;
    case 0x22:
        // Advanced: G sets the rally point of the selected factories (then click the
        // map); Shift+G puts it back at the factory door.
        // Factories (0x40), repair bays (0x08 / 0x80 aircraft) and the like (0x10 / 0x20):
        // every selected one gets the point.
        if (auto* building = selected_building(); building && building->team == view_team() &&
            (building->type->flags & 0xF8U)) {
            ::dk::IGI_SetShowBuildingExitPoint(true);
            if (click_modifiers() & 3) {
                for_each_selected_building([] {
                    auto* each = selected_building();
                    if (!(each->type->flags & 0x40U)) return; // only factories go back to their door
                    const unsigned bay = each->type->bay;
                    const int bx = static_cast<int>((bay & 15U) ^ 8U) - 8, by = static_cast<int>(((bay >> 4) & 15U) ^ 8U) - 8;
                    Orders_QueueSetBldDest(view_team(), each->id, each->tile_x + bx, each->tile_y + by);
                });
            } else set_action(14);
        }
        break;
    case 0x2C:
        // Advanced: Z jumps to the saved view and Ctrl+Z saves it (as Ctrl+H / H).
        if (click_modifiers() & 4) {
            ::dk::igi_quick_bookmark_x = ::dk::view_pixel_origin.x;
            ::dk::igi_quick_bookmark_y = ::dk::view_pixel_origin.y;
        }
        Map_JumpScroll(::dk::igi_quick_bookmark_x, ::dk::igi_quick_bookmark_y);
        constrain_minimap_frame(true);
        break;
    case 0x23:
        // Advanced (single player): H with units selected holds position;
        // Ctrl+H still stores the bookmark and H with nothing selected jumps to it.
        if (!(click_modifiers() & 0x0C) && hold_selected_units()) break;
        if (click_modifiers() & 4) {
            ::dk::igi_quick_bookmark_x = ::dk::view_pixel_origin.x;
            ::dk::igi_quick_bookmark_y = ::dk::view_pixel_origin.y;
        }
        Map_JumpScroll(::dk::igi_quick_bookmark_x, ::dk::igi_quick_bookmark_y);
        constrain_minimap_frame(true);
        break;
    case 0x24: case 0x29: IGI_SimulateMouseEvent(0x23, 0x200, 1); break;
    case 0x26: if (click_modifiers() & 3) IGI_DoForcedWaterSale(); break;
    case 0x2D:
        if (first_selected_unit()) Orders_QueueScatter(view_team(), &selected_units());
        else std_message(20);
        break;
    case 0x2E: IGI_SimulateMouseEvent(0x21, 0x200, 1); break;
    case 0x2F: Display_AddMessage(original_data::str_005F9FC8); break;
    case 0x30: IGI_SimulateMouseEvent(0x1E, 0x200, 1); break;
    case 0x31: keyboard_cycle_unit(); break;
    case 0x32: set_action(first_selected_unit() != nullptr); break;
    case 0x37: Sound_StopCD(); break;
    case 0x39: keyboard_jump_to_blip(); break;
    case 0x3B:
        if (!(click_modifiers() & 3)) { // Advanced: F1 = help screen; Shift+F1 = the original help file
            set_help_open(true);
            break;
        }
        if (idle()) {
            char filename[256]{};
            Utils_MakeFN(filename, ::dk::tactics_save_state.messages_directory, original_data::str_005F9FEC, original_data::str_005F9FE8,
                         original_data::str_005F9FE0, original_data::str_005F9FD8);
            TxtWnd_CreateWindowFromFile(3, filename, original_data::str_005F9FF0);
        }
        break;
    case 0x3C: case 0x3D:
        if (!multiplayer() && (click_modifiers() & 8)) {
            const bool save = scan == 0x3C;
            char filename[256]{};
            Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, save ? original_data::str_005F9FC0 : original_data::str_005F9FA8,
                         save ? original_data::str_005F9FBC : original_data::str_005F9FA4, save ? original_data::str_005F9FB4 : original_data::str_005F9F9C,
                         save ? original_data::str_005F9FAC : original_data::str_005F9F94);
            if (save) {
                if (Save_WriteGame(filename, 0)) std_message(34);
            } else {
                int result = Save_ReadGame(filename, 0);
                if (result == 2) {
                    ::dk::g_video_state = 7;
                    Save_SetReadGame(filename);
                    // The native tests EAX again after Save_SetReadGame, which leaves the copy size in EAX.
                    result = static_cast<int>(std::strlen(filename) + 1);
                }
                if (result == 1) std_message(31);
                else if (result == 3) std_message(32);
            }
        }
        break;
    case 0x47: case 0x48: case 0x49: case 0x4B: case 0x4C: case 0x4D: case 0x4F: case 0x50: case 0x51:
        IGI_DoKeypadOperations();
        break;
    case 0x4A: Sound_PlayCD(Sound_CdTrack() - 1); break;
    case 0x4E: Sound_PlayCD(Sound_CdTrack() + 1); break;
    case 0x57: Video_Set_Brightness_Level(wrapped_difference(Video_Get_Brightness_Level(), 1)); break;
    case 0x58: Video_Set_Brightness_Level(wrapped_difference(Video_Get_Brightness_Level(), -1)); break;
    case 0xB7: IGI_ScreenShot(0); break;
    case 0xC7: case 0xCF:
        if (auto* building = selected_building(); building && building->team == view_team()) {
            ::dk::IGI_SetShowBuildingExitPoint(true); // Advanced: show the marker while setting it
            set_action(scan == 0xC7 ? 14 : 15);
        }
        break;
    }
}

void IGI_ProcessOneEvent(const INPUT_EVENT* event) {
    ::dk::igi_input.mouse_changed = 1;
    ::dk::igi_input.event_x = event->x;
    ::dk::igi_input.event_y = event->y;
    mouse_event_flags() = std::bit_cast<int>(event->flags);
    ::dk::igi_input.key = event->key;
    ::dk::igi_input.scan = event->scan;
    ::dk::igi_input.modifiers = event->modifiers;
    auto& zone = ::dk::igi_input.zone;
    zone = IGI_GetActiveZoneAt(::dk::igi_input.event_x, ::dk::igi_input.event_y);
    IGI_ClearEventSpecificInfo();
    auto& tile_x = ::dk::igi_input.click_tile_x;
    auto& tile_y = ::dk::igi_input.click_tile_y;
    auto& unit = ::dk::igi_input.clicked_unit;
    auto& building = ::dk::igi_input.clicked_building;
    if (zone == 0x24) {
        tile_x = static_cast<std::uint16_t>(IGI_GetMinimapTileX(::dk::igi_input.event_x));
        tile_y = static_cast<std::uint16_t>(IGI_GetMMX(::dk::igi_input.event_y));
        unit = IGI_GetUnitAtMapXY(tile_x * 24, tile_y * 24);
        building = IGI_GetBuildingAtMapXY(tile_x * 24, tile_y * 24);
    } else if (zone == 0x25) {
        const auto x = static_cast<std::uint16_t>(IGI_ScreenToMapHorizontal(::dk::igi_input.event_x));
        const auto y = static_cast<std::uint16_t>(IGI_ScreenToMapX(::dk::igi_input.event_y));
        unit = IGI_GetUnitAtMapXY(x, y);
        building = IGI_GetBuildingAtMapXY(x, y);
        const auto to_tile = [](std::uint16_t coordinate, int extent) {
            return static_cast<std::uint16_t>((std::max)(1, (std::min)((coordinate + 12) / 24, extent - 1)));
        };
        tile_x = to_tile(x, map_width());
        tile_y = to_tile(y, map_height());
        ::dk::igi_input.click_map_x = x;
        ::dk::igi_input.click_map_y = y;
        if (::dk::igi_shared.mfd_mode == 3) ::dk::igi_input.clicked_waypoint = ::dk::igi_hover.waypoint;
    }
    // Advanced: the F1 help screen takes every key and click; any of them closes it,
    // and the release of the closing click is swallowed too.
    static bool swallow_release = false;
    if (adv::Help_IsOpen()) {
        const int flags = mouse_event_flags();
        if (flags == 0x80 || flags == 0x20 || flags == 0x40) {
            set_help_open(false);
            swallow_release = flags != 0x80;
        }
        return;
    }
    if (swallow_release && (mouse_event_flags() == 0x200 || mouse_event_flags() == 0x400)) {
        swallow_release = false;
        return;
    }
    // Advanced: the help and hold buttons drawn on the top bar.
    if (!::dk::igi_shared.popup && (mouse_event_flags() == 0x40 || mouse_event_flags() == 0x20)) {
        if (const int which = IGI_AdvTopBarButtonAt(::dk::igi_input.event_x, ::dk::igi_input.event_y)) {
            if (mouse_event_flags() == 0x40 && which == 1) {
                set_help_open(true); // the open help swallows this click's release itself
                return;
            }
            if (mouse_event_flags() == 0x40) hold_selected_units();
            swallow_release = true;
            return;
        }
    }
    if (const int capture = ::dk::igi_shared.popup) IGI_DoZoneOperation(capture, 2);
    else if (mouse_event_flags() == 0x80) IGI_ProcessKeyboardEvents();
    else if (zone) IGI_DoZoneOperation(zone, 2);
}

#ifdef DARKREIGN_PORTMASTER
namespace {

HudFocusTarget pad_focus{};
int pad_slider = -1;
std::uint16_t pad_value{}, pad_offset{};
int pad_popup{};
int pad_modal{}, pad_panel{};
int last_pad_recall = -1;
std::uint32_t last_pad_recall_ms{};

std::vector<UNIT*> PadUnits(bool visible, bool turrets) {
    const auto [left, top] = view_pixel_origin;
    const int right = left + Map_ViewPixelXSize();
    const int bottom = top + Map_ViewPixelYSize();
    std::vector<UNIT*> units;
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, view_team(), 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        if (BuildId_Valid(&unit->service_building) != turrets) continue;
        if (visible && (unit->pixel_x < left || unit->pixel_x >= right ||
                        unit->pixel_y < top || unit->pixel_y >= bottom)) continue;
        units.push_back(unit);
    }
    return units;
}

void PadSelectUnit(UNIT* unit) {
    set_action(0);
    clear_building();
    clear_selected();
    add_selected(unit);
    actions_on_select();
    if (pad_focus.zone) IGI_PadPointer();
}

void PadUnitSelection(PadAction action) {
    const bool map_wide = action == PadAction::cycle_unit_prev || action == PadAction::cycle_unit_next;
    auto* selected = first_selected_unit();
    auto units = PadUnits(!map_wide, map_wide && selected && BuildId_Valid(&selected->service_building));
    if (units.empty()) return;

    if (action == PadAction::select_nearest_unit) {
        int mx{}, my{};
        unsigned buttons{};
        Mouse_Current(&mx, &my, &buttons);
        const auto& viewport = igi_zones()[0x25];
        const int x = IGI_ScreenToMapHorizontal(std::clamp<int>(mx, viewport.left, viewport.right));
        const int y = IGI_ScreenToMapX(std::clamp<int>(my, viewport.top, viewport.bottom));
        const auto nearest = std::ranges::min_element(units, {}, [=](const UNIT* unit) {
            const auto dx = static_cast<std::int64_t>(unit->pixel_x) - x;
            const auto dy = static_cast<std::int64_t>(unit->pixel_y) - y;
            return std::tuple{dx * dx + dy * dy, unit->id};
        });
        PadSelectUnit(*nearest);
        return;
    }

    if (!map_wide) {
        std::ranges::sort(units, {}, [](const UNIT* unit) {
            return std::tie(unit->pixel_x, unit->pixel_y, unit->id);
        });
    }
    auto current = std::ranges::find(units, selected);
    UNIT* target{};
    if (action == PadAction::cycle_visible_prev || action == PadAction::cycle_unit_prev) {
        target = current == units.begin() || current == units.end() ? units.back() : *--current;
    } else {
        target = current == units.end() || ++current == units.end() ? units.front() : *current;
    }
    PadSelectUnit(target);
    if (map_wide) keyboard_center_on(target->tile_x, target->tile_y, true);
}

int PadModal() {
    for (const int index : {0x11, 0xE, 0x16, 0x14, 0xC, 4, 3, 2}) {
        const auto& zone = igi_zones()[index];
        if (zone.active && zone.handler) return index;
    }
    return 0;
}

bool PadZoneAvailable(int index, int modal) {
    const auto& zone = igi_zones()[index];
    if (!zone.handler || !zone.active || zone.right < zone.left || zone.bottom < zone.top) return false;
    if (igi_shared.popup && index != igi_shared.popup) return false;
    if (modal && zone.state != modal && (index != modal || zone.kind == 3)) return false;
    // MFD tabs use L1/R1; the minimap and world use the pointer.
    if (index >= 0x1E && index <= 0x25) return false;
    return zone.kind != 0 || zone.available;
}

bool PadTargetHit(const HudFocusTarget& target) {
    return target.visible() && IGI_GetActiveZoneAt(target.x(), target.y()) == target.zone;
}

bool SamePadItem(const HudFocusTarget& a, const HudFocusTarget& b) {
    return a.zone == b.zone && a.list == b.list && a.item == b.item && a.item_value == b.item_value;
}

GRAPH_CLIP_RECT PadListViewport(const IGI_ZONE& zone, const SList& list) {
    const int left = std::max<int>(zone.left, list.left);
    const int top = std::max<int>(zone.top, list.top);
    return {left, top, std::min<int>(zone.right, list.right) + 1 - left,
            std::min<int>(zone.bottom, list.bottom) + 1 - top};
}

int PadColumnWidth(const SList& list) {
    if (list.columns == 1) return list.right - list.left + 1;
    return list.column_width ? list.column_width : list.measured_width;
}

void AppendPadListTargets(std::vector<HudFocusTarget>& targets, int index, SList* list) {
    if (!list || !list->items || list->columns < 1 || list->row_height < 1) return;
    const int width = PadColumnWidth(*list);
    const auto view = PadListViewport(igi_zones()[index], *list);
    if (width <= 0 || view.width <= 0 || view.height <= 0) return;

    int i = 0;
    for (auto* node = list->items->head; node; node = node->next, ++i) {
        const auto* entry = static_cast<const SListEntry*>(node->data);
        const int row = i / list->columns, column = i % list->columns;
        const int x = list->left + column * width - list->scroll_x;
        const int y = list->top + row * list->row_height - list->scroll_y;
        const void* item = entry->data ? entry->data : entry->name;
        HudFocusTarget target{index, list, row, column, item ? item : entry, entry->value,
            std::max(x, view.x), std::max(y, view.y),
            std::min(x + width, view.x + view.width), std::min(y + list->row_height, view.y + view.height)};
        if (!target.visible() || PadTargetHit(target)) targets.push_back(target);
    }
}

std::vector<HudFocusTarget> PadTargets(int modal, int only = 0) {
    std::vector<HudFocusTarget> targets;
    for (int index = only ? only : 1, end = only ? only + 1 : static_cast<int>(std::size(igi_zones()));
         index < end; ++index) {
        if (!PadZoneAvailable(index, modal)) continue;
        const auto& zone = igi_zones()[index];
        switch (index) {
        case 0x2C:
            if (igi_shared.mfd_mode == 1 && static_cast<unsigned>(build_list_mode()) < std::size(igi_build_panel.lists))
                AppendPadListTargets(targets, index, build_list());
            break;
        case 0x42:
            if (igi_shared.mfd_mode == 3) AppendPadListTargets(targets, index, igi_trail_panel.list);
            break;
        case 9:
            if (modal == 0xC) AppendPadListTargets(targets, index, saved_games());
            break;
        case 0x44:
            // Native Comms uses fixed player slots rather than an SList.
            if (igi_shared.mfd_mode == 4) {
                for (int row = 0; row < static_cast<int>(std::size(igi_comms_slots)); ++row) {
                    const auto& slot = igi_comms_slots[row];
                    if (!slot.active) continue;
                    const int top = zone.top + 18 * row;
                    HudFocusTarget target{index, nullptr, row, 0, &slot, slot.team,
                        zone.left, top, zone.right + 1, std::min<int>(top + 18, zone.bottom + 1)};
                    if (PadTargetHit(target)) targets.push_back(target);
                }
            }
            break;
        default: {
            HudFocusTarget target{.zone = index, .left = zone.left, .top = zone.top,
                .right = zone.right + 1, .bottom = zone.bottom + 1};
            if (PadTargetHit(target)) targets.push_back(target);
            break;
        }
        }
    }
    return targets;
}

std::optional<HudFocusTarget> FindPadTarget(const HudFocusTarget& wanted, int modal) {
    for (const auto& target : PadTargets(modal, wanted.zone)) {
        if (target.visible() && SamePadItem(target, wanted)) return target;
    }
    return std::nullopt;
}

void RevealPadTarget(const HudFocusTarget& target) {
    auto& list = *target.list;
    const auto view = PadListViewport(igi_zones()[target.zone], list);
    const int x = list.left + target.column * PadColumnWidth(list) - list.scroll_x;
    const int y = list.top + target.row * list.row_height - list.scroll_y;
    const int dx = x < view.x ? x - view.x : x >= view.x + view.width ? x - view.x - view.width + 1 : 0;
    const int dy = y < view.y ? y - view.y : std::max(0, y + list.row_height - view.y - view.height);
    SList_Scroll(&list, dx, dy);
    zone_update(target.zone);
}

void ActivatePadTarget(const HudFocusTarget& target) {
    if (!idle() || !PadTargetHit(target)) return;
    const int modal = PadModal(), panel = igi_shared.mfd_mode, capture = igi_shared.popup;
    INPUT_EVENT event{};
    event.x = target.x();
    event.y = target.y();
    event.flags = 0x40;
    IGI_ProcessOneEvent(&event);

    // The press may rebuild the list or open another panel, popup or capture.
    if (!idle() || PadModal() != modal || igi_shared.mfd_mode != panel || igi_shared.popup != capture) return;
    const auto same = FindPadTarget(target, modal);
    if (!same || same->x() != event.x || same->y() != event.y) return;
    event.flags = 0x200;
    IGI_ProcessOneEvent(&event);
}

void RightClickPadTarget(const HudFocusTarget& target) {
    if (!idle() || !PadTargetHit(target)) return;
    INPUT_EVENT event{};
    event.x = target.x();
    event.y = target.y();
    event.flags = 0x20;
    IGI_ProcessOneEvent(&event);

    // Build-list right-down starts a pending scroll. Right-up completes the click.
    event.flags = 0x400;
    IGI_ProcessOneEvent(&event);
}

void ConfirmPadPopup(int index) {
    const auto& zone = igi_zones()[index];
    INPUT_EVENT event{};
    event.flags = 0x80;
    event.key = 13;
    event.scan = 0x1C;
    event.x = (zone.left + zone.right) / 2;
    event.y = (zone.top + zone.bottom) / 2;
    IGI_ProcessOneEvent(&event);
}

void CancelPadSlider() {
    const int index = std::exchange(pad_slider, -1);
    IGI_PadRestoreSlider(slider(index), pad_value, pad_offset);
    zone_update(index);
}

bool CancelPadPopup() {
    if (const int capture = igi_shared.popup) {
        if (capture == 3 && current_operation() == 5) IGI_SimulateMouseEvent(3, 0x400, 0);
        // Route Escape directly to the captured editor or text window. It must
        // not reach the global keyboard handler, where Escape opens the Menu MFD.
        igi_input.scan = 1;
        igi_input.key = 27;
        igi_input.modifiers = 0;
        IGI_SimulateMouseEvent(capture, 0x80, 0);
        return true;
    }

    switch (const int modal = PadModal()) {
    case 0x11: IGI_SimulateMouseEvent(0x10, 0x200, 0); break; // No
    case 0xE: IGI_SimulateMouseEvent(0xD, 0x200, 0); break; // Dismiss the notice.
    case 0x16: case 0x14: case 0xC:
        change_enabled(modal, 0);
        break;
    case 4:
        if (current_operation() == 6) IGI_SimulateMouseEvent(4, 0x400, 0);
        IGI_CloseJapChat(0);
        break;
    case 3: TxtWnd_CloseWindow(0); break;
    case 2:
        if (multiplayer()) NET_send_pause(0);
        IGI_HandlePause(original_data::str_005F9C3C, 0);
        break;
    default: return false;
    }
    return true;
}

int PadInitialPriority(const HudFocusTarget& target, bool prefer_mfd) {
    const bool toolbar = target.zone >= 0x17 && target.zone <= 0x1D;
    const bool panel = target.zone >= 0x28 && target.zone <= 0x62;
    if (prefer_mfd) {
        if (target.zone == 0x2C) return 0; // Start on a build icon, not its scroll buttons.
        return panel ? 1 : toolbar ? 2 : 3;
    }
    return toolbar ? 0 : panel ? 1 : 2;
}

} // namespace

int IGI_PadCyclePanel(int panel, int direction, bool multi) {
    if (panel < 1 || panel > 6) panel = 1;
    const int step = direction < 0 ? 5 : 1;
    do { panel = 1 + (panel - 1 + step) % 6; } while (!multi && panel == 4);
    return panel;
}

void IGI_PadRestoreSlider(IgiSlider& item, std::uint16_t value, std::uint16_t offset) {
    item.value = value;
    item.offset = offset;
    if (item.callback) item.callback(value);
}

std::optional<HudFocusTarget> IGI_PadFocusedTarget() {
    if (!pad_focus.zone || pad_popup != igi_shared.popup || pad_panel != igi_shared.mfd_mode ||
        pad_modal != PadModal()) return std::nullopt;
    return FindPadTarget(pad_focus, pad_modal);
}

bool IGI_PadCanPan() { return igi_shared.popup == 0 && pad_slider < 0; }
bool IGI_PadRepeat() { return IGI_PadFocusedTarget().has_value(); }
bool IGI_PadHasFocus() {
    return pad_slider >= 0 || igi_shared.popup || PadModal() || IGI_PadFocusedTarget().has_value();
}

void IGI_PadPointer() {
    if (pad_slider >= 0 && pad_popup == igi_shared.popup) CancelPadSlider();
    if (pad_focus.zone) zone_update(pad_focus.zone);
    pad_slider = -1;
    pad_focus = {};
    pad_popup = igi_shared.popup;
    pad_modal = PadModal();
    pad_panel = igi_shared.mfd_mode;
}

void IGI_PadAction(PadAction action) {
    if (action == PadAction::back) {
        if (pad_slider >= 0) CancelPadSlider();
        else if (CancelPadPopup()) IGI_PadPointer();
        else if (action_mode()) set_action(0);
        else if (const auto from = IGI_PadFocusedTarget(); from && from->zone == 0x2C) RightClickPadTarget(*from);
        else if (pad_focus.zone) IGI_PadPointer();
        return;
    }

    const bool owner_changed = pad_popup != igi_shared.popup || pad_modal != PadModal() ||
                               pad_panel != igi_shared.mfd_mode;
    if (owner_changed) IGI_PadPointer();
    if (action >= PadAction::select_nearest_unit && action <= PadAction::cycle_unit_next) {
        last_pad_recall = -1;
        if (!igi_shared.popup && !pad_modal && pad_slider < 0) PadUnitSelection(action);
        return;
    }
    if (action >= PadAction::select_visible) {
        if (igi_shared.popup || pad_modal) {
            last_pad_recall = -1;
            return;
        }
        if (action >= PadAction::recall_squad_1 && action <= PadAction::recall_squad_4) {
            const int group = static_cast<int>(action) - static_cast<int>(PadAction::recall_squad_1);
            const auto now = static_cast<std::uint32_t>(Timer_get_ms());
            const bool center = group == last_pad_recall && now - last_pad_recall_ms <= 400;
            last_pad_recall = center ? -1 : group;
            last_pad_recall_ms = now;
            apply_unit_group(group, center ? 1 : 0); // Shift+number centers on recall.
        } else {
            last_pad_recall = -1;
            if (action == PadAction::select_visible) select_visible_units(nullptr, false, true);
            else if (action == PadAction::jump_alert) keyboard_jump_to_blip();
            else if (action >= PadAction::assign_squad_1 && action <= PadAction::assign_squad_4)
                apply_unit_group(static_cast<int>(action) - static_cast<int>(PadAction::assign_squad_1),
                                 4); // Ctrl+number assigns.
        }
        return;
    }
    if (action == PadAction::toggle_pause) {
        if (!igi_shared.popup && !pad_modal && !multiplayer()) {
            tactics_run_options.paused = !tactics_run_options.paused;
            IGI_SetUpdateForEntireScreen();
        }
        return;
    }
    if (action == PadAction::previous_panel || action == PadAction::next_panel) {
        if (igi_shared.popup || pad_modal || pad_slider >= 0) return;
        const int mode = IGI_PadCyclePanel(igi_shared.mfd_mode,
            action == PadAction::previous_panel ? -1 : 1, multiplayer() != 0);
        if (IGI_ChangeMfdMode(mode)) IGI_PadPointer();
        return;
    }
    if (pad_slider >= 0) {
        if (action == PadAction::activate) {
            IGI_SliderUpdateUserValue(pad_slider);
            pad_slider = -1;
        } else if (action == PadAction::left || action == PadAction::right) {
            auto& item = slider(pad_slider);
            const int next = std::clamp(static_cast<int>(item.offset) +
                (action == PadAction::left ? -1 : 1), 0, static_cast<int>(item.span));
            item.offset = static_cast<std::uint16_t>(next);
            IGI_SliderUpdateUserValue(pad_slider);
            zone_update(pad_slider);
        }
        return;
    }
    const auto from = IGI_PadFocusedTarget();
    if (action == PadAction::activate) {
        const int index = from ? from->zone : 0;
        if ((index >= 0x50 && index <= 0x53) || index == 0x62) {
            pad_slider = index;
            pad_value = slider(index).value;
            pad_offset = slider(index).offset;
        } else if (igi_shared.popup) ConfirmPadPopup(igi_shared.popup);
        else if (from) {
            ActivatePadTarget(*from);
            if (action_mode() != 0 || (from->zone >= 0x17 && from->zone <= 0x1D)) IGI_PadPointer();
        }
        return;
    }
    if (!idle()) return;
    const int dx = action == PadAction::left ? -1 : action == PadAction::right ? 1 : 0;
    const int dy = action == PadAction::up ? -1 : action == PadAction::down ? 1 : 0;
    const bool prefer_mfd = dx > 0 || dy > 0;
    const auto targets = PadTargets(pad_modal);
    const HudFocusTarget* best = nullptr;
    std::tuple<int, int, int> rank{};
    for (const auto& target : targets) {
        const int priority = pad_modal || igi_shared.popup ? 0 : PadInitialPriority(target, prefer_mfd);
        auto candidate = std::tuple{priority, target.top, target.left};
        if (from) {
            if (SamePadItem(*from, target)) continue;
            const bool neighbor = from->row >= 0 && from->zone == target.zone && from->list == target.list &&
                from->row + dy == target.row && from->column + dx == target.column;
            const int x = target.x() - from->x(), y = target.y() - from->y();
            const int ahead = x * dx + y * dy, cross = std::abs(x * dy + y * dx);
            if (!neighbor && (!target.visible() || ahead <= 0)) continue;
            candidate = {neighbor ? 0 : 1, ahead + 2 * cross, cross};
        } else if (!target.visible()) {
            continue;
        }
        if (!best || candidate < rank) { best = &target; rank = candidate; }
    }
    if (best) {
        if (best->list && !best->visible()) {
            RevealPadTarget(*best);
            const auto revealed = FindPadTarget(*best, pad_modal);
            if (!revealed) return;
            pad_focus = *revealed;
        } else {
            pad_focus = *best;
        }
        if (from) zone_update(from->zone);
        zone_update(pad_focus.zone);
    }
}
#endif

void IGI_ProcessEvents() {
    IGI_SelUnitsValidate();
    IGI_SelBuildValidate();
    Mouse_Current(&::dk::igi_input.mouse_x, &::dk::igi_input.mouse_y, &::dk::igi_input.mouse_buttons);
    IGI_ClearEventSpecificInfo();
    IGI_ActiveZoneOperation(1);
    auto** tail = &input_event_tail();
    auto** head = &input_event_head();
    Event_PushEvent(tail, head);
    INPUT_EVENT event{};
    while (Event_GetEvent(tail, head, &event)) IGI_ProcessOneEvent(&event);
    GameMsg_Update();
    IGI_AllZoneOperation(5);
}

void IGI_InitEventInfo() {
    __time32_t time{};
    ::_time32(&time);
    const auto* local = ::_localtime32(&time);
    ::dk::igi_input.mouse_changed = 1;
    constexpr std::uint32_t initial[]{
        0xB77BBB5BU, 0x20B4F4CCU, 0xC448FD8BU, 0x53E56772U, 0xA2F8CF20U,
        0x32EEDB8EU, 0x01E2D5EBU, 0x60F1C2C6U, 0x82CC90DDU, 0x82CC90DDU,
        0x71A6313EU, 0xA4747426U, 0x9E1B5D65U, 0xE784318CU, 0xE21D5AE4U,
        0x857E74B7U, 0x81BF6900U, 0x4A40BF86U, 0x8CFC4FD9U, 0xB9F0D4BDU,
        0xB072EFD3U, 0x5BD8D057U, 0xBA9537ECU, 0x12F1ECCCU,
    };
    static_assert(sizeof(igi_command_checksums) == sizeof(initial));
    std::memcpy(igi_command_checksums, initial, sizeof(initial));
    igi_command_month = local ? local->tm_mon : 0;
}

void IGI_FlagMap(int team, int flag, int x, int y) {
    auto& record = teams()[team];
    record.map_flag = flag;
    record.map_flag_x = x;
    record.map_flag_y = y;
    if (flag && Team_AgreedRelation(team, view_team(), 4))
        GameMsg_TriggerVarXY(::dk::game_message_slots[98], x, y, Team_GetPlayerNameString(team));
}

void IGI_ZHandlerAPBARS(int event) {
    if (event == 0) {
        zone_update(0x27);
        draw_misc(0x27);
    } else if (left_down(event)) IGI_DoForcedWaterSale();
}

void IGI_DoForcedWaterSale() {
    const auto queue = &::dk::Orders_QueueSellResource;
    auto* building = selected_building();
    if (building && building->team == view_team() && building->type->resources[0].sale_price > 0) {
        queue(view_team(), building->id);
        return;
    }
    if (auto* active = IGI_GetFirstActiveBuilding()) {
        queue(view_team(), active->id);
        return;
    }
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, view_team(), 0);
    BUILDING* best{};
    int amount{};
    while (auto* candidate = Iterate_BuildNext(&iterator)) {
        if (candidate->type->resources[0].sale_price > 0 && candidate->resources[0].stored > amount) {
            amount = candidate->resources[0].stored;
            best = candidate;
        }
    }
    if (best) queue(view_team(), best->id);
}

namespace {

void special_availability(int zone, int value) {
    auto& item = igi_zones()[zone];
    require(item.kind == 0, 0x5A7, original_data::str_005F8DF0, original_data::str_005F8DC8);
    auto& old = item.available;
    if (old != value) {
        old = value;
        zone_update(zone);
    }
}

using SpecialOrder = void (*)(int, const UNIT_LIST*);

void handle_special_order(int event, int zone, std::uint8_t available, SpecialOrder order, bool reset_action = false) {
    special_availability(zone, available);
    if (button_event(zone, event, 0) != 1 || !first_selected_unit()) return;
    order(view_team(), &selected_units());
    if (reset_action) set_action(0);
}

} // namespace

void IGI_ZHandlerSPMORP(int event) {
    special_availability(0x59, ::dk::igi_selection_summary.morph);
    if (button_event(0x59, event, 3) == 1) set_action(10);
}

void IGI_ZHandlerSPREVE(int event) {
    handle_special_order(event, 0x5A, igi_selection_summary.transforming, Orders_QueueUnMorph, true);
}

void IGI_ZHandlerSPSELF(int event) {
    handle_special_order(event, 0x5B, igi_selection_summary.special, Orders_QueueSelfDestruct);
}

void IGI_ZHandlerSPPHAS(int event) {
    handle_special_order(event, 0x5C, igi_selection_summary.can_phase, Orders_QueuePhase);
}

void IGI_ZHandlerSPUNPH(int event) {
    handle_special_order(event, 0x5D, igi_selection_summary.some_phased, Orders_QueueUnPhase);
}

void IGI_ZHandlerAPTEAM(int event) {
    auto& shown = ::dk::igi_resource_team;
    const auto status = [](int other, int team) {
        return teams()[team].seen_resources[other];
    };
    if (event == 0) {
        zone_update(0x26);
        draw_misc(0x26);
    } else if (event == 1) {
        const int team = view_team();
        if (shown != team && !status(shown, team) && !Team_AgreedRelation(shown, team, 4))
            shown = static_cast<std::uint8_t>(view_team());
    } else if (left_down(event) && !::dk::game_rule_flags[3]) {
        const auto& zone = igi_zones()[0x26];
        const int row = wrapped_difference(::dk::igi_input.event_y, zone.top) / 17;
        const int col = wrapped_difference(::dk::igi_input.event_x, zone.left) / 13;
        const int other = row * 4 + col;
        const int team = view_team();
        if (other == team || status(other, team) || Team_AgreedRelation(other, team, 4))
            shown = static_cast<std::uint8_t>(other);
    }
}

void IGI_ZHandlerMEBACK(int event) {
    switch (event) {
    case 0:
        zone_update(0xC);
        draw_misc(0xC);
        break;
    case 3:
        ::dk::g_video_state = 4;
        refresh_save_list();
#ifdef DARKREIGN_PORTMASTER
        if (!::dk::igi_dialogs.save_name[0]) {
            char name[8]{};
            if (EDIT_DefaultSaveName(name, [](const char* candidate) {
                    char path[0x104]{};
                    Utils_MakeFN(path, ::dk::tactics_save_state.saves_directory, original_data::str_005F9DF8,
                                 original_data::str_005F9DF4, candidate, original_data::str_005F9DEC);
                    return ::_access(path, 0) == 0;
                })) {
                std::memcpy(::dk::igi_dialogs.save_name, name, sizeof name);
            }
        }
#endif
        break;
    case 4:
        ::dk::g_video_state = 3;
        break;
    case 5: {
        auto& zone = igi_zones()[0xC];
        require(zone.kind == 3, 0x3DB, original_data::str_005F8A28, original_data::str_005F8A00);
        if (!zone.value) break;
        require(zone.kind == 3, 0x3F4, original_data::str_005F8B38, original_data::str_005F8B10);
        if (IGI_ZoneEnabled(0xC)) change_enabled(0xC, 0);
        else if (idle()) {
            require(zone.kind == 3, 0x3E8, original_data::str_005F8AB0, original_data::str_005F8A88);
            zone.value = 0;
            change_enabled(0xC, 1);
        } else {
            require(zone.kind == 3, 0x3E8, original_data::str_005F8AB0, original_data::str_005F8A88);
            zone.value = 1;
        }
        IGI_ZoneEnabled(0xC);
        break;
    }
    }
}

void IGI_ZHandlerSPFORM(int event) {
    special_availability(0x5E, ::dk::igi_shared.bridges_hidden);
    if (button_event(0x5E, event, 0) == 1) set_action(2);
}

void IGI_ZHandlerSPWATE(int event) {
    special_availability(0x5F, ::dk::igi_resource_supply > 0);
    if (button_event(0x5F, event, 0) == 1) IGI_DoForcedWaterSale();
}

void IGI_ZHandlerSPEXIT(int event) {
    special_availability(0x61, 1);
    set_button(0x61, ::dk::IGI_ShowBuildingExitPoint());
    const int result = button_event(0x61, event, 2);
    if (result == 1 || result == 2) {
        ::dk::IGI_SetShowBuildingExitPoint(result == 1);
    }
}

void IGI_ZHandlerTRMODE(int event) {
    if (event == 0) draw_misc(0x3F);
    else if (left_down(event)) {
        const int cell = wrapped_difference(::dk::igi_shared.mouse_x, igi_zones()[0x3F].left) / 23;
        const auto index = static_cast<std::uint8_t>((std::min)(cell, 2));
        ::dk::igi_trail_panel.waypoint_mode = igi_trail_panel.waypoint_modes[index];
    }
}

void IGI_ZHandlerTRCURR(int event) {
    if (event == 0) IGI_DisplayEditZone(0x41);
    else if (event == 2 && ::dk::igi_trail_panel.selected_row != -1 &&
             IGI_ProcessEditZoneEvents(0x41)) {
        ::dk::SList_ChangeSelected(
            ::dk::igi_trail_panel.list, ::dk::igi_trail_panel.name, nullptr, ::dk::igi_trail_panel.trail_index, 0);
        zone_update(0x42);
    }
}

namespace {

void handle_deferred_popup(int event, int zone) {
    if (event == 0) {
        zone_update(zone);
        draw_misc(zone);
    } else if (event == 5) {
        auto& item = igi_zones()[zone];
        require(item.kind == 3, 0x3DB, original_data::str_005F8A28, original_data::str_005F8A00);
        if (item.value) toggle_popup(zone, false);
    }
}

} // namespace

void IGI_ZHandlerKIBACK(int event) {
    handle_deferred_popup(event, 0x14);
}

void IGI_ZHandlerKIDOIT(int event) {
    zone_update(0x13);
    if (button_event(0x13, event, 0) == 1) {
        ::dk::NET_ROUND_handle_disconnect();
        toggle_popup(0x14, false);
    }
}

void IGI_ZHandlerSIBACK(int event) {
    handle_deferred_popup(event, 0x16);
}

void IGI_ZHandlerSIDOIT(int event) {
    zone_update(0x15);
    if (button_event(0x15, event, 0) == 1) {
        ::dk::NET_ROUND_continue_solo();
        toggle_popup(0x16, false);
    }
}

void IGI_ZHandlerKILIST(int event) {
    if (!event) {
        zone_update(0x12);
        draw_misc(0x12);
    }
}

void IGI_SetSelectedGlobalTrail(int index) {
    auto*& list = ::dk::igi_trail_panel.list;
    SList_SetSelectedIndex(list, index);
    ::dk::igi_trail_panel.selected_row = SList_GetSelected(list, nullptr, nullptr, &::dk::igi_trail_panel.trail_index);
    char* name{};
    const char* label{};
    if (::dk::igi_trail_panel.selected_row == -1) label = ::dk::igi_localized_labels[51];
    else if (SList_GetSelected(list, &name, nullptr, nullptr) != -1) label = name;
    if (label) std::memcpy(::dk::igi_trail_panel.name, label, std::strlen(label) + 1);
    zone_update(0x42);
}

void IGI_ZHandlerAPTRAI(int event) {
    if (event == 0) IGI_DispMfdBtn(0x20);
    else if (event == 1) {
        if (::dk::igi_shared.mfd_mode != 3 || action_mode() != 6 ||
            ::dk::igi_trail_panel.editing != 1 || Key_Pressed(0xF) || !first_selected_unit()) return;
        IGI_SetSelectedGlobalTrail(-1);
        if (IGI_IsZoneActive(0x3E)) {
            mouse_event_flags() = 0x200;
            IGI_DoZoneOperation(0x3E, 2);
        }
        change_mfd(::dk::igi_trail_panel.previous_panel);
    } else if (left_down(event)) {
        std_message(95);
        change_mfd(3);
    }
}

void IGI_ZHandlerTRGLOB(int event) {
    if (button_event(0x40, event, 0) != 1) return;
    TRAIL* route{};
    auto& selected = ::dk::igi_trail_panel.selected_row;
    if (Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr)) route = &editing_trail();
    else if (selected == -1) route = ::dk::igi_trail_panel.selected_trail;
    if (!route || !route->head) {
        std_message(29);
    } else if (selected != -1) {
        Orders_QueueChangeGlobalTrail(view_team(), ::dk::igi_trail_panel.trail_index, route);
        ::dk::igi_trail_panel.current_waypoint = nullptr;
        Trail_ClearTrail(&editing_trail());
    } else {
        for (int index = 0; index < 30; ++index) {
            const auto& entry = teams()[view_team()].trails[index];
            if (Trail_PeekFirst(&entry, nullptr, nullptr, nullptr, nullptr)) continue;
            auto& sequence = ::dk::igi_trail_panel.name_sequence;
            const auto number = sequence++;
            char name[256]{};
            const auto format = ::dk::igi_localized_labels[50];
            std::sprintf(name, format, static_cast<int>(number));
            const auto& bounds = igi_zones()[0x42];
            SList_Add(::dk::igi_trail_panel.list, -3, name, nullptr, index, bounds.right - bounds.left + 1);
            Orders_QueueChangeGlobalTrail(view_team(), index, route);
            IGI_SetSelectedGlobalTrail(0);
            ::dk::igi_trail_panel.current_waypoint = nullptr;
            Trail_ClearTrail(&editing_trail());
            break;
        }
    }
    set_action(0);
}

void IGI_ZHandlerTRDELA(int event) {
    if (button_event(0x3C, event, 0) != 1) return;
    if (Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr)) {
        ::dk::igi_trail_panel.current_waypoint = nullptr;
        Trail_ClearTrail(&editing_trail());
    } else if (const int selected = ::dk::igi_trail_panel.selected_row; selected != -1) {
        SList_Delete(::dk::igi_trail_panel.list, selected);
        Orders_QueueChangeGlobalTrail(view_team(), ::dk::igi_trail_panel.trail_index, nullptr);
        IGI_SetSelectedGlobalTrail(-1);
    } else if (first_selected_unit()) {
        Orders_QueueChangeLocalTrail(view_team(), &selected_units(), nullptr);
    }
    set_action(0);
}

void IGI_ZHandlerTREXEC(int event) {
    if (button_event(0x3E, event, 0) != 1) return;
    if (!first_selected_unit()) std_message(20);
    else if (::dk::igi_trail_panel.selected_row != -1) {
        play_unit_sound<true>(first_selected_unit());
        Orders_QueueExecuteGlobalTrail(view_team(), &selected_units(), ::dk::igi_trail_panel.trail_index,
                                       ::dk::igi_trail_panel.waypoint_mode);
    } else {
        if (Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr) && editing_trail().head) {
            Orders_QueueChangeLocalTrail(view_team(), &selected_units(), &editing_trail());
            ::dk::igi_trail_panel.current_waypoint = nullptr;
            Trail_ClearTrail(&editing_trail());
            IGI_SetSelectedGlobalTrail(-1);
        }
        auto* unit = first_selected_unit();
        require(unit != nullptr, 0xA9, original_data::str_005F8630, original_data::str_005F862C);
        play_unit_sound<true>(unit);
        Orders_QueueExecuteLocalTrail(view_team(), &selected_units(), ::dk::igi_trail_panel.waypoint_mode);
    }
    set_action(0);
}

void IGI_ZHandlerTRDESE(int event) {
    if (button_event(0x43, event, 0) == 1) {
        IGI_SetSelectedGlobalTrail(-1);
        set_action(0);
    }
}

void IGI_AddNewMoveWaypoint(int x, int y) {
    if (!::dk::igi_trail_panel.editing) copy_trail_for_editing();
    if (!Trail_FindWaypoint(&editing_trail(), static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y)))
        ::dk::igi_trail_panel.current_waypoint = Trail_InsertWaypoint(&editing_trail(), ::dk::igi_trail_panel.current_waypoint, 0, x, y, 0);
}

void IGI_AddNewFireWaypoint(int x, int y) {
    copy_trail_for_editing();
    if (Trail_PeekFirst(&editing_trail(), nullptr, nullptr, nullptr, nullptr) && !Trail_FindWaypoint(&editing_trail(), x, y))
        ::dk::igi_trail_panel.current_waypoint = Trail_InsertWaypoint(&editing_trail(), ::dk::igi_trail_panel.current_waypoint, 1, x, y, 0);
}

SList* IGI_CreateSListFromTextFile(int zone, const char* filename, const char* fallback) {
    const int row_height = Font_Height(1);
    const auto& bounds = igi_zones()[zone];
    auto* list = SList_Create(bounds.left + 20, bounds.top + 28, bounds.right - 20, bounds.bottom - 26,
                             0, row_height, &::dk::TxtWnd_DrawItem, nullptr);
    if (!list) return nullptr;
    SList_Clear(list);
    const auto open = &std::fopen;
    int max_width{};
    if (auto* file = open(filename, original_data::str_005F9030)) {
        const auto get_line = &std::fgets;
        const auto close = &std::fclose;
        char line[256]{};
        while (get_line(line, 256, file)) {
            const auto length = std::strlen(line);
            if (length && line[length - 1] == '\n') line[length - 1] = '\0';
            const int width = Font_Width(line, 0) + 5;
            max_width = (std::max)(max_width, width);
            SList_Add(list, -4, line, nullptr, 0, width);
        }
        close(file);
    } else {
        SList_Add(list, -4, fallback, nullptr, 0, 140);
    }
    SList_SetColumns(list, 1, max_width);
    return list;
}

void IGI_MoveEditWaypoint(WAYPOINT* waypoint, std::uint16_t x, std::uint16_t y) {
    require(waypoint != nullptr, 0x92A, original_data::str_005F9038, original_data::str_005F9034);
    require(Map_ValidLocation(x, y) != 0, 0x92B, original_data::str_005F9074, original_data::str_005F905C);
    if (!Trail_FindWaypoint(&editing_trail(), x, y)) {
        waypoint->x = x;
        waypoint->y = y;
    }
}

namespace {

IgiCommsSlot& comms_row(int index) {
    return igi_comms_slots[index];
}

void set_comms_message_box(int row, int checked) {
    auto& recipient = comms_row(std::clamp(row, 0, 6));
    if (!recipient.active) return;
    if (!multiplayer()) checked = 0;
    else {
        const int slot = ::dk::NET_SLOT_team2slot(recipient.team);
        if (!::dk::NET_SLOT_valid(slot)) checked = 0;
    }
    if (recipient.checked != checked) {
        recipient.checked = checked;
        zone_update(0x45);
    }
}

void set_comms_relation(int relation) {
    for (int row = 0; row < 7; ++row) {
        const bool checked = Team_GetRelation(view_team(), comms_row(row).team) == relation;
        set_comms_message_box(row, checked);
    }
}

void set_comms_mode(int mode) {
    for (int zone = 0x4A; zone <= 0x4E; ++zone) set_button(zone, false);
    ::dk::igi_trail_panel.communications_mode = mode;
    if (static_cast<unsigned>(mode) < 5) set_button(0x4A + mode, true);
}

IgiCommsSlot* selected_recipient() {
    const int selected = ::dk::igi_shared.first_comms_box;
    if (selected == -1) return nullptr;
    auto& recipient = comms_row(selected);
    return recipient.active ? &recipient : nullptr;
}

void give_units() {
    if (::dk::game_rule_flags[2] || !first_selected_unit()) return;
    if (const auto* recipient = selected_recipient())
        Orders_QueueGiveUnits(view_team(), &selected_units(), recipient->team);
}

int entered_credits() {
    return std::atoi(::dk::igi_trail_panel.waypoint_delay);
}

int current_credits() {
    return teams()[view_team()].credits;
}

void give_credits() {
    const int credits = entered_credits();
    if (credits <= 0) return;
    if (const auto* recipient = selected_recipient()) {
        if (current_credits() >= credits) Orders_QueueGiveCredits(view_team(), recipient->team, credits);
        else std_message(27);
    }
}

} // namespace

void IGI_GiveUnitsCallback(int answer) {
    if (answer) give_units();
}

void IGI_GiveCashCallback(int answer) {
    if (answer) give_credits();
}

void IGI_ZHandlerCOUNIT(int event) {
    if (button_event(0x47, event, 0) != 1 || ::dk::game_rule_flags[2] ||
        !first_selected_unit() || !selected_recipient()) return;
    const bool plural = Units_ListSize(&selected_units()) > 1;
    const auto* format = MLString_KeyLookupPtrDef(plural ? original_data::str_005F9CC8 : original_data::str_005F9CE8, 1,
                                                  plural ? original_data::str_005F9CB4 : original_data::str_005F9CD8);
    const int count = Units_ListSize(&selected_units());
    const auto* name = Team_GetPlayerNameString(comms_row(::dk::igi_shared.first_comms_box).team);
    char prompt[256]{};
    std::sprintf(prompt, format, name, count);
    if (Team_AgreedRelation(view_team(), comms_row(::dk::igi_shared.first_comms_box).team, 4)) give_units();
}

void IGI_ZHandlerCOCASH(int event) {
    if (button_event(0x48, event, 0) != 1 || ::dk::game_rule_flags[2]) return;
    const int credits = entered_credits();
    if (credits <= 0 || !selected_recipient()) return;
    if (current_credits() < credits) {
        std_message(27);
        return;
    }
    const auto* format = MLString_KeyLookupPtrDef(original_data::str_005F9D08, 1, original_data::str_005F9CF8);
    const auto* name = Team_GetPlayerNameString(comms_row(::dk::igi_shared.first_comms_box).team);
    char prompt[256]{};
    std::sprintf(prompt, format, credits, name);
    if (Team_AgreedRelation(view_team(), comms_row(::dk::igi_shared.first_comms_box).team, 4)) give_credits();
    else trigger_confirm(&::dk::IGI_GiveCashCallback, prompt);
}

void IGI_ProcessDebugKeys() {
    auto& debug = ::dk::igi_shared.display_flags;
    const int scan = ::dk::igi_input.scan;
    switch (scan) {
    case 0xC:
        Team_SetCredits(view_team(), wrapped_difference(current_credits(), 100000));
        break;
    case 0xD:
        if (const int increase = wrapped_difference(2000000, current_credits()); increase > 0) {
            Team_SetCredits(view_team(), 2000000);
            AI_UnspentCreditAdd(view_team(), increase);
        }
        break;
    case 0xE:
        ::dk::DebCons_Console();
        break;
    case 0x16:
        if (auto* building = selected_building()) building->action_remaining_ticks = 0;
        else {
            debug ^= 2;
            Display_AddMessage(original_data::str_005F9EDC, (debug & 2) ? original_data::str_005F9ED4 : original_data::str_005F9ED8);
        }
        break;
    case 0x25:
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, 0, 0,
                           Video_OffScreenXSize(), Video_OffScreenYSize(), 2);
        break;
    case 0x29:
        debug ^= 4;
        Fog_DebugHide((debug & 4) != 0);
        break;
    case 0x2B:
        debug ^= 0x10;
        break;
    case 0x43:
    case 0x44: {
        const bool next = scan == 0x44;
        view_team() = wrapped_difference(view_team(), next ? -1 : 1);
        if (next && view_team() >= 9) view_team() = 0;
        if (!next && view_team() < 0) view_team() = 8;
        IGI_UpdateCurrentBuildList();
        Display_AddMessage(next ? original_data::str_005F9E7C : original_data::str_005F9E24, view_team());
        ::dk::g_trace_file = next ? original_data::str_005F9E90 : original_data::str_005F9E38;
        ::dk::g_trace_line = next ? 0x227C : 0x2271;
        ::dk::tlog(
            1, next ? original_data::str_005F9EB4 : original_data::str_005F9E5C, view_team());
        break;
    }
    }
}

void IGI_SetCommsMessageBox(int row, int checked) {
    set_comms_message_box(row, checked);
}

void IGI_SendChatMessage(char* message) {
    const auto team = view_team();
    if (!teams()[team].emp_cooldown && teams()[team].emp_active) {
        for (char* character = message; *character; ++character) {
            if (Random_NonSync(100) < 20) {
                constexpr char replacements[]{'?', ';', '#', '@'};
                const auto index = Random_NonSync(100) / 25;
                *character = index < 4 ? replacements[index] : '%';
            } else *character ^= 3;
        }
    }
    for (int row = 0; row < 7; ++row) {
        const auto& recipient = comms_row(row);
        if (!recipient.active) continue;
        const auto team_to_slot = &::dk::NET_SLOT_team2slot;
        if (::dk::NET_SLOT_valid(team_to_slot(recipient.team)) && recipient.checked)
            ::dk::NET_send_message2slot(team_to_slot(recipient.team), 0, message);
    }
    Display_GameMessage(original_data::str_005F9C34, Team_GetPlayerNameString(view_team()), message);
}

void IGI_CloseJapChat(int send) {
    if (send) {
        char* message{};
    if (SList_GetSelected(igi_zones()[4].list, &message, nullptr, nullptr) != -1)
            IGI_SendChatMessage(message);
    }
    change_enabled(4, 0);
}

namespace {

void start_chat(int zone, const char* empty_text) {
    auto& item = igi_zones()[zone];
    ::dk::igi_shared.popup = zone;
    item.text.editing = 1;
    auto* buffer = item.text.buffer;
    buffer[0] = *empty_text;
    ::dk::EDIT_ZONE_init(
        &item.text.editor, item.text.x, item.text.y, item.text.width, 1, buffer, item.text.flags,
        static_cast<int>(std::strlen(buffer)), 0, item.text.capacity, item.text.font);
#ifdef DARKREIGN_PORTMASTER
    Input_SetTextFocus(true);
#endif
}

void process_chat(int event, bool world) {
    if (event == 0) {
        zone_update(1);
        draw_misc(1);
        return;
    }
    auto& item = igi_zones()[1];
    auto& editing = item.text.editing;
    auto& capture = ::dk::igi_shared.popup;
    if (!world && event == 3) {
        require(!editing, 0x1E96, original_data::str_005F9D74, original_data::str_005F9D5C);
        require(!capture, 0x1E97, original_data::str_005F9DB4, original_data::str_005F9D98);
        start_chat(1, original_data::str_005F9DD8);
        return;
    }
    if (event != 2) return;
    if (capture == 1 && mouse_event_flags() != 0x80) {
        const int zone = ::dk::igi_input.zone;
        if (zone != 0x45 && (zone < 0x4A || zone > 0x4E)) return;
        IGI_DoZoneOperation(zone, 2);
    }
    if (mouse_event_flags() == 0x80 && editing) {
        const int result = ::dk::EDIT_ZONE_key(
            &item.text.editor, ::dk::igi_input.scan,
            ::dk::igi_input.key, ::dk::igi_input.modifiers);
        if (result == 1 || result == 2) {
            capture = 0;
            editing = 0;
#ifdef DARKREIGN_PORTMASTER
            Input_SetTextFocus(false);
#endif
            change_enabled(1, 0);
            if (const int previous = ::dk::igi_previous_mfd; previous != 4) change_mfd(previous);
        }
        if (multiplayer() && result == 1) IGI_SendChatMessage(item.text.buffer);
    } else if (world && mouse_event_flags() == 0x200 && !editing) {
        require(!capture, 0x1E4E, original_data::str_005F9D34, original_data::str_005F9D18);
        start_chat(1, original_data::str_005F9D58);
    }
}

} // namespace

void IGI_ZHandlerCOCHAT_World(int event) {
    process_chat(event, true);
}

void IGI_ZHandlerCOCHAT_Japan(int event) {
    process_chat(event, false);
}

void IGI_ZHandlerCOCHAT(int event) {
    if (::dk::g_latin_fonts) IGI_ZHandlerCOCHAT_World(event);
    else IGI_ZHandlerCOCHAT_Japan(event);
}

void IGI_SetCommsMessagesForRelation(int relation) {
    set_comms_relation(relation);
}

void IGI_SetCommsMessageMode(int mode) {
    set_comms_mode(::dk::igi_trail_panel.communications_mode == mode ? 5 : mode);
}

// These native callbacks only change the filter; COMESS refreshes its boxes on event 1.
void IGI_CommsSelectAll(int event) {
    if (button_event(0x4A, event, 1) == 1) IGI_SetCommsMessageMode(0);
}

void IGI_CommsSelectNone(int event) {
    if (button_event(0x4B, event, 1) == 1) IGI_SetCommsMessageMode(1);
}

void IGI_CommsSelectAllies(int event) {
    if (button_event(0x4C, event, 1) == 1) IGI_SetCommsMessageMode(2);
}

void IGI_CommsSelectNeutral(int event) {
    if (button_event(0x4D, event, 1) == 1) IGI_SetCommsMessageMode(3);
}

void IGI_CommsSelectEnemies(int event) {
    if (button_event(0x4E, event, 1) == 1) IGI_SetCommsMessageMode(4);
}

void IGI_MenuRestart(int event) {
    if (button_event(0x55, event, 0) == 1) IGI_Quit(2, 0, igi_zones()[0x55].caption);
}

void IGI_MenuRelinquish(int event) {
    if (button_event(0x56, event, 0) == 1) IGI_Quit(0, 0, igi_zones()[0x56].caption);
}

void IGI_MenuSurrender(int event) {
    if (button_event(0x57, event, 0) == 1) IGI_Quit(0, 1, igi_zones()[0x57].caption);
}

void IGI_ZHandlerCOPLAY(int event) {
    auto& selected = ::dk::igi_shared.first_comms_box;
    if (event == 0) ::dk::IGI_DispCommsZone(0x44);
    else if (event == 1) {
        for (int index = 0; index < 7; ++index) {
            auto& player = comms_row(index);
            if (player.active && !teams()[player.team].type)
                player.active = 0;
        }
        if (selected != -1 && !comms_row(selected).active) selected = -1;
    } else if (left_down(event)) {
        const int row = (std::min)(6, wrapped_difference(::dk::igi_input.event_y, igi_zones()[0x44].top) / 18);
        if (comms_row(row).active) selected = row;
        zone_update(0x44);
    }
}

void IGI_ZHandlerCOMESS(int event) {
    if (event == 0) ::dk::IGI_DispCommsZone(0x45);
    else if (event == 1) {
        switch (::dk::igi_trail_panel.communications_mode) {
        case 0:
        case 1: {
            const bool checked = ::dk::igi_trail_panel.communications_mode == 0;
            for (int row = 0; row < 7; ++row) set_comms_message_box(row, checked);
            break;
        }
        case 2: set_comms_relation(4); break;
        case 3: set_comms_relation(2); break;
        case 4: set_comms_relation(1); break;
        case 5:
            for (int row = 0; row < 7; ++row) set_comms_message_box(row, comms_row(row).checked);
            break;
        }
    } else if (left_down(event)) {
        set_comms_mode(5);
        const auto row = static_cast<std::uint8_t>(wrapped_difference(::dk::igi_input.event_y, igi_zones()[0x45].top) / 18);
        IGI_SetCommsMessageBox(row, comms_row(row).checked == 0);
    }
}

void IGI_ZHandlerCORELA(int event) {
    if (event == 0) ::dk::IGI_DispCommsZone(0x46);
    else if (event == 1) zone_update(0x46);
    else if (left_down(event)) {
        const auto& zone = igi_zones()[0x46];
        const int col = wrapped_difference(::dk::igi_shared.mouse_x, zone.left) / 22;
        const int row = wrapped_difference(::dk::igi_shared.mouse_y, zone.top) / 18;
        const auto& entry = comms_row(row);
        if (!entry.active) return;
        // The original default branch reads an unwritten stack slot.
        int relation{};
        if (col == 0) relation = 1;
        else if (col == 1) relation = 2;
        else if (col == 2) relation = 4;
        Orders_QueueChangeAlly(view_team(), entry.team, relation);
    }
}

void IGI_SListUpdateSaveGames() {
    refresh_save_list();
}

int IGI_NoCurrentOperation() {
    return idle();
}

int IGI_PopUpRequested(int zone) {
    require(zone >= 0 && zone < 99, 0x3DA, original_data::str_005F89DC, original_data::str_005F89C4);
    auto& item = igi_zones()[zone];
    require(item.kind == 3, 0x3DB, original_data::str_005F8A28, original_data::str_005F8A00);
    return item.value;
}

void IGI_PopUpSetRequestedState(int zone, int requested) {
    popup_requested(zone, requested);
}

int IGI_TogglePopUp(int zone) {
    return toggle_popup(zone, true);
}

void IGI_TriggerOKWindow(void (* callback)(), const char* first, const char* second) {
    trigger_ok(callback, first, second);
}

void IGI_TriggerConfirmWindow(void (* callback)(int), const char* message) {
    trigger_confirm(callback, message);
}

void IGI_DoMissionCompleteWindow(int success) {
    trigger_ok(&::dk::IGI_OKHandlerExitToShell, igi_localized_labels[success ? 52 : 53], nullptr);
}

void IGI_DoOutOfSyncWindow() {
    trigger_ok(&::dk::IGI_OKHandlerExitToShell, ::dk::igi_localized_labels[54], ::dk::igi_localized_labels[55]);
}

void IGI_OKHandlerExitToShell() {
    ::dk::g_video_state = 0;
}

void IGI_DisplaySkip(int skip) {
    ::dk::igi_display_skip = skip;
    zone_update(0x52);
}

void IGI_ForceToolTipDisplay() {
    ::dk::igi_hover.force_tooltip = 1;
}

void IGI_TurnDebugModeOn() {
    ::dk::igi_shared.display_flags |= 1;
    const auto display = &::dk::Display_AddMessage;
    display(original_data::str_005F8BE4);
    display(original_data::str_005F8BF8);
    display(original_data::str_005F8C38);
    ::dk::g_trace_file = original_data::str_005F8C74;
    ::dk::g_trace_line = 0x4C7;
    ::dk::tlog(1, original_data::str_005F8C98);
}

void IGI_SimulateMouseEvent(int zone, int flags, int require_active) {
    if (require_active && !::dk::IGI_IsZoneActive(zone)) return;
    mouse_event_flags() = flags;
    ::dk::IGI_DoZoneOperation(zone, 2);
}

int IGI_GetFreeGlobalIndex(int team) {
    for (int i = 0; i < 30; ++i)
        if (!Trail_PeekFirst(&teams()[team].trails[i], nullptr, nullptr, nullptr, nullptr)) return i;
    return -1;
}

void IGI_ClearEditTrail() {
    igi_trail_panel.current_waypoint = nullptr;
    Trail_ClearTrail(&editing_trail());
}

void IGI_SetFullScreenMouseBounds() {
    Mouse_SetBounds(0, 0, Video_OffScreenXSize() - 1, Video_OffScreenYSize() - 1);
}

void IGI_LockMouseToZone(int zone) {
    const auto& item = igi_zones()[zone];
    Mouse_SetBounds(item.left, item.top, item.right, item.bottom);
}

void IGI_StdBtnToggle(int zone) {
    auto& item = igi_zones()[zone];
    require(item.kind == 0, 0x597, original_data::str_005F8D68, original_data::str_005F8D40);
    auto& value = item.value;
    value = value != 1;
}

void IGI_SetStdBtnAvailability(int zone, int available) {
    require(zone >= 0 && zone < 99, 0x5A6, original_data::str_005F8DA4, original_data::str_005F8D8C);
    auto& item = igi_zones()[zone];
    require(item.kind == 0, 0x5A7, original_data::str_005F8DF0, original_data::str_005F8DC8);
    auto& value = item.available;
    if (value != available) {
        value = available;
        zone_update(zone);
    }
}

void IGI_StdBtnTurnOn(int zone) {
    set_button(zone, true);
}

void IGI_StdBtnTurnOff(int zone) {
    set_button(zone, false);
}

void IGI_StdBtnSetOnOff(int zone, int on) {
    require(zone >= 0 && zone < 99, 0x5D6, original_data::str_005F8F3C, original_data::str_005F8F24);
    if (zone < 0 || zone >= 99) return;
    require(igi_zones()[zone].kind == 0, 0x5D7, original_data::str_005F8F88, original_data::str_005F8F60);
    set_button(zone, on != 0);
}

int IGI_StdBtnHnd(int zone, int event, int mode) {
    switch (event) {
    case 0:
        ::dk::IGI_DispStdBtn(zone);
        return 0;
    case 1:
        if (!mode) set_button(zone, false);
        return 0;
    case 2:
        if (mouse_event_flags() != 0x200 && mouse_event_flags() != 0x2000) return 0;
        if (!igi_zones()[zone].available) {
            std_message(96);
            return 0;
        }
        std_message(26);
        switch (mode) {
        case 0:
        case 1:
            set_button(zone, true);
            return 1;
        case 2:
            if (igi_zones()[zone].value == 1) {
                set_button(zone, false);
                return 2;
            }
            set_button(zone, true);
            return 1;
        case 3:
            return 1;
        default:
            return 0;
        }
    case 3:
        igi_zones()[zone].value = 0;
    }
    return 0;
}

void IGI_SliderUpdateUserValue(int zone) {
    update_slider(slider(zone));
}

void IGI_SliderSetUserValue(int zone, std::uint16_t value, std::uint8_t update) {
    auto& item = slider(zone);
    item.value = (std::min)(value, item.maximum);
    item.offset = item.maximum ? static_cast<std::uint16_t>(wrapped_product(item.span, item.value) / item.maximum) : 0;
    if (update) update_slider(item);
    zone_update(zone);
}

void IGI_SliderEventAndUpdate(int zone, int event) {
    if (event == 1) {
        auto& item = slider(zone);
        if (!item.dragging) return;
        if (::dk::igi_input.mouse_buttons & 1) {
            const auto offset = static_cast<std::uint16_t>(::dk::igi_input.mouse_x - igi_zones()[zone].left);
            if (item.maximum == 3 && item.span > 1) {
                const std::uint32_t denom = static_cast<std::uint32_t>(item.span - 1);
                const std::uint32_t clamped = (std::min<std::uint32_t>)(offset, denom);
                const auto snapped_value = static_cast<std::uint16_t>(
                    (std::min<std::uint32_t>)(item.maximum, (wrapped_product(item.maximum, clamped) + denom / 2U) / denom));
                const auto snapped_offset = static_cast<std::uint16_t>(wrapped_product(item.span, snapped_value) / item.maximum);
                if (item.offset == snapped_offset) return;
                item.offset = snapped_offset;
                zone_update(zone);
                if (item.live_update) update_slider(item);
            } else {
                if (item.offset == offset) return;
                item.offset = offset;
                zone_update(zone);
                if (item.live_update) update_slider(item);
            }
        } else {
            update_slider(item);
            if (item.maximum == 3) {
                item.offset = static_cast<std::uint16_t>(wrapped_product(item.span, item.value) / item.maximum);
                zone_update(zone);
            }
            IGI_SetFullScreenMouseBounds();
            item.dragging = 0;
            pending_operation() = 0;
        }
    } else if (event == 2 && mouse_event_flags() == 0x40 && idle()) {
        const auto& geometry = igi_zones()[zone];
        Mouse_SetBounds(geometry.left, geometry.top, geometry.right, geometry.bottom);
        slider(zone).dragging = 1;
        pending_operation() = 4;
    }
}

void IGI_RightClickDeselect() {
    if (action_mode() != 9) {
        auto*& waypoint = ::dk::igi_trail_panel.current_waypoint;
        if (::dk::igi_shared.mfd_mode == 3 && waypoint) waypoint = nullptr;
        else if (!first_selected_unit() && !selected_building()) change_mfd(1);
        else {
            clear_selected();
            clear_building();
        }
    }
    set_action(0);
}

void IGI_SetTenacity(int value) {
    queue_behavior(&::dk::Orders_QueueSetTenacity, value);
}

void IGI_SetSelfPres(int value) {
    queue_behavior(&::dk::Orders_QueueSetSelfPreservation, value);
}

void IGI_SetAutonomy(int value) {
    queue_behavior(&::dk::Orders_QueueSetAutonomy, value);
}

void IGI_SetViewTeamResource(int resource) {
    ::dk::igi_resource_team = static_cast<std::uint8_t>(resource);
}

void IGI_ChangeDigitalVolume(std::uint16_t volume) {
    Sound_SetDigitalVolume(volume & 0xFFFF);
    adv::SetInt("Sound", "EffectsVolume", Sound_GetDigitalVolume());
}

void IGI_ChangeVoiceVolume(std::uint16_t volume) {
    Sound_SetVoiceVolume(volume & 0xFFFF);
    adv::SetInt("Sound", "VoiceVolume", Sound_GetVoiceVolume());
}

void IGI_ChangeMusicVolume(std::uint16_t volume) {
    Sound_SetCdVolume(volume & 0xFFFF);
    if (Sound_RedbookOn()) adv::SetInt("Sound", "MusicVolume", Sound_GetCdVolume());
}

void IGI_ChangeGameSpeed(std::uint16_t tier) {
    const int speed = tier_to_game_speed(static_cast<int>(tier));
    Orders_QueueGameSpeed(speed);
    if (!multiplayer()) adv::SetInt("Game", "Speed", speed);
}

void IGI_ChangeScrollSpeed(std::uint16_t speed) {
    ::dk::igi_shared.scroll_speed = static_cast<std::uint16_t>(speed);
}

BUILDING* IGI_GetFirstActiveBuilding() {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &selected_units());
    while (auto* unit = Iterate_UnitNextList(&iterator))
        if (auto* building = BuildId_Ptr(&unit->service_building)) return building;
    return nullptr;
}

int IGI_OverLimit(int x1, int x2, int y1, int y2, int limit) {
    return signed_magnitude(wrapped_difference(x1, x2)) > limit || signed_magnitude(wrapped_difference(y1, y2)) > limit;
}

void IGI_ClearActionModesOnSelect() {
    clear_action_modes();
}

void IGI_DoActionsOnUnitSelect() {
    actions_on_select();
}

void IGI_GroupSelectUnits(int left, int top, int right, int bottom, UNIT_TYPE* type) {
    group_select(left, top, right, bottom, type);
}

void IGI_GroupSelectUnitsInPixelRect(int left, int top, int right, int bottom, UNIT_TYPE* type) {
    if (right < left) std::swap(left, right);
    if (bottom < top) std::swap(top, bottom);
    IGI_GroupSelectUnits(wrapped_difference(left, -12) / 24, wrapped_difference(top, -12) / 24,
                         right / 24, bottom / 24, type);
}

int IGI_GetFireMode() {
    return action_mode() == 3 ? 0 : action_mode() == 4 ? 1 : 2;
}

void IGI_TriggerUnitSpecialFunction() {
    if (!first_selected_unit()) return;
    if (Units_ListSize(&selected_units()) == 1 && Units_HasBuildingPackage(first_selected_unit())) {
        set_action(9);
        ::dk::igi_build_panel.selected_type = static_cast<std::uint16_t>(first_selected_unit()->package->equivalent_type);
    } else if (::dk::igi_selection_summary.morph) set_action(10);
    else if (::dk::igi_selection_summary.all_phased)
        ::dk::Orders_QueueUnPhase(view_team(), &selected_units());
    else ::dk::Orders_QueueUnitSpecFunc(view_team(), &selected_units());
}

void IGI_DoSaveFile(int proceed) {
    if (proceed) save_current_file();
}

void IGI_ZHandlerMELOAD(int event) {
    zone_update(5);
    if (button_event(5, event, 0) != 1) return;
    prepare_save_name(30);
    char path[0x104]{};
    make_save_path(path, original_data::str_005F9DE8, original_data::str_005F9DE4, original_data::str_005F9DDC);
    const int result = Save_IsGameShellOnly(path) ? 1 : Save_ReadGame(path, 0);
    if (result == 2) {
        ::dk::g_video_state = 7;
        Save_SetReadGame(path);
    } else if (result == 1) std_message(31);
    else if (result == 3) std_message(32);
}

void IGI_ZHandlerMESAVE(int event) {
    zone_update(6);
    if (button_event(6, event, 0) != 1) return;
    prepare_save_name(33);
    auto* path = ::dk::igi_save_path;
    make_save_path(path, original_data::str_005F9DF8, original_data::str_005F9DF4, original_data::str_005F9DEC);
    if (::_access(path, 0) == 0)
        trigger_confirm(&::dk::IGI_DoSaveFile, ::dk::igi_localized_labels[1]);
    else save_current_file();
}

void IGI_ZHandlerMEDELE(int event) {
    zone_update(7);
    if (button_event(7, event, 0) != 1) return;
    char path[0x104]{};
    make_save_path(path, original_data::str_005F9E08, original_data::str_005F9E04, original_data::str_005F9DFC);
    ::_unlink(path);
    refresh_save_list();
}

void IGI_FreeScrollLists() {
    free_scroll_lists();
}

void IGI_CloseEvent() {
#ifdef DARKREIGN_PORTMASTER
    Input_SetTextFocus(false);
#endif
    free_scroll_lists();
}

void IGI_InitPauseHandler() {
    ::dk::igi_sound_queue.count = 0;
}

void IGI_RetryPause() {
    auto& queued = ::dk::igi_sound_queue.count;
    if (!multiplayer() || queued != 1) return;
    const auto* name = ::dk::igi_sound_queue.name;
    const int state = ::dk::igi_sound_queue.state;
    queued = process_pause(name, state, multiplayer());
    if (!queued) change_enabled(2, state != 0);
}

void IGI_ZHandlerOKBACK(int event) {
    if (event == 0) {
        zone_update(14);
        draw_misc(14);
    } else if (event == 5) {
        require(igi_zones()[14].kind == 3, 0x3DB, original_data::str_005F8A28, original_data::str_005F8A00);
        if (igi_zones()[14].value) toggle_popup(14, false);
    }
}

void IGI_ZHandlerOKBUTT(int event) {
    zone_update(13);
    if (button_event(13, event, 0) == 1) {
        change_enabled(14, 0);
        if (const auto callback = ::dk::igi_dialogs.notice_action) callback();
    }
}

void IGI_ZHandlerCFBACK(int event) {
    if (event == 0) {
        zone_update(17);
        draw_misc(17);
    } else if (event == 3 || event == 4) {
        if (!multiplayer()) ::dk::g_video_state = event == 3 ? 4 : 3;
    } else if (event == 5) {
        require(igi_zones()[17].kind == 3, 0x3DB, original_data::str_005F8A28, original_data::str_005F8A00);
        if (igi_zones()[17].value) toggle_popup(17, false);
    }
}

void IGI_ZHandlerCFBUTY(int event) {
    confirm_button(event, 15, 1);
}

void IGI_ZHandlerCFBUTN(int event) {
    confirm_button(event, 16, 0);
}

void IGI_ZHandlerAPSELL(int event) {
    action_button(event, 0x17, 0xB);
}

void IGI_ZHandlerAPPOWE(int event) {
    action_button(event, 0x18, 0xC);
}

void IGI_ZHandlerAPREPA(int event) {
    action_button(event, 0x19, 0xD);
}

void IGI_ZHandlerAPCRED(int event) {
    if (event == 0) draw_misc(0x1A);
    else if (event == 1) {
        const auto resource = ::dk::igi_resource_team;
        IGI_ApproachResourceValue(teams()[resource].credits, &::dk::igi_resource_amount);
        if (igi_zones()[0x1A].value != ::dk::igi_resource_amount) zone_update(0x1A);
    } else if (left_down(event)) IGI_DoForcedWaterSale();
}

void IGI_ZHandlerAPFIRE(int event) {
    mode_button(event, 0x1B, 3);
}

void IGI_ZHandlerAPNOMV(int event) {
    mode_button(event, 0x1C, 4);
}

void IGI_ZHandlerAPSTOP(int event) {
    if (event == 0) ::dk::IGI_DispTopBtn(0x1D);
    else if (event == 1) set_button(0x1D, false);
    else if (left_down(event)) {
        set_action(0);
        set_button(0x1D, true);
        if (first_selected_unit())
            ::dk::Orders_QueueStop(view_team(), &selected_units());
    }
}

void IGI_ZHandlerAPBUIL(int event) {
    panel_button(event, 0x1E, 1);
}

void IGI_ZHandlerAPCOMM(int event) {
    panel_button(event, 0x21, 4);
}

void IGI_ZHandlerAPMENU(int event) {
    panel_button(event, 0x22, 5);
}

void IGI_ZHandlerAPORDE(int event) {
    panel_button(event, 0x1F, 2);
}

void IGI_ZHandlerAPSPEC(int event) {
    panel_button(event, 0x23, 6);
}

void IGI_ZHandlerBUPGUP(int event) {
    page_build_list(event, 0x28, -250);
}

void IGI_ZHandlerBUPGDN(int event) {
    page_build_list(event, 0x29, 250);
}

void IGI_ZHandlerORBASI(int event) {
    // Advanced: the merged orders tab has no Basic/Advanced bar.
    (void)event;
}

void IGI_ZHandlerORADVA(int event) {
    (void)event;
}

void IGI_ZHandlerORORD1(int event) {
    orders_button(event, 0x2F, 0);
}

void IGI_ZHandlerORORD2(int event) {
    orders_button(event, 0x30, 1);
}

void IGI_ZHandlerORORD3(int event) {
    orders_button(event, 0x31, 2);
}

void IGI_ZHandlerORSETD(int event) {
    if (button_event(0x38, event, 0) == 1 && first_selected_unit())
        ::dk::Orders_QueueChangeTacticalAi(
            view_team(), ::dk::igi_selection_summary.autonomy, ::dk::igi_selection_summary.tenacity, ::dk::igi_selection_summary.preservation);
}

void IGI_ZHandlerTRBASI(int event) {
    // Advanced: the merged trail tab has no Basic/Advanced bar.
    (void)event;
}

void IGI_ZHandlerTRADVA(int event) {
    (void)event;
}

void IGI_ZHandlerTRMOVE(int event) {
    if (button_event(0x3B, event, 3) == 1) {
        ::dk::igi_trail_panel.editing = 0;
        set_action(6);
    }
}

void IGI_ZHandlerTRDELO(int event) {
    if (button_event(0x3D, event, 0) != 1) return;
    auto*& waypoint = ::dk::igi_trail_panel.current_waypoint;
    if (waypoint) waypoint = ::dk::Trail_RemoveMoveAndFire(&editing_trail(), waypoint);
    set_action(0);
}

void IGI_ZHandlerCOVALU(int event) {
    if (event == 0) ::dk::IGI_DisplayEditZone(0x49);
    else if (event == 2) IGI_ProcessEditZoneEvents(0x49);
}

void IGI_HandlePause(const char* name, int state) {
    auto& queued = ::dk::igi_sound_queue.count;
    const bool multi = multiplayer();
    int retry = process_pause(name, state, multi);
    if (!multi) queued = 0;
    if (!retry) {
        change_enabled(2, state != 0);
        retry = queued;
    }
    queued = retry;
}

void IGI_ZHandlerMETEXT(int event) {
    zone_update(8);
    if (event == 0) ::dk::IGI_DisplayEditZone(8);
    else if (event == 2) IGI_ProcessEditZoneEvents(8);
}

void IGI_ZHandlerMEPGUP(int event) {
    page_save_list(event, true);
}

void IGI_ZHandlerMEPGDN(int event) {
    page_save_list(event, false);
}

void IGI_ZHandlerMEPOPU(int event) {
    if (button_event(0x4F, event, 0) == 1)
        toggle_popup(12, false);
}

void IGI_ZHandlerMESOUN(int event) {
    slider_event(0x50, event);
}

void IGI_ZHandlerMEVOIC(int event) {
    slider_event(0x62, event);
}

void IGI_ZHandlerMEMUSI(int event) {
    slider_event(0x51, event);
}

void IGI_ZHandlerMEGAME(int event) {
    slider_event(0x52, event);
}

void IGI_ZHandlerMESCRL(int event) {
    slider_event(0x53, event);
}

void IGI_ClearEventSpecificInfo() {
    ::dk::igi_input.click_tile_x = 0;
    igi_input.clicked_unit = nullptr;
    ::dk::igi_input.click_tile_y = 0;
    igi_input.clicked_building = nullptr;
    igi_input.clicked_waypoint = nullptr;
}

} // namespace dk
