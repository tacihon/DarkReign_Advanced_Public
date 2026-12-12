#include "tactics.h"
#include "adv_settings.h"
#ifdef DARKREIGN_PORTMASTER
#include "handheld_input.h"
#include <cmath>
#endif
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#include <unistd.h>
#include <SDL3/SDL.h>
#endif
#include <cstdlib>
#ifdef _WIN32
#include <io.h>
#include <mmsystem.h>
#endif
#include "me_main.h"
#include "debug.h"
#include "edit.h"
#include "error.h"
#include "igievnt.h"
#include "mm_instant_entry.h"
#include "net.h"
#include "net_round.h"
#include "net_session.h"
#include "net_slot.h"
#include "tlog.h"

#include "igidisp.h"
#include "pathsrch_process.h"
#include "tfparse.h"
#include "ai.h"
#include "anim.h"
#include "ap.h"
#include "backbuf.h"
#include "blip.h"
#include "bmp.h"
#include "build.h"
#include "buildid.h"
#include "codemsg.h"
#include "cre.h"
#include "cursor.h"
#include "damage.h"
#include "display.h"
#include "dk_globals.h"
#include "effects.h"
#include "endcond.h"
#include "event.h"
#include "expl.h"
#include "fog.h"
#include "font.h"
#include "gamemsg.h"
#include "gameplay_layout.h"
#include "graph.h"
#include "id.h"
#include "igiinit.h"
#include "input.h"
#include "iterate.h"
#include "key.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "mlstring.h"
#include "mouse.h"
#include "mp_teams.h"
#include "orders.h"
#include "ovl.h"
#include "packman.h"
#include "palstuff.h"
#include "parts.h"
#include "path.h"
#include "pathsrch.h"
#include "pcx.h"
#include "phaseeff.h"
#include "prereq.h"
#include "random.h"
#include "sdl_video_options.h"
#include "region.h"
#include "save.h"
#include "seemap.h"
#include "shell.h"
#include "sortdisp.h"
#include "sound.h"
#include "sprite.h"
#include "str.h"
#include "swave.h"
#include "syncstr.h"
#include "team.h"
#include "textfile.h"

#include <string>
#include "tfbuild.h"
#include "tfgen.h"
#include "tfovl.h"
#include "tfscen.h"
#include "tftact.h"
#include "tfunit.h"
#include "tfweapon.h"
#include "tile.h"
#include "timer.h"
#include "trail.h"
#include "unitinit.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "unitproc.h"
#include "utils.h"
#include "video.h"
#include "vortex.h"
#include "weapon.h"

#ifdef _WIN32
#include <Windows.h>
#endif
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>

namespace dk {

#ifdef _WIN32
tagMSG tactics_window_message{};
#endif

struct TACTICS_TIMER {
    std::uint32_t flags, interval;
    std::uint32_t unknown_0x08[2];
    std::uint32_t last;
};

namespace {

int progress_count_storage{};
inline auto& progress_count() noexcept { return progress_count_storage; }
int progress_steps_storage{};
inline auto& progress_steps() noexcept { return progress_steps_storage; }
int progress_x_storage{};
inline auto& progress_x() noexcept { return progress_x_storage; }
int progress_y_storage{};
inline auto& progress_y() noexcept { return progress_y_storage; }
int progress_active_storage{};
inline auto& progress_active() noexcept { return progress_active_storage; }
TILE_BITMAP progress_bitmap_storage{};
inline auto& progress_bitmap() noexcept { return progress_bitmap_storage; }
int frame_skipping_storage{};
inline auto& frame_skipping() noexcept { return frame_skipping_storage; }
int sync_acquire_storage{};
inline auto& sync_acquire() noexcept { return sync_acquire_storage; }
inline int& base_authorized() noexcept { return ::dk::g_original_authorized; }
inline int& expansion_authorized() noexcept { return ::dk::g_expansion_authorized; }
inline auto& benchmark_enabled() noexcept { return ::dk::tactics_run_options.benchmark_enabled; }
inline auto& benchmark_cycles() noexcept { return ::dk::tactics_run_options.benchmark_cycles; }
inline auto& speed() noexcept { return ::dk::tactics_settings.speed; }
int previous_speed = -1;
int saved_network_speed_storage{};
inline auto& saved_network_speed() noexcept { return saved_network_speed_storage; }
auto& network_interval() noexcept { return tactics_timing.network_interval; }
auto& frame_interval() noexcept { return tactics_timing.frame_interval; }
auto& timing_budget() noexcept { return tactics_timing.budget; }
auto& timing_epoch() noexcept { return tactics_timing.epoch; }
inline const char*& tactics_log_source() noexcept { return ::dk::g_trace_file; }
inline int& tactics_log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& tactics_error_source() noexcept { return ::dk::g_error_file; }
inline int& tactics_error_line() noexcept { return ::dk::g_error_line; }
int application_ending_storage{};
inline auto& application_ending() noexcept { return application_ending_storage; }
#ifdef _WIN32
auto& win_message() noexcept { return tactics_window_message; }
using Peek = BOOL (WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
#endif
inline int& current_video_state() noexcept { return ::dk::g_video_state; }
inline int& viewed_team() noexcept { return ::dk::g_viewing_team; }
inline auto& menu_team_flags() noexcept { return ::dk::game_rule_flags; }
inline auto& menu_flag_a() noexcept { return ::dk::g_editing_flags; }
inline auto& menu_flag_b() noexcept { return ::dk::tactics_run_options.paused; }
inline auto& display_cycles() noexcept { return ::dk::display_cycle_count; }
inline auto& game_window() noexcept { return ::dk::g_game_window; }
inline auto& base_initialized() noexcept { return ::dk::tactics_run_options.base_initialized; }
inline auto& common_initialized() noexcept { return ::dk::tactics_run_options.common_initialized; }
inline auto& game_initialized() noexcept { return ::dk::tactics_run_options.game_initialized; }
inline auto& close_statistics() noexcept { return ::dk::tactics_run_options.close_statistics; }
inline auto& statistics_file() noexcept { return ::dk::tactics_run_options.statistics_file; }
inline auto& benchmark_file() noexcept { return ::dk::tactics_run_options.benchmark_file; }
inline int& mono_active() noexcept { return ::dk::g_mono_screen_active; }
int game_timing_storage[4]{};
inline auto& game_timing() noexcept { return game_timing_storage; }
inline auto& game_setting() noexcept { return ::dk::g_game_tech_level; }
inline int& instant_action() noexcept { return ::dk::g_instant_action; }
auto& game_pack_class() noexcept { return tactics_pack_classes[2]; }
auto& alternate_pack_class() noexcept { return tactics_pack_classes[3]; }
inline auto& scenario_directory() noexcept { return ::dk::g_scenario_directory_type; }
inline auto& definition_root() noexcept { return ::dk::tactics_save_state.definition_root; }
inline int& expansion_game() noexcept { return ::dk::g_active_expansion_rules; }
inline int& expansion_rules() noexcept { return ::dk::g_expansion_capability; }
inline auto& game_mode_flags() noexcept { return ::dk::tactics_save_state.campaign_warnings; }
auto& warn_scan_needed() noexcept { return reinterpret_cast<std::uint8_t&>(building_warning_scan); }
auto& warn_type_found() noexcept { return reinterpret_cast<std::uint8_t&>(building_warning_found); }
auto& prior_required_building() noexcept { return reinterpret_cast<std::uint8_t&>(building_warning_prior); }
inline auto& warning_type() noexcept { return ::dk::tactics_save_state.warning_unit_type; }
inline auto tactics_messages() noexcept { return std::span<GAME_MSG*, 4>(::dk::game_message_slots + 57, 4); }
inline auto& check_end_conditions() noexcept { return ::dk::tactics_run_options.check_end_conditions; }
inline auto& won_message() noexcept { return ::dk::game_message_slots[16]; }
inline auto& lost_message() noexcept { return ::dk::game_message_slots[17]; }
constexpr const auto* window_class_name = original_data::str_005C54D8;
using Show = BOOL (WINAPI*)(HWND, int);
inline auto& bypass_exception_handler() noexcept { return ::dk::tactics_run_options.bypass_exception_handler; }
inline auto& skip_shell() noexcept { return ::dk::tactics_run_options.skip_shell; }
inline int& single_player() noexcept { return ::dk::g_single_player; }
inline auto& window_mode() noexcept { return ::dk::tactics_run_options.window_mode; }
inline auto& digital_enabled() noexcept { return ::dk::tactics_run_options.digital_enabled; }
inline auto& redbook_enabled() noexcept { return ::dk::tactics_run_options.redbook_enabled; }
inline auto& sound_cache_kb() noexcept { return ::dk::tactics_settings.sound_cache_kb; }
std::uint32_t gameplay_profile_storage[3]{};
inline auto& gameplay_profile() noexcept { return gameplay_profile_storage; }
std::uint32_t display_profile_storage[3]{};
inline auto& display_profile() noexcept { return display_profile_storage; }
inline auto& local_orders() noexcept { return ::dk::g_primary_orders; }
inline auto& secondary_orders() noexcept { return ::dk::g_secondary_orders; }
inline auto& benchmark_next_cycle() noexcept { return ::dk::tactics_run_options.benchmark_next_cycle; }
auto& round_active() noexcept { return tactics_timing.round_active; }
auto& round_poll() noexcept { return tactics_timing.round_poll; }
auto& round_running() noexcept { return tactics_timing.round_running; }
auto& round_ready() noexcept { return tactics_timing.round_ready; }
auto& round_elapsed() noexcept { return tactics_timing.round_elapsed; }
std::uint8_t round_backoff_storage{};
inline auto& round_backoff() noexcept { return round_backoff_storage; }
inline auto& allow_surrender() noexcept { return ::dk::game_rule_flags[4]; }
int cd_message_read_storage{};
inline auto& cd_message_read() noexcept { return cd_message_read_storage; }
inline int& cd_present() noexcept { return ::dk::g_check_game_cd; }
std::uint16_t shell_expansion_authorized_storage{};
inline auto& shell_expansion_authorized() noexcept { return shell_expansion_authorized_storage; }
inline auto& network_start_mode() noexcept { return ::dk::g_network_start_mode; }
inline auto& thaw_session() noexcept { return ::dk::g_resume_network_session; }

constexpr char edition_section[] = "DarkReignRE";
constexpr char edition_key[] = "Edition";
constexpr char original_edition[] = "Original";
constexpr char expansion_edition[] = "Expansion";
char edition_config_path[MAX_PATH]{};
bool prefer_expansion{};

void read_edition_preference(const char* config_path) {
    strmcpy(edition_config_path, config_path, sizeof(edition_config_path));
    char edition[32]{};
    GetPrivateProfileStringA(edition_section, edition_key, original_edition, edition,
                             sizeof(edition), edition_config_path);
    prefer_expansion = lstrcmpiA(edition, expansion_edition) == 0;
}

std::string cd_message_body;
std::string cd_message_title;

void set_scenario_paths() {
    const auto* name = ::dk::scenario_paths.name;
    auto* path = ::dk::scenario_paths.directory;
    Utils_MakeFN(path, ::dk::tactics_save_state.scenarios_directory, name, original_data::str_005C662C,
                 original_data::str_005C6628, original_data::str_005C6624);
    Utils_MakeFN(::dk::scenario_paths.definition, path, original_data::str_005C663C, original_data::str_005C6638,
                 name, original_data::str_005C6630);
    Utils_MakeFN(::dk::scenario_paths.map, path, original_data::str_005C664C, original_data::str_005C6648,
                 name, original_data::str_005C6640);
    Utils_MakeFN(::dk::scenario_paths.preview, path, original_data::str_005C6660, original_data::str_005C665C,
                 original_data::str_005C6654, original_data::str_005C6650);
}

template<class... Args>
void trace(int level, int line, const char* source, const char* message, Args... args) {
    tactics_log_source() = source;
    tactics_log_line() = line;
    ::dk::tlog(level, message, args...);
}

void report_invalid_state(int line, const char* source, const char* message) {
    tactics_error_source() = source;
    tactics_error_line() = line;
    ::dk::_error(4, message);
}

void close_team_data() {
    for (auto& team : teams()) {
        for (auto& trail : team.trails) Trail_ClearTrail(&trail);
        Units_ListClose(&team.unit_list);
    }
}

void check_address_node(bool condition, int line, const char* source, const char* expression) {
    if (!condition) ::dk::Debug_Assert(
        line, source, expression);
}

int compare_address_names(const char* first, const char* second) {
    return (::_stricmp)(first, second);
}

void log_duplicate_unit_base(UNIT& unit, BUILD_ID& handle, int line, const char* source, const char* fmt) {
    if (const auto* base = BuildId_Ptr(&handle)) {
        trace(1, line, source, fmt, unit.type->description, base->type->description, base->id);
    }
}

int cd_state() {
    const int state = Sound_CheckCDIdentification();
    switch (state) {
    case 0: trace(4, 0x15E, original_data::str_005C5608, original_data::str_005C562C); break;
    case 1: trace(4, 0x162, original_data::str_005C563C, original_data::str_005C5660); break;
    case 2: trace(4, 0x166, original_data::str_005C5670, original_data::str_005C5694); break;
    default: trace(4, 0x16A, original_data::str_005C56A4, original_data::str_005C56C8); break;
    }
    return state;
}

[[maybe_unused]] bool cd_authorized(int state) {
    return (state == 1 && base_authorized()) || (state == 2 && expansion_authorized());
}

unsigned native_millis() {
    return (::timeGetTime)();
}

DWORD profile_tick() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.LowPart;
}

void profile_report(int index, const char* fmt, DWORD ticks) {
    ::dk::DiagnosticMonoDisplay(index, fmt, ticks);
}

void profile_print(int column, int row, const char* value) {
    ::dk::DiagnosticMonoPrint(column, row, value);
}

bool advance_profile(std::uint32_t* rate) {
    const auto now = native_millis();
    ++rate[1];
    if (!rate[0]) rate[0] = native_millis();
    if (now - rate[0] <= 1000U) return false;
    rate[0] += 1000U;
    const auto sum = ((3U * rate[2]) + rate[1]) << 6;
    rate[2] = std::bit_cast<std::uint32_t>(std::bit_cast<int>(sum) >> 8);
    rate[1] = 0;
    return true;
}

void profile_print_value(int column, const char* format, int value) {
    char output[24];
    (std::sprintf)(output, format, value);
    profile_print(column, 0, output);
}

bool advance_game_clock(int ticks) {
    if (benchmark_enabled() && timer_cycles() < benchmark_cycles()) return true;
    const auto now = native_millis();
    const auto interval = static_cast<unsigned>(frame_interval());
    if (now - timing_epoch() < interval) return false;
    timing_epoch() += interval;
    if (ticks < frame_skipping()) return true;
    if (now - timing_epoch() > interval) timing_epoch() = now - interval;
    return false;
}

void dispatch_orders() {
    Orders_UpdateSelectedUnits();
    if (!::dk::NET_multiplay()) {
        if (benchmark_enabled()) {
            Orders_QueueClear(&local_orders());
            Orders_QueueClear(&secondary_orders());
            if (timer_cycles() == benchmark_next_cycle()) {
                Orders_ReadOrderQueue(benchmark_file(), &local_orders());
                benchmark_next_cycle() = Orders_ReadUnitCycle(benchmark_file());
                benchmark_enabled() = benchmark_next_cycle() != 0;
            }
        }
        if (!Orders_OrdersQueued()) return;
    }
    while (Orders_InterpretOrder()) {}
}

unsigned peer_interval() {
    const auto peer_latency = &::dk::NET_ROUND_interval;
    const auto calculate = [&] { return (peer_latency() * static_cast<unsigned>(speed())) / 1000U; };
    return calculate() < 1U ? 1U : calculate();
}

void set_speed(int value) {
    // Cap both singleplayer and multiplayer max speed at 26 TPS (38 ms/tick).
    speed() = std::clamp(value, 1, 26);
    network_interval() = peer_interval();
    timing_epoch() = native_millis();
}

void load_addon_definitions() {
    char filename[0x104]{};
    Utils_MakeFN(filename, ::dk::scenario_paths.terrain_directory, original_data::str_005C58FC, original_data::str_005C58F8,
                 ::dk::tactics_save_state.map_palette, original_data::str_005C58F4);
    MLString_Open(filename, 0, 0);
    MLString_Open(filename, 1, 0);
    Utils_MakeFN(filename, ::dk::scenario_paths.directory, original_data::str_005C5908, original_data::str_005C5904,
                 ::dk::tactics_save_state.map_palette, original_data::str_005C5900);
    MLString_Open(filename, 0, 0);
}

void clear_pack_classes() {
    for (const auto& pack_class : tactics_pack_classes) {
        PackMan_ClearClassPacks(&pack_class);
    }
}

} // namespace

void Tactics_SetScenarioDir(int index) {
    scenario_directory() = index;
    char scenario[0x104]{};
    const char* name = ::dk::scenario_paths.name;
    std::memcpy(scenario, name, std::strlen(name) + 1);
    const auto& directory = original_data::scenario_directories[static_cast<unsigned>(index)];
    Utils_MakeFN(::dk::tactics_save_state.scenarios_directory, ::dk::tactics_save_state.multiplayer_directory, directory.data(),
                 original_data::str_005C54FC, original_data::str_005C54F8, original_data::str_005C54F4);
    std::memcpy(::dk::scenario_paths.name, scenario, std::strlen(scenario) + 1);
    set_scenario_paths();
}

void Progress_Open(int steps, int x, int y, const char* name) {
    progress_steps() = steps;
    progress_x() = x;
    progress_count() = 0;
    progress_y() = y;
    progress_active() = 0;

    char path[0x104]{};
    Utils_MakeFN(path, ::dk::tactics_save_state.interface_directory, name, original_data::str_005C5508,
                 original_data::str_005C5504, original_data::str_005C5500);
    std::uint8_t* pixels{};
    int width{}, height{}, depth{};
    const auto status = BMP_Read(path, &pixels, nullptr, &width, &height, &depth);
    if (status) {
        trace(1, 0xE4, original_data::str_005C550C, original_data::str_005C5530, path, status);
        return;
    }
    if (depth != 8) {
        trace(1, 0xEB, original_data::str_005C5550, original_data::str_005C5574, path);
        return;
    }
    if (!Graph_BmpCreate(&progress_bitmap(), width, height, pixels)) {
        trace(1, 0xF2, original_data::str_005C5590, original_data::str_005C55B4, path);
        return;
    }
    progress_bitmap().flags = 0;
    progress_active() = 1;
}

void Progress_Close() {
    if (progress_active()) Graph_BmpDispose(&progress_bitmap());
}

void Progress_Update(const char* message) {
    trace(0x1000, 0x108, original_data::str_005C55D4, original_data::str_005C55F8, message);
    if (!progress_active()) return;
    auto& bitmap = progress_bitmap();
    const auto count = static_cast<std::uint32_t>(progress_count()) + 1U;
    progress_count() = std::bit_cast<int>(count);
    const auto width = std::bit_cast<int>(static_cast<std::uint32_t>(bitmap.width) * count) / progress_steps();
    auto* backbuffer = Backbuf_GetBackbuffer();
    Graph_BmpCopy(backbuffer, nullptr, nullptr, progress_x(), progress_y(), &bitmap, 0, 0, width, bitmap.height);
    Graph_PageUpdate();
}

void Game_SyncAcquire() {
    if (sync_acquire()) {
        Key_Acquire();
        Mouse_Acquire();
    } else {
        Key_Unacquire();
        Mouse_Unacquire();
    }
}

int Tactics_GetCDState() {
    return cd_state();
}

int Tactics_CDOk() {
#ifdef DARKREIGN_RUNTIME_DATA
    return 1;
#else
    return base_authorized();
#endif
}

void Tactics_EnforceCD() {
    if (Tactics_CDOk()) {
        trace(4, 0x19A, original_data::str_005C56D4, original_data::str_005C56F8);
    } else {
        trace(4, 0x19E, original_data::str_005C5714, original_data::str_005C5738);
        tactics_error_source() = original_data::str_005C575C;
        tactics_error_line() = 0x19F;
        ::dk::_error(4, original_data::str_005C5780);
    }
}

void Tactics_AddToString(char* dest, const char* source) {
    while (static_cast<unsigned char>(*source) >= 0x14) *dest++ = *source++;
    *dest = '\0';
}

void Tactics_GetCDMessage() {
    if (cd_message_read()) return;
    cd_message_read() = 1;
    char path[0x104]{}, line[100]{};
    Utils_MakeFN(path, ::dk::tactics_save_state.working_directory, original_data::str_005C57C0, original_data::str_005C57BC,
                 original_data::str_005C57AC, original_data::str_005C57A8);
    const auto open = &std::fopen;
    auto* file = open(path, original_data::str_005C57C4);
    if (!file) {
        cd_message_body = original_data::str_005C57C8;
        cd_message_title = original_data::str_005C580C;
        return;
    }
    const auto read = &std::fgets;
    read(line, sizeof(line), file);
    char text[sizeof(line)];
    Tactics_AddToString(text, line);
    cd_message_title = text;
    bool first = true;
    while (read(line, sizeof(line), file)) {
        if (!first) cd_message_body += '\n';
        Tactics_AddToString(text, line);
        cd_message_body += text;
        first = false;
    }
    std::fclose(file);
}

bool Tactics_ExpansionInstalled() {
    return expansion_rules() != 0;
}

bool Tactics_ExpansionEditionSelected() {
    return prefer_expansion && Tactics_ExpansionInstalled();
}

void Tactics_SelectEdition(bool expansion) {
    if (expansion && !Tactics_ExpansionInstalled()) return;
    prefer_expansion = expansion;
    if (edition_config_path[0]) {
        WritePrivateProfileStringA(edition_section, edition_key,
                                   expansion ? expansion_edition : original_edition, edition_config_path);
    }
}

void Tactics_SelectCampaignRules(bool expansion) {
    // The translated shell uses this unaligned field for campaign progress and UI.
    set_campaign_mode_word(expansion ? 10U : 0U);
}

int Tactics_CheckExpansionCredentials(HWND) {
    expansion_rules() = 0;
    char first[0x104]{}, second[0x104]{};
    const auto* root = ::dk::tactics_save_state.media_directory;
    Utils_MakeFN(first, root, original_data::str_005C5830, original_data::str_005C582C, original_data::str_005C5820,
                 original_data::str_005C5818);
    Utils_MakeFN(second, root, original_data::str_005C5844, original_data::str_005C5840, original_data::str_005C5838,
                 original_data::str_005C5834);
    const auto access = &::_access;
    if (!access(::dk::tactics_save_state.expansion_definitions, 0) && !access(first, 0) && !access(second, 0)) expansion_rules() = 1;
    if (expansion_rules()) {
        char path[MAX_PATH]{};
        const auto* game_root = ::dk::tactics_save_state.data_directory;
        const auto present = [&](const char* relative) {
            const auto length = std::snprintf(path, sizeof(path), "%s\\%s", game_root, relative);
            if (length < 0 || static_cast<std::size_t>(length) >= sizeof(path)) return false;
            const auto attributes = GetFileAttributesA(path);
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
        };
        expansion_rules() = present("PackmnEx.cfg") && present("graphics\\spriteEx.ftg") &&
                            present("sndfx\\soundsEx.ftg");
        for (const auto* name : {"ANIMATE", "BUILD", "DAMAGE", "GENERAL", "OVERLAY", "OVLEFF", "TRNEFF", "UNITS", "WEAPON"}) {
            char relative[32]{};
            std::snprintf(relative, sizeof(relative), "deftxtEx\\%s.TXT", name);
            if (!present(relative)) expansion_rules() = 0;
        }
        for (const auto* campaign : {"FGX", "SH"}) {
            for (int mission = 1; expansion_rules() && mission <= 7; ++mission) {
                for (const auto* extension : {"map", "scn"}) {
                    char relative[48]{};
                    std::snprintf(relative, sizeof(relative), "scenario\\FIXED\\%s%d\\%s%d.%s",
                        campaign, mission, campaign, mission, extension);
                    if (!present(relative)) expansion_rules() = 0;
                }
            }
        }
    }
    expansion_authorized() = expansion_rules();
    base_authorized() = 1;
    cd_present() = 1; // The original local-media gate is satisfied by the installed data.
    Tactics_SelectCampaignRules(false);
    shell_expansion_authorized() = static_cast<std::uint16_t>(expansion_authorized());
    expansion_game() = 0;
    return 1;
}

int Tactics_IsSkipping() {
    return frame_skipping() == 3;
}

void Tactics_EnableSkipping(unsigned enabled) {
    frame_skipping() = enabled >= 1 ? 3 : 2;
}

void Tactics_ClearPackClasses() {
    clear_pack_classes();
}

void Tactics_LoadAddonMLDefs() {
    load_addon_definitions();
}

void Tactics_LoadPackConfigFiles() {
    clear_pack_classes();
    const char* const roots[]{tactics_save_state.data_directory, ::dk::scenario_paths.terrain_directory, ::dk::scenario_paths.directory};
    constexpr const char* configs[]{original_data::str_005C590C, original_data::str_005C5918, original_data::str_005C5924, original_data::str_005C5930, original_data::str_005C5940, original_data::str_005C5950};
    for (int i = 0; i < 6; ++i) PackMan_AddConfig(roots[i % 3], configs[i]);
    load_addon_definitions();
}

void Tactics_ParseCommandLine() {
    const auto* command = ::dk::tactics_save_state.command_line;
    char value[0x100]{};
    if (Tactics_GetCmd(command, original_data::str_005C5960, nullptr, value, sizeof(value))) {
        trace(4, 0x2CB, original_data::str_005C5968, original_data::str_005C598C, value);
        const auto matches = [&value](const char* token, std::size_t size) {
            return std::memcmp(value, token, size) == 0;
        };
        if (matches(original_data::str_005C59A0, 7)) {
            current_video_state() = 2;
            ::dk::shellNextDebriefInstant();
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
        } else if (matches(original_data::str_005C59A8, 5)) {
            current_video_state() = 5;
            ::dk::shellNextMainMenu();
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
        } else if (matches(original_data::str_005C59B0, 6)) {
            current_video_state() = 1;
            network_start_mode() = 0;
            ::dk::shellNextDebriefMulti();
            if (!::_access(original_data::str_005C59B8, 0)) {
                trace(0x1000, 0x2E6, original_data::str_005C59C4, original_data::str_005C59E8);
                thaw_session() = 1;
                if (!::dk::NET_SESSION_thaw()) {
                    MessageBoxA(nullptr, original_data::str_005C5A14, original_data::str_005C5A00, MB_ICONERROR);
                    current_video_state() = 6;
                    return;
                }
                ::dk::NET_poll_thread();
            }
        }
        struct NetworkMode { const char* token; std::size_t width; int mode; };
        constexpr NetworkMode modes[]{
            {original_data::str_005C5A34, 4, 2}, {original_data::str_005C5A38, 9, 1},
            {original_data::str_005C5A44, 6, 4}, {original_data::str_005C5A4C, 7, 3},
            {original_data::str_005C5A54, 9, 5},
        };
        bool selected_mode = false;
        for (const auto& mode : modes) {
            if (!matches(mode.token, mode.width)) continue;
            current_video_state() = 1;
            network_start_mode() = mode.mode;
            ::dk::shellNextDebriefMulti();
            selected_mode = true;
            break;
        }
        if (!selected_mode && matches(original_data::str_005C5A60, 8)) {
            Tactics_EnforceCD();
            instant_action() = current_video_state() = 1;
            ::dk::shellNextDebriefInstant();
        }
    }
    if (Tactics_GetCmd(command, original_data::str_005C5A68, nullptr, value, sizeof(value))) {
        trace(4, 0x32F, original_data::str_005C5A6C, original_data::str_005C5A90, value);
        Tactics_SetScenarioName(value);
    }
    int number{};
    if (Tactics_GetCmd(command, original_data::str_005C5AA4, &number, nullptr, 0)) {
        trace(4, 0x336, original_data::str_005C5AB0, original_data::str_005C5AD4, number);
        skip_shell() = static_cast<std::uint8_t>(number);
    }
    if (Tactics_GetCmd(command, original_data::str_005C5AEC, &number, nullptr, 0)) {
        trace(4, 0x33D, original_data::str_005C5AF8, original_data::str_005C5B1C, number);
        digital_enabled() = static_cast<std::int8_t>(number);
    }
    if (Tactics_GetCmd(command, original_data::str_005C5B34, &number, nullptr, 0)) {
        trace(4, 0x344, original_data::str_005C5B3C, original_data::str_005C5B60, number);
        redbook_enabled() = static_cast<std::int8_t>(number);
    }
    if (Tactics_GetCmd(command, original_data::str_005C5B78, nullptr, value, sizeof(value))) {
        trace(4, 0x34B, original_data::str_005C5B80, original_data::str_005C5BA4, value);
        strmcpy(network_identity.player_name, value, sizeof(network_identity.player_name));
    }
}

namespace {
bool base_video_failed = false;
}

void Tactics_InitBaseSystem() {
    trace(0x10, 0x359, original_data::str_005C5BB8, original_data::str_005C5BDC);
    const int exclusive = window_mode() == 0;
    if (base_initialized() == 1) report_invalid_state(0x35F, original_data::str_005C5BF8, original_data::str_005C5C1C);
    base_video_failed = false;
    base_initialized() = 1;
    Tactics_ParseCommandLine();
    Display_InitGraphics();
    SyncStr_Init();
    trace(4, 0x36D, original_data::str_005C5C3C, original_data::str_005C5C70, original_data::str_005C5C60);
    trace(4, 0x370, original_data::str_005C5C74, original_data::str_005C5C98, ::dk::tactics_save_state.working_directory);
    trace(4, 0x371, original_data::str_005C5CB4, original_data::str_005C5CD8, ::dk::tactics_save_state.installation_directory);
    trace(4, 0x372, original_data::str_005C5CF4, original_data::str_005C5D18, ::dk::tactics_save_state.data_directory);
    ::dk::Debug_Init();
    const bool capture_mouse = exclusive && !sdl_video::GetConfig().no_mouse_capture;
    if (!Input_Init(game_window(), static_cast<HINSTANCE>(tactics_application_instance),
                    static_cast<unsigned>(capture_mouse))) {
        report_invalid_state(0x37A, original_data::str_005C5D34, original_data::str_005C5D58);
    }
    if (!Video_Init(game_window(), 640, 480, 8, exclusive)) {
        // Video already diagnosed the failure. Only unwind services reached
        // before it, not the full base-system shutdown (0x005C5D74U, 0x005C5D98U).
        Input_Close(game_window());
        Display_ShutdownGraphics();
        ::dk::Debug_Done();
        base_initialized() = 0;
        base_video_failed = true;
        return;
    }
    Key_Init();
    PackMan_Init();
    constexpr const char* class_names[]{original_data::str_005C5DB4, original_data::str_005C5DBC, original_data::str_005C5DC8, original_data::str_005C5DD0, original_data::str_005C5DDC};
    for (unsigned i = 0; i < std::size(class_names); ++i) PackMan_RegisterClass(class_names[i], &tactics_pack_classes[i]);
    Textfile_SetPackClass(&tactics_pack_classes[4]);
    MLString_SetPackClass(&tactics_pack_classes[4]);
    Sound_Init(digital_enabled(), redbook_enabled());
    // Advanced: the player's sound and music volumes (dkreign_Advanced.ini [Sound]).
    if (const int volume = adv::GetInt("Sound", "EffectsVolume", -1, 0, 127); volume >= 0) Sound_SetDigitalVolume(volume);
    if (const int volume = adv::GetInt("Sound", "VoiceVolume", -1, 0, 127); volume >= 0) Sound_SetVoiceVolume(volume);
    if (const int volume = adv::GetInt("Sound", "MusicVolume", -1, 0, 127); volume >= 0) Sound_SetCdVolume(volume);
    if (const int gs = adv::GetInt("Game", "Speed", -1, 1, 100); gs >= 1) Tactics_SetGameSpeed((std::min)(gs, 26));
    Sound_SetPackClass(&tactics_pack_classes[0], &tactics_pack_classes[1]);
    Sound_SetMaxCache(std::bit_cast<int>(static_cast<unsigned>(sound_cache_kb()) << 10));
    trace(4, 0x39C, original_data::str_005C5DE8, original_data::str_005C5E0C, sound_cache_kb());

    Cursor_Init();
    char path[0x104]{};
    Utils_MakeFN(path, ::dk::tactics_save_state.interface_directory, original_data::str_005C5E38, original_data::str_005C5E34,
                 original_data::str_005C5E28, original_data::str_005C5E24);
    if (!Cursor_Load(path)) {
        tactics_error_source() = original_data::str_005C5E3C;
        tactics_error_line() = 0x3A5;
        ::dk::_error(0, original_data::str_005C5E60, path);
    }
    Mouse_Init();
    if (Video_HasSDLWindow()) {
        sync_acquire() = Video_WindowHasFocus() ? 1 : 0;
        Game_SyncAcquire();
    }
    Backbuf_Init();
    Event_ResetEvents();
    Font_ModuleInit();
    MLString_Init();
    Utils_MakeFN(path, ::dk::tactics_save_state.messages_directory, original_data::str_005C5E7C, original_data::str_005C5E78,
                 ::dk::tactics_save_state.map_palette, original_data::str_005C5E74);
    MLString_Open(path, 0, 1);
    Utils_MakeFN(path, ::dk::tactics_save_state.messages_directory, original_data::str_005C5E88, original_data::str_005C5E84,
                 ::dk::tactics_save_state.radar_palette, original_data::str_005C5E80);
    MLString_Open(path, 0, 1);
    Key_SetupXlate();
    ::dk::EDIT_multilang();
    Save_Init();
    AI_FSMInit();
    Random_NonSyncInit(native_millis());
}

void Tactics_CloseBaseSystem() {
    trace(0x10, 0x3E5, original_data::str_005C5E8C, original_data::str_005C5EB0);
    if (!base_initialized()) report_invalid_state(0x3E9, original_data::str_005C5ECC, original_data::str_005C5EF0);

    Textfile_SaveUserSettings();
    Font_ModuleShutdown();
    Event_ResetEvents();
    Backbuf_Done();
    Mouse_Done();
    Cursor_Done();
    Display_ShutdownGraphics();
    Sound_Close();
    PackMan_Done();
    MLString_Shutdown();
    Key_Done();
    Video_Close(game_window());
    Input_Close(game_window());
    ::dk::Debug_Done();
    const auto close = &std::fclose;
    if (close_statistics()) close(static_cast<std::FILE*>(statistics_file()));
    if (benchmark_enabled()) close(static_cast<std::FILE*>(benchmark_file()));
    base_initialized() = 0;
}

bool Tactics_NetworkExpansionRules() {
    const auto valid_slot = &::dk::NET_SLOT_valid;
    const auto clearance = &::dk::NET_SLOT_get_clearance;
    bool expansion_selected = false;
    for (int slot = 0; slot < 8; ++slot) {
        if (!valid_slot(slot)) continue;
        const auto player_clearance = clearance(slot);
        if (!player_clearance) return false;
        if (player_clearance == 2) expansion_selected = true;
    }
    return expansion_selected;
}

void Tactics_SetGameType() {
    const bool multiplayer = ::dk::NET_multiplay() != 0;
    expansion_game() = 0;
    if (multiplayer) {
        expansion_game() = Tactics_NetworkExpansionRules();
    } else {
        auto credentials = campaign_mode_word();
        // Only the Instant Action lobby and its match use the edition preference.
        // Loaded games use the campaign rules set from the validated save header.
        if (instant_action() && (current_video_state() == 1 || current_video_state() == 2)) {
            credentials = Tactics_ExpansionEditionSelected();
        }
        if (credentials && expansion_rules()) expansion_game() = 1;
    }
    definition_root() = expansion_game() ? tactics_save_state.expansion_definitions : tactics_save_state.original_definitions;
    for (auto& team : teams()) team.expansion_units = expansion_game();
    if (expansion_game() && multiplayer) {
        const auto valid_slot = &::dk::NET_SLOT_valid;
        const auto clearance = &::dk::NET_SLOT_get_clearance;
        const auto start = &::dk::NET_SLOT_get_start;
        for (int slot = 0; slot < 8; ++slot) {
            if (!valid_slot(slot) || clearance(slot) == 2) continue;
            // Random starts are still unassigned when the lobby validates the roster.
            const int team = start(slot);
            if (team >= 0 && team < 8) teams()[team].expansion_units = 0;
        }
    }
    std::fill_n(game_mode_flags(), 3, 0);
}

void Tactics_InitCommonGameSystems() {
    trace(0x10, 0x48C, original_data::str_005C5F0C, original_data::str_005C5F30);
    if (common_initialized() == 1) report_invalid_state(0x490, original_data::str_005C5F54, original_data::str_005C5F78);
    common_initialized() = 1;
    if (mono_active()) ::dk::DiagnosticMonoClear();
    Tactics_SetGameType();

    Id_Reset();
    display_cycles() = 0;
    timer_cycles() = 0;
    std::fill_n(game_timing(), 4, 0);
    Sound_ClearSfxKnowledge();
    Seemap_Init();
    Sortdisp_Init();
    Swaves_Init();
    PhaseEff_Init();
    VORTEX_Init();
    Path_Init();
    Trail_Init();
    Random_SyncInit(0);
    Effects_Init();
    Region_Init();
    AI_SpecialForcesInit();
    AI_AIPInit();
    Endcond_Init();
    Damage_Init();
    Weapon_Init();
    Sprite_Init();
    Sprite_SetPackClass(&game_pack_class(), &alternate_pack_class());
    Tile_SetPackClass(&game_pack_class());
    PalStuff_SetPackClass(&game_pack_class());
    Anim_Init();
    Expl_Init();
    Pathsrch_Init(50, 50, 200);
    Mapsetup_Init();
    Team_InitTeamData();
    Build_Init();
    Parts_Init();
    Units_Init();
    Blip_Init();
    GameMsg_Init();
    CodeMsg_Close(); // CodeMsg_Init is a tail entry to CodeMsg_Close.
    MP_Teams_Init();
    game_setting() = 100;
}

void Tactics_CloseCommonGameSystems() {
    trace(0x10, 0x4E3, original_data::str_005C5F9C, original_data::str_005C5FC0);
    if (!common_initialized()) report_invalid_state(0x4E7, original_data::str_005C5FE4, original_data::str_005C6008);

    MP_Teams_Delete();
    CodeMsg_Close();
    GameMsg_Close();
    Blip_Close();
    Tile_Done();
    Build_Close();
    Units_Close();
    Ovl_Close();
    Build_DeAllocTypes();
    close_team_data();
    Units_FlushUnitIdAvailList();
    Endcond_Shutdown();
    AI_SpecialForcesClose();
    AI_AIPClose();
    Effects_Shutdown();
    Region_Shutdown();
    Damage_Close();
    Swaves_Shutdown();
    Weapon_Close();
    Pathsrch_Shutdown();
    Anim_Init();
    Expl_Init();
    Sortdisp_FreeLists();
    Parts_Close();
    Fog_Done();
    Mapgrid_Done();
    Trail_Close();
    Line_Closedown();
    Path_Shutdown();
    PhaseEff_Shutdown();
    VORTEX_Done();
    Sprite_Done();
    CRE_Shutdown();
    common_initialized() = 0;
}

void Tactics_InitGameSpecifics() {
    trace(0x10, 0x52A, original_data::str_005C6028, original_data::str_005C604C);
    if (game_initialized() == 1) trace(0x10, 0x52E, original_data::str_005C606C, original_data::str_005C6090);
    const auto multiplayer = &::dk::NET_multiplay;
    if (multiplayer()) {
        saved_network_speed() = speed();
        ::dk::NET_ROUND_init();
    }
    game_initialized() = 1;
    Units_InitEmpPulses();
    Units_InitPowerSpikes();
    Progress_Open(29, 71, 418, original_data::str_005C60B4);
    if (!multiplayer()) allow_surrender() = 0;

    Progress_Update(original_data::str_005C60C0);
    Orders_Init();
    SyncStr_Init();
    Display_InitTerrainBuffer();
    Progress_Update(original_data::str_005C60C4);
    trace(4, 0x551, original_data::str_005C60C8, original_data::str_005C60EC, ::dk::scenario_paths.name);
    Textfile_ScenarioLoad(Progress_Update);
    CRE_Init();
    Progress_Update(original_data::str_005C6104);
    MP_Teams_Place_All_Teams_Default_Starting_Units();
    Progress_Update(original_data::str_005C6108);
    Tactics_PostScenarioLoadProcessing();
    Progress_Update(original_data::str_005C610C);
    AP_Init();
    Progress_Update(original_data::str_005C6110);
    IGI_Init();
    Progress_Update(original_data::str_005C6114);
    Tactics_TimingReset(1);
    Endcond_GrabCurrentState();
    Progress_Update(original_data::str_005C6118);
    Tactics_InitAIControl();
    Progress_Update(original_data::str_005C611C);
    Endcond_LoadAIPs();
    Progress_Update(original_data::str_005C6120);
    Endcond_InitStates();
    Progress_Update(original_data::str_005C6124);
    if (Save_LoadPending()) {
        if (Save_ReadGame(Save_GameName(), 1) == 0) {
            current_video_state() = 2;
        } else {
            MessageBoxA(game_window(), "The save body could not be read for this mission.",
                        "Dark Reign", MB_OK | MB_ICONINFORMATION);
            shellNextMainMenu();
            current_video_state() = 0;
        }
    }
    ::dk::Display_InitPaletteCycling();
    Mouse_Show();
    if (multiplayer()) {
        trace(0x1000, 0x593, original_data::str_005C6128, original_data::str_005C6154, allow_surrender() ? original_data::str_005C614C : original_data::str_005C6150);
    } else {
        trace(0x1000, 0x597, original_data::str_005C6170, original_data::str_005C6194);
        allow_surrender() = 1;
    }
    Progress_Close();
    Graph_BmpFill(Backbuf_GetBackbuffer(), nullptr, nullptr, rgb555_palette_indices[0]);
    Graph_PageUpdate();
    Display_UseTilePalette();
    prior_required_building() = 0;
    warn_scan_needed() = 1;
    warning_type() = nullptr;
    warn_type_found() = 0;
    frame_skipping() = 2;
    if (multiplayer()) ::dk::NET_ROUND_ingame();
    if (game_mode_flags()[2]) {
        Display_AddMessage(MLString_KeyLookupPtrDef(original_data::str_005C61BC, 1, original_data::str_005C61A8));
    } else if (game_mode_flags()[1]) {
        Display_AddMessage(MLString_KeyLookupPtrDef(original_data::str_005C61E4, 1, original_data::str_005C61D0));
    } else if (game_mode_flags()[0]) {
        Display_AddMessage(MLString_KeyLookupPtrDef(original_data::str_005C6210, 1, original_data::str_005C61F8));
    }
}

void Tactics_CloseGameSpecifics() {
    trace(0x10, 0x5CD, original_data::str_005C6228, original_data::str_005C624C);
    if (!game_initialized()) report_invalid_state(0x5D1, original_data::str_005C626C, original_data::str_005C6290);
    if (instant_action()) ::dk::NET_SESSION_instant_action_done();
    else ::dk::NET_done();
    AI_Close();
    AI_FSMClose();
    PREREQ_Done();
    IGI_Close();
    AP_Close();
    Display_ShutdownTerrainBuffer();
    Orders_Close();
    if (::dk::NET_multiplay()) set_speed(saved_network_speed());
    if (Sound_RedbookOn()) Sound_StopCD();
    MLString_CloseAddons();
    clear_pack_classes();
    game_initialized() = 0;
}

void Tactics_RefreshBeforeMenu() {
    Team_SetDefaults();
    Display_SetupRemapColours();
    Cursor_SetCursor(0);
    Mouse_SetBounds(0, 0, 639, 479);
    Mouse_SetPosition(320, 240);
    Mouse_Show();
    AI_FSMNew();
    viewed_team() = 0;
    std::fill_n(menu_team_flags(), 8, std::uint8_t{});
    menu_flag_a() = 0;
    menu_flag_b() = 0;
}

namespace {

bool live_resize_redraw = false;

bool apply_gameplay_viewport_resize(int new_w, int new_h) {
    if (!Video_ResizeFrame(new_w, new_h)) return false;
    Backbuf_SyncToVideo();
    if (map_dirty_grid && !Graph_DirtyGridResize(map_dirty_grid, Video_OffScreenXSize(), Video_OffScreenYSize())) {
        Error_ReportAt(__FILE__, __LINE__, 3, "Could not resize the gameplay dirty grid.");
    }
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    Font_SetClip(0, 0, layout.frame_w, layout.frame_h);
    igi_viewport = GameplayViewportRect(layout);
    Map_SetViewportSize(layout.view_w, layout.view_h);
    IGI_ApplyLayout(layout);
    Mouse_SetBounds(0, 0, layout.frame_w - 1, layout.frame_h - 1);
    IGI_SetUpdateForEntireScreen();
    return true;
}

} // namespace

void Tactics_MainGameLoop() {
    struct GameplayFrameScope {
        static void Sync(int width, int height) {
            Backbuf_SyncToVideo();
            if (map_dirty_grid && !Graph_DirtyGridResize(map_dirty_grid, width, height)) {
                Error_ReportAt(__FILE__, __LINE__, 3, "Could not resize the gameplay dirty grid.");
            }
            Mouse_SetBounds(0, 0, width - 1, height - 1);
        }

        ~GameplayFrameScope() {
#ifdef DARKREIGN_PORTMASTER
            IGI_PadPointer();
            Handheld_SetFocusCallbacks(nullptr, nullptr, nullptr);
#endif
            Video_SetLiveResizeCallback(nullptr);
            Video_SetDynamicGameplayMode(false);
            Sync(640, 480);
            Font_SetClip(0, 0, 640, 480);
            igi_viewport = {0, 32, 448, 448};
            Map_SetViewportSize(448, 448);
        }
    } gameplay_frame;

    Tactics_InitGameSpecifics();
    if (current_video_state() == 0) {
        Sound_StopAllVoices();
        Graph_ScreenClear();
        Tactics_CloseGameSpecifics();
        return;
    }
    Video_SetDynamicGameplayMode(true);
    Video_SetLiveResizeCallback([](int w, int h) {
        if (current_video_state() != 3 && current_video_state() != 4) return;
        if (!apply_gameplay_viewport_resize(w, h)) return;
        // The resized terrain cache normally fills over several game frames.
        while (!Map_ReadyToDraw()) Map_MakeMapView(view_tile_coordinates.x, view_tile_coordinates.y, 0);
        struct RedrawScope {
            RedrawScope() { live_resize_redraw = true; }
            ~RedrawScope() { live_resize_redraw = false; }
        } redraw;
        Tactics_UpdateDisplay();
    });
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    GameplayFrameScope::Sync(layout.frame_w, layout.frame_h);
    Font_SetClip(0, 0, layout.frame_w, layout.frame_h);
    igi_viewport = GameplayViewportRect(layout);
    Map_SetViewportSize(layout.view_w, layout.view_h);
    IGI_ApplyLayout(layout);
    IGI_SetUpdateForEntireScreen();
    standalone_startup_stage("Tactics_MainGameLoop: scenario initialized");
    standalone_startup_stage(::dk::scenario_paths.name);
    standalone_startup_stage(definition_root());
    current_video_state() = 3;
#ifdef DARKREIGN_PORTMASTER
    Handheld_SetFocusCallbacks(IGI_PadAction, IGI_PadRepeat, IGI_PadPointer, nullptr, IGI_PadHasFocus);
    auto camera_tick = dk_ticks_ms();
    double camera_x = 0, camera_y = 0;
#endif
    const auto multiplayer = &::dk::NET_multiplay;
    while (current_video_state() == 3 || current_video_state() == 4) {
        frame_interval() = 1000 / speed();
        auto* const timing = game_timing();
        if (advance_game_clock(timing[0])) {
            ++timing[0];
            tactics_timing.frame_delta = std::bit_cast<int>(Timer_get_ms() - static_cast<unsigned>(tactics_timing.last_frame));
            tactics_timing.last_frame = std::bit_cast<int>(Timer_get_ms());
            if (menu_flag_b() && multiplayer()) ::dk::NET_poll();
            if (current_video_state() != 4 && !menu_flag_b() &&
                (multiplayer() || !IGI_IsPopupWindowActive())) {
                const auto start = profile_tick();
                Tactics_GamePlay();
                profile_report(1, original_data::str_005C62B0, profile_tick() - start);
                if (mono_active() && advance_profile(gameplay_profile())) {
                    profile_print_value(10, original_data::str_005C62BC, std::bit_cast<int>(gameplay_profile()[2]));
                }
            }
        } else {
            timing[3] = timing[2];
            const auto filtered = (240U * static_cast<unsigned>(timing[1]) + (static_cast<unsigned>(timing[0]) << 12)) >> 8;
            timing[1] = static_cast<int>(filtered);
            timing[2] = static_cast<int>((std::min)(filtered >> 8, 2U));
            if (timing[3] != timing[2]) {
                if (mono_active()) profile_print_value(79, original_data::str_005C62C8, timing[2]);
                ::dk::IGI_DisplaySkip(timing[2]);
            }
            timing[0] = 0;
            const auto start = profile_tick();
            Tactics_UpdateDisplay();
            profile_report(2, original_data::str_005C62CC, profile_tick() - start);
            if (mono_active()) {
                if (advance_profile(display_profile())) {
                    profile_print_value(0, original_data::str_005C62D4, std::bit_cast<int>(display_profile()[2]));
                }
                profile_print(20, 0, original_data::str_005C62E0);
            }
        }
        ::dk::IGI_ProcessEvents();
        if (!Tactics_ProcessWinMessages()) current_video_state() = 6;
#ifdef DARKREIGN_PORTMASTER
        const auto now = dk_ticks_ms();
        const auto dt = std::min(now - camera_tick, 50U);
        camera_tick = now;
        if (Handheld_ControllerActive() && IGI_PadCanPan()) {
            const auto camera = Handheld_CameraIntent(true);
            camera_x += camera.x * dt * 0.43;
            camera_y += camera.y * dt * 0.43;
            const int dx = static_cast<int>(camera_x), dy = static_cast<int>(camera_y);
            if (dx || dy) Map_ScrollBy(dx, dy);
            camera_x -= dx;
            camera_y -= dy;
        } else camera_x = camera_y = 0;
#endif
        if (current_video_state() == 3 || current_video_state() == 4) {
            int resized_w = 0, resized_h = 0;
            if (Video_PollGameplayResize(&resized_w, &resized_h)) {
                apply_gameplay_viewport_resize(resized_w, resized_h);
            }
        }
    }
    ::dk::shellSaveStatistics();
    Sound_StopAllVoices();
    Graph_ScreenClear();
    Tactics_CloseGameSpecifics();
}

#ifdef _WIN32
LRESULT CALLBACK Tactics_WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_DESTROY:
        trace(4, 0x705, original_data::str_005C6368, original_data::str_005C638C);
        PostQuitMessage(0);
        break;
    case WM_ACTIVATE:
        sync_acquire() = LOWORD(wparam);
        trace(4, 0x6DC, original_data::str_005C62E4, original_data::str_005C6310, sync_acquire() ? original_data::str_005C6308 : original_data::str_005C630C);
        Game_SyncAcquire();
        break;
    case WM_ACTIVATEAPP:
        sync_acquire() = static_cast<int>(wparam);
        trace(4, 0x6E2, original_data::str_005C6324, original_data::str_005C6350, sync_acquire() ? original_data::str_005C6348 : original_data::str_005C634C);
        Game_SyncAcquire();
        break;
    case WM_SETCURSOR:
        SetCursor(nullptr);
        return 1;
    case WM_SYSKEYDOWN:
        if (wparam == VK_F4 && GetKeyState(VK_MENU) < 0) return 0;
        break;
    case WM_SYSCOMMAND:
        if (wparam == SC_SCREENSAVE || wparam == SC_MONITORPOWER) return 0;
        break;
    case WM_USER:
        Game_SyncAcquire();
        break;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}
#endif

bool Tactics_WindowCloseRequested() noexcept {
    return Video_HasSDLWindow() && std::atomic_ref(application_ending()).load() != 0;
}

int Tactics_ProcessWinMessages() {
#ifdef _WIN32
    const auto thread_id = GetCurrentThreadId();
#else
    const auto thread_id = static_cast<std::uint32_t>(SDL_GetCurrentThreadID());
#endif
    // Graph_PageUpdate also pumps messages; leave the modal resize loop in charge.
    if (thread_id == Video_MainThreadId() && live_resize_redraw)
        return !Tactics_WindowCloseRequested();
    if (Video_HasSDLWindow()) {
        if (thread_id != Video_MainThreadId()) {
            return !Tactics_WindowCloseRequested();
        }
        const auto on_focus = [](bool focused) {
            sync_acquire() = focused ? 1 : 0;
            Game_SyncAcquire();
        };
        int ending = std::atomic_ref(application_ending()).load();
        while (!ending) {
            if (!Video_PumpEvents(sync_acquire() == 0, on_focus)) {
                ending = 1;
                break;
            }
            ending = std::atomic_ref(application_ending()).load();
            // Keep the existing main-thread network poll running in an
            // unfocused lobby or match. SDL still waits briefly for input.
            if (ending || sync_acquire() || ::dk::NET_multiplay()) break;
        }
        std::atomic_ref(application_ending()).store(ending);
        if (!ending) Key_UpdateEvents();
        return ending == 0;
    }

    Key_UpdateEvents();
    Mouse_UpdateEvents();
#ifdef _WIN32
    const auto peek = &::PeekMessageA;
    int ending = application_ending();
    while (!ending) {
        application_ending() = ending;
        auto& message = win_message();
        while (!ending) {
            const BOOL pending = peek(&message, nullptr, 0, 0, PM_REMOVE);
            ending = application_ending();
            if (!pending) break;
            ending = 1;
            if (message.message == WM_QUIT) break;
            TranslateMessage(&message);
            DispatchMessageA(&message);
            ending = application_ending();
        }
        if (ending || sync_acquire()) break;
    }
    application_ending() = ending;
    return ending == 0;
#else
    return !Tactics_WindowCloseRequested();
#endif
}

int Tactics_GetCmd(const char* command, const char* key, int* number, char* value, unsigned capacity) {
    char needle[0x200]{}, parsed[0x100]{};
    const auto format = &std::sprintf;
    format(needle, original_data::str_005C63B8, original_data::str_005C63B4, key);
    const auto search = static_cast<const char*(*)(const char*, const char*)>(&std::strstr);
    auto* cursor = search(command, needle);
    if (!cursor) return 0;
    if (!number && !value) return 1;
    cursor += std::strlen(needle);
    if (*cursor != '=') return 0;
    char* output = parsed;
    bool quoting = false;
    for (++cursor; *cursor && (quoting || *cursor != ' '); ++cursor) {
        if (*cursor == '"') quoting = !quoting;
        else *output++ = *cursor;
    }
    *output = '\0';
    if (!*parsed) return 0;
    if (number) *number = std::atoi(parsed);
    if (value) strmcpy(value, parsed, capacity);
    return 1;
}

int WINAPI Tactics_WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show) {
#ifdef _WIN32
    if (!previous) {
        if (const HWND existing = FindWindowA(window_class_name, nullptr)) {
            if (IsIconic(existing)) ::ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
            return 0;
        }
    }
#else
    (void)previous;
#endif

    char cfg[MAX_PATH]{};
    char* const working_path = ::dk::tactics_save_state.working_directory;
#ifdef _WIN32
    GetCurrentDirectoryA(MAX_PATH, working_path);
#else
    if (!getcwd(working_path, MAX_PATH)) return 1;
#endif
    Utils_MakeFN(cfg, working_path, original_data::str_005C63D4, original_data::str_005C63D0,
                 original_data::str_005C63C4, original_data::str_005C63C0);
    strmcpy(::dk::tactics_save_state.command_line, command, MAX_PATH);
    if (!Textfile_ParseINI(cfg)) return 0;
    read_edition_preference(cfg);

    // Video_CreateWindow uses the icon name at 0x005C63D8U; the PE extractor pins it here.
    const HWND window = Video_CreateWindow(instance, window_class_name, nullptr, show);
    if (!window) return 1;
    Font_DisableJapaneseFontPalette();
    if (!Tactics_CheckExpansionCredentials(window)) {
        Video_DestroyWindow();
        return 0;
    }

    tactics_application_instance = instance;
    game_window() = window;
    sync_acquire() = Video_WindowHasFocus() ? 1 : 0;
    ::dk::tlog_init(working_path);
    if (bypass_exception_handler()) {
        Tactics_Main(0, nullptr);
    } else {
        ::dk::Debug_ExceptionHandler(Tactics_Main, 0, nullptr);
    }
    ::dk::tlog_done();
    Video_DestroyWindow();
    return base_video_failed ? 1 : 0;
}

void Tactics_ScreenUpdate() {
    Mouse_Vis(0);
    const int state = current_video_state();
    if (state != 2 && state != 7) return;
    if (const auto tracks = Sound_GetCDTrackCount()) Sound_PlayCD(Random_NonSync(tracks) + 1);
    Pcx_LoadToScreen(::dk::tactics_save_state.interface_directory, original_data::str_005C63E4);
}

int Tactics_Main(int, char**) {
    standalone_startup_stage("Tactics_InitBaseSystem");
    Tactics_InitBaseSystem();
    if (base_video_failed) return 1;
    standalone_startup_stage("Tactics_ScreenUpdate");
    Tactics_ScreenUpdate();
    Tactics_RefreshBeforeMenu();
    while (current_video_state() != 6 && !Tactics_WindowCloseRequested()) {
        switch (current_video_state()) {
        case 0:
            single_player() = 1;
            if (!skip_shell()) {
                Tactics_RefreshBeforeMenu();
                ::dk::shellRun();
            } else {
                current_video_state() = 6;
            }
            Tactics_ScreenUpdate();
            break;
        case 1:
            single_player() = 0;
            Tactics_RefreshBeforeMenu();
            ::dk::Mm_InstantAction_Main();
            Tactics_ScreenUpdate();
            if (!current_video_state() && !Tactics_WindowCloseRequested()) ::dk::shellReset();
            break;
#ifdef DARKREIGN_PORTMASTER
        case handheld_options_video_state:
            Tactics_RefreshBeforeMenu();
            Mm_HandheldOptions_Main();
            current_video_state() = 0;
            break;
#endif
        case 2:
            if (!::dk::NET_multiplay()) Tactics_EnforceCD();
            Tactics_InitCommonGameSystems();
            Tactics_MainGameLoop();
            Tactics_ScreenUpdate();
            Tactics_CloseCommonGameSystems();
            break;
        case 5:
            single_player() = 1;
            Tactics_EnforceCD();
            Tactics_RefreshBeforeMenu();
            Tactics_InitCommonGameSystems();
            ::dk::Me_Main(); // Reconstructed Me_Main in standalone.
            Tactics_ScreenUpdate();
            Tactics_CloseCommonGameSystems();
            break;
        case 7: {
            single_player() = 1;
            if (Save_ReadGame(Save_GameName(), 0) != 2) {
                MessageBoxA(game_window(), "The save could not be loaded with the installed game data.",
                            "Dark Reign", MB_OK | MB_ICONINFORMATION);
                shellNextMainMenu();
                current_video_state() = 0;
                break;
            }
            Tactics_SetScenarioDir(Save_GameType());
            Tactics_SetScenarioName(Save_ScenarioName());
            if (!Textfile_ScenarioAssetsPresent()) {
                Save_CancelLoad();
                MessageBoxA(game_window(), "The selected save's mission or map is missing.", "Dark Reign",
                            MB_OK | MB_ICONINFORMATION);
                shellNextMainMenu();
                current_video_state() = 0;
                break;
            }
            Tactics_SelectCampaignRules(Save_GameExpansion());
            Tactics_InitCommonGameSystems();
            Tactics_MainGameLoop();
            Tactics_ScreenUpdate();
            Tactics_CloseCommonGameSystems();
            break;
        }
        }
    }
    base_video_failed = Video_StartupPresentFailed();
    Tactics_CloseBaseSystem();
    standalone_startup_stage("Tactics_Main: clean return");
    trace(4, 0x88A, original_data::str_005C63F4, original_data::str_005C6418);
    return base_video_failed ? 1 : 0;
}

void Tactics_DoTextFile(const char* name, int apply_patches, TacticsTextLoader load) {
    char path[0x104]{};
    Utils_MakeFN(path, ::dk::scenario_paths.directory, original_data::str_005C6434, original_data::str_005C6430,
                 name, original_data::str_005C642C);
    if (load(path, 0)) {
        trace(4, 0x8C2, original_data::str_005C64F4, original_data::str_005C6518, path);
    } else if (load(name, 1)) {
        trace(4, 0x8BE, original_data::str_005C64C0, original_data::str_005C64E4, name);
    } else {
        Utils_MakeFN(path, ::dk::scenario_paths.terrain_directory, original_data::str_005C6440, original_data::str_005C643C,
                     name, original_data::str_005C6438);
        if (!load(path, 0)) {
            Utils_MakeFN(path, definition_root(), original_data::str_005C644C, original_data::str_005C6448,
                         name, original_data::str_005C6444);
            if (load(path, 0)) {
                trace(4, 0x8B9, original_data::str_005C6490, original_data::str_005C64B4, path);
            } else {
                tactics_error_source() = original_data::str_005C6450;
                tactics_error_line() = 0x8B6;
                ::dk::_error(4, original_data::str_005C6474, name);
            }
        }
    }
    if (!apply_patches) return;
    char patch[0x104]{};
    strmcpy(patch, name, sizeof(patch));
    Utils_ChangeExtension(patch, original_data::str_005C6524);
    int count = 0;
    Utils_MakeFN(path, ::dk::scenario_paths.terrain_directory, original_data::str_005C6534, original_data::str_005C6530,
                 patch, original_data::str_005C652C);
    if (load(path, 0)) {
        ++count;
        trace(4, 0x8D0, original_data::str_005C6538, original_data::str_005C655C, path);
    }
    if (load(patch, 1)) {
        ++count;
        trace(4, 0x8D7, original_data::str_005C6568, original_data::str_005C658C, path);
    }
    Utils_MakeFN(path, ::dk::scenario_paths.directory, original_data::str_005C65A4, original_data::str_005C65A0,
                 patch, original_data::str_005C659C);
    if (load(path, 0)) {
        ++count;
        trace(4, 0x8DF, original_data::str_005C65A8, original_data::str_005C65CC, path);
    }
    if (count) trace(8, 0x8E5, original_data::str_005C65D8, original_data::str_005C6604, count,
                     count > 1 ? original_data::str_005C65FC : original_data::str_005C6600, name);
}

void Tactics_SetScenarioName(const char* scenario) {
    auto* current = ::dk::scenario_paths.name;
    std::memmove(current, scenario, std::strlen(scenario) + 1);
    set_scenario_paths();
}

void Tactics_SetTerrainName(const char* name) {
    const auto* root = ::dk::tactics_save_state.data_directory;
    char directory[0x104]{};
    unsigned edition = 0;
    if (!PackMan_GetTerrainDir(root, original_data::str_005C6664, name, directory, sizeof(directory))) {
        if (!PackMan_GetTerrainDir(root, original_data::str_005C66A4, name, directory, sizeof(directory))) {
            report_invalid_state(0x95B, original_data::str_005C66E0, original_data::str_005C6704);
            return;
        }
        edition = 1;
    }
    auto* terrain = ::dk::scenario_paths.terrain_name;
    std::memmove(terrain, name, std::strlen(name) + 1);
    const auto* parts = original_data::terrain_path_parts[edition].data();
    Utils_MakeFN(::dk::scenario_paths.terrain_directory, directory, parts + 0x0C, parts + 0x08, parts + 0x04, parts);
    Utils_MakeFN(::dk::scenario_paths.terrain_tiles, directory, parts + 0x1C, parts + 0x18, terrain, parts + 0x10);
    Utils_MakeFN(::dk::scenario_paths.terrain_palette, directory, parts + 0x2C, parts + 0x28, terrain, parts + 0x20);
}

void Tactics_SetupScenario(TacticsProgress update) {
    GameMsg_LoadDefinitionFiles();
    CodeMsg_SetMessages();
    const auto part = [update](const char* note, const char* path, TacticsTextLoader load, int patches = 1) {
        if (update) update(note);
        Tactics_DoTextFile(path, patches, load);
    };
    const auto& state = tactics_save_state;
    part(original_data::str_005C671C, state.effects_file, Textfile_LoadEffectTypes);
    part(original_data::str_005C6730, state.overlay_effects_file, Textfile_LoadOvlEffects);
    part(original_data::str_005C674C, state.animation_file, Textfile_LoadAnimationFile);
    part(original_data::str_005C6764, state.damage_file, Textfile_LoadDamageFile);
    part(original_data::str_005C6778, state.weapons_file, Textfile_LoadWeaponFile);
    part(original_data::str_005C678C, state.units_file, Textfile_LoadUnitTypes);
    MP_Teams_Convert_Equivalents_To_Unittypeptrs();
    part(original_data::str_005C67A0, state.overlays_file, Textfile_LoadOvlTypes);
    part(original_data::str_005C67B4, state.building_file, Textfile_LoadBuildingTypes);
    part(original_data::str_005C67CC, state.general_file, Textfile_LoadGeneral, 0);
    trace(0x2000, 0x996, original_data::str_005C67E0, original_data::str_005C6804);
}

void Tactics_PostScenarioLoadProcessing() {
    Tactics_CheckForDuplicates();
    Display_SetupRemapColours();
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        auto& transport = unit->pickup_building;
        if (BuildId_Valid(&transport)) Units_SetupTransportTrail(unit, BuildId_Ptr(&transport));
    }
    PREREQ_Init();
    Iterate_BuildInit(&iterator, 0, 7);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        const auto* type = building->type;
        if (type->flags & 0x1000U) continue;
        while (auto* next = type->upgrade_base) type = next;
        const auto* makers = PREREQ_GetMakers(type->prerequisite_id);
        if (*makers && PREREQ_IsUnit(*makers)) {
            building->builder = Units_New(PREREQ_UnitTypePtr(*makers), building->team, -1);
        }
    }
    int index = 0;
    for (auto& team : teams()) {
        if (!team.units_created && !team.buildings_completed) {
            team.type = 0;
            team.controller = 0;
            team.credits = 0;
            trace(4, 0x9E8, original_data::str_005C6824, original_data::str_005C6848, index);
        }
        ++index;
    }
}

void Tactics_InitAIControl() {
    AI_Init();
    for (int i = 0; i < 9; ++i) {
        if (teams()[i].type == 2) AI_EnableTeam(i);
    }
}

void Tactics_CloseTeamData() {
    close_team_data();
}

void Tactics_CheckWinCond() {
    const auto multiplayer = &::dk::NET_multiplay;
    int winner{};
    bool finished = false;
    int won = 0;
    const auto allied_or_self = [](int first, int second) {
        return first == second || (Team_GetRelation(first, second) == 4 && Team_GetRelation(second, first) == 4);
    };
    if (check_end_conditions() && Endcond_CheckEndCond(&winner) == 1) {
        finished = true;
        won = allied_or_self(viewed_team(), winner);
        trace(4, 0xA7C, original_data::str_005C6874, original_data::str_005C68D4, winner, won ? original_data::str_005C6898 : original_data::str_005C68B0);
    } else if (!multiplayer()) {
        const auto& player = teams()[viewed_team()];
        if (!player.unit_count && !player.building_head) {
            finished = true;
            trace(4, 0xA87, original_data::str_005C68EC, original_data::str_005C6910);
        }
    }
    for (int i = 0; i < 8; ++i) teams()[i].won = allied_or_self(i, winner);
    if (!finished) return;
    if (multiplayer()) ::dk::NET_report_scores();
    ::dk::shellSaveWin(won);
    GameMsg_TriggerStd(won ? won_message() : lost_message());
    ::dk::IGI_DoMissionCompleteWindow(won);
    current_video_state() = 4;
}

void Tactics_GamePlay() {
    Tactics_ProcessWinMessages();
    ::dk::IGI_RetryPause();
    if (!::dk::NET_multiplay()) {
        Tactics_Act();
        dispatch_orders();
        return;
    }

    ::dk::NET_poll();
    if (round_active()) {
        if (round_poll()) {
            Orders_QueueCheckSync(viewed_team());
            round_elapsed() = 0;
        }
        const auto process = &::dk::NET_ROUND_process;
        const unsigned result = process(&round_poll());
        round_active() = (result >> 1) & 1U;
        if (!(result & 1U)) Display_GameMessage(original_data::str_005C693C);
        if (result & 4U) Display_GameMessage(original_data::str_005C6964);
        if (!round_active()) {
            round_ready() = 1;
            round_backoff() = round_running() == 0;
        } else if (!round_running()) {
            ::dk::NET_ROUND_trouble();
        }
    }
    if (round_running()) {
        Tactics_Act();
        if (++round_elapsed() >= network_interval()) round_running() = 0;
    }
    if (!round_ready() || round_running()) return;
    round_ready() = 0;
    round_running() = 1;
    const auto now = Timer_get_ms();
    const int interval = 1000 / speed();
    if (previous_speed != speed()) {
        previous_speed = speed();
        timing_epoch() = now;
        timing_budget() = 10;
        frame_interval() = interval;
    }
    if (round_backoff()) {
        frame_interval() = (std::min)(frame_interval() + timing_budget(), 100 * interval);
    } else {
        frame_interval() = (std::max)(frame_interval() - timing_budget(), interval);
    }
    timing_budget() = (std::max)(timing_budget() - 1, 1);
    dispatch_orders();
    round_active() = round_poll() = 1;
}

void Tactics_UpdateGameMsg() {
    if (display_cycles() % 100U != 0) return;
    const auto& team = teams()[viewed_team()];
    if (warn_scan_needed()) {
        const auto count = Units_UnitTypeCount();
        for (int i = 0; i < count && !warn_type_found(); ++i) {
            auto* type = Units_GetTypePtr(i);
            warning_type() = type;
            if ((type->flags & 0x20000000U) && team.side == type->side && type->phase_prerequisite)
                warn_type_found() = 1;
        }
        warn_scan_needed() = 0;
    }
    if (warn_type_found()) {
        const auto id = warning_type()->phase_prerequisite->prerequisite_id;
        const auto team_id = static_cast<std::uint8_t>(viewed_team());
        if (PREREQ_HowMany(id, team_id) <= 0 && prior_required_building()) {
            prior_required_building() = 0;
            GameMsg_TriggerStd(tactics_messages()[0]);
        } else if (PREREQ_HowMany(id, team_id) > 0 && !prior_required_building()) {
            prior_required_building() = 1;
            GameMsg_TriggerStd(tactics_messages()[1]);
        }
    }
    const auto capacity = team.resources[2].usage;
    const auto load = team.resources[2].supply;
    if ((capacity / 100) * 70 > load) GameMsg_TriggerStd(tactics_messages()[2]);
    else if (load < capacity) GameMsg_TriggerStd(tactics_messages()[3]);
}

void Tactics_UpdateDisplay() {
    if (benchmark_enabled()) {
        const auto cycles = timer_cycles();
        if (cycles < benchmark_cycles() && cycles % 100U != 0) return;
    }
    ::dk::Display_UpdatePaletteCycling();
    ++display_cycles();
    ::dk::IGI_UpdateDisplay();
    Tactics_UpdateGameMsg();
}

void Tactics_Act() {
    const auto counter = &::QueryPerformanceCounter;
    const auto now = [counter] {
        LARGE_INTEGER reading{};
        counter(&reading);
        return reading.LowPart;
    };
    const auto report = &::dk::DiagnosticMonoDisplay;
    auto start = now();
    Tactics_ProcessSurrender();
    auto elapsed = now() - start;
    start = now();
    AI_Process();
    report(3, original_data::str_005C698C, now() - start);
    start = now();
    Swaves_Update();
    VORTEX_UpdateDamage();
    Units_UpdateEmpPulses();
    Units_UpdatePowerSpikes();
    elapsed += now() - start;
    start = now();
    Build_Business();
    report(4, original_data::str_005C6994, now() - start);
    start = now();
    Pathsrch_ProcessQueue();
    report(5, original_data::str_005C699C, now() - start);
    Units_ProcessAll();
    start = now();
    Weapon_UpdateProjectiles();
    Expl_UpdateExplosions();
    Ovl_UpdateOverlayAndMiniBuildingVisibility();
    Tactics_CheckWinCond();
    Sound_CheckCD();
    report(6, original_data::str_005C69A8, elapsed + now() - start);
    timer_cycles() = timer_cycles() + 1;
}

std::uint8_t Tactics_IsTime(TACTICS_TIMER* timer, int level) {
    if (benchmark_enabled() && timer_cycles() < benchmark_cycles()) return 1;
    const auto now = native_millis();
    if (now - timer->last < timer->interval) return 0;
    timer->last += timer->interval;
    if (level < frame_skipping()) return 1;
    if (now - timer->last > timer->interval) timer->last = now - timer->interval;
    return 0;
}

void Tactics_TimingReset(std::uint8_t reset_network) {
    const auto now = Timer_get_ms();
    if (previous_speed != speed()) {
        previous_speed = speed();
        timing_epoch() = now;
        timing_budget() = 10;
        frame_interval() = 1000 / speed();
    }
    if (reset_network) {
        network_interval() = peer_interval();
        tactics_timing.last_frame = tactics_timing.frame_delta = 0;
        tactics_timing.round_active = tactics_timing.round_poll = tactics_timing.round_running = 1;
        tactics_timing.round_ready = 0;
        timing_budget() = 10;
        frame_interval() = 1000 / speed();
    }
}

void Tactics_ChangeMiniMapStatus(int index, int delta) {
    if (index < 0 || index >= 9) return;
    auto& count = teams()[index].command_point_load;
    count = std::bit_cast<int>(static_cast<unsigned>(count) + static_cast<unsigned>(delta));
    if (count < 0) trace(1, 0xC53, original_data::str_005C69B4, original_data::str_005C69D8);
}

void Tactics_ProcessSurrender() {
    for (int index = 0; index < 9; ++index) {
        auto& team = teams()[index];
        auto& surrendered = team.surrendered;
        if (!surrendered) continue;
        bool found = false;
        ITERATOR iterator{};
        Iterate_BuildInit(&iterator, index, 0);
        while (auto* building = Iterate_BuildNext(&iterator)) {
            found = true;
            ::dk::Build_DoDamaged(building, 0);
        }
        Iterate_UnitInit(&iterator, index, 0, 6);
        while (auto* unit = Iterate_UnitNext(&iterator)) {
            found = true;
            ::dk::Units_SetHitpoints(unit, 0);
        }
        for (auto* unit = team.unit_head; unit;) {
            found = true;
            auto* next = unit->next;
            ::dk::Units_Delete(unit);
            unit = next;
        }
        if (!found) surrendered = 0;
    }
}

void Tactics_SetGameSpeed(int value) {
    set_speed(value);
}

TACTICS_ADDRESS_NODE* Tactics_NewAddressNode() {
    auto* node = static_cast<TACTICS_ADDRESS_NODE*>(dk_malloc(sizeof(TACTICS_ADDRESS_NODE)));
    if (!node) {
        tactics_error_source() = original_data::str_005C69F8;
        tactics_error_line() = 0xCB1;
        ::dk::_error(3, original_data::str_005C6A1C);
    }
    node->name[0] = node->address[0] = '\0';
    node->next = nullptr;
    return node;
}

void Tactics_RemoveAddressBookEntry(TACTICS_ADDRESS_NODE* entry, TACTICS_ADDRESS_NODE** head) {
    check_address_node(entry != nullptr, 0xCC4, original_data::str_005C6A30, original_data::str_005C6A28);
    check_address_node(*head != nullptr, 0xCC5, original_data::str_005C6A58, original_data::str_005C6A54);
    if (entry->previous) entry->previous->next = entry->next;
    if (entry->next) entry->next->previous = entry->previous;
    if (*head == entry) *head = entry->next;
    entry->next = entry->previous = nullptr;
}

void Tactics_DeleteAddressBookEntry(TACTICS_ADDRESS_NODE** head, const char* name, const char* address) {
    for (auto* entry = *head; entry; entry = entry->next) {
        if (compare_address_names(name, entry->name) || std::strcmp(address, entry->address)) continue;
        Tactics_RemoveAddressBookEntry(entry, head);
        void* storage = entry;
        dk_free(&storage);
        return;
    }
}

void Tactics_AddAddressBookEntry(TACTICS_ADDRESS_NODE** head, const char* name, const char* address) {
    TACTICS_ADDRESS_NODE* previous = nullptr;
    auto* next = *head;
    for (; next; previous = next, next = next->next) {
        const auto name_order = compare_address_names(name, next->name);
        const auto address_order = std::strcmp(address, next->address);
        if (name_order < 0 || (!name_order && address_order < 0)) break;
        if (!name_order && !address_order) return;
    }
    auto* node = Tactics_NewAddressNode();
    std::memcpy(node->name, name, std::strlen(name) + 1);
    std::memcpy(node->address, address, std::strlen(address) + 1);
    node->previous = previous;
    node->next = next;
    if (next) next->previous = node;
    if (previous) previous->next = node;
    else *head = node;
}

void Tactics_FreeAddressBook(TACTICS_ADDRESS_NODE** head) {
    for (auto* entry = *head; entry;) {
        auto* next = entry->next;
        Tactics_RemoveAddressBookEntry(entry, head);
        void* storage = entry;
        dk_free(&storage);
        entry = next;
    }
}

void Tactics_NetGameStarting() {
    saved_network_speed() = speed();
}

void Tactics_NetGameEnding() {
    set_speed(saved_network_speed());
}

void Tactics_CheckForDuplicates() {
    bool duplicated = false;
    ITERATOR outer{};
    Iterate_UnitInitAll(&outer);
    while (auto* unit = Iterate_UnitNext(&outer)) {
        auto inner = outer;
        while (auto* other = Iterate_UnitNext(&inner)) {
            if (unit == other || unit->id != other->id) continue;
            duplicated = true;
            trace(1, 0xD7D, original_data::str_005C6A7C, original_data::str_005C6AA0, unit->id);
            log_duplicate_unit_base(*unit, unit->service_building, 0xD81, original_data::str_005C6AD8, original_data::str_005C6AFC);
            log_duplicate_unit_base(*unit, unit->pickup_building, 0xD86, original_data::str_005C6B3C, original_data::str_005C6B60);
            log_duplicate_unit_base(*other, other->service_building, 0xD8B, original_data::str_005C6BA4, original_data::str_005C6BC8);
            log_duplicate_unit_base(*other, other->pickup_building, 0xD90, original_data::str_005C6C08, original_data::str_005C6C2C);
        }
        Iterate_BuildInit(&inner, 0, 7);
        while (auto* building = Iterate_BuildNext(&inner)) {
            if (unit->id != building->id) continue;
            duplicated = true;
            trace(1, 0xD9C, original_data::str_005C6C70, original_data::str_005C6C94, unit->id);
            log_duplicate_unit_base(*unit, unit->service_building, 0xDA0, original_data::str_005C6CD8, original_data::str_005C6CFC);
            log_duplicate_unit_base(*unit, unit->pickup_building, 0xDA5, original_data::str_005C6D3C, original_data::str_005C6D60);
        }
    }
    Iterate_BuildInit(&outer, 0, 7);
    while (auto* building = Iterate_BuildNext(&outer)) {
        auto inner = outer;
        while (auto* other = Iterate_BuildNext(&inner)) {
            if (building == other || building->id != other->id) continue;
            duplicated = true;
            trace(1, 0xDB8, original_data::str_005C6DA4, original_data::str_005C6DC8, building->id);
        }
    }
    if (duplicated) report_invalid_state(0xDBF, original_data::str_005C6E04, original_data::str_005C6E28);
}

} // namespace dk
