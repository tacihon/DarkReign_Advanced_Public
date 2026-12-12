#include "igiinit.h"
#include "adv_attackmove.h"
#include "adv_settings.h"
#include "dk_data.h"
#include "igidisp.h"
#include "igievnt.h"
#include "tlog.h"

#include "buildid.h"
#include "dk_globals.h"
#include "igizone.h"
#include "mlstring.h"
#include "net.h"
#include "sound.h"
#include "trail.h"
#include "unitlist.h"

#include <cstring>
#include <initializer_list>

namespace dk {
namespace {

int igi_initialized_storage{};
inline auto& igi_initialized() noexcept { return igi_initialized_storage; }
auto& igi_localized_strings() noexcept { return igi_localized_labels; }
inline auto& igi_unit_groups() noexcept { return ::dk::g_unit_groups; }
inline auto& igi_selection() noexcept { return ::dk::g_selected_units; }
inline auto& igi_building_selection() noexcept { return ::dk::g_selected_building; }
inline auto& igi_trail() noexcept { return ::dk::g_editing_trail; }
inline int& igi_viewed_team() noexcept { return ::dk::g_viewing_team; }
inline auto& first_comms_box() noexcept { return ::dk::igi_shared.first_comms_box; }
inline const char*& init_log_file() noexcept { return ::dk::g_trace_file; }
inline int& init_log_line() noexcept { return ::dk::g_trace_line; }

auto& comms_boxes() noexcept { return igi_comms_slots; }

void localize() {
    for (int i = 0; i < 58; ++i) {
        const auto* key = original_data::igi_key_names[i];
        igi_localized_strings()[i] = MLString_KeyLookupPtrDef(key, 1, key);
    }
}

void free_global_info() {
    for (auto& group : igi_unit_groups()) Units_ListClose(&group);
    Units_ListClose(&igi_selection());
    Trail_ClearTrail(&igi_trail());
}

void save_user_settings() {
    // Advanced: the volumes are the player's, not the mission's: kept as they are
    // (the stock "+1" here raised the sound volume by one on every mission or load)
    // and written to dkreign_Advanced.ini [Sound].
    if (Sound_DigitalOn()) {
        ::dk::tactics_settings.digital_volume = static_cast<unsigned>(Sound_GetDigitalVolume());
        adv::SetInt("Sound", "EffectsVolume", Sound_GetDigitalVolume());
        adv::SetInt("Sound", "VoiceVolume", Sound_GetVoiceVolume());
    }
    if (Sound_RedbookOn()) adv::SetInt("Sound", "MusicVolume", Sound_GetCdVolume());
    if (!::dk::NET_multiplay()) adv::SetInt("Game", "Speed", ::dk::tactics_settings.speed);
    adv::Save();
    ::dk::tactics_settings.scroll_speed = static_cast<std::uint16_t>(::dk::igi_shared.scroll_speed + 1U);
}

void log_comms_box(int team, int position) {
    init_log_file() = original_data::str_005C975C;
    init_log_line() = 0xB5;
    ::dk::tlog(
        0x10, original_data::str_005C9780, team, position);
}

} // namespace

void IGI_InitMLSupport() {
    localize();
}

void IGI_InitGlobalInfo() {
    reinterpret_cast<std::uint32_t&>(::dk::igi_shared.mfd_mode) = 0;
    reinterpret_cast<std::uint32_t&>(::dk::g_igi_action_mode) = 0;
    ::dk::igi_hover.show_tooltip = 0;
    ::dk::igi_hover.force_tooltip = 0;
    const auto viewed_team_byte = static_cast<std::uint8_t>(igi_viewed_team());
    igi_shared.first_unit = nullptr;
    igi_shared.building = nullptr;
    reinterpret_cast<std::uint32_t&>(::dk::igi_shared.popup) = 0;
    ::dk::igi_resource_team = viewed_team_byte;
    reinterpret_cast<std::uint32_t&>(::dk::igi_shared.message_count) = 0;
    BuildId_Clear(&igi_building_selection());
    Units_ListInit(&igi_selection());
    for (auto& group : igi_unit_groups()) Units_ListInit(&group);

    igi_blip_jump = {-1, -1, -1, -1, 0};
    reinterpret_cast<std::uint32_t&>(::dk::igi_shared.current_operation) = 0;
    reinterpret_cast<std::uint32_t&>(::dk::igi_shared.pending_operation) = 0;
    ::dk::igi_resource_bar_head = 0;
    int viewed_team = igi_viewed_team();
    igi_resource_bar_tail = igi_resource_bar_reserved = igi_resource_bar_displayed = 0;
    ::dk::igi_shared.scroll_speed = 0;
    ::dk::igi_build_panel.selected_type = 0;
    ::dk::igi_build_panel.mode = 0;
    ::dk::igi_build_panel.show_upgrades = 0;
    igi_last_spied_building = nullptr;
    igi_pressed_build_index = -1;
    ::dk::igi_resource_amount = teams()[viewed_team].credits;

    for (auto& box : comms_boxes()) box.active = 0;
    first_comms_box() = -1;
    for (int team = 0, position = 0; team < 8 && position < 7; ++team) {
        if (team == viewed_team || teams()[team].type == 0) continue;
        log_comms_box(team, position);
        auto& box = comms_boxes()[position];
        box.active = 1;
        box.team = team;
        ::dk::IGI_SetCommsMessageBox(position, 1); // IGI_SetCommsMessageBox
        viewed_team = igi_viewed_team();
        if (first_comms_box() == -1) first_comms_box() = position;
        ++position;
    }

    // Advanced: [Display] AdvancedTabs=1 (default) opens the order and path tabs
    // in their advanced view; the tab bar can still switch back.
    const bool advanced_tabs = adv::GetInt("Display", "AdvancedTabs", 1, 0, 1) == 1;
    adv::AttackMove_Reset();
    IGI_AdvClearBuildingGroups();
    ::dk::igi_build_panel.advanced_orders = advanced_tabs ? 1 : ::dk::tactics_settings.advanced_panel;
    igi_trail_panel.current_waypoint = nullptr;
    ::dk::igi_trail_panel.communications_mode = 5;
    ::dk::igi_trail_panel.waypoint_mode = 2;
    ::dk::igi_trail_panel.name_sequence = 1;
    igi_trail_panel.selected_row = -1;
    Trail_InitTrail(&igi_trail());
    const auto settings_byte = ::dk::tactics_settings.advanced_panel;
    igi_trail_panel.selected_trail = nullptr;
    ::dk::igi_trail_panel.waypoint_modes[1] = 0;
    ::dk::igi_trail_panel.advanced = advanced_tabs ? 1 : settings_byte;
    ::dk::igi_trail_panel.editing = 0;
    ::dk::igi_dialogs.quit_marked = 0;
    ::dk::igi_dialogs.notice_first[0] = 0;
    ::dk::igi_dialogs.notice_second[0] = 0;

    auto& panel_flags = ::dk::igi_shared.display_flags;
    auto flags = static_cast<std::uint8_t>(panel_flags & 0xFE);
    ::dk::igi_dialogs.notice_action = nullptr;
    ::dk::igi_trail_panel.waypoint_modes[0] = 2;
    ::dk::igi_trail_panel.waypoint_modes[2] = 1;
    panel_flags = flags;
    for (const auto mask : {0xFD, 0xFB, 0xF7, 0xEF, 0xBF}) {
        flags = static_cast<std::uint8_t>(flags & mask);
        panel_flags = flags;
    }
    const auto secondary_flags = igi_secondary_flags;
    flags &= 0xDF;
    panel_flags = flags;
    igi_secondary_flags = static_cast<std::uint8_t>(secondary_flags & 0xFE);
    flags &= 0x7F;
    panel_flags = flags;
    igi_frame_timing = {};
    for (auto& coordinate : igi_map_bookmarks) coordinate = -1;
    igi_quick_bookmark_x = ::dk::view_pixel_origin.x;
    igi_quick_bookmark_y = ::dk::view_pixel_origin.y;
}

void IGI_FreeGlobalInfo() {
    free_global_info();
}

void IGI_SaveUserSettings() {
    save_user_settings();
}

void IGI_Init() {
    if (igi_initialized() == 1) return;
    igi_initialized() = 1;
    localize();
    IGI_InitGlobalInfo();
    IGI_InitZone();
    ::dk::IGI_InitDisp(); // IGI_InitDisp
    ::dk::IGI_InitEvent(); // IGI_InitEvent
}

void IGI_Close() {
    if (!igi_initialized()) return;
    save_user_settings();
    ::dk::IGI_CloseEvent(); // IGI_CloseEvent
    ::dk::IGI_CloseDisp(); // IGI_CloseDisp
    IGI_CloseZone();
    free_global_info();
    igi_initialized() = 0;
}

} // namespace dk
