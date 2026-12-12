#pragma once

#include "dk_structs.h"
#include "dk_data.h"

#include <bit>
#include <cstring>
#include <span>

struct HWND__;
struct tagMSG;

namespace dk {

struct SList;
struct MeMiniMap;
namespace mm_instant { struct Layer; struct TIButton; struct InterfaceFont; struct String; struct ScrollItem; struct Edit; }
namespace me_terrain { struct TerrainNameNode; }
namespace me_endcond {
struct DescriptionControls {
    mm_instant::Edit* name;
    mm_instant::String* text;
    mm_instant::Layer* description;
};
}
struct IgiSharedControls {
    int mfd_mode, current_operation, pending_operation, popup;
    UNIT* first_unit;
    BUILDING* building;
    std::uint8_t bridges_hidden, mfd_tab, display_flags;
    int message_count, mouse_x, mouse_y, hover_zone;
    std::uint16_t scroll_speed;
    int minimap_origin_x, minimap_origin_y;
    std::uint16_t minimap_screen_x, minimap_screen_y;
    int first_comms_box;
    SList* saved_games;
};
inline IgiSharedControls igi_shared{};
struct IgiBuildPanel {
    int mode;
    std::uint16_t selected_type;
    SList* lists[4];
    std::uint8_t show_upgrades;
    std::uint8_t advanced_orders;
};
inline IgiBuildPanel igi_build_panel{};

struct IgiDialogState {
    char save_name[0xFF];
    std::uint8_t quit_marked;
    int quit_destination, quit_reason;
    SList* mission_list;
    char notice_first[0xFF], notice_second[0xFF];
    void (*notice_action)();
    char confirmation[0xFF];
    void (*confirm_action)(int);
};
inline IgiDialogState igi_dialogs{};
struct IgiTrailPanel {
    SList* list;
    char name[0xFF];
    std::uint16_t name_sequence;
    int waypoint_mode;
    WAYPOINT* current_waypoint;
    int trail_index, selected_row;
    TRAIL* selected_trail;
    std::uint8_t waypoint_modes[3];
    std::uint8_t advanced, editing;
    int previous_panel, communications_mode;
    char waypoint_delay[0xFF], waypoint_target[0xFF];
};
inline IgiTrailPanel igi_trail_panel{};
inline int igi_map_bookmarks[18]{};
struct IgiInputState {
    int mouse_x, mouse_y, event_x, event_y;
    unsigned mouse_buttons;
    int scan, modifiers, zone;
    std::uint8_t key, mouse_changed;
    std::uint16_t drag_x, drag_y;
    std::uint8_t dragging;
    std::uint16_t click_map_x, click_map_y, click_tile_x, click_tile_y;
    UNIT* clicked_unit;
    BUILDING* clicked_building;
    WAYPOINT* clicked_waypoint;
};
inline IgiInputState igi_input{};

struct IgiHoverState {
    unsigned buttons;
    std::uint16_t tile_x, tile_y;
    int modifiers;
    UNIT* unit;
    BUILDING* building;
    WAYPOINT* waypoint;
    void* item;
    std::uint8_t item_visible, show_tooltip, force_tooltip;
    int item_x, item_y;
};
inline IgiHoverState igi_hover{};

struct IgiSelectionSummary {
    UNIT_TYPE* common_type;
    int autonomy, preservation, tenacity;
    std::uint8_t morph, transforming, can_phase, some_phased, special, all_phased;
};
inline IgiSelectionSummary igi_selection_summary{};
struct IgiBlipJump {
    int return_x, return_y, last_x, last_y;
    std::uint32_t time;
};
inline IgiBlipJump igi_blip_jump{};

struct IgiButtonArt {
    std::uint8_t width, height;
    std::uint16_t source_x;
    std::uint8_t text_left, text_y, text_right, unused;
};
inline IgiButtonArt igi_button_art[4]{};

struct IgiFrameTiming {
    std::uint32_t last_tick;
    std::uint32_t samples;
    float elapsed, total_elapsed, frame_ms, frame_rate, average_frame_rate;
};
inline IgiFrameTiming igi_frame_timing{};
inline int igi_quick_bookmark_x{}, igi_quick_bookmark_y{};
inline std::uint8_t igi_resource_team{};
inline int igi_resource_amount{}, igi_resource_bar_head{}, igi_resource_bar_tail{},
           igi_resource_bar_reserved{}, igi_resource_bar_displayed{}, igi_resource_supply{};
inline std::int16_t igi_drag_velocity_x{}, igi_drag_velocity_y{};
inline std::uint16_t igi_selection_anchor_x{}, igi_selection_anchor_y{};
inline BUILDING* igi_last_spied_building{};
inline int igi_pressed_build_index{};
inline int igi_previous_mfd{}, igi_display_skip{};
inline std::uint8_t igi_secondary_flags{};
inline std::uint16_t igi_minimap_width{}, igi_minimap_height{};
inline GRAPH_CLIP_RECT igi_minimap_clip{};
inline TILE_BITMAP igi_static_radar{};
struct IgiSoundQueue {
    int count;
    std::uint8_t state;
    const char* name;
};
inline IgiSoundQueue igi_sound_queue{};
struct IgiCommsSlot {
    int active, team, checked;
};
inline IgiCommsSlot igi_comms_slots[7]{};
inline const char* igi_localized_labels[58]{};
inline std::uint32_t display_cycle_count{};
inline std::uint16_t net_host_id{};
using NetworkChecksums = std::array<std::uint32_t, 33>;
inline std::uint8_t network_outgoing[0xFF]{};
inline NetworkChecksums network_player_checksums[8]{};
inline int network_crc_received[8]{};
struct ProductionQueue {
    BUILD_ID primary;
    GLL* makers;
    int priority, general_paused, primary_paused;
    GLL* paused;
};
inline ProductionQueue production_queues[9 * 200]{};
inline int production_initialized{};
inline std::uint16_t** low_fog_grids[9]{};
inline std::uint16_t** high_fog_grids[9]{};
inline auto fog_shroud_enabled = original_data::shroud_enabled_initial;
inline auto fog_visibility_enabled = original_data::fog_enabled_initial;
struct SyncNumberState {
    char digits[192];
    int source_line;
    const char* source_file;
    char* cursor;
};
inline SyncNumberState sync_numbers{};
inline auto& sync_number_cursor = sync_numbers.cursor;
inline int grassfire_initialized{}, grassfire_rows{}, grassfire_columns{};
inline int** grassfire_scratch{};
inline void *grassfire_copy{}, *grassfire_front{}, *grassfire_back{};
inline BLOB_REGION blob_regions[2000]{};
inline auto terrain_shade_offsets = original_data::shade_offsets_initial;
inline std::int32_t terrain_altitude_levels{};
inline std::uint8_t terrain_altitude_tree[0x1555]{};
inline std::uint8_t map_tile_cache[400]{};
inline auto map_redraw_pending = original_data::view_redraw_initial;
inline std::int32_t mapgrid_unit_influence[16]{};
inline std::uint8_t* tile_texture_pixmaps[512]{};
inline PathBlock* path_free_head{};
inline std::uint32_t path_pooled_blocks{};
inline SAVE_BLOCK_NODE* save_block_tree{};
inline SAVE_BLOCK_NODE* save_block_leaf{};
inline GLL* region_entries{};
inline GLL* active_vortices{};
struct DeadItem {
    int id, count;
};
static_assert(sizeof(DeadItem) == 8 && offsetof(DeadItem, count) == 4);
struct EndConditionState {
    int objective_counter_a, objective_counter_b;
    int marked_items, dead_item_count;
    DeadItem dead_items[200];
    int initial_buildings[9], initial_units[9];
    int other_initial_buildings[9], other_initial_units[9];
    int tree_delay[9];
};
inline EndConditionState end_conditions{};
struct LoggingOptions {
    std::uint32_t mask;
    char path[260];
    std::uint8_t clear, reserved_a, to_file, to_mono, reserved_b;
    unsigned mono_columns;
    std::uint32_t options;
    int mono_rows;
};
inline LoggingOptions logging_options{};

inline const char* g_trace_file{};
inline int g_trace_line{};
inline const char* g_error_file{};
inline int g_error_line{};
inline const char* lobby_background_asset{original_data::str_0060248C};
inline const char* desktop_assets{original_data::str_00612BB8};
inline const std::uint8_t* interface_frame_palette{original_data::menu_frame_colors.data()};
inline int g_mono_screen_active{};
inline std::uint32_t g_interface_allocations{};
inline int g_multiplayer_active{};
inline std::uint32_t g_desktop_default_flags{};
inline unsigned g_string_allocation_quantum{original_data::menu_string_quantum_initial};
inline int g_session_is_host{};
inline std::uint16_t g_local_player_id{};
struct PlayerMediaStatus {
    std::int32_t changed;
    std::int32_t original;
    std::int32_t expansion;
};
inline int player_media_receipts[8]{};
inline PlayerMediaStatus player_media_status[8]{};
inline int g_latin_fonts{};
inline JAPANESE_FONT japanese_font_state{};
inline int& japanese_font_height_word() noexcept {
    return reinterpret_cast<int&>(japanese_font_state.height);
}
inline const std::int32_t* localization_pack_class{};
struct DefenseClass;
inline constexpr int damage_category_count = 260;
struct DamageClasses {
    DefenseClass* defenses[40];
    int offense_count;
    std::byte padding[12];
    int offenses[damage_category_count];
    int defense_count;
};
inline DamageClasses damage_classes{};
inline FONT latin_fonts[21]{};

inline FONT read_font_slot(int index) noexcept {
    return latin_fonts[index];
}

inline std::uint8_t* font_width_bytes(int index) noexcept {
    return latin_fonts[index].widths;
}

inline int font_slot_height(int index) noexcept {
    return latin_fonts[index].height;
}

inline std::uint8_t font_slot_color(int index) noexcept {
    return latin_fonts[index].color;
}

inline int g_viewing_team{};
inline volatile std::uint32_t g_timer_cycles{};
inline PATH_POINT view_pixel_origin{};
inline PATH_POINT view_tile_coordinates{};
inline PATH_POINT view_subtile_offset{};
inline int g_map_width{};
inline int g_map_height{};
inline MAPGRID_CELL** g_mapgrid_rows{};
inline int g_mapgrid_width{};
inline int g_mapgrid_height{};
inline int g_mapgrid_extents[5]{};
inline GRAPH_DIRTY_GRID* map_dirty_grid{};
inline auto igi_viewport = std::bit_cast<GRAPH_CLIP_RECT>(original_data::igi_viewport_bounds);
inline const GRAPH_CLIP_RECT* map_clip_rectangle{&igi_viewport};
// The wide effect lookup reads beyond the shade rows into the low blend plane.
inline constexpr std::size_t shade_palette_bytes = 0x4100;
inline constexpr std::size_t terrain_blend_bytes = 0x10000;
alignas(256) inline std::uint8_t terrain_palette_planes[shade_palette_bytes + 2 * terrain_blend_bytes]{};
inline auto* const shade_palette_storage = terrain_palette_planes;
inline auto* const terrain_blend_low = terrain_palette_planes + shade_palette_bytes;
inline auto* const terrain_blend_high = terrain_blend_low + terrain_blend_bytes;
inline std::uint8_t* active_shade_palette{shade_palette_storage};
inline std::uint8_t map_scratch_pixels[24 * 24]{};
inline TILE_BITMAP map_scratch_bitmap{map_scratch_pixels,
    static_cast<std::uint32_t>(original_data::scratch_bitmap_dimensions[0]),
    original_data::scratch_bitmap_dimensions[1], original_data::scratch_bitmap_dimensions[2]};
#ifdef DARKREIGN_RUNTIME_DATA
inline std::array<PATH_POINT, 8> path_parent_steps{};
#else
inline const auto path_parent_steps =
    std::bit_cast<std::array<PATH_POINT, 8>>(original_data::path_neighbor_offsets_initial);
#endif
inline std::uint32_t path_max_cost{};
inline std::uint32_t path_min_cost{original_data::search_min_cost_initial};
inline std::uint32_t path_max_score{};
inline std::uint32_t path_min_score{original_data::search_min_score_initial};
inline std::uint32_t path_direction_order{};
struct PathTraceCursor {
    std::uint8_t stopped;
    std::byte padding[3];
    std::uint32_t direction;
    PATH_POINT position;
    std::int32_t origin_visits;
};
struct PathTraceBounds {
    PATH_POINT min;
    PATH_POINT max;
};
struct PathSearchState {
    std::int32_t algorithm;
    PATH_FRONTIER* frontier;
    PATH_CELL** cell_rows;
    std::uint8_t* row_marks;
    UNIT* current_unit;
    std::uint32_t reserved;
    PATH_POINT start, popped, goal, best;
    std::uint32_t best_remaining, goal_radius, call_work, unit_work;
    std::uint32_t remaining_budget, base_budget, triple_budget;
    PATH_UNIT_QUEUE unit_queues[9];
    std::uint32_t team;
    const void* cached_mobility;
    PATH_POINT cached_endpoint, cached_goal;
    PathTraceCursor trace_cursors[2];
    PATH_POINT trace_origin;
    PathTraceBounds trace_bounds;
    std::uint32_t selected_walker;
    PATH result;
    PATH_POINT trace_normal;
};
inline PathSearchState path_search_state{};
inline auto& g_path_team = path_search_state.team;
inline auto& path_trace_cursors = path_search_state.trace_cursors;
inline auto& path_trace_bounds = path_search_state.trace_bounds;
inline auto& path_trace_origin = path_search_state.trace_origin;
inline auto& path_trace_normal = path_search_state.trace_normal;
inline auto& path_cached_mobility = path_search_state.cached_mobility;
inline TILE_BITMAP map_terrain_buffer{};
inline TILE_BITMAP igi_terrain_minimap{}, igi_minimap{};
inline std::uint8_t radar_sweep_colors[520]{};

struct CampaignSoundState {
    std::uint32_t campaign_mode;
    std::int32_t maximum_cache_bytes;
};
inline CampaignSoundState campaign_sound_state{};

// The unaligned mode word shares its high byte with the low byte of the cache limit.
inline std::uint32_t campaign_mode_word() noexcept {
    return campaign_sound_state.campaign_mode |
        (static_cast<std::uint32_t>(campaign_sound_state.maximum_cache_bytes) << 24);
}

inline void set_campaign_mode_word(std::uint32_t mode) noexcept {
    campaign_sound_state.campaign_mode = mode & 0xFFFFFFU;
    auto& cache = campaign_sound_state.maximum_cache_bytes;
    cache = std::bit_cast<int>((static_cast<std::uint32_t>(cache) & ~0xFFU) | (mode >> 24));
}
struct ColorComponents {
    std::uint8_t red[256], green[256], blue[256];
};
inline ColorComponents palette_components{};
inline ColorComponents radar_components{};
struct ShellFont {
    void* allocation;
    std::uint8_t* pixels;
    std::uint16_t width, height;
    std::uint16_t widths[256], offsets[256];
};
inline ShellFont shell_fonts[20]{};
struct SavedVideoColor {
    std::uint8_t red, green, blue, flags;
};
inline SavedVideoColor saved_video_palette[256]{};
struct PhongTables {
    std::uint8_t shades[32768];
    std::int32_t divisions[8192];
};
inline auto phong_tables = std::bit_cast<PhongTables>(original_data::phong_shade_initial);
struct PhongScratch {
    int rows;
    std::uint32_t deltas[4];
    std::uint32_t tile_row_steps[4];
};
inline PhongScratch phong_scratch{};

inline std::uint8_t phong_shade(unsigned index) noexcept {
    if (index < std::size(phong_tables.shades)) return phong_tables.shades[index];
    index -= std::size(phong_tables.shades);
    const auto word = index / 4;
    if (word >= std::size(phong_tables.divisions)) return 0;
    return static_cast<std::uint8_t>(
        std::bit_cast<std::uint32_t>(phong_tables.divisions[word]) >> ((index % 4) * 8));
}

inline std::uint32_t phong_division(std::int32_t difference) noexcept {
    return std::bit_cast<std::uint32_t>(phong_tables.divisions[4096 + difference]);
}

inline std::uint8_t rgb555_palette_indices[32768]{};
inline std::uint32_t palette_blend_weights[16384]{};
alignas(256) inline std::uint8_t palette_remaps[8192]{};
inline int g_launch_transport{};
inline int g_chat_ended{};
inline unsigned g_lobby_map_type{};
inline unsigned g_lobby_browse_type{};
inline unsigned g_lobby_random_map{};
inline int g_manual_starts{};
inline int g_session_changed{};
inline int g_slot_update_lockout{};
inline int g_session_launch_pending{};
inline int g_building_type_count{};
inline auto& g_orders_sync_line = sync_numbers.source_line;
inline unsigned g_unit_initialization_state{};
inline std::uint32_t g_log_started_ms{};
inline int g_parser_error_line{};
inline int g_igi_action_mode{};
inline int g_mobility_type_count{};
inline float inverse_speed_rows[16][256]{};
struct MovementEffects {
    GLL* overlays;
    std::byte padding[12];
    EFFECT_TYPE types[16];
};
inline MovementEffects movement_effects{};
inline int g_server_topology{};
inline int g_rearm_step{};
inline int g_healing_step{};
inline int g_repair_step{};
inline int g_healing_cost{};
inline int g_repair_cost{};
inline int g_retaliation_range{original_data::tactical_retaliation_range};
inline int g_rapid_defense_range{original_data::rapid_defense_range_initial};
inline const char* g_parser_error_file{};
inline auto& g_orders_sync_file = sync_numbers.source_file;
inline char* g_objective_names[9]{};
inline END_TREE* g_primary_condition_trees[9]{};
inline END_TREE* g_secondary_condition_trees[9]{};
inline UNIT_LIST g_selected_units{};
inline UNIT_LIST g_unit_groups[10]{};
inline BUILD_ID g_selected_building{};
inline TRAIL g_editing_trail{};
inline ORDER_QUEUE g_primary_orders{};
inline ORDER_QUEUE g_secondary_orders{};
inline int g_scenario_directory_type{};
struct ScenarioPaths {
    char name[0x104];
    char directory[0x104];
    char definition[0x104];
    char map[0x104];
    char preview[0x104];
    char terrain_name[13];
    char terrain_directory[0x104];
    char terrain_tiles[0x104];
    char terrain_palette[0x104];
};
inline ScenarioPaths scenario_paths{};
inline HWND__* g_game_window{};
inline int igi_transfer_length{-1};
inline GAME_MSG* game_message_slots[99]{};
struct NetworkIdentityConfig {
    int start_mode;
    std::uint8_t resume;
    char player_name[64];
    char server_name[64];
    std::byte padding[3];
    int scan_servers;
    TACTICS_ADDRESS_NODE* address_book;
    TACTICS_ADDRESS_NODE* phone_book;
};
inline NetworkIdentityConfig network_identity{};
inline auto& internet_address_book = network_identity.address_book;
inline auto& modem_phone_book = network_identity.phone_book;
struct TransportOptions {
    std::uint32_t serial_port, serial_baud;
    std::uint32_t modem_port, modem_baud;
    char initialization[64];
    char phone[128];
    std::uint32_t dialing;
    std::byte padding[4];
};
inline TransportOptions transport_options{};

struct TerrainElevations {
    std::uint8_t fine_to_coarse[64];
    float heights[32];
};
inline TerrainElevations terrain_elevations{};
struct TacticsRunOptions {
    void* statistics_file;
    void* benchmark_file;
    unsigned benchmark_cycles;
    std::uint32_t benchmark_next_cycle;
    std::uint8_t skip_shell, primary_production_queue, check_end_conditions;
    std::uint8_t base_initialized, common_initialized, game_initialized, window_mode;
    std::uint8_t orders_log_enabled, close_statistics, benchmark_enabled;
    std::int8_t allocation_mode;
    std::uint8_t state_messages, bypass_exception_handler, skip_movies;
    std::int8_t brightness;
    std::uint8_t paused, editing_flags, editor_active;
    std::uint8_t game_rule_flags[8];
    std::int8_t digital_enabled, redbook_enabled;
    std::uint8_t reserved_switch;
    std::byte padding[3];
};
inline TacticsRunOptions tactics_run_options{};
inline auto& primary_production_queue = tactics_run_options.primary_production_queue;
inline auto& g_editing_flags = tactics_run_options.editing_flags;
inline auto& game_rule_flags = tactics_run_options.game_rule_flags;
struct TacticsGameplaySettings {
    std::uint8_t reserved_switch;
    std::byte padding[3];
    int tech_level, tech_override;
    int speed, sound_cache_kb, instant_action;
    int health_thresholds[2];
    std::uint8_t allow_move, allow_fire;
    std::byte delay_padding[2];
    std::uint32_t tooltip_delay, digital_volume;
    std::uint16_t scroll_speed;
    std::uint8_t scroll_inverted, advanced_panel;
    int sound_effect_radius;
};
inline TacticsGameplaySettings tactics_settings{};
inline auto& g_game_tech_level = tactics_settings.tech_level;
inline auto& g_game_tech_override = tactics_settings.tech_override;
inline auto& g_instant_action = tactics_settings.instant_action;
inline auto& health_thresholds = tactics_settings.health_thresholds;
inline auto& g_network_start_mode = network_identity.start_mode;
inline auto& g_resume_network_session = network_identity.resume;

struct DebugExitAction {
    DebugExitAction* next;
    void (*callback)();
};
struct DebugAllocationStats {
    std::uint32_t unused;
    std::uint32_t current_count, current_bytes;
    std::uint32_t peak_count, peak_bytes;
    std::uint32_t total_count, total_bytes;
};
struct DebugAllocationSymbol {
    const char* name;
    const DebugAllocationStats* stats;
    const DebugAllocationSymbol* left;
    const DebugAllocationSymbol* right;
};
struct DebugAllocationModule {
    const char* name;
    const DebugAllocationStats* stats;
    const DebugAllocationSymbol* symbols;
    const DebugAllocationModule* next;
};
inline const DebugAllocationModule* debug_allocation_modules{};
inline DebugExitAction* debug_exit_actions{};
inline auto& debug_allocation_mode = tactics_run_options.allocation_mode;

struct TacticsTiming {
    unsigned network_interval;
    int frame_interval;
    unsigned round_elapsed;
    int budget;
    unsigned epoch;
    int last_frame, frame_delta;
    int round_active, round_poll, round_running, round_ready;
};
inline TacticsTiming tactics_timing{};

inline std::int32_t tactics_pack_classes[5]{};
inline std::uint32_t building_warning_prior{};
inline std::uint32_t building_warning_scan{};
inline std::uint32_t building_warning_found{};
extern tagMSG tactics_window_message;
inline void* tactics_application_instance{};
struct TacticsBenchmarkPaths {
    char statistics[260];
    char playback[260];
};
inline TacticsBenchmarkPaths tactics_benchmark_paths{};

// Mission state and live process configuration, with separate save semantics.
struct TacticsSaveState {
    UNIT_TYPE* warning_unit_type;
    std::uint32_t reserved;
    int expansion_capability;
    int expansion_authorized;
    int original_authorized;
    int check_game_cd;
    int active_expansion_rules;
    int campaign_warnings[3];
    int single_player;
    char configuration_prefix[0x1A];
    char animation_file[13];
    char building_file[13];
    char damage_file[13];
    char effects_file[13];
    char overlays_file[13];
    char overlay_effects_file[13];
    char units_file[13];
    char weapons_file[13];
    char general_file[13];
    char map_palette[13];
    char radar_palette[13];
    char briefing_directory[13];
    char working_directory[0x104];
    char installation_directory[0x104];
    char data_directory[0x104];
    char media_directory[0x104];
    char original_definitions[0x104];
    char expansion_definitions[0x104];
    char alignment[2];
    const char* definition_root;
    char download_directory[0x104];
    char messages_directory[0x104];
    char ai_directory[0x104];
    char scenarios_directory[0x104];
    char multiplayer_directory[0x104];
    char saves_directory[0x104];
    char interface_directory[0x104];
    char transfers_directory[0x104];
    int video_state;
    char command_line[0x104];
};
inline TacticsSaveState tactics_save_state{};
inline int& g_expansion_capability = tactics_save_state.expansion_capability;
inline int& g_expansion_authorized = tactics_save_state.expansion_authorized;
inline int& g_original_authorized = tactics_save_state.original_authorized;
inline int& g_check_game_cd = tactics_save_state.check_game_cd;
inline int& g_active_expansion_rules = tactics_save_state.active_expansion_rules;
inline int& g_single_player = tactics_save_state.single_player;
inline int& g_video_state = tactics_save_state.video_state;

struct ShellProgressState {
    int screen_current;
    int screen_next;
    int previous_screen;
    int scenario_mode;
    std::uint16_t progress_only;
    std::uint16_t expansion_authorized;
    int mission_highlight;
    int mission_unlocked;
    int mission_won;
    std::uint16_t campaign_completion[4];
    int mission_selection;
    int campaign_selection;
    char scenario_title[64];
    int previous_mission;
    int previous_campaign;
    SHELL_TEAM_STATS teams[8];
};
inline ShellProgressState shell_progress{};

struct MeBigMap {
    int zoom;
    int maximum_zoom;
    std::byte unknown_08[0x14];
    int edge_speed;
    int drag_x, drag_y;
};
static_assert(offsetof(MeBigMap, edge_speed) == 0x1C);
static_assert(offsetof(MeBigMap, drag_y) == 0x24);
static_assert(sizeof(MeBigMap) == 0x28);
static_assert(offsetof(MeBigMap, maximum_zoom) == 4);

struct EditorTeamStats {
    int buildings, units, worth;
};

struct TerrainBrush {
    ME_BRUSH base;
    int left, right, top, bottom;
    int altitude, size, texture, variation, shape;
    int spray, paint_texture, paint_altitude, reserved;
    unsigned masks;
    std::uint8_t* visited;
    std::uint8_t* mask;
    int mask_texture, mask_inclusive;
};

struct EditorPathBrush : ME_OBJECT_BRUSH {
    TRAIL trail;
    unsigned trail_flags;
};

struct MapEditorState {
    ME_EDITOR_PREFIX prefix;
    ME_BRUSH* active_brush;
    ME_OBJECT_BRUSH object_brush;
    TerrainBrush terrain_brush;
    ME_BRUSH start_brush;
    ME_BRUSH region_brush;
    EditorPathBrush path_brush;
    ME_BRUSH base_brush;
    TILE_BITMAP zoom_tile;
    std::uint32_t mode_flags;
    int show_object_ids, show_object_owners, loaded_mode;
    MeBigMap big_map;
    mm_instant::Layer* map_object;
    int selected_team;
    EditorTeamStats teams[9];
    int overlay_count, water_count, crystal_count;
    MeMiniMap* minimap;
    ME_BRUSH* previous_start_brush;
    ME_BRUSH* previous_region_brush;
    mm_instant::TIButton* terrain_zoom_in;
    mm_instant::TIButton* object_zoom_in;
    struct RelationControl {
        int selection;
        ME_MENU_BAR* menu;
    } relations[8];
    mm_instant::Layer* root;
    mm_instant::InterfaceFont* fonts[4];
    int selected_mode, selected_side;
    ME_MENU_BAR* side_menu;
    mm_instant::String* pending_name;
    mm_instant::String* loaded_name;
    mm_instant::Layer* scenario_list;
    mm_instant::Layer* scenario_mode_menu;
    unsigned scenario_crc;
    mm_instant::Layer* entity_lists[3];
    mm_instant::Layer* region_list;
    mm_instant::Layer* masks;
    mm_instant::Layer* textures;
    mm_instant::ScrollItem* default_entity_row;
    mm_instant::ScrollItem* default_terrain_row;
    struct {
        me_terrain::TerrainNameNode* first;
        me_terrain::TerrainNameNode* last;
        int count;
    } terrain_names;
    me_terrain::TerrainNameNode* current_terrain;
    struct PathControls {
        mm_instant::String* text;
        ME_MENU_BAR* direction_menu;
        int direction;
        unsigned direction_mask;
    } paths;
    mm_instant::String* credits_text;
    mm_instant::String* tech_text;
    int selected_group;
    ME_MENU_BAR* main_menu;
    ME_MENU_BAR* terrain_brush_menu;
    ME_MENU_BAR* object_brush_menu;
    mm_instant::Layer* status_label;
    mm_instant::Layer* relations_panel;
    mm_instant::Layer* group_menu;
    mm_instant::Layer* condition_panel;
    mm_instant::Layer* condition_footer;
    me_endcond::DescriptionControls end_condition;
    me_endcond::DescriptionControls fsm;
};
inline MapEditorState map_editor{};
inline auto& me_editor_prefix() noexcept { return map_editor.prefix; }
inline auto& g_editor_mode_flags = map_editor.mode_flags;
inline auto& g_editor_selected_team = map_editor.selected_team;
inline auto& editor_big_map = map_editor.big_map;

inline std::uint32_t& me_object_allocations() noexcept { return ::dk::g_interface_allocations; }
inline const char*& me_log_source() noexcept { return ::dk::g_trace_file; }
inline std::int32_t& me_log_line() noexcept { return ::dk::g_trace_line; }
inline std::int32_t& me_mono_active() noexcept { return ::dk::g_mono_screen_active; }
inline std::uint32_t me_mono_reserved_bytes_storage{};
inline auto& me_mono_reserved_bytes() noexcept { return me_mono_reserved_bytes_storage; }
inline std::uint32_t me_mono_column_bytes_storage{};
inline auto& me_mono_column_bytes() noexcept { return me_mono_column_bytes_storage; }
inline std::uint32_t me_mono_row_storage{};
inline auto& me_mono_row() noexcept { return me_mono_row_storage; }
inline auto& active_editor_brush = map_editor.active_brush;
inline auto& me_active_brush() noexcept { return active_editor_brush; }
inline auto& me_object_brush() noexcept { return map_editor.object_brush; }
inline auto& me_terrain_brush() noexcept { return map_editor.terrain_brush.base; }
inline auto& me_start_brush() noexcept { return map_editor.start_brush; }
inline auto& me_region_brush() noexcept { return map_editor.region_brush; }
inline auto& me_path_brush() noexcept { return map_editor.path_brush; }
inline auto& me_base_brush() noexcept { return map_editor.base_brush; }
inline auto& me_mode_flags() noexcept { return ::dk::g_editor_mode_flags; }

inline void* net_anet_context_storage{};
inline auto& net_anet_context() noexcept { return net_anet_context_storage; }
inline std::int32_t& net_multiplayer_active() noexcept { return ::dk::g_multiplayer_active; }
#ifdef DARKREIGN_RUNTIME_DATA
inline NET_SLOT_INFO net_empty_slot{};
#else
inline const auto net_empty_slot = std::bit_cast<NET_SLOT_INFO>(original_data::net_empty_slot_initial);
#endif
inline NET_SLOT_INFO net_slots[8]{};
inline NET_SLOT_INFO net_local_slot{};
inline int net_local_slot_number{};
inline const NET_SLOT_INFO& net_slot_empty_info() noexcept { return net_empty_slot; }
inline auto& net_player_slots() noexcept { return net_slots; }
inline NET_SLOT_INFO& net_console_slot_info() noexcept { return net_local_slot; }
inline AL_LIST net_discovered_sessions_storage{};
inline auto& net_discovered_sessions() noexcept { return net_discovered_sessions_storage; }
inline std::int32_t& net_console_is_host() noexcept { return ::dk::g_session_is_host; }
inline std::uint16_t& net_console_player_id() noexcept { return ::dk::g_local_player_id; }
inline AL_LIST net_players{};
inline AL_LIST& net_session_players() noexcept { return net_players; }
inline char net_console_name[16]{};
inline void (*net_chat_message_handler)(std::uint32_t, const char*, const char*){};
inline void (*net_kick_handler)(){};
inline void (*net_host_change_handler)(){};
inline void (*net_transfer_complete_handler)(){};
inline std::uint32_t net_round_number_storage{};
inline auto& net_round_number() noexcept { return net_round_number_storage; }
inline NET_ROUND_PAYLOAD net_round_incoming_storage[8]{};
inline auto& net_round_incoming() noexcept { return net_round_incoming_storage; }
inline NET_ROUND_PAYLOAD net_round_future_storage[8]{};
inline auto& net_round_future() noexcept { return net_round_future_storage; }
inline std::uint32_t net_round_interval_storage{};
inline auto& net_round_interval() noexcept { return net_round_interval_storage; }
struct NetTransferState {
    int receive_complete;
    int phase;
    int transfer_abort;
    std::int32_t progress, total_progress;
    std::byte padding_14[4];
    int player_responses[8];
    int transfer_required, transfer_completed;
    char receive_directory[0x104];
    int receive_response, abort_response;
    std::byte padding_14C[4];
    NET_TRANSFER_SLOT_STATUS slots[8];
};
inline NetTransferState transfer_state{};
inline auto& net_transfer_progress() noexcept { return transfer_state.progress; }
inline auto& net_transfer_total_progress() noexcept { return transfer_state.total_progress; }
inline auto& net_transfer_slot_statuses() noexcept { return transfer_state.slots; }
inline AL_LIST net_server_list_storage{};
inline auto& net_server_list() noexcept { return net_server_list_storage; }
inline std::uint32_t net_server_last_search_storage{};
inline auto& net_server_last_search() noexcept { return net_server_last_search_storage; }
inline std::uint32_t net_server_search_delay_storage{};
inline auto& net_server_search_delay() noexcept { return net_server_search_delay_storage; }

inline std::int32_t next_id_storage{};
inline auto& next_id() noexcept { return next_id_storage; }
inline std::uint32_t random_non_sync_seed_storage{};
inline auto& random_non_sync_seed() noexcept { return random_non_sync_seed_storage; }
inline std::uint32_t random_sync_seed_storage{};
inline auto& random_sync_seed() noexcept { return random_sync_seed_storage; }
// The initialized table starts at 1.0f; the original image owns all 1024 samples.
inline const auto& geom_cosines() noexcept { return original_data::geom_cosines; }
inline auto& map_width() noexcept { return ::dk::g_map_width; }
inline auto& map_height() noexcept { return ::dk::g_map_height; }
inline std::int32_t line_initialized_storage{};
inline auto& line_initialized() noexcept { return line_initialized_storage; }
inline std::int32_t line_element_warning_storage{};
inline auto& line_element_warning() noexcept { return line_element_warning_storage; }
inline std::int32_t line_hyp_warning_storage{};
inline auto& line_hyp_warning() noexcept { return line_hyp_warning_storage; }
inline std::int32_t** line_hyp_rows_storage{};
inline auto& line_hyp_rows() noexcept { return line_hyp_rows_storage; }
inline MAPCELL** map_rows_storage{};
inline auto& map_rows() noexcept { return map_rows_storage; }
inline volatile std::uint32_t& timer_cycles() noexcept { return ::dk::g_timer_cycles; }
inline auto& path_frontier() noexcept { return ::dk::path_search_state.frontier; }
inline auto& path_cell_rows() noexcept { return ::dk::path_search_state.cell_rows; }
inline auto& path_current_unit() noexcept { return ::dk::path_search_state.current_unit; }
inline auto& path_unit_queues() noexcept { return ::dk::path_search_state.unit_queues; }
inline auto& path_search_result() noexcept { return ::dk::path_search_state.result; }
inline std::int32_t overlay_type_count_storage{};
inline auto& overlay_type_count() noexcept { return overlay_type_count_storage; }
inline OVERLAY* overlay_head_storage{};
inline auto& overlay_head() noexcept { return overlay_head_storage; }
inline OVERLAY_TYPE overlay_types_storage[150]{};
inline auto& overlay_types() noexcept { return overlay_types_storage; }
inline OVERLAY_TYPE* crater_types[150]{};
inline DISPLAY_ELEMENT** display_layers_storage[34]{};
inline auto& display_layers() noexcept { return display_layers_storage; }
inline GAME_MSG* game_message_head_storage{};
inline auto& game_message_head() noexcept { return game_message_head_storage; }
inline INPUT_EVENT* input_event_tail_storage{};
inline auto& input_event_tail() noexcept { return input_event_tail_storage; }
inline INPUT_EVENT* input_event_head_storage{};
inline auto& input_event_head() noexcept { return input_event_head_storage; }
inline KEY_QUEUE keyboard_queue_storage{};
inline auto& keyboard_queue() noexcept { return keyboard_queue_storage; }
inline MOUSE_QUEUE mouse_queue_storage{};
inline auto& mouse_queue() noexcept { return mouse_queue_storage; }
inline TEAM teams_storage[9]{};
inline auto& teams() noexcept { return teams_storage; }
inline PROJECTILE* projectile_head_storage{};
inline auto& projectile_head() noexcept { return projectile_head_storage; }
inline PROJECTILE* projectile_free_storage{};
inline auto& projectile_free() noexcept { return projectile_free_storage; }
inline BlipForm* blip_forms_storage{};
inline auto& blip_forms() noexcept { return blip_forms_storage; }
inline WAYPOINT* waypoint_free_storage{};
inline auto& waypoint_free() noexcept { return waypoint_free_storage; }
inline UNIT_LIST_NODE* unit_list_free_storage{};
inline auto& unit_list_free() noexcept { return unit_list_free_storage; }
inline std::int32_t unit_list_allocated_count_storage{};
inline auto& unit_list_allocated_count() noexcept { return unit_list_allocated_count_storage; }
inline std::int32_t part_type_count_storage{};
inline auto& part_type_count() noexcept { return part_type_count_storage; }
inline PART* part_free_storage{};
inline auto& part_free() noexcept { return part_free_storage; }
inline std::int32_t part_allocated_count_storage{};
inline auto& part_allocated_count() noexcept { return part_allocated_count_storage; }
inline std::int32_t unit_type_count_storage{};
inline auto& unit_type_count() noexcept { return unit_type_count_storage; }
inline UNIT* unit_free_storage{};
inline auto& unit_free() noexcept { return unit_free_storage; }
inline std::int32_t unit_allocated_count_storage{};
inline auto& unit_allocated_count() noexcept { return unit_allocated_count_storage; }
inline PART_TYPE part_types_storage[600]{};
inline auto& part_types() noexcept { return part_types_storage; }
inline UNIT_TYPE unit_types_storage[200]{};
inline auto& unit_types() noexcept { return unit_types_storage; }
inline BUILDING* building_free_storage{};
inline auto& building_free() noexcept { return building_free_storage; }
inline std::int32_t building_allocated_count_storage{};
inline auto& building_allocated_count() noexcept { return building_allocated_count_storage; }
inline ORDER* order_free_storage{};
inline auto& order_free() noexcept { return order_free_storage; }
inline auto& order_queue() noexcept { return ::dk::g_secondary_orders; }
inline auto& native_building_type_count() noexcept { return ::dk::g_building_type_count; }
inline std::int32_t native_building_count_storage{};
inline auto& native_building_count() noexcept { return native_building_count_storage; }
inline BUILDING* building_head_storage{};
inline auto& building_head() noexcept { return building_head_storage; }
inline BUILDING_TYPE* building_definitions{};
inline std::uint8_t building_category_actions[0x118]{};
inline auto& native_building_types() noexcept { return building_definitions; }
struct PrerequisiteRecord;
inline PrerequisiteRecord* prerequisite_records{};
inline STRATEGY_MAP* active_strategy_map{};
inline auto& strategy_map() noexcept { return active_strategy_map; }
inline C_LINKED_LIST loaded_aips_storage{};
inline auto& loaded_aips() noexcept { return loaded_aips_storage; }
inline std::uint32_t save_mode_storage{};
inline auto& save_mode() noexcept { return save_mode_storage; }
inline IGI_ZONE igi_zones_storage[98]{};
inline auto& igi_zones() noexcept { return igi_zones_storage; }
inline std::int32_t igi_zone_count_storage{};
inline auto& igi_zone_count() noexcept { return igi_zone_count_storage; }

} // namespace dk
