#include "audio_backend.h"
#include "backbuf.h"
#include "build.h"
#include "display.h"
#include "dk_globals.h"
#include "fog.h"
#include "font.h"
#include "gameplay_layout.h"
#include "graph.h"
#include "graph_blit.h"
#include "igidisp.h"
#include "igievnt.h"
#include "igiinit.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "orders.h"
#include "ovl.h"
#include "packman.h"
#include "phaseeff.h"
#include "sdl_video_options.h"
#include "slist.h"
#include "sound.h"
#include "swave.h"
#include "video.h"
#include "vortex.h"

#include <Windows.h>

#pragma warning(push, 3)
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#pragma warning(pop)

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace {

using namespace dk;

#define REQUIRE(condition) do { \
    if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return false; } \
} while (false)

constexpr bool CheckLayout(int input_w, int input_h, int frame_w, int frame_h,
                           int center_dx, int right_dx, int bottom_dy, int popup_dy) {
    const auto layout = ComputeGameplayLayout(input_w, input_h);
    const auto rect = GameplayViewportRect(layout);
    return layout.frame_w == frame_w && layout.frame_h == frame_h &&
           layout.view_w == frame_w - 192 && layout.view_h == frame_h - 32 &&
           layout.top_bar_dx == center_dx && layout.right_dx == right_dx &&
           layout.bottom_dy == bottom_dy && layout.popup_dx == center_dx && layout.popup_dy == popup_dy &&
           rect.x == 0 && rect.y == 32 && rect.width == frame_w - 192 && rect.height == frame_h - 32;
}

static_assert(CheckLayout(640, 480, 640, 480, 0, 0, 0, 0));
static_assert(CheckLayout(1280, 720, 1280, 720, 320, 640, 240, 120));
static_assert(CheckLayout(1920, 1080, 1920, 1080, 640, 1280, 600, 300));
static_assert(CheckLayout(2560, 1440, 2560, 1440, 960, 1920, 960, 480));
static_assert(CheckLayout(320, 200, 640, 480, 0, 0, 0, 0));

constexpr bool CheckBuildLayout(int width, int height, int rows, int extra_h, int list_h, int bar_y) {
    const auto layout = ComputeGameplayLayout(width, height);
    return layout.build_extra_rows == rows && layout.build_extra_h == extra_h &&
           layout.build_list_h == list_h && layout.build_bar_y == bar_y;
}

static_assert(CheckBuildLayout(640, 480, 0, 0, 250, 314));
static_assert(CheckBuildLayout(1280, 720, 4, 200, 450, 514));
static_assert(CheckBuildLayout(1920, 1080, 12, 600, 850, 914));

bool CheckFontClip() {
    constexpr int width = 1280, height = 720, x = 1100, y = 620;
    constexpr std::uint8_t glyph_color = 7, mapped_color = 9;
    std::vector<std::uint8_t> pixels(width * height);
    TILE_BITMAP bitmap{};
    Graph_BmpCreate(&bitmap, width, height, pixels.data());
    alignas(256) std::array<std::uint8_t, 256> colors{};
    colors[glyph_color] = mapped_color;

    std::uint8_t latin_glyph[]{glyph_color, 0};
    std::uint8_t japanese_glyphs['A' + 1]{};
    japanese_glyphs['A'] = 0x80;
    g_latin_fonts = 1;
    Font_Init(16);
    const struct Teardown {
        ~Teardown() {
            Font_SetClip(0, 0, 640, 480);
            japanese_font_state = {};
            latin_fonts[0] = {};
            g_latin_fonts = 1;
            Font_Shutdown();
            g_latin_fonts = 0;
        }
    } teardown;

    auto& latin = latin_fonts[0];
    latin.pixels = latin_glyph;
    latin.width = 1;
    latin.height = 2;
    latin.widths['A'] = 1;
    latin.color = glyph_color;
    japanese_font_state.pixels = japanese_glyphs;
    japanese_font_state.pitch = japanese_font_state.height = 1;
    japanese_font_state.widths['A'] = 1;

    auto& pixel = pixels[y * width + x];
    for (const int latin_mode : {1, 0}) {
        g_latin_fonts = latin_mode;
        Font_SetClip(0, 0, width, height);
        Font_XPrint(x, y, "A", 0, 0, colors.data(), nullptr, &bitmap);
        REQUIRE(pixel == mapped_color);
        pixel = 0;
        Font_SetClip(0, 0, 640, 480);
        Font_XPrint(x, y, "A", 0, 0, colors.data(), nullptr, &bitmap);
        REQUIRE(pixel == 0);
    }
    return true;
}

bool CheckHudAnchors() {
    g_latin_fonts = 1;
    igi_minimap_width = 100;
    igi_minimap_height = 101;
    igi_shared.minimap_screen_x = 468;
    igi_shared.minimap_screen_y = 361;
    IGI_InitMLSupport();
    IGI_InitGlobalInfo();
    IGI_InitZone();
    IGI_InitDisplayInfo();
    IGI_InitEvent();
    const struct Teardown {
        ~Teardown() {
            SList_Destroy(igi_zones()[4].list);
            igi_zones()[4].list = nullptr;
            IGI_CloseEvent();
            IGI_CloseZone();
            IGI_FreeGlobalInfo();
            g_latin_fonts = 0;
        }
    } teardown;

    auto& jp_briefing = igi_zones()[4];
    jp_briefing.list = SList_Create(jp_briefing.left + 1, jp_briefing.top + 1,
                                   jp_briefing.right - 1, jp_briefing.bottom - 1, 0, 12, nullptr, nullptr);
    REQUIRE(jp_briefing.list);

    struct Rect { int left, top, right, bottom; };
    const auto bounds = [](const IGI_ZONE& zone) -> Rect {
        return {zone.left, zone.top, zone.right, zone.bottom};
    };
    std::array<Rect, 0x62> original{};
    for (int i = 1; i < 0x62; ++i) original[i] = bounds(igi_zones()[i]);
    const auto& edit = igi_zones()[8];
    const int text_x = edit.text.x, text_y = edit.text.y;
    const auto edit_handler = edit.handler;
    const auto edit_active = edit.active;
    auto& slider = igi_zones()[0x53].slider;
    slider.dragging = 1;
    const auto slider_value = slider.value;
    const auto slider_offset = slider.offset;

    struct Case { int width, height, center_x, right_x, bottom_y, popup_y, build_extra_h; };
    const Case cases[]{
        {640, 480, 0, 0, 0, 0, 0},
        {1280, 720, 320, 640, 240, 120, 200},
        {1366, 768, 363, 726, 288, 144, 250},
        {1920, 1080, 640, 1280, 600, 300, 600},
        {640, 480, 0, 0, 0, 0, 0},
    };
    for (const auto& test : cases) {
        IGI_ApplyLayout(ComputeGameplayLayout(test.width, test.height));
        for (int index = 1; index < 0x62; ++index) {
            auto expected = original[index];
            int dx = 0, dy = 0;
            if (index <= 0x16) {
                dx = test.center_x;
                dy = test.popup_y;
            } else if (index <= 0x1D) {
                dx = test.center_x;
            } else if (index == 0x25) {
                expected = {0, 32, test.width - 193, test.height - 1};
            } else {
                dx = test.right_x;
                if (index == 0x24 || index == 0x26 || index == 0x27) dy = test.bottom_y;
                if (index == 0x24) expected = {468, 361, 567, 461};
                if (index >= 0x28 && index <= 0x2B) dy = test.build_extra_h;
                if (index == 0x2C) expected = {448, 64, 639, 313 + test.build_extra_h};
            }
            const auto actual = bounds(igi_zones()[index]);
            REQUIRE(actual.left == expected.left + dx && actual.right == expected.right + dx);
            REQUIRE(actual.top == expected.top + dy && actual.bottom == expected.bottom + dy);
        }
        REQUIRE(igi_minimap_clip.x == 468 + test.right_x && igi_minimap_clip.y == 361 + test.bottom_y);
        REQUIRE(igi_minimap_clip.width == 100 && igi_minimap_clip.height == 101);
        REQUIRE(igi_shared.minimap_screen_x == igi_minimap_clip.x && igi_shared.minimap_screen_y == igi_minimap_clip.y);
        REQUIRE(edit.text.x == text_x + test.center_x && edit.text.y == text_y + test.popup_y);
        REQUIRE(edit.active == edit_active && edit.handler == edit_handler);
        REQUIRE(slider.dragging && slider.value == slider_value && slider.offset == slider_offset);
        const auto build = bounds(igi_zones()[0x2C]);
        for (const auto* list : igi_build_panel.lists) {
            REQUIRE(list->left == build.left && list->right == build.right);
            REQUIRE(list->top == build.top && list->bottom == build.bottom + 1);
        }
        const auto inset = [&](const SList* list, int index) {
            const auto zone = bounds(igi_zones()[index]);
            return list->left == zone.left + 1 && list->right == zone.right - 1 &&
                   list->top == zone.top + 1 && list->bottom == zone.bottom - 1;
        };
        REQUIRE(inset(igi_trail_panel.list, 0x42));
        REQUIRE(inset(igi_shared.saved_games, 0x09));
        REQUIRE(inset(igi_dialogs.mission_list, 0x12));
        REQUIRE(inset(jp_briefing.list, 0x04));
    }
    return true;
}

bool CheckHudFillers(TILE_BITMAP* bitmap) {
    const auto layout = ComputeGameplayLayout(bitmap->width, bitmap->height);
    const auto art_dir = (std::filesystem::path(__FILE__).parent_path().parent_path() /
                          "runtime/future-of-war/dark/graphics/INTFACE/IGI").make_preferred().string();
    REQUIRE(art_dir.size() < sizeof(tactics_save_state.interface_directory));
    REQUIRE(std::filesystem::is_directory(art_dir));
    std::strcpy(tactics_save_state.interface_directory, art_dir.c_str());
    IGI_LoadDefinedBitmaps();
    const struct Teardown {
        int mode;
        ~Teardown() {
            IGI_FreeDefinedBitmaps();
            tactics_save_state.interface_directory[0] = '\0';
            igi_shared.mfd_mode = mode;
        }
    } teardown{igi_shared.mfd_mode};

    constexpr std::uint8_t untouched = 0xA5;
    std::fill_n(bitmap->pixels, bitmap->width * bitmap->height, untouched);
    const auto pixel = [bitmap](int x, int y) { return bitmap->pixels[y * bitmap->width + x]; };
    // Put uncut reference art in the map area to compare with the HUD blits.
    IGI_PlaceGraphic(2, 0, 32);
    IGI_PlaceGraphic(7, 0, 64);
    IGI_PlaceGraphic(15, 192, 64);
    IGI_PlaceGraphic(4, 192, 92);

    const int button_start = layout.top_bar_dx + 6;
    const int button_end = layout.top_bar_dx + 441;
    const int minimap_y = 342 + layout.bottom_dy;
    const int build_end = 342 + layout.build_extra_h;
    const auto filler_matches = [&](int start_y) {
        for (int y = start_y; y < minimap_y; ++y) {
            for (int x = 0; x < 192; ++x) {
                if (pixel(layout.view_w + x, y) != pixel(x, 64 + 70 + (y - start_y) % 150)) return false;
            }
        }
        return true;
    };
    igi_shared.mfd_mode = 1;
    IGI_UpdateStaticScreenRegions();
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 6; ++x) REQUIRE(pixel(x, y) == pixel(x, 32 + y));
        for (int x = 6; x < button_start; ++x) REQUIRE(pixel(x, y) == pixel(3, 32 + y));
        for (int x = button_start; x < button_end; ++x) REQUIRE(pixel(x, y) == untouched);
        for (int x = button_end; x < layout.view_w - 7; ++x) REQUIRE(pixel(x, y) == pixel(147, 32 + y));
        for (int x = 0; x < 7; ++x) REQUIRE(pixel(layout.view_w - 7 + x, y) == pixel(147 + x, 32 + y));
    }
    REQUIRE(pixel(layout.view_w, build_end - 1) == untouched);
    REQUIRE(filler_matches(build_end));

    IGI_UpdateMfdBackground(1);
    REQUIRE(pixel(layout.view_w, 64) == 0 && pixel(layout.view_w + 191, layout.build_bar_y - 1) == 0);
    for (int y = 0; y < 28; ++y) {
        for (int x = 0; x < 192; ++x) {
            REQUIRE(pixel(layout.view_w + x, layout.build_bar_y + y) == pixel(192 + x, 64 + y));
        }
    }
    REQUIRE(filler_matches(build_end));

    igi_shared.mfd_mode = 6;
    IGI_UpdateMfdBackground(6);
    REQUIRE(filler_matches(342));
    for (int x = 0; x < 140; ++x) REQUIRE(pixel(layout.view_w + x, minimap_y) == pixel(192 + x, 92));
    return true;
}

bool CheckFogCheckerboard() {
    constexpr int width = 1001, height = 32;
    constexpr std::uint8_t visible = 9;
    std::vector<std::uint8_t> pixels(width * height + 1);
    std::vector<std::uint8_t> fog(width * height);
    for (int y = 0; y < height; ++y) {
        int run = y * width;
        for (int x = 0; x < width; x += 63)
            fog[run++] = static_cast<std::uint8_t>(0x40 | (std::min)(63, width - x));
    }

    for (const int offset : {0, 1}) {
        TILE_BITMAP bitmap{};
        Graph_BmpCreate(&bitmap, width, height, pixels.data() + offset);
        const GRAPH_CLIP_RECT clips[]{{0, 0, width, height}, {3, 5, width - 7, height - 8}};
        for (const auto& clip : clips) {
            std::fill(pixels.begin(), pixels.end(), visible);
            Graph_BmpFogBuffer(&bitmap, &clip, nullptr, 0, 0, width, height, fog.data());
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const bool inside = x >= clip.x && x < clip.x + clip.width &&
                                        y >= clip.y && y < clip.y + clip.height;
                    REQUIRE(bitmap.pixels[y * width + x] == (inside && ((x + y) & 1) ? 0 : visible));
                }
            }
        }
    }
    return true;
}

bool CheckRleFogCheckerboard() {
    // Two rows at screen x=1, y=0, with a transparent pixel before each stipple run.
    constexpr std::uint16_t runs[]{1, 0x4003, 0xC000, 1, 0x4003, 0xC000, 0xC000};
    alignas(2) std::uint8_t pixels[10]{};
    std::fill_n(pixels, 10, std::uint8_t{9});
    graph_bmprlefog(pixels + 1, 1, 1, runs);
    constexpr std::uint8_t expected[]{9, 9, 0, 9, 0, 9, 9, 9, 0, 9};
    REQUIRE(std::equal(std::begin(pixels), std::end(pixels), std::begin(expected)));
    return true;
}

bool CheckDirtyGrid(int width, int height, int columns, int rows) {
    const auto count = static_cast<std::size_t>(columns) * rows;
    std::vector<std::uint8_t> guarded(count + 2, 0xA5);
    GRAPH_DIRTY_GRID grid{};
    const struct Teardown {
        GRAPH_DIRTY_GRID* grid;
        ~Teardown() { Graph_DirtyGridDispose(grid); }
    } teardown{&grid};

    REQUIRE(Graph_DirtyGridCreate(&grid, width, height, guarded.data() + 1));
    REQUIRE(grid.borrowed && grid.columns == columns && grid.rows == rows);
    REQUIRE(std::all_of(guarded.begin() + 1, guarded.end() - 1, [](auto cell) { return cell == 2; }));

    Graph_DirtyGridFill(&grid, width - 1, height - 1, 1, 1, 1);
    REQUIRE(grid.cells[count - 1] == 1 && grid.cells[count - 2] == 2);
    Graph_DirtyGridFill(&grid, width - 1, height - 1, 64, 64, 3);
    Graph_DirtyGridFill(&grid, -16, -16, 17, 17, 4);
    Graph_DirtyGridFill(&grid, -16, -16, 16, 16, 5);
    Graph_DirtyGridFill(&grid, columns * 16, rows * 16, 16, 16, 5);
    REQUIRE(grid.cells[0] == 4 && grid.cells[count - 1] == 3);
    REQUIRE(std::all_of(guarded.begin() + 2, guarded.end() - 2, [](auto cell) { return cell == 2; }));
    REQUIRE(guarded.front() == 0xA5 && guarded.back() == 0xA5);

    REQUIRE(Graph_DirtyGridResize(&grid, width, height));
    REQUIRE(!grid.borrowed && grid.columns == columns && grid.rows == rows);
    REQUIRE(std::all_of(grid.cells, grid.cells + count, [](auto cell) { return cell == 2; }));
    REQUIRE(guarded[1] == 4 && guarded[count] == 3);
    Graph_DirtyGridFill(&grid, width - 1, height - 1, 64, 64, 4);
    REQUIRE(grid.cells[count - 1] == 4 && grid.cells[count - 2] == 2);
    REQUIRE(Graph_DirtyGridResize(&grid, 640, 480));
    REQUIRE(grid.columns == 40 && grid.rows == 30 && grid.cells[1199] == 2);
    return true;
}

bool CheckTerrainRing() {
    const struct Teardown {
        ~Teardown() {
            map_width() = map_height() = 0;
            Map_ScrollTo(0, 0);
            Map_SetViewportSize(448, 448);
            Display_ShutdownTerrainBuffer();
        }
    } teardown;

    Display_InitTerrainBuffer();
    REQUIRE(map_terrain_buffer.pixels && map_terrain_buffer.width == 480 && map_terrain_buffer.height == 480);
    auto* const initial_pixels = map_terrain_buffer.pixels;
    Display_ResizeTerrainBuffer(1, 1);
    REQUIRE(map_terrain_buffer.pixels == initial_pixels);

    const auto layout = ComputeGameplayLayout(1920, 1080);
    map_width() = 32;
    map_height() = 64;
    Map_ScrollTo(500, 500);
    REQUIRE(view_pixel_origin.x == 320 && view_pixel_origin.y == 500);

    Map_SetViewportSize(layout.view_w, layout.view_h);
    REQUIRE(Map_ViewPixelXSize() == 1728 && Map_ViewPixelYSize() == 1048);
    REQUIRE(map_terrain_buffer.pixels);
    REQUIRE(map_terrain_buffer.width == ((1728 + 23) / 24 + 1) * 24);
    REQUIRE(map_terrain_buffer.height == ((1048 + 23) / 24 + 1) * 24);
    REQUIRE(view_pixel_origin.x == 0 && view_pixel_origin.y == 488);

    Map_ScrollTo(500, 500);
    REQUIRE(view_pixel_origin.x == 0 && view_pixel_origin.y == 488);
    Map_ScrollBy(50, -20);
    REQUIRE(view_pixel_origin.x == 0 && view_pixel_origin.y == 468);
    Map_JumpScroll(-100, 800);
    REQUIRE(view_pixel_origin.x == 0 && view_pixel_origin.y == 488);
    map_width() = 128;
    map_height() = 32;
    Map_JumpScroll(2000, 500);
    REQUIRE(view_pixel_origin.x == 1344 && view_pixel_origin.y == 0);

    Map_SetViewportSize(448, 448);
    REQUIRE(Map_ViewPixelXSize() == 448 && Map_ViewPixelYSize() == 448);
    REQUIRE(map_terrain_buffer.pixels && map_terrain_buffer.width == 480 && map_terrain_buffer.height == 480);
    Map_JumpScroll(0, 500);
    REQUIRE(view_pixel_origin.x == 0 && view_pixel_origin.y == 320);
    return true;
}

bool CheckEntityVisibility() {
    REQUIRE(Map_ViewPixelXSize() == 1728 && Map_ViewPixelYSize() == 1048);
    const int left = view_tile_coordinates.x, top = view_tile_coordinates.y;
    const int right = left + Map_ViewTileXSize(), bottom = top + Map_ViewTileYSize();
    REQUIRE(right > left + 19 && bottom > top + 19);

    UNIT unit{};
    BUILDING_TYPE type{};
    type.placement = (1U << 16) | (1U << 20);
    BUILDING building{};
    building.type = &type;
    const auto place = [&](int x, int y) {
        unit.tile_x = building.tile_x = static_cast<std::uint16_t>(x);
        unit.tile_y = building.tile_y = static_cast<std::uint16_t>(y);
    };
    place(right, bottom);
    REQUIRE(IGI_UnitOnScreen(&unit) && Build_OnScreen(&building));
    place(right + 1, bottom);
    REQUIRE(!IGI_UnitOnScreen(&unit) && !Build_OnScreen(&building));
    place(right, bottom + 1);
    REQUIRE(!IGI_UnitOnScreen(&unit) && !Build_OnScreen(&building));
    unit.movement_words[5] = right;
    unit.movement_words[6] = bottom;
    REQUIRE(IGI_UnitOnScreen(&unit));

    Mapgrid_Init();
    const struct Teardown {
        ~Teardown() { Mapgrid_Done(); }
    } teardown;
    DISPLAY_ELEMENT element{};
    OVERLAY overlay{};
    overlay.type = -1;
    overlay.element = &element;
    overlay.frame = 2;
    element.x = overlay.x = view_pixel_origin.x + 600;
    element.y = overlay.y = view_pixel_origin.y + 600;
    overlay.x_extent = overlay.y_extent = 24;
    Mapgrid_PutOverlay(&overlay);
    Ovl_ProcessOverlaysOnScreen();
    Mapgrid_RemoveOverlay(&overlay);
    REQUIRE(element.flags != 0);
    return true;
}

bool CheckDistortions(TILE_BITMAP* bitmap, const std::filesystem::path& graphics) {
    auto& media = tactics_save_state.media_directory;
    REQUIRE(graphics.string().size() < sizeof(media));
    std::strcpy(media, graphics.string().c_str());
    PhaseEff_Init();
    Swaves_Init();
    VORTEX_Init();
    const struct Teardown {
        ~Teardown() {
            PhaseEff_Shutdown();
            Swaves_ClearArchiveState();
            Swaves_Shutdown();
            VORTEX_Done();
            active_vortices = nullptr;
            projectile_head() = nullptr;
            tactics_save_state.media_directory[0] = '\0';
        }
    } teardown;

    constexpr int screen_x = 600, screen_y = 600;
    const int world_x = view_pixel_origin.x + screen_x;
    const int world_y = view_pixel_origin.y + screen_y - 32;
    UNIT unit{};
    UNIT_TYPE type{};
    unit.type = &type;
    unit.team = static_cast<std::uint8_t>(g_viewing_team);
    unit.tile_x = world_x / 24;
    unit.tile_y = world_y / 24;
    PhaseEff_Add(&unit);

    PROJECTILE projectile{};
    projectile.id = 1;
    projectile_head() = &projectile;
    const int wave_x = (world_x + 12) / 24;
    const int wave_y = (world_y + 12) / 24;
    low_fog_grids[g_viewing_team][wave_y][wave_x] = 0xFFFF;
    ShockWaveSaveState wave;
    wave.waves.push_back({1, 0.0, 10, 0, 0, 0, 0, 0, 0, 1,
        {{static_cast<unsigned>(world_x) << 8, static_cast<unsigned>(world_y) << 8, 0, 0}}});
    REQUIRE(Swaves_ApplyArchive(wave));

    VortexSaveState vortex;
    vortex.position = 1;
    vortex.entries.push_back({1, world_x - 128, world_y - 128, 10, 0.0f, 0.5f, 0.0f, 0.5f});
    REQUIRE(VORTEX_ApplyArchive(vortex));

    REQUIRE(bitmap->width != 640);
    std::fill_n(shade_palette_storage, shade_palette_bytes, 0x5A);
    const auto check = [&](void (*draw)(), int left, int top, int right, int bottom) {
        constexpr std::uint8_t background = 0xA5;
        std::fill_n(bitmap->pixels, bitmap->width * bitmap->height, background);
        draw();
        int changed_rows = 0;
        for (int y = 0; y < bitmap->height; ++y) {
            bool changed = false;
            for (int x = 0; x < bitmap->width; ++x) {
                if (bitmap->pixels[y * bitmap->width + x] == background) continue;
                REQUIRE(x >= left && x < right && y >= top && y < bottom);
                REQUIRE(bitmap->pixels[y * bitmap->width + x] == 0x5A);
                changed = true;
            }
            changed_rows += changed;
        }
        REQUIRE(changed_rows >= 2);
        return true;
    };
    const int phase_x = unit.tile_x * 24 - view_pixel_origin.x;
    const int phase_y = unit.tile_y * 24 - view_pixel_origin.y + 32;
    return check(PhaseEff_Draw, phase_x - 32, phase_y - 32, phase_x + 32, phase_y + 32) &&
           check(Swaves_Draw, screen_x - 16, screen_y - 16, screen_x + 16, screen_y + 16) &&
           check(VORTEX_UpdateDisplay, screen_x - 65, screen_y - 65, screen_x + 65, screen_y + 65);
}

bool CheckPositionalAudio(const std::filesystem::path& sound_dir) {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(PackMan_Init());
    const auto saved_settings = tactics_settings;
    const struct Teardown {
        decltype(tactics_settings) settings;
        ~Teardown() {
            Sound_Close();
            PackMan_Done();
            tactics_settings = settings;
        }
    } teardown{saved_settings};
    int sound_class{}, expansion_class{};
    REQUIRE(PackMan_RegisterClass("sounds", &sound_class));
    REQUIRE(PackMan_RegisterClass("soundsEx", &expansion_class));
    REQUIRE(PackMan_AddPackFile(sound_dir.string().c_str(), "SOUNDS.FTG", &sound_class));
    REQUIRE(Sound_Init(1, 0) && Sound_DigitalOn());
    Sound_SetPackClass(&sound_class, &expansion_class);
    Sound_SetDigitalVolume(127);
    SOUND_EFFECT effect{};
    Sound_InitEffect(&effect, "gxclkoc0.wav", 127);
    Sound_SetEffectLooping(&effect, 0);
    tactics_settings.sound_effect_radius = 40;
    tactics_settings.scroll_inverted = 1;
    Map_ScrollTo(0, 0);

    std::atomic<std::uint32_t> peaks{};
    REQUIRE(dk::audio::set_output_observer([](void* context, const float* pcm, int samples, int channels) {
        auto& output = *static_cast<std::atomic<std::uint32_t>*>(context);
        if (channels < 2) return;
        int left = 0, right = 0;
        for (int i = 0; i + 1 < samples; i += channels) {
            left = std::max(left, static_cast<int>(std::min(std::abs(pcm[i]), 1.0f) * 32767.0f));
            right = std::max(right, static_cast<int>(std::min(std::abs(pcm[i + 1]), 1.0f) * 32767.0f));
        }
        if (left || right) output.store((static_cast<std::uint32_t>(left) << 16) | static_cast<std::uint32_t>(right));
    }, &peaks));
    const struct Unregister {
        ~Unregister() { dk::audio::set_output_observer(nullptr, nullptr); }
    } unregister;

    const auto play = [&](int x, int y, int pan_direction) {
        auto& fog = low_fog_grids[g_viewing_team][y][x];
        fog = 0x8000;
        REQUIRE(IGI_PlayEffectAtLocation(&effect, x, y, -1) == 0 && !dk::audio::any_voice_playing());
        fog = 0xFFFF;
        peaks = 0;
        SDL_Delay(210); // The same sample is rate-limited to one start per 200 ms.
        REQUIRE(IGI_PlayEffectAtLocation(&effect, x, y, -1) == 1 && dk::audio::any_voice_playing());
        for (int i = 0; i < 50 && !peaks.load(); ++i) SDL_Delay(10);
        const auto mixed = peaks.load();
        const int left = static_cast<int>(mixed >> 16);
        const int right = static_cast<int>(mixed & 0xFFFF);
        Sound_StopAllVoices();
        fog = 0x8000;
        REQUIRE(right > 0 && (pan_direction == 0 ? left == right : (right - left) * pan_direction > 0));
        return true;
    };
    for (const auto& layout : {ComputeGameplayLayout(1920, 1080), ComputeGameplayLayout(880, 1720)}) {
        Map_SetViewportSize(layout.view_w, layout.view_h);
        Map_MakeMapView(0, 0, 0);
        REQUIRE(play((layout.view_w - 1) / 24, (layout.view_h - 1) / 24, 1));
        REQUIRE(play(Map_ViewTileXSize() / 2, Map_ViewTileYSize() / 2, 0));
    }
    Map_SetViewportSize(448, 448);
    REQUIRE(play(10, 10, -1)); // Stock pan at the legacy listener tile is 63, not 64.
    tactics_settings.sound_effect_radius = 3;
    auto& stock_edge = low_fog_grids[g_viewing_team][18][18];
    stock_edge = 0xFFFF;
    REQUIRE(IGI_PlayEffectAtLocation(&effect, 18, 18, -1) == 0 && !dk::audio::any_voice_playing());
    return true;
}

bool CheckWorldRendering(TILE_BITMAP* bitmap, bool small_map, bool check_entities = false) {
    std::uint8_t texture[24 * 24];
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x) texture[y * 24 + x] = static_cast<std::uint8_t>(1 + x + 3 * y);
    }
    const struct Teardown {
        ~Teardown() {
            Fog_Done();
            fog_shroud_enabled = fog_visibility_enabled = 0;
            Line_Closedown();
            tile_texture_pixmaps[1] = nullptr;
            map_width() = map_height() = 0;
            Map_ScrollTo(0, 0);
            igi_viewport = {0, 32, 448, 448};
            Map_SetViewportSize(448, 448);
            Display_ShutdownTerrainBuffer();
        }
    } teardown;

    const auto layout = ComputeGameplayLayout(bitmap->width, bitmap->height);
    const int cache_cols = (layout.view_w + 23) / 24 + 1;
    const int cache_rows = (layout.view_h + 23) / 24 + 1;
    map_width() = small_map ? 10 : cache_cols * 3;
    map_height() = small_map ? 12 : cache_rows * 3;
    Line_Init();
    tile_texture_pixmaps[1] = texture;
    for (std::size_t i = 0; i < shade_palette_bytes; ++i) {
        shade_palette_storage[i] = static_cast<std::uint8_t>(i);
    }
    for (int y = 0; y < map_height(); ++y) {
        for (int x = 0; x < map_width(); ++x) {
            auto* cell = Line_GetElement(x, y, __FILE__, __LINE__);
            cell->tile_variants = cell->seen_tile_variants = 1;
        }
    }
    const auto fog_file = std::filesystem::path(__FILE__).parent_path().parent_path() /
                          "runtime/future-of-war/dark/graphics/FOGTILE.FOG";
    REQUIRE(std::filesystem::is_regular_file(fog_file));
    Fog_Init(3, fog_file.string().c_str(), 1, 1);
    igi_viewport = GameplayViewportRect(layout);
    Map_SetViewportSize(layout.view_w, layout.view_h);
    Map_JumpScroll((cache_cols - 1) * 24 + 7, (cache_rows - 1) * 24 + 13);
    const int draw_w = std::min(layout.view_w, map_width() * 24);
    const int draw_h = std::min(layout.view_h, map_height() * 24);
    std::fill_n(bitmap->pixels, bitmap->width * bitmap->height, 0xA5);
    for (int frame = 0; frame < 10 && !Map_ReadyToDraw(); ++frame) Map_DisplayMapView();
    REQUIRE(Map_ReadyToDraw());
    if (check_entities) REQUIRE(CheckEntityVisibility());
    const auto pixel = [bitmap](int x, int y) { return bitmap->pixels[(32 + y) * bitmap->width + x]; };
    for (int y = 0; y < layout.view_h; ++y) {
        for (int x = 0; x < layout.view_w; ++x) {
            const int tx = (x + view_pixel_origin.x) % 24;
            const int ty = (y + view_pixel_origin.y) % 24;
            REQUIRE(pixel(x, y) == (x < draw_w && y < draw_h ? texture[ty * 24 + tx] : 0));
        }
    }
    REQUIRE(pixel(layout.view_w, 0) == 0xA5);
    Fog_Display(0);
    for (int y = 0; y < layout.view_h; ++y) {
        REQUIRE(std::all_of(&bitmap->pixels[(32 + y) * bitmap->width],
                            &bitmap->pixels[(32 + y) * bitmap->width + layout.view_w],
                            [](auto value) { return value == 0; }));
    }
    REQUIRE(pixel(layout.view_w, 0) == 0xA5);
    if (check_entities) {
        REQUIRE(CheckDistortions(bitmap, fog_file.parent_path()));
        REQUIRE(CheckPositionalAudio(fog_file.parent_path().parent_path() / "sndfx"));
    }
    return true;
}

bool CheckBuildingExitPoint(TILE_BITMAP* bitmap) {
    constexpr int exit_zone_index = 0x61;
    const struct Teardown {
        BUILDING* selected = igi_shared.building;
        BUILD_ID selection_id = g_selected_building;
        BUILDING* head = building_head();
        decltype(igi_input) input = igi_input;
        int mode = g_igi_action_mode;
        int width = map_width(), height = map_height();
        decltype(view_tile_coordinates) tile_origin = view_tile_coordinates;
        decltype(view_pixel_origin) pixel_origin = view_pixel_origin;
        const GRAPH_CLIP_RECT* clip = map_clip_rectangle;
        decltype(fog_shroud_enabled) shroud = fog_shroud_enabled;
        decltype(fog_visibility_enabled) fog = fog_visibility_enabled;
        bool show_exit_point = IGI_ShowBuildingExitPoint();
        IGI_ZONE exit_zone = igi_zones()[exit_zone_index];
        ~Teardown() {
            igi_shared.building = selected;
            g_selected_building = selection_id;
            building_head() = head;
            igi_input = input;
            g_igi_action_mode = mode;
            map_width() = width;
            map_height() = height;
            view_tile_coordinates = tile_origin;
            view_pixel_origin = pixel_origin;
            map_clip_rectangle = clip;
            fog_shroud_enabled = shroud;
            fog_visibility_enabled = fog;
            IGI_SetShowBuildingExitPoint(show_exit_point);
            igi_zones()[exit_zone_index] = exit_zone;
        }
    } teardown;
    REQUIRE(IGI_ShowBuildingExitPoint());

    BUILDING_TYPE type{};
    BUILDING building{};
    building.type = &type;
    building.id = 1;
    building.team = g_viewing_team;
    igi_shared.building = &building;
    g_igi_action_mode = 0;
    const auto action = [](UNIT* target = nullptr, BUILDING* hovered = nullptr) {
        return IGI_GetEventAction(target, hovered, nullptr, 12, 4, 0);
    };
    for (const auto flags : {0x40U, 0x08U, 0x10U, 0x80U}) {
        type.flags = flags;
        REQUIRE(action() == 0x26);
    }

    UNIT_TYPE unit_type{};
    UNIT unit{};
    unit.type = &unit_type;
    unit.id = 2;
    unit.team = static_cast<std::uint8_t>(g_viewing_team);
    unit.visibility[g_viewing_team] = 1;
    auto other = building;
    other.id = 3;
    REQUIRE(action(&unit) == 0x1A && action(nullptr, &other) == 0x25);
    REQUIRE(action(nullptr, &building) == 0x25);
    g_igi_action_mode = 14;
    REQUIRE(action(&unit) == 0x26 && action(nullptr, &other) == 0x26);
    g_igi_action_mode = 0;

    type.flags = 0x240; // Even if eligible for exit placement, a loaded Rift Creator takes priority.
    building.held_units.count = 1;
    REQUIRE(action() == 0x20);
    building.held_units.count = 0;

    // The building is off-screen. Its bay offsets (-1, -1) align the line with the rally tile.
    map_width() = 48;
    map_height() = 32;
    view_tile_coordinates = {10, 0};
    view_pixel_origin = {240, 0};
    GRAPH_CLIP_RECT clip{2, 32, 74, 200};
    map_clip_rectangle = &clip;
    fog_shroud_enabled = fog_visibility_enabled = 0;
    building.tile_x = 2;
    building.tile_y = 5;
    building.rally = {12, 4};
    building.exit = {11, 4};
    type.bay = 0xFF;

    const auto render = [bitmap] {
        std::fill_n(bitmap->pixels, bitmap->width * bitmap->height, 7);
        IGI_DisplayMainViewDetail();
    };
    const auto pixel = [bitmap](int x, int y) { return bitmap->pixels[y * bitmap->width + x]; };
    const auto unmarked = [bitmap] {
        return std::all_of(bitmap->pixels, bitmap->pixels + bitmap->width * bitmap->height,
                           [](auto value) { return value == 7; });
    };
    const int ry = 32 + 4 * 24 + 12;

    type.flags = 0x40;
    render();
    REQUIRE(pixel(1, ry) == 7);
    for (int x = 2; x < 54; ++x) REQUIRE(pixel(x, ry) == ((x + 204) % 9 < 3 ? 93 : 7));
    REQUIRE(pixel(54, ry - 6) == 0 && pixel(65, ry + 5) == 0 && pixel(66, ry + 5) == 7);
    REQUIRE(pixel(55, ry - 5) == 138 && pixel(64, ry + 4) == 138 && pixel(60, ry) == 138);
    REQUIRE(pixel(36, ry - 5) == 7 && pixel(69, ry - 5) == 7);
    clip.width = 61;
    render();
    REQUIRE(pixel(62, ry) == 138 && pixel(63, ry) == 7);
    clip.width = 74;

    // From the right, the next dash would start just outside the box without the cutoff.
    building.tile_x = 38;
    render();
    REQUIRE(pixel(65, ry) == 0 && pixel(66, ry) == 7 && pixel(73, ry) == 93);
    building.tile_x = 2;

    auto& exit_zone = igi_zones()[exit_zone_index];
    exit_zone = {};
    exit_zone.active = 1;
    exit_zone.handler = &IGI_ZHandlerSPEXIT;
    IGI_ZHandlerSPEXIT(1);
    REQUIRE(exit_zone.available == 1 && exit_zone.value == 1);
    IGI_SimulateMouseEvent(exit_zone_index, 0x200, 0);
    REQUIRE(!IGI_ShowBuildingExitPoint() && exit_zone.value == 0 && g_igi_action_mode == 0);
    render();
    REQUIRE(unmarked() && action() == 0x26);

    REQUIRE(Orders_Init());
    const struct CloseOrders {
        ~CloseOrders() { Orders_Close(); }
    } close_orders;
    building_head() = &building;
    igi_input = {};
    igi_input.click_tile_x = 11;
    igi_input.click_tile_y = 5;
    IGI_ProcessMainViewLeftClick();
    REQUIRE(igi_shared.building == &building && g_primary_orders.count == 1);
    auto* order = g_primary_orders.head;
    REQUIRE(order && order->type == 0x28);
    Orders_InterpretSetBldDest(order);
    REQUIRE(building.rally.x == 11 && building.rally.y == 5 && building.exit.x == 11 && building.exit.y == 5);
    render();
    REQUIRE(unmarked());

    igi_shared.building = nullptr;
    IGI_SimulateMouseEvent(exit_zone_index, 0x200, 0);
    REQUIRE(IGI_ShowBuildingExitPoint() && exit_zone.available == 1 && exit_zone.value == 1);
    igi_shared.building = &building;
    render();
    REQUIRE(pixel(36, ry + 24) == 138 && pixel(60, ry) == 7);

    building.exit = {11, 4};
    for (const auto flags : {0x08U, 0x10U, 0x80U}) {
        type.flags = flags;
        render();
        REQUIRE(pixel(36, ry) == 138 && pixel(36, ry + 24) == 7);
    }
    building.team = (g_viewing_team + 1) % 8;
    render();
    REQUIRE(unmarked() && action() == 0);
    building.team = g_viewing_team;
    type.flags = 0;
    render();
    REQUIRE(unmarked() && action() == 0);
    type.flags = 0x80;
    for (const auto exit : {BUILDING::Destination{-1, 4}, BUILDING::Destination{11, map_height()}}) {
        building.exit = exit;
        render();
        REQUIRE(unmarked());
    }
    building.exit = {11, 4};
    IGI_RightClickDeselect();
    render();
    REQUIRE(!igi_shared.building && unmarked());
    return true;
}

bool CheckLiveResize(HWND hwnd, SDL_Window* window, TILE_BITMAP* bitmap) {
    // Leave a fallback resize queued to check that the live resize supersedes it.
    SDL_SetWindowSize(window, 853, 571);
    REQUIRE(Video_PumpEvents(false, nullptr));
    int dw{}, dh{};
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(bitmap->width != dw || bitmap->height != dh);

    static HWND resize_window{};
    static int calls{};
    static bool presented{};
    resize_window = hwnd;
    calls = 0;
    presented = false;
    const struct Teardown {
        ~Teardown() { Video_SetLiveResizeCallback(nullptr); }
    } teardown;
    Video_SetLiveResizeCallback([](int w, int h) {
        if (++calls != 1) return;
        // A nested WM_SIZE before allocation must not re-enter the callback.
        SendMessageW(resize_window, WM_SIZE, SIZE_RESTORED, MAKELPARAM(w, h));
        if (!Video_ResizeFrame(w, h)) return;
        Backbuf_SyncToVideo();
        presented = Video_BlitOffScreen() == 0 && Video_FlipPages() == 0;
    });

    // SetWindowPos enters the subclassed window procedure synchronously.
    RECT outer{}, client{};
    REQUIRE(GetWindowRect(hwnd, &outer) && GetClientRect(hwnd, &client));
    const int width = outer.right - outer.left - client.right + 871;
    const int height = outer.bottom - outer.top - client.bottom + 581;
    REQUIRE(SetWindowPos(hwnd, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(calls == 1 && presented);
    REQUIRE(bitmap->width == dw && bitmap->height == dh && bitmap->pixels == Video_OffScreenPtr());
    REQUIRE(!Video_PollGameplayResize(nullptr, nullptr));
    GLint viewport[4]{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    REQUIRE(viewport[2] == dw && viewport[3] == dh);
    REQUIRE(Video_PumpEvents(false, nullptr));
    REQUIRE(calls == 1 && !Video_PollGameplayResize(nullptr, nullptr));
    return true;
}

bool CheckFramebuffer() {
    const struct Teardown {
        ~Teardown() {
            Backbuf_UngetBackbuffer();
            Backbuf_Done();
            Video_DestroyWindow();
        }
    } teardown;

    sdl_video::Config config{};
    config.no_mouse_capture = true;
    sdl_video::SetConfig(config);
    const auto hwnd = Video_CreateWindow(nullptr, nullptr, "Dark Reign dynamic viewport test", SW_SHOWNORMAL);
    REQUIRE(hwnd && Video_Init(hwnd, 640, 480, 8, 1));
    auto* const window = SDL_GL_GetCurrentWindow();
    REQUIRE(window);
    Backbuf_Init();
    auto* const bitmap = Backbuf_GetBackbuffer();
    REQUIRE(bitmap && bitmap->width == 640 && bitmap->height == 480);
    REQUIRE(CheckBuildingExitPoint(bitmap));
    REQUIRE(CheckHudFillers(bitmap));

    SDL_SetWindowSize(window, 901, 607);
    REQUIRE(Video_PumpEvents(false, nullptr));
    REQUIRE(!Video_PollGameplayResize(nullptr, nullptr));
    int dw{}, dh{};
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(dw > 640 && dh > 480);
    Video_SetDynamicGameplayMode(true);
    Backbuf_SyncToVideo();
    REQUIRE(Video_DynamicGameplayMode());
    REQUIRE(bitmap->pixels == Video_OffScreenPtr() && bitmap->width == dw && bitmap->height == dh);
    RECT rect{};
    Video_WindowRect(&rect);
    REQUIRE(rect.left == 0 && rect.top == 0 && rect.right == dw && rect.bottom == dh);
    GLint viewport[4]{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    REQUIRE(viewport[0] == 0 && viewport[1] == 0 && viewport[2] == dw && viewport[3] == dh);

    SDL_SetWindowSize(window, 837, 563);
    REQUIRE(Video_PumpEvents(false, nullptr));
    int width{}, height{};
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(Video_PollGameplayResize(&width, &height) && width == dw && height == dh);
    REQUIRE(!Video_PollGameplayResize(nullptr, nullptr));
    REQUIRE(Video_ResizeFrame(width, height));
    Backbuf_SyncToVideo();
    REQUIRE(bitmap->pixels == Video_OffScreenPtr() && bitmap->width == dw && bitmap->height == dh);
    REQUIRE(CheckHudFillers(bitmap));
    REQUIRE(CheckWorldRendering(bitmap, false));
    REQUIRE(CheckWorldRendering(bitmap, true));
    REQUIRE(CheckLiveResize(hwnd, window, bitmap));
    REQUIRE(Video_ResizeFrame(1920, 1080));
    Backbuf_SyncToVideo();
    REQUIRE(CheckHudFillers(bitmap));
    REQUIRE(CheckWorldRendering(bitmap, false, true));

    Video_SetDynamicGameplayMode(false);
    Backbuf_SyncToVideo();
    REQUIRE(!Video_DynamicGameplayMode() && !Video_PollGameplayResize(nullptr, nullptr));
    REQUIRE(bitmap->pixels == Video_OffScreenPtr() && bitmap->width == 640 && bitmap->height == 480);
    Video_WindowRect(&rect);
    REQUIRE(rect.left == 0 && rect.top == 0 && rect.right == 640 && rect.bottom == 480);
    return true;
}

bool CheckScaledFramebuffer() {
    const struct Teardown {
        ~Teardown() {
            Video_SetLiveResizeCallback(nullptr);
            Backbuf_UngetBackbuffer();
            Backbuf_Done();
            Video_DestroyWindow();
            sdl_video::SetConfig({});
        }
    } teardown;

    sdl_video::Config config{};
    config.scale = 2;
    config.no_mouse_capture = true;
    sdl_video::SetConfig(config);
    const auto hwnd = Video_CreateWindow(nullptr, nullptr, "Dark Reign scaled viewport test", SW_SHOWNORMAL);
    REQUIRE(hwnd && Video_Init(hwnd, 640, 480, 8, 1));
    auto* const window = SDL_GL_GetCurrentWindow();
    REQUIRE(window);
    Backbuf_Init();
    auto* const bitmap = Backbuf_GetBackbuffer();
    REQUIRE(bitmap && bitmap->width == 640 && bitmap->height == 480);

    int dw{}, dh{};
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(dw > 640 && dh > 480);
    Video_SetDynamicGameplayMode(true);
    Backbuf_SyncToVideo();
    REQUIRE(Video_DynamicGameplayMode());
    REQUIRE(bitmap->width == (std::max)(640, dw / 2) && bitmap->height == (std::max)(480, dh / 2));

    const auto apply_queued_resize = [&](int window_w, int window_h, int frame_w, int frame_h) {
        SDL_SetWindowSize(window, window_w, window_h);
        REQUIRE(Video_PumpEvents(false, nullptr));
        SDL_GetWindowSizeInPixels(window, &dw, &dh);
        REQUIRE(frame_w == (std::max)(640, dw / 2) && frame_h == (std::max)(480, dh / 2));
        int width{}, height{};
        REQUIRE(Video_PollGameplayResize(&width, &height) && width == frame_w && height == frame_h);
        REQUIRE(Video_ResizeFrame(width, height));
        Backbuf_SyncToVideo();
        REQUIRE(bitmap->width == frame_w && bitmap->height == frame_h);
        return true;
    };
    REQUIRE(apply_queued_resize(1400, 1000, 700, 500));
    REQUIRE(apply_queued_resize(900, 700, 640, 480));

    static int live_calls{};
    live_calls = 0;
    Video_SetLiveResizeCallback([](int w, int h) {
        ++live_calls;
        if (Video_ResizeFrame(w, h)) Backbuf_SyncToVideo();
    });
    RECT outer{}, client{};
    REQUIRE(GetWindowRect(hwnd, &outer) && GetClientRect(hwnd, &client));
    const int width = outer.right - outer.left - client.right + 1440;
    const int height = outer.bottom - outer.top - client.bottom + 1024;
    REQUIRE(SetWindowPos(hwnd, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    REQUIRE(dw / 2 > 640 && dh / 2 > 480);
    REQUIRE(live_calls == 1 && bitmap->width == dw / 2 && bitmap->height == dh / 2);
    REQUIRE(Video_PumpEvents(false, nullptr));
    REQUIRE(live_calls == 1 && !Video_PollGameplayResize(nullptr, nullptr));

    Video_SetDynamicGameplayMode(false);
    Backbuf_SyncToVideo();
    REQUIRE(!Video_DynamicGameplayMode() && !Video_PollGameplayResize(nullptr, nullptr));
    REQUIRE(bitmap->width == 640 && bitmap->height == 480);
    return true;
}

} // namespace

namespace dk {
void standalone_startup_stage(const char*) {}
}

int main() {
    return CheckFontClip() &&
           CheckHudAnchors() &&
           CheckFogCheckerboard() &&
           CheckRleFogCheckerboard() &&
           CheckDirtyGrid(1920, 1080, 120, 68) &&
           CheckDirtyGrid(1366, 768, 86, 48) &&
           CheckTerrainRing() &&
           CheckFramebuffer() &&
           CheckScaledFramebuffer() ? 0 : 1;
}
