#pragma once

#include "dk_platform.h"
#include "edit.h"


namespace dk {


struct UNIT;
struct BUILDING;
struct PART;
struct BuildingUnitQueue;
struct BYTEMAP;
struct MINI_BUILDING;
struct OVERLAY;
struct AI_TEAM;
struct AIP;
struct GLL;
struct REGION;
struct PathBlock;
struct AI_SQUAD;
struct AITargetCell;
using SCHEDULE_GOAL = AITargetCell;
struct SORTLIST;
struct EFFECT_TYPE;


// Me_Main (004DCD00) installs the asset root and dispatches through the desktop.
// This is the observed prefix, not the complete editor instance.
struct ME_EDITOR_PREFIX {
    const char* asset_root;
    void* desktop;
};

// Shared by the base, terrain, region, object, starting-location and path
// brushes. The constructors install native point/rect secondary tables.
struct ME_BRUSH_POINT {
    const std::uintptr_t* table;
    std::int32_t x, y;
};

struct ME_BRUSH_RECT {
    const std::uintptr_t* table;
    std::int32_t x, y, width, height;
};

struct ME_BRUSH {
    const std::uintptr_t* table;
    void* field_04;
    std::uint32_t flags;
    std::int32_t state;
    std::int32_t field_10;
    ME_BRUSH_POINT anchor;
    ME_BRUSH_POINT current;
    ME_BRUSH_RECT bounds;
};

struct ME_OBJECT_BRUSH {
    ME_BRUSH base;
    std::int32_t size, shape, field_48;
    std::uint32_t flags;
};

// IOMenuBar's IObj base is followed by its active child and position output.
// 0051D560 stores the toggle mode in the following word.
struct ME_MENU_BAR;

// The inline and explicit remaps in TIFont::print use the same two words.
struct TI_REMAP {
    const std::uint8_t* base;
    std::uint32_t offset;
};

// ActivLink List: append allocates 0x0C bytes; iterate uses four dwords.
struct AL_LIST_NODE {
    void* data;
    AL_LIST_NODE* previous;
    AL_LIST_NODE* next;
};
struct AL_LIST {
    std::uint32_t count;
    AL_LIST_NODE* head;
    AL_LIST_NODE* tail;
};
struct AL_LIST_ITERATOR {
    AL_LIST* list;
    AL_LIST_NODE* current;
    AL_LIST_NODE* next;
    AL_LIST_NODE* previous;
};

// NET_SLOT_player_{get,set}_info copy one 16-byte record. The getters
// at 005906E0..005907AA establish the packed subfields.
struct NET_SLOT_INFO {
    std::uint16_t id;
    std::uint8_t flags;
    std::uint8_t color_bits;
    std::uint8_t handicap_bits;
    std::uint8_t relations[8];
    std::uint8_t side_start_bits;
    std::uint8_t team_bits;
    std::uint8_t reserved;
};
// NET_SESSION_player_add allocates 0x24 bytes and copies the name at +8.
struct NET_PLAYER {
    std::uint16_t id;
    std::uint8_t pad_0x02[2];
    std::uint32_t state;
    char name[16];
    std::uint8_t address[10];
    std::uint8_t pad_0x22[2];
};
// NET_ROUND_recv copies 0x3B dwords into each 0xEC-byte inbound record.
struct NET_ROUND_PAYLOAD {
    std::uint8_t bytes[0xEC];
};
struct NET_TRANSFER_SLOT_STATUS {
    std::int32_t slot_status;
    std::int32_t player_status;
};
// The server enumeration callback allocates 0x114 bytes.
struct NET_SERVER_INFO {
    char name[0x104];
    std::int32_t value_0x104;
    std::int32_t value_0x108;
    std::int32_t value_0x10c;
    std::int32_t value_0x110;
};


struct MAPCELL {
    UNIT* unit_head;
    std::uint16_t tile_variants;
    std::uint16_t seen_tile_variants;
    std::uint16_t terrain_flags;
    std::uint8_t shade_flags;
    std::uint8_t effect_run;
    std::uint16_t height_word;
};

// Mapgrid_Init and Mapgrid_IsOvlAt use a 0x75C-byte grid stride.
struct MAPGRID_CELL {
    std::uint32_t unit_counts[9];
    std::uint32_t building_counts[9];
    UNIT* unit_heads[9];
    BUILDING* building_heads[9];
    OVERLAY* overlay_head;
    MINI_BUILDING* mini_building_head;
    std::uint8_t fog_changed;
    std::uint8_t pad_0x99[7];
    UNIT* influence_unit_heads[9][16];
    BUILDING* influence_building_a_heads[9][16];
    BUILDING* influence_building_b_heads[9 * 16 - 1];
};

struct MAPGRID_UNIT_LINK {
    UNIT* next;
    UNIT* previous;
};

struct MAP_ANIMATION {
    std::int32_t tile;
    std::uint8_t frame;
    std::uint8_t countdown;
    std::uint8_t pad_0x06[2];
};

struct GRAPH_CLIP_RECT {
    std::int32_t x, y, width, height;
};

struct GRAPH_DIRTY_GRID {
    std::uint8_t* cells;
    std::uint32_t borrowed;
    std::int32_t columns;
    std::int32_t rows;
};

struct GRAPH_SCREEN_MOVE {
    const std::uint8_t* source;
    std::int32_t source_step;
    std::uintptr_t secondary_source;
    std::int32_t secondary_source_step;
    std::uintptr_t fog;
    std::int32_t fog_step;
    std::uint8_t* dest;
    std::uintptr_t secondary_dest;
    std::int32_t dest_step;
    std::int32_t dest_offset;
    std::int32_t columns;
    std::int32_t source_delay;
    std::int32_t source_rows;
    std::uint8_t reserved_blit[8];
    std::int32_t fog_delay;
    std::int32_t fog_rows;
    std::int32_t rows;
};

struct TILE_BITMAP {
    std::uint8_t* pixels;
    std::uint32_t flags;
    std::int32_t width;
    std::int32_t height;
};

struct SPRITE_SECTION {
    std::int32_t x, y, scale, hotspot_count;
};

struct SPRITE_HOTSPOT {
    std::uint8_t x, y, kind;
};

struct SPRITE_IMAGE {
    std::uint32_t pixel_offset, hotspot_offset;
};

struct SPRITE {
    char name[261];
    std::uint8_t padding_0x105[3];
    std::int32_t caps;
    std::int32_t references;
    std::int32_t frames;
    std::int32_t rotations;
    std::int32_t width;
    std::int32_t height;
    std::int32_t hotspots;
    std::int32_t sections;
    std::uint32_t* image_indices;
    SPRITE_SECTION* section_data;
    std::uint32_t* frame_geometry;
    SPRITE_IMAGE* image_data;
    std::uint8_t* pixels;
    SPRITE_HOTSPOT* hotspot_data;
    SPRITE* next;
    SPRITE* previous;
    std::uint32_t allocated_bytes;
    std::int32_t alternate_pack;
};

struct ANIM_FRAME_RANGE {
    std::int32_t first, last, duration;
    ANIM_FRAME_RANGE* next;
};

struct ANIM {
    char name[64];
    std::int32_t id;
    SPRITE* sprite;
    ANIM_FRAME_RANGE* head;
    ANIM_FRAME_RANGE* tail;
    ANIM* link;
    std::uint8_t loops;
    std::uint8_t padding[3];
    ANIM* next;
};

struct ANIM_ITERATOR {
    ANIM* type;
    ANIM_FRAME_RANGE* range;
    std::int32_t frame, step, remaining;
    SPRITE* sprite;
    std::int32_t display_frame;
    std::uint8_t finished, frame_changed, type_changed, loops;
};

struct CURSOR {
    std::int32_t x, y, frame_count;
    std::int32_t* frames;
};

struct FONT {
    std::uint8_t* pixels;
    std::int32_t width;
    std::int32_t height;
    std::uint8_t widths[256];
    std::int16_t offsets[256];
    std::uint8_t color;
    std::uint8_t reserved_font[0x13];
};

struct JAPANESE_FONT {
    std::uint8_t reserved_font_header[0x10];
    std::uint32_t glyph_count;
    std::uint8_t* pixels;
    std::uint32_t pitch, width, height;
    std::uint8_t left[0x22B0];
    std::uint8_t widths[0x22B0];
};

struct DISPLAY_ELEMENT {
    std::uint32_t flags;
    std::uint32_t render_flags;
    std::int32_t x, y;
    SPRITE* sprite;
    DISPLAY_ELEMENT* connected_next;
    DISPLAY_ELEMENT* connected_previous;
    DISPLAY_ELEMENT* next;
    DISPLAY_ELEMENT* previous;
};

struct OVERLAY_TYPE {
    char name[0x104];
    char lookup_name[0x40];
    TILE_BITMAP menu_image;
    ANIM* animation;
    ANIM* secondary_animation;
    SPRITE* sprite;
    void* health_explosions;
    std::int32_t index;
    std::int32_t x_extent, y_extent;
    std::int32_t display_layer;
    std::int32_t initial_health;
    std::int32_t instances;
    std::uint32_t flags;
};

struct EXPLOSION;
struct EXPLOSION_REF {
    EXPLOSION* pointer;
    std::int32_t id;
};

struct OVERLAY {
    std::int32_t owner_id;
    DISPLAY_ELEMENT* element;
    DISPLAY_ELEMENT* secondary_element;
    ANIM_ITERATOR animation;
    ANIM_ITERATOR secondary_animation;
    std::int32_t type;
    std::int32_t team_color;
    std::int32_t tile_x, tile_y;
    std::int32_t x_extent, y_extent;
    std::int32_t frame;
    std::int32_t x, y;
    std::int32_t health;
    EXPLOSION_REF explosion;
    std::uint32_t reserved_overlay_state;
    std::uint8_t hidden, pending_delete;
    std::uint8_t padding_0x82[2];
    OVERLAY* next;
    OVERLAY* previous;
    OVERLAY* grid_next;
    OVERLAY* grid_previous;
    std::int32_t static_mode, static_section;
};

struct SOUND_ASSET;
struct BlipForm {
    std::int32_t kind, color, life, speed, repeats;
    BlipForm* next;
};

struct SOUND_EFFECT {
    std::int32_t id;
    std::int32_t volume;
    std::int32_t loops;
    SOUND_ASSET* asset;
};

struct SOUND_EFFECT_NODE {
    SOUND_EFFECT effect;
    SOUND_EFFECT_NODE* next;
};

struct RESERVED_VOICE {
    std::int32_t index;
    std::int32_t queued;
    SOUND_EFFECT_NODE* head;
    SOUND_EFFECT_NODE* tail;
};

struct GAME_MSG {
    char name[0x40];
    std::int32_t type;
    SOUND_EFFECT_NODE* sounds;
    std::uint8_t queue_sounds;
    std::uint8_t padding_0x49[3];
    std::int32_t sound_type;
    std::uint8_t force_string;
    std::uint8_t padding_0x51[3];
    BlipForm* blip;
    char text[0x100];
    std::uint32_t type_time;
    std::uint32_t last_trigger;
    GAME_MSG* next;
};

struct DK_MOUSE_EVENT {
    std::uint32_t flags;
    std::uint32_t time;
    std::int32_t x, y;
    std::uint32_t motion;
    std::uint32_t buttons;
    std::uint8_t modifiers;
    std::uint8_t padding_0x19[3];
};

struct MOUSE_QUEUE {
    DK_MOUSE_EVENT events[64];
    std::int32_t capacity, write, read, count;
};

struct DK_KEY_EVENT {
    std::uint32_t scan;
    std::uint8_t key;
    std::uint8_t modifiers;
};

struct KEY_QUEUE {
#ifdef DARKREIGN_RUNTIME_DATA
    // OmniOSK can enqueue its entire default 256-character buffer plus Return in one pump.
    static constexpr int storage_capacity = 257;
#else
    static constexpr int storage_capacity = 64;
#endif
    DK_KEY_EVENT events[storage_capacity];
    std::int32_t capacity, write, read, count;
};

struct INPUT_EVENT {
    std::uint32_t flags;
    std::int32_t x, y;
    std::uint32_t motion;
    std::uint8_t key;
    std::uint8_t padding_0x11[3];
    std::uint32_t scan;
    std::uint32_t modifiers;
    std::uint32_t double_click;
    INPUT_EVENT* next;
};

struct WAYPOINT {
    std::int32_t action, x, y, delay;
    WAYPOINT* next;
    WAYPOINT* previous;
};

struct TRAIL {
    WAYPOINT* head;
    WAYPOINT* tail;
};

template<class Entity>
struct ENTITY_ID {
    Entity* pointer;
    std::int32_t id;
};

struct PART;
using UNIT_ID = ENTITY_ID<UNIT>;
using PART_ID = ENTITY_ID<PART>;
using BUILD_ID = ENTITY_ID<BUILDING>;

struct MINI_BUILDING {
    MINI_BUILDING* previous;
    MINI_BUILDING* next;
    MINI_BUILDING* grid_previous;
    MINI_BUILDING* grid_next;
    BUILD_ID building;
    std::int32_t x, y, width, height;
    std::uint8_t team, fogged, remove_on_reveal, displayable;
};

struct UNIT_LIST_NODE {
    UNIT_ID handle;
    UNIT_LIST_NODE* next;
};

struct UNIT_LIST {
    std::int32_t count;
    UNIT_LIST_NODE* head;
    UNIT_LIST_NODE* tail;
};

struct TeamStartPosition {
    std::int32_t x, y;
};

struct TeamResource {
    std::int32_t supply, usage, efficiency;
};

struct TEAM {
    std::int32_t type;
    std::int32_t controller;
    char player_name[16];
    std::int32_t group, command_point_load;
    std::int32_t relations[9];
    std::int32_t shared_vision[9], seen_resources[9];
    std::int32_t credits, starting_credits;
    TeamResource resources[5];
    std::int32_t command_point_supply, command_point_capacity;
    std::int32_t reserved_economy, command_point_percent;
    UNIT* unit_head;
    UNIT* unit_heads_by_category[5];
    BUILDING* building_head;
    UNIT_LIST unit_list;
    std::int32_t unit_count;
    std::int32_t side;
    std::uint32_t presentation_flags;
    std::int32_t colour, palette_colour;
    std::uint8_t surrendered;
    std::uint8_t reserved_presentation[3];
    TRAIL trails[30];
    std::uint32_t unit_kills, building_kills, unit_losses, building_losses;
    std::uint32_t units_created, buildings_completed;
    std::int32_t resources_collected[5];
    std::int32_t won, map_flag, map_flag_x, map_flag_y;
    TeamStartPosition start;
    std::int32_t autonomy, tenacity, self_preservation;
    std::int32_t emp_active, emp_cooldown, emp_next, power_spike;
    std::int32_t expansion_units;
};

struct WEAPON_TYPE;
struct EXPLOSION_TYPE;
struct HEALTH_EXPLOSION;
struct BUILDING_TYPE;
struct BUILD_EFFECT;
struct OVERLAY_EFFECT;

struct PART_TYPE {
    char name[16];
    SPRITE* sprite;
    int base_animation, stop_animation, firing_animation;
    struct Weapon {
        WEAPON_TYPE* type;
        int animation, fire_frame;
    } weapons[4];
    int weapon_count;
    unsigned rotation_speed, rotation_limit;
    int scan_delay;
    HEALTH_EXPLOSION* health_explosions;
};

struct UnitTransportRoute {
    char source[64], destination[64];
    std::int32_t source_type, destination_type;
    std::int32_t parameter;
};

struct UNIT_TYPE {
    std::int32_t index;
    char name[64], description[64], menu_filename[16];
    SPRITE* menu_sprite;
    char shadow_filename[16];
    SPRITE* shadow_sprite;
    char effects_name[64];
    EFFECT_TYPE* movement_effects;
    std::int32_t default_category;
    std::int32_t map_level;
    int default_attack_mode;
    std::int8_t defense;
    std::int32_t damage_scale;
    std::uint8_t damage_inset;
    int select_sound_count;
    SOUND_EFFECT select_sounds[4];
    int response_sound_count;
    SOUND_EFFECT response_sounds[4];
    GAME_MSG* construct_message;
    GAME_MSG* charged_message;
    int command_point_load;
    std::int32_t max_hp;
    int tick_interval, steal_time;
    std::uint16_t material_cost, production_time;
    std::uint8_t mass, speed;
    std::uint8_t sight;
    std::uint8_t hold_slots, hold_mass;
    std::int32_t transport_count;
    UnitTransportRoute transport_routes[20];
    int resource_transport[5][3];
    std::uint32_t flags;
    unsigned special_flags;
    int los_mask_required, ally_los_mask_required, los_mask_duration;
    int control_mask_required, ally_control_mask_required, control_mask_duration;
    int ally_control_mask_taken, neutral_control_mask_taken, enemy_control_mask_taken;
    int retraining_time, provoked_behavior, provoked_radius;
    int wander_priorities[5];
    std::int32_t influence_mask, influence_range;
    int group_interval, tactical_ai[3];
    int emp_radius, emp_ticks, emp_power, emp_cooldown;
    SOUND_EFFECT emp_sound;
    int emp_animation;
    EXPLOSION_TYPE* emp_explosion;
    int self_heal_interval;
    float self_heal_amount;
    int terraform_radius, terraform_texture;
    SOUND_EFFECT terraform_sound;
    int terraform_anim;
    EXPLOSION_TYPE* terraform_explosion;
    int decoy_mode;
    char decoy_name[64];
    UNIT_TYPE* decoy_type;
    int decoy_duration;
    int sabotage_ticks, sabotage_chance, sabotage_animation;
    int spike_arm_ticks, spike_animation, spike_cooldown, spike_duration;
    char grab_name[64];
    UNIT_TYPE* grab_type;
    int grab_ticks;
    int spy_min_delay, spy_max_delay, spy_cooldown;
    char alternate_name[64];
    UNIT_TYPE* alternate_type;
    int alternate_delay;
    char veteran_name[64];
    UNIT_TYPE* veteran_type;
    int veteran_threshold, veteran_delay;
    int weapon_charge_time;
    WEAPON_TYPE* special_weapon;
    int crush_strength, crush_resistance;
    SOUND_EFFECT crush_sound;
    int phase_min_health;
    std::uint32_t garrison_damage_scale;
    char phase_building_name[64];
    BUILDING_TYPE* phase_prerequisite;
    int phase_animation;
    EXPLOSION_TYPE* unit_morph_explosion;
    int unit_morph_ticks;
    EXPLOSION_TYPE* overlay_morph_explosion;
    int overlay_morph_ticks;
    int load_angle, load_animation, unload_angle, unload_animation;
    unsigned idle_delay_min, idle_delay_max;
    int idle_animation_min, idle_animation_max;
    std::int32_t part_count;
    PART_TYPE* part_types[3];
    std::uint8_t side;
    std::uint16_t prerequisite_id, makers[8], prerequisites[8], equivalence_id;
    std::uint8_t tech_level;
};

struct BuildingPackage {
    std::int32_t equivalent_type;
    UNIT* retained_unit;
};

struct TARGET {
    std::int32_t kind;
    union {
        struct { std::int32_t x, y; } position;
        UNIT_ID unit;
        BUILD_ID building;
    };
    std::int32_t tile_x, tile_y;
};

struct StandingOrder {
    int kind;
    std::uint32_t time;
    union {
        std::uint32_t words[12];
        struct { BUILD_ID handle; std::uint32_t arguments[4]; } building;
        struct { UNIT_ID handle; std::uint32_t attempts; } unit;
        struct { UNIT_TYPE* type; int team, delay; } morph_unit;
        struct { OVERLAY_TYPE* type; int delay; } morph_overlay;
        struct {
            TARGET target;
            std::uint32_t origin_x, origin_y, flags1, flags2, sub_range, passes;
        } attack;
        struct { std::uint8_t starting; int mode, value; TRAIL* trail; WAYPOINT* waypoint; } trail;
        struct {
            BUILD_ID building;
            int command, attempts, x, y, eject_x, eject_y, eject_delay;
            std::uint16_t prerequisite;
            int duration, remaining;
        } spy;
        struct {
            BUILD_ID building;
            UNIT_ID spare_unit;
            std::uint32_t ticks, attempts;
        } sabotage;
    } data;
};

struct SEEMAP_SLOT {
    BYTEMAP* map;
    std::uint8_t mask;
    std::uint8_t padding[3];
};

struct SEEMAP {
    SEEMAP_SLOT slots[2];
    std::int32_t teams;
    std::int32_t x;
    std::int32_t y;
    std::int32_t radius;
};

struct PATH {
    PathBlock* head;
    PathBlock* tail;
    std::uint32_t count;
    std::int32_t last_x;
    std::int32_t last_y;
};

struct DeferredUnitOrder {
    std::int32_t kind, phase;
    union {
        std::int32_t value;
        TARGET target;
        struct { std::int32_t x, y, group; } move;
    };
};

struct UNIT {
    UNIT_TYPE* type;
    std::int32_t id;
    std::int32_t category;
    std::int32_t map_level;
    std::uint8_t team;
    std::uint8_t team_state[3];
    std::uint32_t idle_delay;
    std::uint32_t flags;
    BUILD_ID home_building;
    std::uint8_t visibility[9];
    std::uint8_t visible[9], known_team[9], visibility_state;
    std::uint32_t detection_state[5];
    TRAIL* local_trail;
    StandingOrder current_order, next_order;
    std::uint32_t behavior[3], default_behavior[3];
    std::int32_t hp;
    std::uint32_t health_state[3];
    std::uint32_t last_hit;
    std::uint32_t combat_state;
    BuildingPackage* package;
    UNIT_TYPE* alternate_type;
    std::int32_t action_state[8];
    std::uint16_t stolen_plans[4];
    std::int32_t spy_cooldown;
    std::int32_t tile_x, tile_y, pixel_x, pixel_y;
    SEEMAP sight_map;
    UNIT_LIST targets;
    BUILD_ID pickup_building, service_building;
    UNIT_ID assigned_units[2];
    std::int32_t movement_order;
    DeferredUnitOrder deferred_order;
    PATH path;
    std::int32_t movement_words[7];
    std::uint8_t interpolation_words[8];
    const std::int8_t* position_samples;
    std::uint32_t movement_deadline;
    std::uint8_t path_ready;
    AI_SQUAD* squad;
    std::uint32_t resource_words[10];
    PART* primary_part;
    UNIT* next;
    UNIT* previous;
    MAPGRID_UNIT_LINK grid_link;
    MAPGRID_UNIT_LINK tile_link;
    DISPLAY_ELEMENT* element;
    MAPGRID_UNIT_LINK influence_links[16];
    std::int32_t activity_words[6];
    BUILD_ID pending_building;
    std::int32_t control_cooldown;
    std::uint8_t group_flags[10];
};

struct ITERATOR {
    enum Kind { unit_teams, unit_list, building_teams, unit_grid, building_grid } kind;
    struct UnitTeams {
        int team, relation, category, current_team, current_category;
        UNIT* current;
    };
    struct UnitList {
        UNIT_LIST_NODE* current;
    };
    struct BuildingTeams {
        int team, relation, current_team;
        BUILDING* current;
    };
    struct GridBounds {
        int first_col, first_row, last_col, last_row;
        int left, top, right, bottom;
        int team, relation;
    };
    struct UnitGrid {
        GridBounds bounds;
        int category, team, col, row;
        UNIT* current;
    };
    struct BuildingGrid {
        GridBounds bounds;
        int team, col, row;
        BUILDING* current;
    };
    union {
        UnitTeams units;
        UnitList list;
        BuildingTeams buildings;
        UnitGrid grid_units;
        BuildingGrid grid_buildings;
    };
};

struct BUILDING_TYPE {
    std::int32_t index;
    std::int32_t reserved_header[2];
    char base_sprite_name[13], idle_sprite_name[13], shadow_sprite_name[13], damaged_sprite_name[13];
    std::int32_t reserved_sprite_slots[4];
    std::int32_t indicator_overlay_ids[5];
    std::int32_t reserved_animation;
    std::int32_t action_frames[8];
    char name[64], description[64];
    std::int32_t reserved_sounds[13];
    std::uint16_t defense, strength;
    std::int32_t command_point_supply, command_point_capacity;
    std::int32_t cost, construction_time;
    std::int32_t sell_value, sell_rate, steal_time, pack_time, unpack_time;
    std::int32_t reserved_healing;
    std::int32_t idle_off_frame, idle_on_frame, idle_delay;
    std::int32_t damage_scale, max_hp, repair_cost, repair_rate;
    struct Resource {
        int generation, initial_amount, capacity, sale_price, sale_cost, used, supplied, supply_scale;
    } resources[5];
    std::uint32_t placement;
    std::uint32_t sprite_extent, bay;
    std::int32_t equivalence_index;
    std::uint8_t sight, reserved_requirements;
    std::uint16_t equivalence_id, prerequisite_id, makers[8];
    std::uint8_t tech_level, reserved_tech;
    std::uint16_t prerequisites[8];
    struct EfficiencyCurve {
        std::uint8_t points[4];
        std::int32_t slope, intercept;
    } health_efficiency, resource_efficiency;
    std::uint8_t hold_slots, hold_mass;
    std::uint16_t reserved_hold;
    std::int32_t spy_effect;
    std::uint32_t flags;
    std::int32_t forbidden_range;
    struct Influence {
        std::uint32_t mask;
        std::int32_t range;
    } influence[2];
    std::int32_t reserved_links[14];
    SPRITE* overlay_sprites[3];
    BUILD_EFFECT* build_effect;
    OVERLAY_EFFECT* footprint;
    SPRITE* damaged_sprite;
    SPRITE* action_sprite;
    HEALTH_EXPLOSION* health_explosions;
    SOUND_EFFECT destruction_sound;
    EXPLOSION_TYPE* destruction_explosion;
    GAME_MSG* construction_message;
    GAME_MSG* upgrade_message;
    int status_id, status_detail_id;
    BUILDING_TYPE* pack_version;
    BUILDING_TYPE* unpack_version;
    BUILDING_TYPE* upgrade_base;
    BUILDING_TYPE* upgrade;
    struct ActivePart {
        int x, y;
        UNIT_TYPE* type;
    } active_parts[4];
    UNIT_TYPE* associated_unit;
    UNIT_TYPE* transport_unit;
};

struct BUILDING {
    BUILDING_TYPE* type;
    OVERLAY* overlays[2];
    OVERLAY* action_overlay;
    OVERLAY* extra_overlay;
    OVERLAY* upgrade_overlay;
    UNIT_ID occupants[4];
    UNIT_ID service_unit;
    UNIT_TYPE* product;
    std::uint32_t production_words[2];
    std::int32_t id, team, category;
    std::int32_t action_total_ticks, action_remaining_ticks;
    std::uint32_t action_words[2];
    std::int32_t hp;
    std::uint32_t health_flags;
    std::int32_t tile_x, tile_y;
    struct Destination {
        std::int32_t x, y;
    } rally, exit, cluster;
    UNIT* builder;
    std::uint32_t construction_flags;
    UNIT_ID team_units[9];
    struct ResourceLevel {
        std::int32_t production_percent, stored;
    } resources[5];
    std::int32_t primary_maker, repairing, production_paused;
    std::uint32_t operational_flags;
    UNIT_LIST held_units;
    SEEMAP sight_map;
    EXPLOSION_REF explosion;
    std::uint32_t scan_words[2];
    BUILDING* next;
    BUILDING* team_previous;
    BUILDING* team_next;
    BUILDING* grid_previous;
    BUILDING* grid_next;
    MINI_BUILDING* minimap;
    struct InfluenceLinks {
        BUILDING* previous;
        BUILDING* next;
    } production_influence[16], defense_influence[16];
    std::uint32_t upgrade_words[3];
    GLL* assistants;
    std::uint32_t priority_words[3];
    BuildingUnitQueue* waiting_units;
    std::uint32_t disable_flags;
};

struct ORDER {
    ORDER* next;
    std::uint8_t type, command, flags, reserved;
    std::uint8_t payload[12];
    UNIT_LIST selected_units;
};

struct ORDER_QUEUE {
    ORDER* head;
    ORDER* tail;
    std::int32_t count;
};

struct END_CRITERIA {
    std::uint16_t kind;
    std::uint16_t prerequisite;
    std::uint8_t recipient;
    std::int32_t arguments[6];
    END_CRITERIA* child;
    GLL* list;
    REGION* region;
    char* name;
};

struct END_CONDITION {
    std::int32_t arguments[4];
    END_CRITERIA* criteria;
    char description[0x3C];
};

struct EndActionPair {
    std::int32_t first, second;
};

struct EndForceRequirement {
    std::int32_t force_id;
    char symbol[64];
    UNIT_TYPE* type;
    std::int32_t count;
};

struct EndRegionPriority {
    REGION* region;
    std::int32_t id, first, second, third;
};

struct END_STATE {
    GLL* conditions;
    GLL* action_lists[8];
    char aip_name[13];
    AIP* aip;
    char messages[13];
    void* allocated_data;
    std::int32_t stop_messages;
};

struct END_TREE {
    GLL* states;
    std::int32_t current;
    std::int32_t elapsed, time_limit;
    void* allocated_data;
};

struct PartState {
    std::int32_t mode;
    union {
        std::uint32_t target_angle;
        TARGET target;
    };
    std::int32_t tick, weapon, once;
};

struct PartDisplayInfo {
    SPRITE* sprite;
    std::int32_t base_animation, stop_animation, firing_animation;
};

struct PART {
    PART_TYPE* type;
    std::int32_t id;
    PartState active, pending;
    SPRITE* sprite;
    std::int32_t base_animation, stop_animation, firing_animation;
    std::uint8_t restored_display;
    DISPLAY_ELEMENT* element;
    std::uint32_t scan_countdown;
    std::int32_t animation_mode, animation, frame_fixed, animation_rate;
    std::uint32_t relative_angle, angle, rotation_time;
    struct Ammo {
        std::uint32_t remaining, field_04;
    } ammo[4];
    EXPLOSION_REF explosion;
    std::int32_t explosion_health;
    UNIT* owner;
    PART* next;
    PART* previous;
};

struct ProjectileOffense {
    std::int32_t category, base, radius;
};

struct WEAPON_TYPE {
    char name[64];
    int kind;
    float travel_limit;
    int max_range, min_range, ammo, reload_time, field_58, alternate_damage;
    int field_60;
    float field_64, field_68, field_6C;
    int field_70;
    std::uint8_t use_shields;
    int shield_penetration;
    ANIM* animation;
    int smoke_interval;
    EXPLOSION_TYPE* smoke_explosion;
    EXPLOSION_TYPE* explosion;
    EXPLOSION_TYPE* launch_explosion;
    ProjectileOffense offense;
    std::uint8_t field_9C, air, tile, ground, building, ignore_line_if_visible, human_only, nonhuman_only, field_A4;
    std::uint8_t persistent;
    int persistence_count, persistence_delay;
    ProjectileOffense persistent_offense;
    int knockback_speed, knockback_factor, knockback_duration;
    std::uint8_t knockback_cancel, reject_field_10C;
    std::uint8_t self_destruct;
    int health_low, scale_low, health_high, scale_high;
    SOUND_EFFECT launch_sound, impact_sound;
};

struct PROJECTILE {
    std::int32_t id;
    WEAPON_TYPE* type;
    UNIT_ID owner;
    TARGET target;
    std::int32_t team;
    float distance, impact_x, impact_y, velocity_x, velocity_y, unit_x, unit_y;
    float x, y, speed;
    std::int32_t orientation;
    DISPLAY_ELEMENT* element;
    ANIM_ITERATOR animation;
    std::int32_t smoke_time, persistent_count, persistent_time;
    ProjectileOffense offense;
    PROJECTILE* next;
    PROJECTILE* previous;
};

struct EXPLOSION_ANIMATION_TYPE;

struct EXPLOSION_TYPE {
    char name[64];
    std::int32_t index;
    EXPLOSION_ANIMATION_TYPE* animations;
    EXPLOSION_TYPE* next;
};

struct HEALTH_EXPLOSION {
    std::int32_t threshold, flags;
    EXPLOSION_TYPE* type;
    HEALTH_EXPLOSION* next;
};

struct REGION {
    std::uint32_t id;
    std::uint32_t type;
    std::int32_t x;
    std::int32_t y;
    std::int32_t right_or_radius;
    std::int32_t bottom;
    std::int32_t damage_received[9];
};

struct PIXMAP {
    std::uint8_t* pixels;
    std::int32_t width;
    std::int32_t height;
    std::uint8_t* palette;
};

struct SYNCSTR_ENTRY {
    const char* file;
    std::int32_t line;
    std::uint32_t cycles;
    std::uint32_t function;
    char text[128];
};

#pragma pack(push, 1)
struct MAP_DISK_CELL {
    std::uint16_t tile_variants;
    std::uint8_t altitude;
    std::uint16_t terrain_flags;
    std::uint8_t shade_flags;
};
#pragma pack(pop)

struct STRATEGY_MAP {
    AI_TEAM* teams[9];
    std::uint32_t field_0x24;
    std::uint32_t field_0x28;
    std::uint32_t field_0x2C;
    std::uint32_t field_0x30;
    std::uint32_t field_0x34;
};

struct BYTEMAP {
    BYTEMAP* next;
    BYTEMAP* previous;
    std::uint32_t id;
    std::uint32_t used;
    std::uint8_t cells[39 * 39];
    std::uint8_t padding[3];
};

struct FOG_RAY {
    std::uint32_t first;
    std::uint32_t count;
};

struct CRE_ROW {
    std::int32_t word_count;
    std::uint16_t* words;
};

struct CRE_MAP {
    std::int32_t row_count;
    CRE_ROW** rows;
};

struct EFFECT_TYPE {
    static constexpr unsigned first_overlay_row = 16;
    static constexpr unsigned variants_per_row = 8;
    static constexpr unsigned overlay_rows = 4;

    char name[64];
    std::uint8_t passable[first_overlay_row + overlay_rows][variants_per_row];
    std::uint8_t relative_speed[first_overlay_row + overlay_rows][variants_per_row];
    std::uint8_t minimum_passable;
    std::uint8_t maximum_passable;
    std::uint8_t pad_0x162[2];
    std::int32_t index;
};

struct TERRAIN_OFFENSE {
    std::int16_t effect;
    std::uint16_t strength;
};

struct OVERLAY_EFFECT {
    void* name;
    std::int16_t width;
    std::int16_t height;
    void* cells;
};

struct BUILD_EFFECT {
    void* bits;
    std::int32_t first_x;
    std::int32_t first_y;
    std::int32_t left;
    std::int32_t top;
    std::int32_t right;
    std::int32_t bottom;
    std::int32_t width;
    std::int32_t height;
};

struct BLOB_REGION {
    std::int32_t count;
    std::int32_t min_row;
    std::int32_t max_row;
    std::int32_t min_col;
    std::int32_t max_col;
    std::int32_t sum_row;
    std::int32_t sum_col;
    float aspect;
    float density;
    float center_row;
    float center_col;
};

struct BLOB_POINT {
    std::uint16_t row;
    std::uint16_t col;
    BLOB_POINT* next;
};

// Geom_VectorMagnitude and Geom_VectorToAngle load float components at +0 and +4.
struct VECTOR2 {
    float x;
    float y;
};

struct VECTOR3 {
    float x;
    float y;
    float z;
};

struct TERRAIN_NORMALS {
    VECTOR3 first;
    VECTOR3 second;
    float first_sun_dot;
    float second_sun_dot;
};

// GLL_Create allocates 0x14 bytes; GLL_Insert/Add allocate 0x0C-byte cells.
struct GLL_NODE {
    GLL_NODE* next;
    GLL_NODE* previous;
    void* data;
};

struct GLL {
    GLL_NODE* head;
    GLL_NODE* current;
    GLL_NODE* tail;
    std::int32_t count;
    std::int32_t position;
};

// C_Linked_List_New and c_list_cell_new allocate 0x14 and 0x0C bytes.
struct C_LIST_CELL {
    void* data;
    C_LIST_CELL* next;
    C_LIST_CELL* previous;
};

struct C_LINKED_LIST {
    std::int32_t modified;
    C_LIST_CELL* cached_cell;
    std::int32_t count;
    C_LIST_CELL* head;
    C_LIST_CELL* tail;
};

struct AI_PRIORITY_NODE {
    std::uint16_t id, padding;
    int count, third;
};

struct AI_PRIORITY_LEVEL {
    std::int32_t first, kind, count;
    AI_PRIORITY_NODE* nodes;
};

struct AI_CONSTRUCTION_ACCOUNT {
    std::int32_t count;
    AI_PRIORITY_LEVEL* levels;
};

struct AI_CONSTRUCTION_PROGRAM {
    void* accounts[32];
};

struct BuildingQueueEntry {
    UNIT_ID id;
    std::int32_t previous_order;
};

struct BuildingUnitQueue {
    C_LINKED_LIST overflow;
    BuildingQueueEntry front[5];
    std::int32_t occupied;
};

struct SPECIAL_FORCES {
    std::int32_t id;
    C_LINKED_LIST units;
    std::int32_t team, state;
    std::int32_t arguments[3];
};

struct AiFsmChoice {
    char* names[3];
    std::int32_t variation;
};

struct AI_BUILD_QUEUE {
    struct Entry {
        int count, id, account, kind;
        AI_PRIORITY_NODE* priority_nodes;
        int priority_index;
    };
    int cursor, count, requested;
    Entry nodes[40];
};

struct AI_CONSTRUCTION_SITE {
    int radius, timeout, searching;
};

struct AI_TEAM {
    std::int32_t index;
    std::int32_t constructor_argument;
    C_LINKED_LIST lists[3];
    std::int32_t next_squad_id;
    AIP* profile;
    std::int32_t planning_reserved, top_match, match_reserved;
    double lowest_match;
    double maximum_priority, minimum_priority;
    std::int32_t peak_threat, enemy_units;
    std::int32_t targeting_words[3];
    std::int32_t rows, columns;
    AITargetCell*** targets;
    int** control;
    int** control_distance;
    std::int32_t maximum_control_distance;
    int** explored;
    int** explored_distance;
    std::int32_t squads_collected, clean, mapgrid_ready, resources_collected;
    std::int32_t squads_ready, sub_ready, matches_ready, storage_ready, resources_ready, squads_updated;
    std::int32_t missions_sent, goal_index;
    SORTLIST* sorted_goals;
    SORTLIST* sorted_matches;
    C_LINKED_LIST* active_goals;
    C_LINKED_LIST* active_matches;
    std::int32_t match_index, assigned_strength, scheduling_reserved;
    AI_CONSTRUCTION_PROGRAM* construction_program;
    std::int32_t spending;
    std::int32_t balances[32], budget_weights[32];
    float budget_total;
    std::int32_t reserve_caps[32];
    std::int32_t credit_distribution, base_x, base_y;
    C_LINKED_LIST construction_units[3];
    C_LINKED_LIST resource_consumers[2];
    std::int32_t requested_transports;
    AI_BUILD_QUEUE build_queue;
    AI_CONSTRUCTION_SITE construction_sites[200];
    int construction_countdown;
    void*** grid;
};

struct AIP {
    static constexpr int type_count = 200;
    std::int32_t ground_threat, threat_priority, distance_priority, recon_period, infiltrator_period;
    std::int32_t construction_delay, defend_buildings_priority, attack_enemy_base_priority;
    std::int32_t persistence_priority, exploration_priority, scripted_priority;
    std::int32_t perimeter_priority, resource_priority, danger_priority;
    float danger;
    double maximum_matching_ratio, minimum_matching_ratio, generic_ground_ratio;
    std::int32_t perimeter_min, perimeter_max, defense_max, defense_min;
    std::int32_t exploration_min, exploration_max, resource_min, resource_max;
    std::int32_t relaxation_cycles;
    float relaxation;
    std::int32_t tactical_ai, strategy_period;
    std::uint32_t last_strategy_update;
    AI_CONSTRUCTION_PROGRAM* construction_program;
    std::int32_t construction_budget[32], construction_reserve[32];
    std::int32_t repair_buildings, builder_prerequisite;
    float force_weight[type_count], building_weight[type_count];
    std::int32_t building_position[type_count];
    UNIT_TYPE* assignments[type_count];
    float unit_weight[type_count], enemy_weight[type_count];
    char debug_name[0x130];
};

struct SAVE_BLOCK_NODE {
    void* address;
    std::uint32_t id;
    std::uint32_t descriptor;
    SAVE_BLOCK_NODE* next;
    SAVE_BLOCK_NODE* left;
    SAVE_BLOCK_NODE* right;
    std::uint32_t reference_tag;
    std::uint32_t initialized_slots;
};

struct SAVE_PTR_PAGE {
    void* fields[256];
    SAVE_PTR_PAGE* next;
};

struct SList;
struct IgiSlider {
    std::uint8_t dragging, live_update;
    std::uint16_t maximum, value, offset, span;
    void (*callback)(std::uint16_t);
};

struct IGI_ZONE {
    std::int32_t index;
    std::int32_t state;
    std::int32_t kind;
    std::uint16_t left, top, right, bottom, flags;
    std::uint8_t update, active;
    void (*handler)(int);
    IGI_ZONE* next;
    IGI_ZONE* previous;
    int value, style, available;
    char caption[32];
    SList* list;
    IgiSlider slider;
    struct Text {
        std::uint16_t x, y, width, flags;
        std::uint8_t editing;
        char* buffer;
        int capacity, font;
        EDIT_ZONE editor;
    } text;
};

struct SHELL_CHUNK_FILE {
    void* file;
    void* mapping;
    std::uint8_t* bytes;
    std::uint32_t size;
};

struct SHELL_ARCHIVE_NODE {
    enum class Kind : std::uint8_t { text = 1, menu = 2 };
    Kind kind;
    const char* labels[32];
    int start, length;
    void* text;
    std::int32_t child_count;
    SHELL_ARCHIVE_NODE* children[32];
    SHELL_ARCHIVE_NODE* parent;
};

struct SHELL_TEAM_STATS {
    std::uint32_t flag;
    std::int32_t scores[9];
    char team_name[64];
};

struct REDWIN_WINDOW;
using RedwinWord = std::uintptr_t;
using RedwinProc = std::intptr_t (*)(REDWIN_WINDOW*, unsigned, RedwinWord, RedwinWord, RedwinWord, RedwinWord);
namespace movie { class Movie; }

struct REDWIN_WINDOW {
    REDWIN_WINDOW* next;
    REDWIN_WINDOW* parent;
    REDWIN_WINDOW* children;
    std::uint32_t type, id, flags, state;
    void* owned;
    const void* picture;
    std::int16_t normal_x, normal_y, active_x, active_y, pressed_x, pressed_y;
    REDWIN_WINDOW* scroll_up;
    std::uint32_t scroll_up_held;
    REDWIN_WINDOW* scroll_down;
    std::uint32_t scroll_down_held;
    int x, y, width, height, draw_x, draw_y, draw_width, draw_height;
    RedwinWord data;
    RedwinProc proc;
    RedwinWord action, widget_font;
    int drag_low_x, drag_low_y, drag_high_x, drag_high_y, drag_offset_x, drag_offset_y;
    int widget_total, widget_visible, widget_position, widget_row_height;
    REDWIN_WINDOW *widget_scroll, *widget_list, *widget_selection;
    char text[256];
    void* popup_art;
    int stat_value;
    movie::Movie* movie;
    void* movie_output;
};

struct TACTICS_ADDRESS_NODE {
    char name[64], address[64];
    TACTICS_ADDRESS_NODE* next;
    TACTICS_ADDRESS_NODE* previous;
};

struct SORTLIST_ENTRY {
    void* data;
    double key;
};

struct SORTLIST {
    void** entries;
    std::int32_t count;
    std::int32_t capacity;
};

struct PRIQUEUE_ITEM {
    std::uint32_t priority;
    std::uint32_t value;
    std::uint16_t x;
    std::uint16_t y;
};

struct PRIQUEUE {
    std::int32_t count;
    std::int32_t capacity;
    PRIQUEUE_ITEM* items;
};

// Path_Peek reads the last coordinate and walks the packed blocks from tail.
struct PATH_POINT {
    std::int32_t x;
    std::int32_t y;
};

using PATH_UNIT_REF = UNIT_ID;

// PathsrchUnitQ_Init clears only the three ring indices/count fields.
struct PATH_UNIT_QUEUE {
    PATH_UNIT_REF entries[1000];
    std::uint32_t append_index;
    std::uint32_t read_index;
    std::int32_t count;
    std::uint32_t work;
};

// The search frontier is one-based and reads its live priority from PATH_CELL.
struct PATH_FRONTIER {
    std::uint32_t count;
    std::uint32_t capacity;
    std::uint32_t* entries;
};

struct PATH_CELL {
    std::uint8_t stamp;
    std::uint16_t cost;
    std::uint16_t score;
    std::uint8_t flags;
};

static_assert(sizeof(MAP_DISK_CELL) == 6);
static_assert(offsetof(MAP_DISK_CELL, tile_variants) == 0);
static_assert(offsetof(MAP_DISK_CELL, altitude) == 2);
static_assert(offsetof(MAP_DISK_CELL, terrain_flags) == 3);
static_assert(offsetof(MAP_DISK_CELL, shade_flags) == 5);

} // namespace dk
