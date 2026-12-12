#include "ai_team.h"
#include "aibuild.h"
#include "schedule.h"
#include "blend.h"
#include "blobs.h"
#include "build.h"
#include "buildid.h"
#include "crc32.h"
#include "cre.h"
#include "damage.h"
#include "dk_globals.h"
#include "dk_structs.h"
#include "effects.h"
#include "event.h"
#include "expressn.h"
#include "fog.h"
#include "font.h"
#include "geom.h"
#include "genllist.h"
#include "graph.h"
#include "graph_blit.h"
#include "grassfire.h"
#include "id.h"
#include "movie_timing.h"
#include "igizone.h"
#include "iterate.h"
#include "key.h"
#include "line.h"
#include "linklist.h"
#include "ll.h"
#include "map.h"
#include "mapgrid.h"
#include "mouse.h"
#include "orders.h"
#include "packman.h"
#include "palstuff.h"
#include "partid.h"
#include "parts.h"
#include "path.h"
#include "pathsrch.h"
#include "pathsrch_process.h"
#include "pathsrch_queue.h"
#include "pixmap.h"
#include "prereq.h"
#include "priqueue.h"
#include "random.h"
#include "region.h"
#include "saveblk.h"
#include "sdl_input.h"
#include "sdl_video_options.h"
#include "sortlist.h"
#include "sortdisp.h"
#include "sprite.h"
#include "syncstr.h"
#include "target.h"
#include "terrain.h"
#include "team.h"
#include "tfunit.h"
#include "tfweapon.h"
#include "tile.h"
#include "timer.h"
#include "trail.h"
#include "unitid.h"
#include "unitinit.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "unitmove.h"
#include "video.h"
#include "video_blit.h"
#include "video_gl.h"
#include "weapon.h"

#include <array>
#include <bit>
#include <chrono>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>
#include <windows.h>

namespace dk {
void standalone_startup_stage(const char*) {}
}

namespace {

bool passed = true;


int zone_operations = 0;
void first_zone_operation(int operation) {
    zone_operations = zone_operations * 10 + operation;
}

void second_zone_operation(int operation) {
    zone_operations = zone_operations * 10 + operation + 1;
}

std::int16_t compare_list_payload(void* left, void* right) {
    const auto a = *static_cast<const int*>(left);
    const auto b = *static_cast<const int*>(right);
    return static_cast<std::int16_t>((a > b) - (a < b));
}

#define CHECK(condition) do { \
    if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); passed = false; } \
} while (false)

void check_mission_definition_parsing() {
    namespace fs = std::filesystem;
    const auto original_directory = fs::current_path();
    const auto scratch = original_directory / ("re-mission-layout-" + std::to_string(GetCurrentProcessId()));
    if (!fs::create_directory(scratch)) {
        CHECK(false);
        return;
    }
    struct Scratch {
        fs::path original_directory, directory;
        ~Scratch() {
            std::error_code error;
            fs::current_path(original_directory, error);
            fs::remove_all(directory, error);
        }
    } scratch_scope{original_directory, scratch};
    fs::current_path(scratch);

    const auto sprite = [](const char* path) {
        std::ofstream out(path, std::ios::binary);
        constexpr std::uint32_t header[]{0x210, 1, 1, 1, 1, 0, 0};
        constexpr std::uint32_t tables[]{0, 0, 1};
        constexpr char pixels_and_hotspot_count[5]{};
        out.write("RSPR", 4);
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        out.write(reinterpret_cast<const char*>(tables), sizeof(tables));
        out.write(pixels_and_hotspot_count, sizeof(pixels_and_hotspot_count));
        return static_cast<bool>(out);
    };
    CHECK(sprite("menu.spr") && sprite("shadow.spr"));
    std::ofstream("weapons.txt") << R"(
DefineWeapon(LayoutWeapon) {
    SetMovement(Linear)
    SetAttributes(0 8 7 15 2000)
    SetSpeed(13.0 0.0 13.0 1)
    SetOffense(C1 8 50)
    CanShootFlyer()
    PersistentDamage(10 5 C1 3 50)
}
)";
    std::ofstream("units.txt") << R"(
DefineUnitType(LayoutUnit) {
    SetDescription(LayoutUnit)
    SetMenuImage(menu.spr)
    SetShadowImage(shadow.spr)
    UseEffects(LayoutEffects)
    SetMoveMode(Ground)
    SetStrength(137)
    SetIdleAnimation(150 300 1 1)
    SetVulnerability(LayoutArmor 80)
    SetRequirements {
        SetType(11)
        SetPrereqs(101)
        SetMaker(102)
        SetEquivalence(3)
        SetTechLevel(7)
    }
    SetRundownInfo {
        SetAttack(5)
        SetDefence(90)
    }
    AddPart {
        SetImage(menu.spr)
        AddWeapon(LayoutWeapon 0 1)
    }
}
)";
    CHECK(dk::PackMan_Init());
    int sprite_class{};
    CHECK(dk::PackMan_RegisterClass("mission-layout", &sprite_class));
    dk::Sprite_Init();
    dk::Sprite_SetPackClass(&sprite_class, &sprite_class);
    dk::Weapon_Init();
    dk::Damage_Init();
    dk::Damage_AddOffensiveClass(21);
    char armor[] = "LayoutArmor";
    dk::Damage_AddDefensiveClass(armor, 100, 0, 0);
    const auto previous_mobility_count = dk::g_mobility_type_count;
    auto& effect = dk::movement_effects.types[0];
    const auto previous_effect = effect;
    effect = {};
    strcpy_s(effect.name, "LayoutEffects");
    dk::g_mobility_type_count = 1;
    CHECK(dk::Textfile_LoadWeaponFile("weapons.txt", 0));
    const auto* weapon = dk::Weapon_FindType("LayoutWeapon");
    CHECK(weapon && weapon->ammo == 7 && weapon->air && weapon->persistent &&
          weapon->persistent_offense.base == 3 && weapon->persistence_delay == 5);
    CHECK(dk::Textfile_LoadUnitTypes("units.txt", 0));
    auto* unit = dk::Units_FindType("LayoutUnit");
    CHECK(unit && unit->menu_sprite && unit->shadow_sprite && unit->menu_sprite != unit->shadow_sprite &&
          std::strcmp(unit->menu_filename, "menu.spr") == 0 && std::strcmp(unit->shadow_filename, "shadow.spr") == 0);
    CHECK(unit && unit->movement_effects == &effect && unit->max_hp == 137 && unit->damage_scale == 80 &&
          unit->crush_strength == 5 && unit->crush_resistance == 90 && unit->prerequisite_id == 11 &&
          unit->makers[0] == 102 && unit->prerequisites[0] == 101 && unit->equivalence_id == 3 && unit->tech_level == 7);
    CHECK(unit && unit->part_count == 1 && unit->part_types[0]->sprite == unit->menu_sprite &&
          unit->part_types[0]->weapon_count == 1 && unit->part_types[0]->weapons[0].type == weapon &&
          unit->part_types[0]->weapons[0].fire_frame == 1);
    if (unit && unit->part_count == 1 && unit->menu_sprite && unit->shadow_sprite) {
        constexpr int owner = 3;
        auto& team = dk::teams()[owner];
        const auto saved_team = team;
        dk::UNIT on_map{};
        dk::BUILDING building{};
        dk::UNIT_LIST_NODE selected{};
        dk::WAYPOINT waypoint{};
        team = {};
        team.unit_heads_by_category[4] = &on_map;
        team.building_head = &building;
        team.unit_list = {1, &selected, &selected};
        team.trails[16] = {&waypoint, &waypoint};
        dk::Team_SetSide(owner, 1);
        dk::Team_SetColour(owner, 2);
        team.start = {24, 48};
        CHECK(team.side == 1 && team.colour == 2 && team.start.x == 24 && team.start.y == 48);
        CHECK(team.unit_heads_by_category[4] == &on_map && team.building_head == &building &&
              team.unit_list.count == 1 && team.unit_list.head == &selected && team.unit_list.tail == &selected &&
              team.trails[16].head == &waypoint && team.trails[16].tail == &waypoint);

        dk::Sortdisp_Init();
        auto* instance = dk::Units_New(unit, owner, -1);
        CHECK(instance && instance->team == owner && instance->idle_delay >= 150 && instance->idle_delay <= 300 &&
              instance->primary_part && instance->primary_part->owner == instance &&
              team.unit_head == instance && team.unit_count == 1);
        dk::Units_Delete(instance);
        dk::Sortdisp_FreeLists();
        CHECK(team.unit_head == nullptr && team.unit_count == 0);
        team = saved_team;
    }
    dk::Units_Init();
    dk::Parts_Close();
    dk::Weapon_Close();
    dk::Damage_Close();
    dk::Sprite_Done();
    dk::PackMan_Done();
    effect = previous_effect;
    dk::g_mobility_type_count = previous_mobility_count;
}

} // namespace

int main() {
    {
        using namespace std::chrono_literals;
        using dk::movie::Playback;
        using dk::movie::playback_timing;
        const auto cube = playback_timing("shell\\CUBE_IN.SMK", 90ms, Playback::menu_transition);
        const auto transition = playback_timing("shell/other.smk", 90ms, Playback::menu_transition);
        const auto imperial = playback_timing("BRIEF_I.SMK", 90ms, Playback::standard);
        const auto freedom = playback_timing("shell/brief_f.smk", 90ms, Playback::standard);
        const auto intro = playback_timing("intro.smk", 90ms, Playback::intro);
        const auto cutscene = playback_timing("cube_in.smk", 90ms, Playback::standard);
        CHECK(cube.speed == 3 && cube.interval == 30ms && cube.paced);
        CHECK(transition.speed == 2 && transition.interval == 45ms && !transition.paced);
        CHECK(imperial.speed == 1 && imperial.interval == 62'500us && imperial.paced);
        CHECK(freedom.speed == 1 && freedom.interval == 62'500us && freedom.paced);
        CHECK(intro.speed == 1 && intro.interval == 90ms && !intro.paced);
        CHECK(cutscene.speed == 1 && cutscene.interval == 90ms && !cutscene.paced);
        const std::chrono::steady_clock::time_point deadline{};
        CHECK(cube.next_deadline(deadline, deadline + 7ms) == deadline + 30ms);
        CHECK(cube.next_deadline(deadline, deadline + 8ms) == deadline + 38ms);
        CHECK(imperial.next_deadline(deadline, deadline + 20ms) == deadline + 82'500us);
    }
    {
        using dk::sdl_video::OptionsResult;
        dk::sdl_video::Config config;
        CHECK(!config.fullscreen && !config.borderless && config.scale == 1 && !config.linear_filter &&
              !config.no_mouse_capture);
        const std::string quoted = R"(-map="a --fullscreen b" -sound=0)";
        std::string command = "--fullscreen --scale=2 --linear " + quoted;
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command == quoted);
        CHECK(config.fullscreen && config.scale == 2 && config.linear_filter);
        const std::string invalid = "--scale=0 --scale=5 --fullscreen-extra";
        command = invalid;
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::None &&
              command == invalid && config.scale == 2);
        command = "--fullscreen --windowed --nearest";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
        CHECK(!config.fullscreen && !config.linear_filter);

        command = "--borderless";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
        CHECK(config.borderless && !config.fullscreen);
        for (int scale = 1; scale <= 4; ++scale) {
            config = {};
            command = "--borderless --scale=" + std::to_string(scale);
            CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
            CHECK(config.borderless && !config.fullscreen && config.scale == scale);
        }
        command = "--fullscreen --borderless";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
        CHECK(config.borderless && !config.fullscreen);
        command = "--borderless --windowed";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
        CHECK(!config.borderless && !config.fullscreen);
        command = "--borderless --fullscreen";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && command.empty());
        CHECK(!config.borderless && config.fullscreen);
        const std::string borderless_lookalikes = R"(-map="a --borderless b" --borderless-extra)";
        command = borderless_lookalikes;
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::None &&
              command == borderless_lookalikes && !config.borderless && config.fullscreen);

        command = R"(-map="a --no-mouse-capture b" --no-mouse-capture)";
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured && config.no_mouse_capture);
        CHECK(command == R"(-map="a --no-mouse-capture b")");

        for (const auto* retired : {"--software-renderer", R"(--windowed "--software-renderer" -sound=0)"}) {
            command = retired;
            CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::RetiredSoftwareRenderer);
        }
        const std::string lookalikes =
            R"(-map="a --software-renderer b" -path="--software-renderer" --software-renderer-extra)";
        command = "--scale=4 " + lookalikes;
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::Configured &&
              command == lookalikes && config.scale == 4);
        CHECK(dk::sdl_video::ConsumeOptions(command, config) == OptionsResult::None && command == lookalikes);
    }

    {
        using dk::video_gl::IsDesktopVersionSupported;
        for (const auto* version : {"4.5", "4.5 vendor", "4.5.0 Vendor", "4.6.0 Compatibility Profile Context", "5.0"})
            CHECK(IsDesktopVersionSupported(version));
        for (const auto* version : {"1.1", "2.0", "OpenGL ES 3.2 Vendor", "OpenGL ES-CM 1.1", "",
                                    "2.1", "2.1 vendor", "3.2", "3.3", "3.3 vendor", "4.4", "4.4 Mesa",
                                    "vendor 4.5", "4", "4.", "4.x"})
            CHECK(!IsDesktopVersionSupported(version));
        CHECK(!IsDesktopVersionSupported(nullptr));
    }

    {
        using dk::video_gl::FitViewport;
        using dk::video_gl::LogicalToClient;
        const auto wide = FitViewport(640, 480, 1280, 720);
        CHECK(wide.x == 160 && wide.y == 0 && wide.w == 960 && wide.h == 720);
        const auto tall = FitViewport(640, 480, 800, 800);
        CHECK(tall.x == 0 && tall.y == 100 && tall.w == 800 && tall.h == 600);
        const auto odd = FitViewport(640, 480, 1001, 750);
        CHECK(odd.x == 0 && odd.y == 0 && odd.w == 1000 && odd.h == 750);
        const auto invalid = FitViewport(640, 480, 1280, 0);
        CHECK(invalid.x == 0 && invalid.y == 0 && invalid.w == 0 && invalid.h == 0);
        const auto start = LogicalToClient(wide, 0, 0, 640, 480, 1280, 720, 640, 360);
        const auto end = LogicalToClient(wide, 640, 480, 640, 480, 1280, 720, 640, 360);
        const auto center = LogicalToClient(wide, 320, 240, 640, 480, 1280, 720, 640, 360);
        CHECK(start.x == 80 && start.y == 0);
        CHECK(end.x == 560 && end.y == 360);
        CHECK(center.x == 320 && center.y == 180);
        const auto fractional = LogicalToClient(wide, 1, 0, 640, 480, 1280, 720, 1024, 576);
        CHECK(fractional.x == 129 && fractional.y == 0);
    }

    CHECK(dk::Video_Get_Pixel_Format() == 0x235);
    CHECK(dk::Video_PackPaletteEntry(0x12, 0x34, 0x56, 5) == 0xFF123456U);
    CHECK(dk::Video_PackPaletteEntry(200, 100, 50, 9) == 0xFFFFB45AU);
    CHECK(dk::Video_PackPaletteEntry(255, 100, 5, 1) == 0xFF331401U);
    {
        constexpr std::array colors{0xFFFF0000U, 0xFF00FF00U, 0xFF0000FFU, 0xFFFFFFFFU};
        std::array<std::uint32_t, 256> palette{};
        for (std::size_t i = 0; i < colors.size(); ++i) palette[i + 1] = colors[i];

        constexpr std::uint8_t indexed_padded[]{1, 2, 0, 3, 4, 0};
        std::array<std::uint32_t, 4> converted{};
        dk::Video_ConvertIndexedToArgb(converted.data(), indexed_padded, 2, 2, 3, palette.data());
        CHECK(converted == colors);

        constexpr std::uint16_t rgb565[]{0, 0, 0, 0, 0, 0xF800, 0x07E0, 0,
                                          0, 0x001F, 0xFFFF, 0, 0, 0, 0, 0};
        constexpr std::uint8_t indexed[]{0, 0, 0, 0, 0, 1, 2, 0, 0, 3, 4, 0, 0, 0, 0, 0};
        std::array<std::uint32_t, 16> rgb_argb{}, indexed_argb{};
        std::array<std::uint16_t, 16> raw_rgb{};
        std::array<std::uint8_t, 16> raw_indexed{};
        dk::Video_ScaleRgb565RectToArgb(rgb_argb.data(), raw_rgb.data(),
                                        reinterpret_cast<const std::uint8_t*>(rgb565), 8,
                                        0, 0, 4, 4, 1, 1, 3, 3, 4, 4);
        dk::Video_ScaleIndexedRectToArgb(indexed_argb.data(), raw_indexed.data(), indexed, 4,
                                         0, 0, 4, 4, 1, 1, 3, 3, 4, 4, palette.data());
        for (std::size_t y = 0; y < 4; ++y) {
            for (std::size_t x = 0; x < 4; ++x) {
                const auto pixel = y * 4 + x;
                const auto quadrant = (y / 2) * 2 + x / 2;
                CHECK(rgb_argb[pixel] == colors[quadrant] && indexed_argb[pixel] == colors[quadrant]);
                CHECK(raw_rgb[pixel] == rgb565[(1 + y / 2) * 4 + 1 + x / 2]);
                CHECK(raw_indexed[pixel] == quadrant + 1);
            }
        }
    }

    const auto start = std::chrono::steady_clock::now();

    dk::IGI_InitZone();
    dk::IGI_ZoneCreate(1, 1, 10, 10, 20, 20, 1, first_zone_operation);
    dk::IGI_ZoneCreate(2, 1, 20, 20, 30, 30, 1, second_zone_operation);
    CHECK(dk::igi_zone_count() == 2);
    dk::IGI_ActivateZone(1);
    CHECK(!dk::IGI_IsZoneActive(1) && dk::IGI_GetActiveZoneAt(20, 20) == 1);
    dk::IGI_ActivateZone(2);
    CHECK(dk::IGI_IsZoneActive(1) && dk::IGI_IsZoneActive(2));
    CHECK(dk::IGI_GetActiveZoneAt(20, 20) == 1 && dk::IGI_GetActiveZoneAt(30, 31) == 0);
    dk::IGI_ActiveZoneOperation(3);
    CHECK(zone_operations == 34);
    zone_operations = 0;
    dk::IGI_ActiveZoneOperationReverse(3);
    CHECK(zone_operations == 43);
    dk::IGI_SetZoneEnabled(1, 0);
    CHECK(dk::IGI_GetActiveZoneAt(20, 20) == 2);
    dk::IGI_ClearActiveZones();
    CHECK(dk::IGI_GetActiveZoneAt(20, 20) == 0);
    dk::IGI_ResetZoneData();
    CHECK(dk::igi_zone_count() == 0);

    dk::KEY_QUEUE keys{};
    dk::KeyboardQ_Init(&keys);
    CHECK(keys.capacity == 64 && dk::KeyboardQ_IsEmpty(&keys) && !dk::KeyboardQ_IsFull(&keys));
    keys.events[63] = {0x9C, '\r', 0x6};
    keys.read = 63;
    keys.write = 0;
    keys.count = 1;
    dk::DK_KEY_EVENT pending_key{};
    CHECK(dk::KeyboardQ_Peek(&keys, &pending_key) && pending_key.scan == 0x9C && pending_key.key == '\r' &&
          pending_key.modifiers == 0x6 && keys.read == 63);
    CHECK(dk::KeyboardQ_Get(&keys, &pending_key) && !keys.read && dk::KeyboardQ_IsEmpty(&keys));
    dk::INPUT_EVENT input_node{};
    input_node.flags = 0x80;
    input_node.scan = 0x9C;
    dk::INPUT_EVENT input_copy{};
    CHECK(dk::Event_PeekEvent(&input_node, &input_copy) && input_copy.flags == 0x80 && input_copy.scan == 0x9C);
    CHECK(!dk::Event_PeekEvent(nullptr, &input_copy));

    dk::TARGET target{1, {{6, 4}}, -1, -1};
    dk::map_width() = 7;
    dk::map_height() = 5;
    dk::TARGET_POSITION destination{};
    CHECK(dk::Target_Valid(&target));
    dk::Target_GetPosition(&target, &destination);
    CHECK(destination.x == 144 && destination.y == 96);
    target.position.x = 7;
    CHECK(!dk::Target_Valid(&target) && target.kind == 0 && target.position.x == 7 && target.position.y == 4);

    dk::TRAIL trail{};
    dk::WAYPOINT waypoint{};
    trail.head = trail.tail = &waypoint;
    dk::Trail_InitTrail(&trail);
    CHECK(!trail.head && !trail.tail);

    dk::UNIT selected_unit{}, team_list_unit{};
    selected_unit.id = 7;
    team_list_unit.id = 43;
    team_list_unit.team = 1;
    dk::UNIT_ID unit_id{};
    dk::UnitId_Setup(&unit_id, &selected_unit);
    CHECK(dk::UnitId_Ptr(&unit_id) == &selected_unit && dk::UnitId_Id(&unit_id) == 7);
    selected_unit.id = 8;
    CHECK(!dk::UnitId_Valid(&unit_id) && !unit_id.pointer && unit_id.id == -1);
    dk::PART part{};
    part.id = -1;
    dk::PART_ID part_id{};
    dk::PartId_Setup(&part_id, &part);
    CHECK(dk::PartId_Valid(&part_id));

    dk::UNIT_LIST unit_list{};
    dk::UNIT_LIST_NODE nodes[2]{};
    nodes[0].next = &nodes[1];
    dk::unit_list_free() = &nodes[0];
    dk::Units_ListAdd(&unit_list, &selected_unit, selected_unit.id, 0);
    dk::Units_ListAppend(&unit_list, &team_list_unit, team_list_unit.id);
    CHECK(dk::Units_ListSize(&unit_list) == 2 && dk::Units_ListGetFirst(&unit_list) == &selected_unit);
    dk::Units_ListValidateTeam(&unit_list, 1);
    CHECK(dk::Units_ListSize(&unit_list) == 1 && dk::Units_ListGetFirst(&unit_list) == &team_list_unit);
    dk::Units_ListClear(&unit_list);
    dk::unit_list_free() = nullptr;

    dk::teams()[0].relations[0] = 4;
    dk::teams()[0].relations[1] = 1;
    dk::teams()[0].unit_heads_by_category[4] = &selected_unit;
    dk::teams()[1].unit_heads_by_category[0] = &team_list_unit;
    dk::ITERATOR iterator{};
    dk::Iterate_UnitInitAll(&iterator);
    CHECK(dk::Iterate_UnitNext(&iterator) == &selected_unit);
    CHECK(dk::Iterate_UnitNext(&iterator) == &team_list_unit);
    CHECK(!dk::Iterate_UnitNext(&iterator));
    dk::teams()[0] = {};
    dk::teams()[1] = {};

    dk::BUILDING selected_building{}, other_building{};
    selected_building.id = 71;
    dk::BUILD_ID building_id{};
    dk::BuildId_Setup(&building_id, &selected_building);
    CHECK(dk::BuildId_Valid(&building_id) && dk::BuildId_Id(&building_id) == 71);
    other_building.id = 72;
    selected_building.team_next = &other_building;
    dk::teams()[0].building_head = &selected_building;
    dk::Iterate_BuildInit(&iterator, 0, 0);
    CHECK(dk::Iterate_BuildNext(&iterator) == &selected_building);
    CHECK(dk::Iterate_BuildNext(&iterator) == &other_building);
    CHECK(!dk::Iterate_BuildNext(&iterator));
    dk::teams()[0].building_head = nullptr;
    selected_building.id = -1;
    CHECK(!dk::BuildId_Ptr(&building_id) && building_id.id == -1);

    dk::PrereqId prerequisites[]{7, 3, 7, 3, 8, 7, 0};
    dk::PREREQ_PruneDuplicates(prerequisites);
    CHECK(prerequisites[0] == 7 && prerequisites[1] == 3 && prerequisites[2] == 8 && prerequisites[3] == 0);
    dk::PREREQ_Prune(prerequisites + 1);
    CHECK(prerequisites[0] == 7 && prerequisites[1] == 8 && prerequisites[2] == 0);

    dk::ORDER_QUEUE pending_orders{};
    dk::ORDER order_a{}, order_b{};
    dk::order_free() = &order_a;
    CHECK(dk::Orders_AllocOrder(3, 8, 1) == &order_a);
    CHECK(!dk::order_free() && order_a.type == 3 && order_a.command == 8 && order_a.flags == 1);
    dk::Orders_Add(&pending_orders, &order_a);
    dk::Orders_Add(&pending_orders, &order_b);
    CHECK(dk::Orders_Peek(&pending_orders) == &order_a && pending_orders.count == 2);
    CHECK(dk::Orders_Get(&pending_orders) == &order_a && pending_orders.head == &order_b);
    CHECK(dk::Orders_Get(&pending_orders) == &order_b && !pending_orders.tail && !pending_orders.count);

    {
        dk::BUILDING building{}, next{};
        dk::BUILDING_TYPE type{};
        dk::UNIT_TYPE product{};
        dk::UNIT builder{}, occupant{};
        building.id = 73;
        building.team = 2;
        building.type = &type;
        building.product = &product;
        building.builder = &builder;
        building.service_unit = {&occupant, 74};
        building.team_units[0] = {&occupant, 74};
        building.next = &next;
        building.grid_next = &next;
        building.tile_x = 6;
        building.tile_y = 9;
        building.rally = {1, 2};
        building.exit = {3, 4};
        building.cluster = {-1, -1};
        auto* const previous_head = dk::building_head();
        dk::building_head() = &building;

        dk::ORDER order{};
        order.flags = static_cast<std::uint8_t>(building.team);
        std::memcpy(order.payload, &building.id, sizeof(building.id));
        const auto coordinates = [&](std::uint16_t x, std::uint16_t y) {
            std::memcpy(order.payload + 4, &x, sizeof(x));
            std::memcpy(order.payload + 6, &y, sizeof(y));
        };
        const auto untouched = [&] {
            return building.type == &type && building.product == &product && building.builder == &builder &&
                building.service_unit.pointer == &occupant && building.service_unit.id == 74 &&
                building.team_units[0].pointer == &occupant && building.team_units[0].id == 74 &&
                building.next == &next && building.grid_next == &next && building.tile_x == 6 && building.tile_y == 9;
        };
        coordinates(84, 15);
        dk::Orders_InterpretSetBldDest(&order);
        CHECK(building.rally.x == 84 && building.rally.y == 15 && building.exit.x == 84 && building.exit.y == 15);
        CHECK(building.cluster.x == -1 && building.cluster.y == -1 && untouched());

        coordinates(101, 42);
        dk::Orders_InterpretSetClustDest(&order);
        CHECK(building.cluster.x == 101 && building.cluster.y == 42 && untouched());
        CHECK(building.rally.x == 84 && building.rally.y == 15 && building.exit.x == 84 && building.exit.y == 15);

        order.flags = 3;
        coordinates(50, 60);
        dk::Orders_InterpretSetBldDest(&order);
        dk::Orders_InterpretSetClustDest(&order);
        CHECK(building.rally.x == 84 && building.rally.y == 15 && building.exit.x == 84 && building.exit.y == 15);
        CHECK(building.cluster.x == 101 && building.cluster.y == 42 && untouched());
        dk::building_head() = previous_head;
    }

    dk::BUILDING_TYPE efficiency_type{};
    dk::BUILDING efficiency_building{};
    efficiency_building.type = &efficiency_type;
    for (const int health_factor : {50, 1}) {
        efficiency_type.health_efficiency.intercept = health_factor;
        efficiency_building.health_flags = ~0U;
        CHECK(dk::Build_EfficiencyPercentage(&efficiency_building) == health_factor);
    }
    const auto* task_flags = dk::building_category_actions;
    constexpr unsigned task_rows[]{
        0x0081U, 0x00C1U, 0x0F83U, 0x0FC1U, 0x0FBFU, 0x0FD9U, 0x0FD9U, 0x00D9U, 0x00C1U, 0x00C1U,
        0x0001U, 0x0001U, 0x0001U, 0x0001U, 0x0001U, 0x0001U, 0x0FFFU, 0x0FC3U, 0x00C1U, 0x00C1U,
    };
    dk::Build_InitTaskTable();
    for (unsigned i = 0; i < 0x118; ++i) CHECK(task_flags[i] == ((task_rows[i / 14] >> (i % 14)) & 1U));

    {
        dk::AI_TEAM team{};
        dk::STRATEGY_MAP strategy{};
        strategy.teams[0] = &team;
        strategy.field_0x2C = 8;
        dk::strategy_map() = &strategy;
        int weights[32]{};
        int caps[32]{};
        for (int i = 1; i < 32; ++i) {
            weights[i] = i * 2;
            caps[i] = i * 3;
        }
        dk::AIBuild_Budget(&team, weights, caps);
        int recorded_weights[32]{};
        int recorded_caps[32]{};
        std::memcpy(recorded_weights, team.budget_weights, sizeof(recorded_weights));
        std::memcpy(recorded_caps, team.reserve_caps, sizeof(recorded_caps));
        CHECK(std::memcmp(weights, recorded_weights, sizeof(weights)) == 0);
        CHECK(std::memcmp(caps, recorded_caps, sizeof(caps)) == 0);

        dk::AITargetCell cell{};
        dk::AITargetCell* columns[]{&cell};
        dk::AITargetCell** rows[]{columns};
        int explored = 0;
        int* explored_rows[]{&explored};
        team.rows = 1;
        team.columns = 1;
        team.targets = rows;
        team.explored = explored_rows;
        dk::UNIT_TYPE type{};
        dk::UNIT unit{};
        unit.type = &type;
        int enemy_count{}, enemy_peak{};
        for (const auto relation : {0, 4, 1}) {
            explored = 0;
            cell.priority_28 = 0;
            unit.team = 1;
            dk::teams()[0].relations[1] = relation;
            dk::AI_Team_Find_Units(&strategy, &unit, &team, &enemy_count, &enemy_peak);
            CHECK(cell.priority_28 == (relation != 1));
            CHECK(explored == (relation == 4));
        }
        unit.team = 0;
        dk::AI_Team_Find_Units(&strategy, &unit, &team, &enemy_count, &enemy_peak);
        CHECK(cell.priority_28 == 1 && explored == 1);
        CHECK(enemy_count == 0 && enemy_peak == 0);
        dk::strategy_map() = nullptr;
    }

    {
        dk::SAVE_BLOCK_NODE leaf{}, root{}, blocks[32]{};
        leaf.left = leaf.right = &leaf;
        root.left = root.right = &leaf;
        auto** native_root = &dk::save_block_tree;
        auto** native_leaf = &dk::save_block_leaf;
        *native_root = &root;
        *native_leaf = &leaf;
        for (unsigned i = 0; i < 32; ++i) {
            blocks[i].id = 0xF2000000U | (i + 2);
            blocks[i].address = &blocks[31 - i];
            CHECK(dk::SaveBlock_InsertId(&blocks[i]) == &blocks[i]);
        }
        for (const auto& block : blocks) {
            const auto id = block.id & 0xFFFFFU;
            CHECK(dk::SaveBlock_ResolveReference(id, 0x20) == block.address);
        }
        *native_root = nullptr;
        *native_leaf = nullptr;
    }

    dk::REGION region{3, 0, -25, 48, 95, 72, {}};
    CHECK(dk::Region_IsTileXYInRegion(&region, -1, 2));
    CHECK(dk::Region_IsTileXYInRegion(&region, 3, 3));
    CHECK(!dk::Region_IsTileXYInRegion(&region, 4, 3));
    region = {3, 0x101, 48, 48, 24, 0, {}};
    CHECK(dk::Region_IsTileXYInRegion(&region, 3, 3));
    CHECK(!dk::Region_IsTileXYInRegion(&region, 4, 3));

    dk::PIXMAP pixmap{nullptr, 123, 456, nullptr};
    dk::Pixmap_Free(&pixmap);
    CHECK(!pixmap.pixels && !pixmap.palette && !pixmap.width && !pixmap.height);
    auto** sync_cursor = &dk::sync_number_cursor;
    char sync_digits[24]{};
    *sync_cursor = sync_digits + 23;
    CHECK(std::strcmp(dk::SyncStr_Dec(-123), "-123") == 0);
    CHECK(dk::SyncStr_Hex(99) == sync_digits + 18);

    dk::Palstuff_SetupPhongShade();
    const auto* division = dk::phong_tables.divisions + 4096;
    const auto* phong = dk::phong_tables.shades;
    CHECK(division[-25] == -1 && division[-23] == 0 && division[48] == 2);
    CHECK(phong[0] == 63 && phong[64 * 256 + 64] == 32 && phong[127 * 256 + 127] == 0);
    constexpr unsigned pinned_phong_offset = 24 * 256 + 144;
    CHECK(std::memcmp(phong + pinned_phong_offset,
                      dk::original_data::phong_shade_initial.data() + pinned_phong_offset, 16) == 0);
    CHECK(dk::phong_shade(32768) == static_cast<std::uint8_t>(dk::phong_tables.divisions[0]));
    const auto previous_offense = dk::damage_classes.offenses[155];
    const auto previous_color = dk::latin_fonts[20].color;
    dk::latin_fonts[20].color = 0x78;
    CHECK(dk::font_slot_color(20) == 0x78);
    CHECK(dk::read_font_slot(20).color == 0x78);
    CHECK(dk::damage_classes.offenses[155] == previous_offense);
    dk::latin_fonts[20].color = previous_color;

    std::uint32_t fixed_integer = 2;
    std::uint32_t fixed_fraction = 0xF0000000U;
    dk::FracAdd(&fixed_integer, &fixed_fraction, 3, 0x20000000U);
    CHECK(fixed_integer == 6 && fixed_fraction == 0x10000000U);
    const std::uint8_t indices[]{1, 0, 99, 0, 1, 99};
    std::uint32_t remap_table[256]{0x11223344U, 0x55667788U};
    std::uint8_t remapped[16]{};
    dk::video_remap_3(remapped, indices, 2, 2, 3, 8, remap_table);
    CHECK(remapped[0] == 0x88 && remapped[2] == 0x66 && remapped[3] == 0x44 && remapped[6] == 0);
    CHECK(remapped[8] == 0x44 && remapped[10] == 0x22 && remapped[11] == 0x88);
    const std::uint8_t rgb[]{0, 0, 0, 128, 200, 255};
    std::uint8_t faded[]{1, 2, 3, 4, 5, 6};
    dk::Graph_PaletteFade(faded, rgb, 1, 1, 128, 256, 64);
    CHECK(faded[0] == 1 && faded[2] == 3 && faded[3] == 64 && faded[4] == 200 && faded[5] == 63);
    auto* blend_weights = dk::palette_blend_weights;
    auto* blend_palette = dk::rgb555_palette_indices;
    blend_weights[1] = 32;
    blend_palette[1] = 42;
    std::uint8_t blend_output[576]{};
    std::uint8_t blend_masks[36]{};
    const std::uint8_t blend_input[]{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const std::uint8_t blend_blank[9]{};
    dk::Blend_BlendTile4Mipmap3(blend_output, blend_masks, blend_input, blend_blank, blend_blank, blend_blank);
    CHECK(blend_output[7 * 24 + 7] == 42 && blend_output[8] == 0 && blend_output[23 * 24 + 23] == 42);
    std::uint8_t plane[]{9, 9, 9, 9, 9, 9};
    dk::graph_bmpoverlay(indices, plane, 1, 1, 2, 2);
    CHECK(plane[0] == 1 && plane[1] == 9 && plane[3] == 9 && plane[4] == 1);

    std::uint8_t box[16]{};
    dk::TILE_BITMAP box_bitmap{box, 0, 4, 4};
    const dk::GRAPH_CLIP_RECT box_clip{1, 1, 2, 2};
    dk::Graph_BmpFill(&box_bitmap, &box_clip, nullptr, 7);
    dk::Graph_BmpPoint(&box_bitmap, &box_clip, nullptr, 2, 2, 4);
    dk::Graph_BmpPoint(&box_bitmap, &box_clip, nullptr, 3, 2, 5);
    CHECK(box[4] == 0 && box[5] == 7 && box[6] == 7 && box[7] == 0);
    CHECK(box[9] == 7 && box[10] == 4 && box[11] == 0 && box[13] == 0);
    dk::Graph_BmpLine_Horizontal(&box_bitmap, 0, 0, 3, 1, 0, 8);
    dk::Graph_BmpLine_Vertical(&box_bitmap, 0, 0, 0, 3, 1, 9);
    CHECK(box[0] == 0 && box[1] == 8 && box[3] == 8 && box[4] == 9 && box[12] == 9);
    int x_code, y_code;
    dk::Graph_PointAreaCode(1, 1, 3, 3, 0, 3, &x_code, &y_code);
    CHECK(x_code == -1 && y_code == 1);
    std::uint8_t dirty_cells[9]{};
    dk::GRAPH_DIRTY_GRID dirty_grid{};
    CHECK(dk::Graph_DirtyGridCreate(&dirty_grid, 48, 48, dirty_cells) == 1);
    dk::Graph_DirtyGridFill(&dirty_grid, 15, 17, 2, 16, 9);
    CHECK(dirty_cells[0] == 2 && dirty_cells[3] == 9 && dirty_cells[4] == 9 && dirty_cells[5] == 2);
    CHECK(dirty_cells[6] == 9 && dirty_cells[7] == 9 && dirty_cells[8] == 2);
    dk::Graph_DirtyGridDispose(&dirty_grid);
    CHECK(dirty_grid.cells == dirty_cells);
    std::uint8_t scaled_pixels[16]{};
    dk::TILE_BITMAP scaled_bitmap{scaled_pixels, 0, 4, 4};
    std::uint8_t sample_pixels[]{1, 2, 3, 4};
    const dk::TILE_BITMAP sample_bitmap{sample_pixels, 0, 2, 2};
    dk::Graph_BmpScaledCopy(&scaled_bitmap, nullptr, nullptr, 0, 0, 4, 4, &sample_bitmap, 0, 0, 2, 2);
    CHECK(scaled_pixels[0] == 1 && scaled_pixels[2] == 2 && scaled_pixels[8] == 1);
    CHECK(scaled_pixels[12] == 3 && scaled_pixels[15] == 4);
    dk::FracDiv(&fixed_integer, &fixed_fraction, 7, 2);
    CHECK(fixed_integer == 3 && fixed_fraction == 0x80000000U);
    dk::Graph_BmpCopy(&scaled_bitmap, nullptr, nullptr, -1, 0, &sample_bitmap, 0, 0, 2, -2);
    CHECK(scaled_pixels[0] == 4 && scaled_pixels[4] == 2);
    dk::Graph_BmpLine(&scaled_bitmap, nullptr, nullptr, -2, -1, 3, 2, 12);
    CHECK(scaled_pixels[0] == 12 && scaled_pixels[11] == 12);
    alignas(256) std::uint8_t sprite_colors[256]{};
    sprite_colors[6] = 16;
    const std::uint8_t sprite_runs[]{1, 0x82, 6, 6, 1, 4};
    dk::Graph_BmpRleSpriteRender(&scaled_bitmap, nullptr, nullptr, -2, 0, sprite_runs, 4, 2, sprite_colors, 0, 0);
    CHECK(scaled_pixels[0] == 16);
    CHECK(scaled_pixels[1] == 1);
    CHECK(scaled_pixels[4] == 2);

    dk::DISPLAY_ELEMENT palette_element{};
    const auto palette_for = [&](unsigned slot) {
        dk::Sortdisp_UpdateTeam(&palette_element, slot);
        return dk::Sortdisp_GetPalette(&palette_element);
    };
    CHECK(palette_for(0) == dk::palette_remaps);
    CHECK(palette_for(31) == dk::palette_remaps + 31 * 256);
    CHECK(palette_for(32) == dk::shade_palette_storage);
    CHECK(palette_for(48) == dk::shade_palette_storage + 16 * 256);
    CHECK(palette_for(63) == dk::shade_palette_storage + 31 * 256);

    auto& shadow_entry = dk::shade_palette_storage[6];
    auto& light_entry = dk::shade_palette_storage[17 * 256 + 6];
    const auto old_shadow = shadow_entry;
    const auto old_light = light_entry;
    shadow_entry = 31;
    light_entry = 91;
    std::uint8_t effect_pixel = 6;
    dk::TILE_BITMAP effect_bitmap{&effect_pixel, 0, 1, 1};
    const std::uint8_t shadow_run[]{0, 1};
    dk::Graph_BmpRleSpriteRender(&effect_bitmap, nullptr, nullptr, 0, 0, shadow_run, 1, 1,
                                palette_for(32), 1, 2);
    CHECK(effect_pixel == 31);
    effect_pixel = 6;
    const std::uint8_t light_run[]{1, 1};
    dk::Graph_BmpRleSpriteRender(&effect_bitmap, nullptr, nullptr, 0, 0, light_run, 1, 1,
                                palette_for(48), 2, 9);
    CHECK(effect_pixel == 91);
    shadow_entry = old_shadow;
    light_entry = old_light;

    const std::uint8_t sjis_bytes[]{0x41, 0x81, 0x40, 0x85, 0x40, 0};
    const auto* sjis = sjis_bytes;
    CHECK(dk::Font_GetShiftJIS(&sjis) == 'A' && sjis == sjis_bytes + 1);
    CHECK(dk::Font_GetShiftJIS(&sjis) == 0xF0 && sjis == sjis_bytes + 3);
    CHECK(dk::Font_GetShiftJIS(&sjis) == '?' && sjis == sjis_bytes + 5);
    CHECK(dk::Font_GetShiftJIS(&sjis) == 0);
    const std::uint8_t packed_glyph[]{0x02, 0x80};
    std::uint8_t expanded_glyph[]{1, 1, 1, 1, 1};
    dk::_Cgraph_bmptranslatebits(expanded_glyph, 5, packed_glyph, 2, 1, 6, 4, 9);
    CHECK(expanded_glyph[0] == 9 && expanded_glyph[1] == 0 && expanded_glyph[2] == 9 &&
          expanded_glyph[3] == 0 && expanded_glyph[4] == 1);
    std::uint8_t glyph_rows[]{0, 0x18, 0, 0};
    dk::JAPANESE_FONT japanese{};
    japanese.pixels = glyph_rows;
    japanese.width = 8;
    japanese.height = 2;
    japanese.pitch = 1;
    dk::Font_SpaceFNJ(&japanese, 0);
    dk::Font_SpaceFNJ(&japanese, 1);
    CHECK(japanese.left[0] == 3 && japanese.widths[0] == 2);
    CHECK(japanese.left[1] == 0 && japanese.widths[1] == 6);

    auto* effect_palette = dk::shade_palette_storage;
    CHECK(effect_palette + dk::shade_palette_bytes == dk::terrain_blend_low &&
          dk::terrain_blend_low + dk::terrain_blend_bytes == dk::terrain_blend_high);
    effect_palette[0x0201] = 33;
    std::uint8_t screen_effect[640 * 4]{};
    std::uint8_t effect_map[4 * 4 * 4]{};
    std::uint8_t scratch_effect[16]{};
    screen_effect[641] = 1;
    effect_map[(1 * 4 + 1) * 4] = 5;
    effect_map[(1 * 4 + 1) * 4 + 2] = 2;
    dk::blitshiftclip(screen_effect, effect_map, scratch_effect, 0, 0, 4, 1, 1, 2, 2);
    CHECK(screen_effect[641] == 33 && scratch_effect[5] == 1 && screen_effect[642] == 0);
    const std::uint8_t vortex_texture[]{2};
    screen_effect[1] = 1;
    dk::VORTEX_apply(screen_effect, vortex_texture, 0, 0, 0, 0, 0, 1, 1, 2);
    CHECK(screen_effect[0] == 0 && screen_effect[1] == 33 && screen_effect[2] == 0);
    std::memset(effect_map, 0, sizeof(effect_map));
    for (std::size_t i = 2; i < sizeof(effect_map); i += 4) effect_map[i] = 2;
    screen_effect[0] = 1;
    dk::blitshift(screen_effect, effect_map, scratch_effect, 0, 0, 4);
    CHECK(scratch_effect[0] == 1 && screen_effect[3] == 33 && screen_effect[1923] == 33);
    const std::uint8_t circle_steps[]{0, 0, 1, 0};
    std::uint8_t circle_plane[16]{};
    dk::graph_circleoctant0(circle_plane + 8, 4, circle_steps, -1, 0, 2, 2, 1, 0, 0, 3, 8);
    CHECK(circle_plane[6] == 8 && circle_plane[8] == 0 && circle_plane[9] == 8);
    alignas(4) std::uint8_t fog_plane[]{9, 9, 9, 9, 9, 9, 9, 9};
    const std::uint16_t fog_runs[]{0x4004, 0xC000, 0x8002, 0x0002, 0xC000, 0xC000};
    dk::graph_bmprlefog(fog_plane, 0, 0, fog_runs);
    CHECK(fog_plane[0] == 0 && fog_plane[1] == 9 && fog_plane[2] == 0 && fog_plane[3] == 9);
    CHECK(fog_plane[4] == 0 && fog_plane[5] == 0 && fog_plane[6] == 9);

    std::uint16_t low_fog[]{0x8000, 0x8001, 0};
    std::uint16_t high_fog[]{0x8001, 0x8000, 0};
    std::uint16_t* low_fog_rows[]{low_fog};
    std::uint16_t* high_fog_rows[]{high_fog};
    dk::low_fog_grids[0] = low_fog_rows;
    dk::high_fog_grids[0] = high_fog_rows;
    dk::fog_shroud_enabled = 1;
    dk::map_width() = 3;
    dk::map_height() = 1;
    CHECK(dk::Fog_Seen(0, 0, 0) == 0x8000 && !dk::Fog_Visible(0, 0, 0) && dk::Fog_HiVisible(0, 0, 0));
    CHECK(dk::Fog_Visible(1, 0, 0) && !dk::Fog_HiVisible(1, 0, 0) && !dk::Fog_Seen(2, 0, 0));
    CHECK(!dk::Fog_VisiblePixelRect(-1, 0, 24, 24, 0) && dk::Fog_VisiblePixelRect(-1, 0, 25, 24, 0));
    CHECK(!dk::Fog_VisibleTileRect(2, 0, 4, 1, 0) && dk::Fog_VisibleTileRect(1, -1, 4, 1, 0));
    dk::Fog_DebugHide(1);
    CHECK(dk::Fog_Seen(-1, -1, 0) == 1 && dk::Fog_Visible(3, 0, 0));
    dk::Fog_DebugHide(0);
    dk::fog_visibility_enabled = 0;
    dk::fog_shroud_enabled = 0;
    CHECK(dk::Fog_VisibleTileRect(2, 0, 2, 0, 0) == 1);

    std::uint16_t region_words[]{2, 7, 3, 12};
    dk::CRE_ROW region_row{4, region_words};
    dk::CRE_ROW* region_rows[]{&region_row};
    dk::CRE_MAP regions{1, region_rows};
    CHECK(dk::CRE_Get_Value_For_X_Y(&regions, 0, 0) == 7);
    CHECK(dk::CRE_Get_Value_For_X_Y(&regions, 1, 0) == 7);
    CHECK(dk::CRE_Get_Value_For_X_Y(&regions, 2, 0) == 12);
    CHECK(dk::CRE_Get_Value_For_X_Y(&regions, 4, 0) == 12);
    CHECK(dk::CRE_Get_Value_For_X_Y(&regions, 5, 0) == 0);

    const std::uint16_t heights[]{0, 1, 300, 301};
    const std::uint16_t* heights_rows[]{heights};
    std::uint16_t labels[4]{};
    std::uint16_t* label_rows[]{labels};
    dk::Blobs_Do_Threshholding(heights_rows, label_rows, 1, 300, 1, 4);
    CHECK(labels[0] == 0 && labels[1] == 2001 && labels[2] == 2001 && labels[3] == 0);
    dk::Blobs_Blank_Region(0);
    for (int y = 2; y < 10; ++y) {
        for (int x = 3; x < 11; ++x) dk::Blobs_Update_Region(y, x, 0);
    }
    dk::Blobs_Compute_Blob_Data(0);
    const auto& blob = dk::blob_regions[0];
    CHECK(blob.count == 64 && blob.aspect == 1.0F && blob.density == 1.0F);
    CHECK(blob.center_row == 5.5F && blob.center_col == 6.5F && dk::Blobs_Keep_Blob(0));

    dk::Effects_Init();
    unsigned strength = 999;
    CHECK(dk::Effects_GetTerrainOffense(16, 3, &strength) == -1 && strength == 0);
    dk::Effects_SetTerrainOffense(16, -1, 9, 100);
    CHECK(dk::Effects_GetEffectOffense(3, &strength) == 9 && strength == 100);
    dk::Effects_SetTerrainOffense(16, 3, -1, 20);
    CHECK(dk::Effects_GetEffectOffense(3, &strength) == -1 && strength == 20);
    CHECK(dk::Effects_GetEffectOffense(4, &strength) == 9 && strength == 100);

    const int seed[]{0, 1, 1, 1, 1};
    const int empty[]{1, 1, 1, 1, 1};
    const int* input[]{seed, empty, empty};
    int scratch_data[3][5]{}, result_data[3][5]{};
    int* scratch_rows[]{scratch_data[0], scratch_data[1], scratch_data[2]};
    int* result_rows[]{result_data[0], result_data[1], result_data[2]};
    int copy[5]{}, forward_buffer[7]{}, reverse_buffer[7]{};
    dk::grassfire_initialized = 1;
    dk::grassfire_rows = 3;
    dk::grassfire_columns = 5;
    dk::grassfire_scratch = scratch_rows;
    dk::grassfire_copy = copy;
    dk::grassfire_front = forward_buffer;
    dk::grassfire_back = reverse_buffer;
    CHECK(dk::Grassfire_Xform(input, result_rows, 0, 0, 0, 4, 3, 5) == 0);
    CHECK(result_data[0][0] == 0 && result_data[2][2] == 4 && result_data[1][2] == 3);
    CHECK(dk::Grassfire_Xform(input, result_rows, 0, 0, 0, 8, 3, 5) == 0);
    CHECK(result_data[2][2] == 2 && result_data[1][2] == 2 && result_data[2][4] == 4);

    dk::VECTOR3 vector{3.0F, 4.0F, 8.0F};
    const dk::VECTOR3 other{1.0F, 2.0F, 3.0F};
    CHECK(dk::Vector_Dot(&vector, &other) == 35.0);
    CHECK(dk::Vector_SubAssign(&vector, &vector, &other) == &vector);
    CHECK(vector.x == 2.0F && vector.y == 2.0F && vector.z == 5.0F);
    dk::Vector_AddAssign(&vector, &other);
    dk::Vector_Scale(&vector, -2.0F);
    CHECK(vector.x == -6.0F && vector.y == -8.0F && vector.z == -16.0F);

    auto* shades = dk::terrain_shade_offsets.data();
    for (std::int32_t i = 0; i < 8; ++i) shades[i] = i * 2048;
    dk::Terrain_SetupFine2CoarseShades();
    const auto* coarse = dk::terrain_elevations.fine_to_coarse;
    CHECK(coarse[4] == 0 && coarse[5] == 1 && coarse[63] == 7);

    dk::view_tile_coordinates = {12, 7};
    dk::view_subtile_offset = {5, 3};
    CHECK(dk::Map_OnScreen(12, 7) == 1);
    CHECK(dk::Map_OnScreen(32, 27) == 1);
    CHECK(dk::Map_OnScreen(33, 27) == 0);
    CHECK(dk::Map_OnScreen(12, 6) == 0);
    std::int32_t tile_x = 0, tile_y = 0;
    dk::Map_MouseViewConvert(-8, 30, &tile_x, &tile_y, 4, 4, 2);
    CHECK(tile_x == 11 && tile_y == 7);
    dk::Map_ForceRedrawNextDisplay();
    CHECK(std::ranges::all_of(dk::map_tile_cache, [](auto byte) { return byte == 0x80; }));
    CHECK(dk::Map_ReadyToDraw() == 0 &&
          dk::map_redraw_pending == 1);
    dk::Mapgrid_MoveUnit(nullptr, 15, 0, 0, -15);
    dk::Mapgrid_Done();
    dk::map_width() = 40;
    dk::map_height() = 32;
    dk::MAPGRID_CELL grid[3]{};
    dk::MAPGRID_CELL* grid_rows[]{grid};
    dk::g_mapgrid_rows = grid_rows;
    dk::UNIT grid_units[2]{};
    dk::UNIT_TYPE grid_type{};
    grid_type.flags = 0x20000U;
    grid_type.influence_mask = 5;
    for (auto& unit : grid_units) {
        unit.type = &grid_type;
        unit.team = 1;
    }
    auto* first_unit = &grid_units[0];
    auto* second_unit = &grid_units[1];
    dk::Mapgrid_PutUnit(first_unit, 1, 1);
    dk::Mapgrid_PutUnit(second_unit, 2, 1);
    CHECK(grid[0].unit_counts[1] == 2 && grid[0].unit_heads[1] == second_unit);
    CHECK(grid[0].influence_unit_heads[1][0] == second_unit &&
          grid[0].influence_unit_heads[1][1] == nullptr &&
          grid[0].influence_unit_heads[1][2] == second_unit);
    dk::g_mapgrid_width = 3;
    dk::g_mapgrid_height = 1;
    grid_type.influence_range = 3;
    auto* unit_influence = dk::mapgrid_unit_influence;
    unit_influence[1] = 3;
    CHECK(dk::Mapgrid_SpecialInfluenceUnit(1, 1, 3, 3) == 1);
    CHECK(dk::Mapgrid_SpecialInfluenceUnit(1, 1, 4, 3) == 0);
    dk::Mapgrid_MoveUnit(first_unit, 17, 1, 1, 1);
    CHECK(grid[0].unit_counts[1] == 1 && grid[1].unit_counts[1] == 1);
    CHECK(grid[1].influence_unit_heads[1][2] == first_unit);
    dk::Mapgrid_RemoveUnit(second_unit, 2, 1);
    dk::Mapgrid_RemoveUnit(first_unit, 17, 1);
    CHECK(grid[0].unit_heads[1] == nullptr && grid[1].unit_heads[1] == nullptr);
    CHECK(grid[0].influence_unit_heads[1][0] == nullptr && grid[1].influence_unit_heads[1][2] == nullptr);
    dk::BUILDING_TYPE placed_type{};
    placed_type.placement = (2U << 16) | (3U << 20);
    placed_type.flags = 3;
    placed_type.influence[0] = {1, 5};
    placed_type.influence[1] = {2, 6};
    dk::BUILDING placed[2]{};
    for (auto& building : placed) {
        building.type = &placed_type;
        building.team = 2;
        building.tile_x = 18;
        building.tile_y = 2;
        dk::Mapgrid_PutBuilding(&building, building.tile_x, building.tile_y);
    }
    CHECK(grid[1].building_counts[2] == 2 && grid[1].building_heads[2] == &placed[1] &&
          placed[1].grid_next == &placed[0] && placed[0].grid_previous == &placed[1]);
    CHECK(grid[1].influence_building_a_heads[2][0] == &placed[1] &&
          placed[1].production_influence[0].next == &placed[0] &&
          grid[1].influence_building_b_heads[2 * 16 + 1] == &placed[1] &&
          placed[1].defense_influence[1].next == &placed[0]);
    for (auto& building : placed) dk::Mapgrid_RemoveBuilding(&building, building.tile_x, building.tile_y);
    CHECK(grid[1].building_counts[2] == 0 && !grid[1].building_heads[2] &&
          !grid[1].influence_building_a_heads[2][0] && !grid[1].influence_building_b_heads[2 * 16 + 1]);
    dk::Mapgrid_ChangeFog(16, 0, 17, 1, 3);
    auto grid_x = -1, grid_y = -1;
    CHECK(dk::Mapgrid_GetNextFogChangedGrid(&grid_x, &grid_y, 0) == 1 && grid_x == 1 && grid_y == 0);
    CHECK(dk::Mapgrid_GetNextFogChangedGrid(&grid_x, &grid_y, 0) == 0);
    CHECK(dk::Mapgrid_GetNextFogChangedGrid(&grid_x, &grid_y, 1) == 1 && grid_x == 1 && grid_y == 0);
    CHECK(grid[1].fog_changed == 0);
    dk::g_mapgrid_rows = nullptr;
    dk::Map_ScrollTo(900, 25);
    CHECK(dk::view_tile_coordinates.x == 21 && dk::view_subtile_offset.x == 8 &&
          dk::view_tile_coordinates.y == 1 && dk::view_subtile_offset.y == 1);
    dk::Map_ScrollBy(-10, -25);
    CHECK(dk::view_tile_coordinates.x == 20 && dk::view_subtile_offset.x == 22 &&
          dk::view_tile_coordinates.y == 0 && dk::view_subtile_offset.y == 0);
    dk::Map_ScrollToZoom(500, 500, 2);
    CHECK(dk::view_tile_coordinates.x == 2 && dk::view_tile_coordinates.y == 0 &&
          dk::view_subtile_offset.x == 0 && dk::view_subtile_offset.y == 0);
    CHECK(dk::Tile_Id(dk::Tile_Get(0x002FFFFF)) == 0x002FFFFF);
    CHECK(dk::Tile_Init("") == 1);
    auto** textures = dk::tile_texture_pixmaps;
    std::uint8_t texture[576], tile_output[576]{};
    std::memset(texture, 47, sizeof texture);
    textures[17] = texture;
    dk::TILE_BITMAP bitmap{tile_output, {}, 24, 24};
    CHECK(dk::Tile_Pixmap(&bitmap, 0, 0x00041111U) == 4);
    CHECK(std::memcmp(tile_output, texture, sizeof texture) == 0);
    textures[17] = nullptr;
    dk::radar_components.red[47] = 2;
    dk::radar_components.green[47] = 3;
    dk::radar_components.blue[47] = 4;
    dk::rgb555_palette_indices[(2 * 32 + 3) * 32 + 4] = 91;
    dk::Tile_TextureMipmap(tile_output, texture, 2);
    CHECK(tile_output[0] == 91 && tile_output[35] == 91 && tile_output[36] == 47);
    std::uint8_t masks[4 * 576], mip_masks[4 * 144]{};
    std::memset(masks, 31, sizeof masks);
    dk::Tile_MaskMipmap(mip_masks, masks, 1);
    CHECK(mip_masks[0] == 15 && mip_masks[144] == 16 &&
          mip_masks[288] == 16 && mip_masks[432] == 16);

    dk::Id_Reset();
    CHECK(dk::Id_New() == 0);
    CHECK(dk::Id_Claim(-1) == -1);
    CHECK(dk::Id_New() == 1);
    CHECK(dk::Id_Claim(56) == 56);
    CHECK(dk::Id_New() == 57);
    CHECK(dk::Id_Claim(INT32_MAX) == INT32_MAX);
    CHECK(dk::Id_New() == INT32_MIN);

    CHECK(dk::Random_Rand(0) == 31U);
    CHECK(dk::Random_Rand(UINT32_MAX) == 0x000F1F6CU);
    dk::Random_SyncInit(0x12345678U);
    dk::Random_NonSyncInit(UINT32_MAX);
    CHECK(dk::Random_Sync(0) == 0);
    CHECK(dk::random_sync_seed() == 0x09233E19U);
    CHECK(dk::random_non_sync_seed() == UINT32_MAX);
    CHECK(dk::Random_NonSync(17) == 1U);
    CHECK(dk::random_non_sync_seed() == 0x000F1F6CU);
    CHECK(dk::random_sync_seed() == 0x09233E19U);

    const auto& crc_table = dk::original_data::crc32_table;
    for (std::uint32_t i = 0; i < 256; ++i) {
        auto crc = i << 24;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc << 1) ^ ((crc & 0x80000000U) != 0 ? 0x04C11DB7U : 0U);
        }
        CHECK(crc_table[i] == crc);
    }
    constexpr char digits[] = "123456789";
    constexpr char reverse[] = "987654321";
    CHECK(dk::CRC32_buff(digits, 9) == 0xFC891918U);
    CHECK(dk::CRC32_buff(nullptr, 0) == 0);
    CHECK(dk::CRC32_buff_rev(digits, 9) == dk::CRC32_buff(reverse, 9));
    CHECK(dk::CRC32_buff_cont(dk::CRC32_buff(digits, 4), digits + 4, 5) == 0xFC891918U);
    CHECK(dk::CRC32_strcmp("\x80", "z") == 1);
    CHECK(dk::CRC32_strcmp("a", "ab") == -1);
    CHECK(dk::CRC32_strcmp("one", "one") == 0);

    int sort_payload = 0;
    dk::SORTLIST_ENTRY entry{&sort_payload, 12.5};
    void* entries[]{&entry};
    dk::SORTLIST full{entries, 1, 1};
    CHECK(dk::Sortlist_Add_Data(&full, nullptr, 8.0) == -1);
    CHECK(dk::Sortlist_Return_Data_By_Number(&full, 0) == &sort_payload);

    dk::PRIQUEUE_ITEM items[5]{};
    dk::PRIQUEUE queue{0, 3, items};
    const dk::PRIQUEUE_ITEM low{10, 1, 1, 2}, high{30, 2, 2, 3}, medium{20, 3, 3, 4};
    dk::PRIQUEUE_ITEM popped{};
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 0);
    dk::Priqueue_Push(&queue, &high);
    dk::Priqueue_Push(&queue, &low);
    dk::Priqueue_Push(&queue, &medium);
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 1 && popped.value == low.value);
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 1 && popped.value == medium.value);
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 1 && popped.value == high.value);
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 0);
    dk::Priqueue_Push(&queue, &high);
    dk::Priqueue_Clear(&queue);
    CHECK(queue.count == 0 && queue.items[1].value == high.value);
    items[1] = high;
    items[2] = low;
    items[3] = low;
    items[3].value = 99;
    items[4] = high;
    queue.count = 4;
    CHECK(dk::Priqueue_Pop(&queue, &popped) == 1 && popped.value == high.value);
    CHECK(queue.items[1].value == low.value); // Equal children select the left child.
    auto changed = queue.items[1];
    changed.priority = 19;
    dk::Priqueue_ChangePri(&queue, &changed);
    CHECK(queue.items[1].priority == 19);

    int first = 1;
    int second = 2;
    dk::C_LINKED_LIST list{};
    dk::C_Linked_List_Init(&list);
    dk::C_LIST_CELL back{&second, nullptr, nullptr};
    dk::C_LIST_CELL front{&first, &back, nullptr};
    back.previous = &front;
    list.head = &front;
    list.tail = &back;
    list.count = 2;
    CHECK(dk::C_Linked_List_Return_Data_By_Number(&list, 1) == &second);
    CHECK(list.cached_cell == &back);
    CHECK(dk::C_Linked_List_Return_Data_By_Number(&list, 0) == &first);

    dk::GLL_NODE gll_back{nullptr, nullptr, &second};
    dk::GLL_NODE gll_front{&gll_back, nullptr, &first};
    gll_back.previous = &gll_front;
    dk::GLL gll{&gll_front, nullptr, &gll_back, 2, 0};
    dk::GLL_First(&gll);
    CHECK(dk::GLL_Get(&gll) == &first);
    dk::GLL_Next(&gll);
    CHECK(dk::GLL_Get(&gll) == &second);
    dk::GLL_Next(&gll);
    CHECK(gll.current == nullptr && gll.position == 3);
    dk::GLL_Prev(&gll);
    CHECK(dk::GLL_Get(&gll) == &second);

    struct PoolItem {
        dk::LL_LINK link;
        int value;
    };
    static_assert(offsetof(PoolItem, value) == sizeof(dk::LL_LINK));
    dk::LL_POOL pool{};
    dk::LL_LIST pooled{};
    CHECK(dk::ll_make_list(&pool, &pooled) == &pooled);
    PoolItem two{{}, 2};
    PoolItem one{{}, 1};
    PoolItem three{{}, 3};
    dk::ll_append_elem(&two.value, &pooled.elements);
    dk::ll_append_elem(&one.value, &pooled.elements);
    dk::ll_append_elem(&three.value, &pooled.elements);
    dk::ll_sort(&pooled, 1, &compare_list_payload);
    CHECK(pooled.elements.head == &one.link && pooled.elements.tail == &three.link);
    CHECK(dk::ll_first_elem(&pooled, pooled.elements.head) == &one.value);
    CHECK(dk::ll_get_bind(1, &one.value) == &two.value);
    CHECK(dk::ll_get_bind(1, &two.value) == &three.value);

    dk::MAPCELL cells[4][4]{};
    dk::MAPCELL* map[]{cells[0], cells[1], cells[2], cells[3]};
    int distance[4][4]{{0, 100, 200, 300}, {100, 141, 223, 316},
                       {200, 223, 282, 360}, {300, 316, 360, 424}};
    int* hyp_rows[]{distance[0], distance[1], distance[2], distance[3]};
    dk::map_rows() = map;
    dk::line_hyp_rows() = hyp_rows;
    dk::map_width() = 4;
    dk::map_height() = 4;
    cells[1][3].height_word = 0x8000U | (3U << 10U) | 6U;
    dk::terrain_altitude_levels = 2;
    dk::Terrain_SetAltitude(-1, 5, 9);
    CHECK(cells[1][3].height_word == (0x8000U | (9U << 10U) | 12U));
    const auto* altitude_tree = dk::terrain_altitude_tree;
    CHECK(altitude_tree[0] == 9 && altitude_tree[2] == 9 && altitude_tree[1] == 0);
    dk::Terrain_SetAltitude(3, 1, 4);
    CHECK(cells[1][3].height_word == (0x8000U | (4U << 10U) | 7U));
    CHECK(altitude_tree[2] == 9);
    dk::Terrain_Tighten();
    CHECK(altitude_tree[0] == 4 && altitude_tree[2] == 4);
    auto* elevations = dk::terrain_elevations.heights;
    elevations[4] = 4.0F;
    dk::VECTOR3 surface{};
    dk::Terrain_SurfacePosition(&surface, 2, 0, 0.75F, 0.5F);
    CHECK(surface.x == 2.75F && surface.y == 0.5F && surface.z == 1.0F);
    cells[1][3].tile_variants = 0xFE0FU;
    dk::Map_SetTileMaskVariation(3, 1, 3);
    dk::Map_SetTileTextureVariation(3, 1, 6);
    CHECK(cells[1][3].tile_variants == 0xFFBFU);
    CHECK(dk::Map_TileId(3, 1) == 0x00FB00FFU);
    CHECK(dk::Map_SeenTileId(3, 1) == 0U);
    auto* tile_palette = dk::shade_palette_storage;
    tile_palette[17] = 81;
    auto* row_steps = dk::phong_scratch.tile_row_steps;
    row_steps[0] = row_steps[1] = row_steps[2] = row_steps[3] = UINT32_MAX;
    std::uint8_t pixels[24 * 24];
    std::memset(pixels, 17, sizeof pixels);
    dk::Terrain_ShadeTile(0, 0, pixels);
    CHECK(pixels[0] == 81 && pixels[sizeof pixels - 1] == 81);
    CHECK(row_steps[0] == UINT32_MAX && row_steps[1] == UINT32_MAX &&
          row_steps[2] == UINT32_MAX && row_steps[3] == UINT32_MAX);
    alignas(256) std::uint8_t shade_fixture[80 * 256];
    auto& shade_palette = dk::active_shade_palette;
    auto* shade_offsets = dk::terrain_shade_offsets.data();
    shade_palette = shade_fixture;
    for (unsigned level = 0; level < 80; ++level) {
        for (unsigned color = 0; color < 256; ++color) {
            const auto palette_color = static_cast<std::uint8_t>(color * 3 + level * 5);
            shade_fixture[level * 256 + color] = palette_color;
            tile_palette[level * 256 + color] = palette_color;
        }
    }
    const auto shade_digest = [&](int x, int y) {
        for (unsigned i = 0; i < sizeof pixels; ++i) pixels[i] = static_cast<std::uint8_t>(i * 11 + 17);
        for (unsigned i = 0; i < 4; ++i) row_steps[i] = UINT32_MAX;
        dk::Terrain_ShadeTile(x, y, pixels);
        std::uint32_t hash = 2166136261U;
        for (const auto pixel : pixels) hash = (hash ^ pixel) * 16777619U;
        return hash;
    };
    // Digests from running pinned v1.4 at 0040A620 in x86 emulation with
    // this map and synthetic palette. Cover all 576 output bytes per case.
    shade_offsets[1] = 8 * 256;
    CHECK(shade_digest(0, 0) == 0x7E664C05U);
    CHECK(row_steps[0] == UINT32_MAX && row_steps[1] == UINT32_MAX &&
          row_steps[2] == UINT32_MAX && row_steps[3] == UINT32_MAX);
    for (unsigned i = 0; i < 8; ++i) shade_offsets[i] = 32 * 256;
    CHECK(shade_digest(1, 1) == 0x352034C5U);
    CHECK(row_steps[0] == UINT32_MAX && row_steps[1] == UINT32_MAX &&
          row_steps[2] == UINT32_MAX && row_steps[3] == UINT32_MAX);
    for (unsigned i = 0; i < 8; ++i) shade_offsets[i] = 0;
    shade_offsets[1] = 8 * 256;
    cells[2][1].shade_flags = 1U << 2U; // Shade index 6 in the southern tile.
    CHECK(shade_digest(1, 1) == 0x7611B3D1U);
    CHECK(row_steps[0] == 4 && row_steps[1] == 128 && row_steps[2] == 4 && row_steps[3] == 0);
    for (unsigned i = 0; i < 8; ++i) shade_offsets[i] = static_cast<int>(i * 0x800);
    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < 4; ++x) {
            std::uint32_t packed = 0;
            for (unsigned k = 0; k < 8; ++k) packed |= ((x * 5 + y * 3 + k) % 8) << (3 * k);
            cells[y][x].terrain_flags = static_cast<std::uint16_t>(packed);
            cells[y][x].shade_flags = static_cast<std::uint8_t>(packed >> 16U);
        }
    }
    CHECK(shade_digest(0, 3) == 0x9C74AF6EU);
    CHECK(row_steps[0] == 0xFFFFFDD8U && row_steps[1] == 0xFFFFFEACU &&
          row_steps[2] == 0xFFFFFF58U && row_steps[3] == 0xFFFFFFB4U);
    CHECK(shade_digest(3, 0) == 0xC60E4151U);
    CHECK(row_steps[0] == 0xFFFFFFF4U && row_steps[1] == 0x48U &&
          row_steps[2] == 0x54U && row_steps[3] == 0x54U);
    for (auto& row : cells) {
        for (auto& cell : row) {
            cell.terrain_flags = 0;
            cell.shade_flags = 0;
        }
    }
    for (unsigned i = 0; i < 8; ++i) shade_offsets[i] = 0;
    shade_palette = nullptr;
    dk::Map_SetEffects(3, 1, 31);
    dk::Map_SetTileTexture(3, 1, 0);
    CHECK(cells[1][0].effect_run == 8 && cells[1][3].effect_run == 1);
    dk::Map_SetTileTexture(3, 1, 1);
    CHECK(cells[1][0].effect_run == 0 && cells[1][3].effect_run == 0);
    cells[1][3] = {};
    CHECK(dk::Line_GetElement(2, 0, __FILE__, __LINE__) == &cells[0][2]);
    CHECK(dk::Line_GetHyps(2, 0, __FILE__, __LINE__) == 200);
    CHECK(dk::Line_Seen(0, 0, 1, 3, 0, 1) == 1);
    cells[0][2].height_word = 0x8002U;
    CHECK(dk::Line_Seen(0, 0, 1, 3, 0, 1) == 0);
    CHECK(dk::Line_Seen(0, 0, 1, 3, 0, 4) == 1);
    CHECK(dk::Line_Seen(0, 0, 1, 3, 1, 1) == 0); // X-major delays the minor step.
    CHECK(dk::Line_Seen(0, 0, 1, 1, 3, 1) == 1);
    cells[1][1].height_word = 2;
    CHECK(dk::Line_Seen(0, 0, 1, 1, 3, 1) == 0); // Y-major steps X on the first advance.

    dk::timer_cycles() = 100;
    std::uint32_t cycle_start = 80;
    CHECK(dk::Timer_GetCycles() == 100U);
    CHECK(dk::Timer_CyclesDone(&cycle_start, 21) == 0 && cycle_start == 80);
    CHECK(dk::Timer_CyclesDone(&cycle_start, 20) == 1 && cycle_start == 100);
    dk::timer_cycles() = 1;
    CHECK(dk::Timer_CyclesDoneNoReset(UINT32_MAX, 12) == 1);
    CHECK(dk::Timer_CyclesDoneNoReset(0, 2) == 0);
    const auto before_ticks = dk::Timer_get_ms() / 10;
    const auto game_ticks = dk::Timer_Get();
    CHECK(game_ticks >= static_cast<int>(before_ticks) && game_ticks <= static_cast<int>(dk::Timer_get_ms() / 10));
    int start_tick = 0;
    const auto set_tick = dk::Timer_Set(&start_tick);
    CHECK(start_tick == set_tick && set_tick >= game_ticks);
    CHECK(dk::Timer_TimeAgain(&start_tick, INT32_MAX) == 0 && start_tick == set_tick);
    --start_tick;
    CHECK(dk::Timer_TimeAgain(&start_tick, 1) == 1 && start_tick >= set_tick);
    std::uint32_t sampled = 0;
    const auto before_ms = dk::Timer_get_ms();
    CHECK(dk::Timer_time_lapsed_ms(UINT32_MAX, before_ms + 1, &sampled) == 1);
    CHECK(sampled >= before_ms && sampled <= dk::Timer_get_ms());
    dk::Timer_Wait(2);
    CHECK(dk::Timer_get_ms() - sampled > 2);

    CHECK(dk::Key_Init() == 0);
    dk::Key_Acquire();
    SDL_Event sdl_event{};
    sdl_event.type = SDL_EVENT_KEY_DOWN;
    sdl_event.key.scancode = SDL_SCANCODE_RCTRL;
    dk::Input_HandleSdlEvent(sdl_event);
    dk::DK_KEY_EVENT key{};
    CHECK(dk::Key_Pressed(0x9D) == 0x80);
    CHECK(dk::Key_GetBufferedKey(&key) && key.scan == 0x9D && key.modifiers == 4);
    sdl_event.key.repeat = true;
    dk::Input_HandleSdlEvent(sdl_event);
    CHECK(!dk::Key_PeekBufferedKey(&key));
    sdl_event.key.repeat = false;
    sdl_event.type = SDL_EVENT_KEY_UP;
    dk::Input_HandleSdlEvent(sdl_event);
    CHECK(!dk::Key_Pressed(0x9D) && !dk::Key_CustomKeyState());
    dk::Key_Done();

    dk::Mouse_Init();
    dk::Mouse_SetBounds(0, 0, 639, 479);
    CHECK(dk::Mouse_Acquire() == S_OK);
    sdl_event = {};
    sdl_event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    sdl_event.button.button = SDL_BUTTON_LEFT;
    sdl_event.button.timestamp = SDL_MS_TO_NS(10);
    dk::Input_HandleSdlEvent(sdl_event, 40, 50);
    dk::DK_MOUSE_EVENT mouse{};
    CHECK(dk::Mouse_GetBufferedEvent(&mouse) && mouse.flags == 2 && mouse.buttons == 1 &&
          mouse.x == 40 && mouse.y == 50 && mouse.time == 10);
    sdl_event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    dk::Input_HandleSdlEvent(sdl_event, 41, 50);
    CHECK(dk::Mouse_GetBufferedEvent(&mouse) && mouse.flags == 4 && mouse.buttons == 0);
    dk::Mouse_Done();

    const auto& cosines = dk::geom_cosines();
    CHECK(dk::Geom_Cos(0) == 1.0f);
    CHECK(dk::Geom_Cos(-1) == 1.0f);
    CHECK(dk::Geom_Cos(-16384) == cosines[1023]);
    CHECK(dk::Geom_Sin(-16384) == cosines[257]);
    float both = 1.0f;
    dk::Geom_SinCos(-16384, &both, &both);
    CHECK(both == cosines[257]);
    CHECK(dk::Geom_OrientationScale(0xFF0000, 1) == 0);
    CHECK(dk::Geom_OrientationScale(0x800000, 12) == 6);
    CHECK(dk::Geom_OrientationScale(0xFF0000, INT32_MAX) == 8388607);
    CHECK(dk::Geom_OrientationScale(0x800000, -1) == 0);
    const dk::VECTOR2 v{3.0f, 4.0f};
    CHECK(dk::Geom_VectorMagnitude(&v) == 5.0);
    const dk::VECTOR2 diagonal{3.0f, 3.0f};
    const auto root = dk::Geom_VectorMagnitude(&diagonal);
    const float reciprocal = static_cast<float>(1.0 / root);
    CHECK(std::bit_cast<std::uint32_t>(3.0f * reciprocal) == 0x3F3504F3U);
    const dk::VECTOR2 near_integer{8192.0f, 128.0f};
    const auto near_integer_root = dk::Geom_VectorMagnitude(&near_integer);
    CHECK(static_cast<float>(near_integer_root) == 8193.0f && static_cast<int>(near_integer_root) == 8192);
    const dk::VECTOR2 east{1.0f, 0.0f};
    const dk::VECTOR2 southeast{1.0f, 1.0f};
    const dk::VECTOR2 northeast{1.0f, -1.0f};
    CHECK(dk::Geom_VectorToAngle(&east) == 0);
    CHECK(dk::Geom_VectorToAngle(&southeast) == 0xE00001U);
    CHECK(dk::Geom_VectorToAngle(&northeast) == 0x1FFFFFU);
    const dk::VECTOR2 large{std::numeric_limits<float>::max(), 0.0f};
    CHECK(std::isfinite(dk::Geom_VectorMagnitude(&large)));

    const char real_tokens[2][0x50] = {{"1"}, {""}};
    const std::int32_t token_kinds[] = {3, 0};
    const std::int32_t integer_values[] = {0, 0};
    const double real_values[] = {0x1p63, 0.0};
    std::int32_t token_index = 0;
    std::int32_t integral = 0;
    std::int32_t integer = -1;
    std::int32_t expression_error = 0;
    std::feclearexcept(FE_ALL_EXCEPT);
    CHECK(dk::negation(nullptr, &token_index, 0, integer_values, real_values,
                       reinterpret_cast<const dk::ExpressionToken*>(real_tokens),
                       token_kinds, &integral, &integer, &expression_error) == 0x1p63);
    CHECK(integer == 0 && (std::fetestexcept(FE_INVALID) & FE_INVALID));
    std::feclearexcept(FE_ALL_EXCEPT);

    dk::PATH path{nullptr, nullptr, 123, 7, -8};
    CHECK(dk::Path_New(&path) == 0);
    CHECK(path.count == 0 && path.last_x == 7 && path.last_y == -8);
    int x = 17;
    int y = -19;
    CHECK(dk::Path_Pop(&path, &x, &y) == 0 && x == 17 && y == -19);
    CHECK(dk::Path_Peek(&path, &x, &y, 0) == 0 && x == 17 && y == -19);

    dk::map_width() = 64;
    dk::map_height() = 8;
    dk::PathBlock blocks[2]{};
    blocks[0].next = &blocks[1];
    auto& free_path_block = dk::path_free_head;
    auto& pooled_blocks = dk::path_pooled_blocks;
    free_path_block = &blocks[0];
    pooled_blocks = 2;
    for (int column = 1; column <= 33; ++column) CHECK(dk::Path_Push(&path, column, 2) == 1);
    CHECK(path.count == 33 && path.tail == &blocks[1] && !free_path_block && pooled_blocks == 0);
    CHECK(dk::Path_Peek(&path, &x, &y, 1) == 1 && x == 32 && y == 2);
    CHECK(dk::Path_PushOptimal(&path, 33, 3) == 1);
    CHECK(path.count == 33 && path.tail == &blocks[1] && !free_path_block && pooled_blocks == 0);
    CHECK(dk::Path_Peek(&path, &x, &y, 1) == 1 && x == 32 && y == 2);
    CHECK(dk::Path_PushOptimal(&path, 34, 3) == 1);
    CHECK(path.count == 34 && path.tail == &blocks[1] && pooled_blocks == 0);
    CHECK(dk::Path_Pop(&path, &x, &y) == 1 && x == 34 && y == 3 && path.count == 33);
    CHECK(dk::Path_Pop(&path, &x, &y) == 1 && x == 33 && y == 3 && path.count == 32);
    CHECK(path.tail == &blocks[0] && free_path_block == &blocks[1] && pooled_blocks == 1);
    CHECK(dk::Path_Push(&path, 33, 2) == 1 && path.tail == &blocks[1] && pooled_blocks == 0);
    dk::Path_Clear(&path);
    CHECK(path.count == 0 && !path.head && !path.tail && pooled_blocks == 2);
    free_path_block = nullptr;
    pooled_blocks = 0;

    dk::PATH_UNIT_QUEUE requests{};
    requests.append_index = 2;
    requests.read_index = 2;
    requests.count = 1000;
    requests.work = 42;
    dk::UNIT queued_unit_storage{};
    queued_unit_storage.id = 17;
    auto* const queued_unit = &queued_unit_storage;
    requests.entries[2] = {queued_unit, 17};
    CHECK(dk::PathsrchUnitQ_Full(&requests) == 1);
    CHECK(dk::PathsrchUnitQ_Contains(&requests, queued_unit) == 0);
    CHECK(dk::PathsrchUnitQ_Delete(&requests, queued_unit) == 0);
    dk::PathsrchUnitQ_Init(&requests);
    CHECK(dk::PathsrchUnitQ_Empty(&requests) == 1 && requests.work == 42);
    CHECK(dk::PathsrchUnitQ_Get(&requests) == nullptr);
    requests.read_index = 999;
    requests.append_index = 1;
    requests.count = 2;
    requests.entries[999] = {queued_unit, 17};
    requests.entries[0] = {queued_unit, 16};
    CHECK(dk::PathsrchUnitQ_Contains(&requests, queued_unit) == 1);
    CHECK(dk::PathsrchUnitQ_Delete(&requests, queued_unit) == 1);
    CHECK(requests.read_index == 999 && requests.append_index == 0 && requests.count == 1);
    CHECK(requests.entries[999].id == 16 && dk::PathsrchUnitQ_Contains(&requests, queued_unit) == 0);

    dk::PATH_CELL first_row[] = {{10, 12, 30, 1}, {11, 13, 10, 2}, {12, 14, 20, 4}};
    dk::PATH_CELL second_row[] = {{13, 15, 40, 8}, {14, 16, 50, 16}, {15, 17, 60, 32}};
    dk::PATH_CELL* path_rows[] = {first_row, second_row};
    std::uint8_t marks[] = {255, 7};
    dk::path_search_state.row_marks = marks;

    {
        dk::MAPCELL slope_cells[3]{};
        dk::MAPCELL* rows[]{nullptr, slope_cells};
        auto* const previous_rows = dk::map_rows();
        const int previous_width = dk::map_width();
        const int previous_height = dk::map_height();
        dk::map_rows() = rows;
        dk::map_width() = 3;
        dk::map_height() = 2;
        dk::UNIT_TYPE unit_type{};
        dk::UNIT unit{};
        unit.type = &unit_type;
        unit.category = 1;
        constexpr float inverse_speed = 12.5f;
        constexpr float terrain_inverse_speed = 3.25f;
        dk::inverse_speed_rows[15][100] = inverse_speed;
        dk::inverse_speed_rows[15][68] = terrain_inverse_speed;
        slope_cells[1].height_word = 15;
        CHECK(dk::Units_ComputeInverseRelativeSpeed(&unit, 0, 1, 1, 1) == inverse_speed);
        slope_cells[1].height_word = 16;
        CHECK(dk::Units_ComputeInverseRelativeSpeed(&unit, 0, 1, 1, 1) == inverse_speed);
        dk::EFFECT_TYPE mobility{};
        unit_type.movement_effects = &mobility;
        mobility.passable[16][0] = 68;
        slope_cells[1].height_word = 31;
        CHECK(dk::Units_ComputeInverseRelativeSpeed(&unit, 0, 1, 1, 1) == terrain_inverse_speed);
        mobility.passable[19][6] = 68;
        mobility.relative_speed[19][6] = 42;
        slope_cells[1].height_word = 31 | (30 << 5);
        CHECK(dk::Units_ComputeInverseRelativeSpeed(&unit, 0, 1, 1, 1) == terrain_inverse_speed);
        int passability{}, relative_speed{};
        dk::Units_GetTileEffects(&unit_type, 1, 1, &passability, &relative_speed);
        CHECK(passability == 68 && relative_speed == 42);
        dk::inverse_speed_rows[15][68] = 0.0f;
        dk::inverse_speed_rows[15][100] = 0.0f;
        dk::map_rows() = previous_rows;
        dk::map_width() = previous_width;
        dk::map_height() = previous_height;
    }

    dk::path_cell_rows() = path_rows;
    dk::map_width() = 3;
    dk::map_height() = 2;
    dk::Pathsrch_AdvanceRowMarks();
    CHECK(marks[0] == 1 && marks[1] == 8);
    CHECK(first_row[0].stamp == 0 && first_row[2].stamp == 0 && second_row[0].stamp == 13);
    CHECK(first_row[1].cost == 13 && first_row[1].score == 10 && first_row[1].flags == 2);
    CHECK(dk::Pathsrch_IsSearchReady() == 1);

    const dk::PATH_POINT origin{4, 6};
    const dk::PATH_POINT normal{3, -2};
    dk::path_trace_origin = origin;
    dk::path_trace_normal = normal;
    const dk::PATH_POINT on_line{6, 9};
    const dk::PATH_POINT positive{5, 6};
    const dk::PATH_POINT negative{4, 7};
    CHECK(dk::Pathsrch_DistanceBetween(&origin, &on_line) == 5);
    CHECK(dk::Pathsrch_SideOfTraceLine(&on_line) == 0);
    CHECK(dk::Pathsrch_SideOfTraceLine(&positive) == 1);
    CHECK(dk::Pathsrch_SideOfTraceLine(&negative) == -1);
    const dk::PATH_POINT signed_min{INT32_MIN, INT32_MIN};
    const dk::PATH_POINT zero{};
    CHECK(dk::Pathsrch_DistanceBetween(&signed_min, &zero) == 0);
    const dk::PATH_POINT overflow_normal{INT32_MAX, 0};
    const dk::PATH_POINT twice{2, 0};
    dk::path_trace_origin = zero;
    dk::path_trace_normal = overflow_normal;
    CHECK(dk::Pathsrch_SideOfTraceLine(&twice) == -1);

    dk::UNIT search_unit_storage{};
    auto* const search_unit = &search_unit_storage;
    search_unit->movement_order = 3;
    dk::path_current_unit() = search_unit;
    CHECK(dk::Pathsrch_IsQueued(search_unit) == 1);
    dk::Pathsrch_DeleteUnitFromQueue(search_unit);
    CHECK(dk::path_current_unit() == nullptr && dk::Pathsrch_IsQueued(search_unit) == 0);
    CHECK(search_unit->movement_order == 3);
    const dk::PATH_POINT same_search_point{1, 1};
    dk::path_search_state.start = same_search_point;
    dk::path_search_state.popped = same_search_point;
    dk::path_current_unit() = search_unit;
    CHECK(dk::Pathsrch_UnitsInTheWayOfFoundAStarPath() == 1);
    dk::path_current_unit() = nullptr;

    auto& search_work = dk::path_search_state.call_work;
    auto& search_quota = dk::path_search_state.remaining_budget;
    auto& search_budget = dk::path_search_state.base_budget;
    search_work = 42;
    search_budget = 100;
    dk::path_unit_queues()[0].work = 150;
    dk::Pathsrch_ProcessQueue();
    CHECK(search_work == 0 && dk::path_unit_queues()[0].work == 150);
    search_quota = 100;
    search_budget = 200;
    dk::Pathsrch_ProcessQueue();
    CHECK(search_work == 0 && dk::path_unit_queues()[0].work == 50 && !dk::path_current_unit());
    dk::path_unit_queues()[0].work = 0;

    dk::UNIT heuristic_unit{};
    dk::UNIT_TYPE definition{};
    dk::EFFECT_TYPE effect{};
    heuristic_unit.type = &definition;
    definition.movement_effects = &effect;
    effect.maximum_passable = 7;
    dk::inverse_speed_rows[0][7] = 10.0f;
    int distances[] = {0, 100, 250};
    int* distance_rows[] = {distances};
    dk::line_hyp_rows() = distance_rows;
    dk::map_height() = 1;
    CHECK(dk::Pathsrch_Heuristic(&heuristic_unit, 0, 0, 2, 0, 0) == 25);
    dk::STRATEGY_MAP ai_context{};
    dk::AI_TEAM team_context{};
    dk::AITargetCell weight_cell{};
    dk::AITargetCell* weights[] = {&weight_cell, &weight_cell, &weight_cell};
    dk::AITargetCell** weight_rows[] = {weights};
    const std::uint32_t divisor = 1;
    team_context.targets = weight_rows;
    ai_context.teams[0] = &team_context;
    ai_context.field_0x2C = divisor;
    dk::strategy_map() = &ai_context;
    dk::teams()[0].type = 2;
    weight_cell.death_differential = -0.0F; // Negative zero does not take the weighting branch.
    CHECK(dk::Pathsrch_Heuristic(&heuristic_unit, 0, 0, 2, 0, 0) == 25);
    weight_cell.death_differential = -2.0F;
    CHECK(dk::Pathsrch_Heuristic(&heuristic_unit, 0, 0, 2, 0, 0) == 50);
    distances[2] = 2;
    weight_cell.death_differential = -5.0F; // Rounding the base first gives 0, not 1.
    CHECK(dk::Pathsrch_Heuristic(&heuristic_unit, 0, 0, 2, 0, 0) == 0);
    distances[2] = 250;
    weight_cell.death_differential = -0x1p60F; // The weighted result exceeds int64_t.
    std::feclearexcept(FE_ALL_EXCEPT);
    CHECK(dk::Pathsrch_Heuristic(&heuristic_unit, 0, 0, 2, 0, 0) == 0);
    CHECK((std::fetestexcept(FE_INVALID) & FE_INVALID) != 0);
    std::feclearexcept(FE_ALL_EXCEPT);
    dk::strategy_map() = nullptr;

    std::uint32_t heap[] = {0xFFFFFFFFU, 0U, 0U, 0U};
    dk::PATH_FRONTIER frontier{0, 3, heap};
    CHECK(dk::PQ_Put(&frontier, 0) == 1);
    CHECK(dk::PQ_Put(&frontier, 1) == 1);
    CHECK(dk::PQ_Put(&frontier, 2) == 1);
    CHECK(frontier.count == 3 && heap[0] == 0xFFFFFFFFU && heap[1] == 1);
    CHECK(dk::PQ_Valid(&frontier, 1) == 1);
    first_row[1].score = 35;
    CHECK(dk::PQ_Valid(&frontier, 1) == 0);
    dk::PQ_ShiftDown(&frontier, 1);
    CHECK(frontier.count == 3 && heap[1] == 2 && dk::PQ_Valid(&frontier, 1) == 1);

    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    CHECK(elapsed.count() < 0.5);
    check_mission_definition_parsing();
    if (passed) std::printf("PASS native layouts and pilot math (%.3f s)\n", elapsed.count());
    return passed ? 0 : 1;
}
