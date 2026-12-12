#include "me_desktop.h"
#ifndef _WIN32
#include "dk_platform_posix.h"
#endif
#include "me_orders.h"
#include <cstdio>
#include "me_bigmap.h"
#include "me_brush_region.h"
#include "me_brush_start.h"
#include "me_terrain.h"
#include "tlog.h"

#include "backbuf.h"
#include "build.h"
#include "debug.h"
#include "dk_globals.h"
#include "effects.h"
#include "font.h"
#include "graph.h"
#include "id.h"
#include "igidisp.h"
#include "iterate.h"
#include "line.h"
#include "map.h"
#include "mapgrid.h"
#include "me.h"
#include "me_font.h"
#include "me_menu_file.h"
#include "me_minimap.h"
#include "me_stats.h"
#include "mm_instant_button.h"
#include "mm_instant_scrollbox.h"
#include "mm_instant_scrolltext.h"
#include "mm_instant_shared_pages.h"
#include "mm_instant_slider.h"
#include "ovl.h"
#include "prereq.h"
#include "sortdisp.h"
#include "sprite.h"
#include "tactics.h"
#include "terrain.h"
#include "tile.h"
#include "unitid.h"
#include "unitinit.h"
#include "unitmisc.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

namespace dk::me {
using namespace mm_instant;
using namespace mm_instant::transport;

namespace {
using Operation = void (*)(void*, void*);
constexpr int kTileSize = 24;

template<class Type>
Type*& preview_type(ScrollBitmapObject* row) {
    return reinterpret_cast<TypePreview<Type>*>(row)->type;
}

MeBigMap* big_map() { return &editor_big_map; }
Desktop* editor_desktop() { return static_cast<Desktop*>(me_editor_prefix().desktop); }

void editor_method(void (* operation)(ME_EDITOR_PREFIX*, void*)) {
    operation(&me_editor_prefix(), nullptr);
}

void invoke(void* object, unsigned slot) { method<Operation>(object, slot)(object, nullptr); }

bool in_map(int x, int y) {
    return x >= 0 && x < ::dk::g_map_width && y >= 0 && y < ::dk::g_map_height;
}

const GRAPH_CLIP_RECT* view_clip() { return ::dk::map_clip_rectangle; }

void draw_minimap() { MeMiniMap_Draw(map_editor.minimap, nullptr); }

void brush_status(Mouse* mouse, char* buffer, const char* format) {
    auto* brush = active_editor_brush;
    if (!(brush->flags & 1U)) return;
    method<void (*)(void*, void*, Mouse*)>(brush, 0x24)(brush, nullptr, mouse);
    NativePoint point;
    ::dk::Me_ScreenToMap(&point, reinterpret_cast<const dk::mm_instant::NativePoint*>(mouse));
    std::sprintf(buffer, format, point.x, point.y, point.x / kTileSize, point.y / kTileSize);
    auto* status = map_editor.status_label;
    method<void (*)(void*, void*, const char*)>(status, 0x40)(status, nullptr, buffer);
}

void refresh_editor() {
    auto* desktop = editor_desktop();
    method<void (*)(Desktop*, void*, const NativeRect*)>(desktop, 0x78)(desktop, nullptr, nullptr);
}

void change_zoom(int increment) {
    const int zoom = editor_big_map.zoom;
    if (increment > 0 ? zoom >= editor_big_map.maximum_zoom : zoom <= 1) return;
    if (!::dk::me_terrain::SetZoom(static_cast<dk::MeBigMap*>(big_map()), nullptr, zoom + increment)) return;
    ::dk::MeBigMap_ZoomUpdate(
        static_cast<dk::MeBigMap*>(big_map()), nullptr, 1, 0, 0, 0, 0);
    refresh_editor();
}

void exit_from_editor(int launch_mode) {
    if (::dk::me_menu_file::QuerySave(&me_editor_prefix(), nullptr) == 0x18) {
        return;
    }
    auto* desktop = editor_desktop();
    desktop->result = 0;
    desktop->flags &= ~1U;
    ::dk::g_video_state = launch_mode;
    if (launch_mode == 2) Tactics_SetScenarioDir(map_editor.loaded_mode);
}

void save_screenshot() {
    char filename[32];
    std::uint8_t palette[256 * 3];
    static unsigned screenshot_sequence{};
    std::sprintf(filename, original_data::str_005FFF78, screenshot_sequence++);
    Graph_PaletteGet(palette, 0, 256);
    Graph_SavePCX(filename, Backbuf_GetBackbuffer(), palette);
}

void append_banner_row(Layer* box, InterfaceFont* font, const char* value) {
    String text_value;
    ConstructString(&text_value, nullptr, value);
    auto* row = static_cast<ScrollText*>(AllocateObject(scroll_text_size));
    if (row) ConstructScrollText(row, nullptr, font, &text_value);
    DestroyString(&text_value);
    method<void (*)(Layer*, void*, ScrollText*)>(box, 0x4C)(box, nullptr, row);
    row->style &= ~1U;
}

int banner_font_height(InterfaceFont* font) {
    return ::dk::g_latin_fonts ? ::dk::font_slot_height(font->index) : ::dk::japanese_font_height_word();
}

void add_child(void* parent, void* child) {
    mm_instant_ui::object_add(static_cast<mm_instant_ui::Object*>(parent), nullptr,
                              static_cast<mm_instant_ui::Object*>(child));
}

Layer* make_banner_slider() {
    auto* slider = static_cast<Layer*>(AllocateObject(slider_size));
    if (!slider) return nullptr;
    ConstructEmptyIOSlider(slider, nullptr);
    static const auto table = [slider] {
        std::array<std::uintptr_t, 18> result{};
        std::copy_n(slider->vtable - 2, result.size(), result.begin());
        result[2] = reinterpret_cast<std::uintptr_t>(DeleteTISlider);
        result[2 + 0x20 / 4] = reinterpret_cast<std::uintptr_t>(DrawTISlider);
        return result;
    }();
    slider->vtable = table.data() + 2;
    slider->rect.vtable = table.data();
    return slider;
}

template<auto Delete, auto Draw, auto Select = nullptr, auto Tooltip = nullptr,
         auto Paint = nullptr, auto Display = nullptr>
void install_preview_table(ScrollBitmapObject* object) {
    static const auto table = [object] {
        std::array<std::uintptr_t, 12> result{};
        std::copy_n(object->vtable - 2, result.size(), result.begin());
        result[2] = reinterpret_cast<std::uintptr_t>(Delete);
        result[4] = reinterpret_cast<std::uintptr_t>(Draw);
        if constexpr (Select != nullptr) result[7] = reinterpret_cast<std::uintptr_t>(Select);
        if constexpr (Tooltip != nullptr) result[8] = reinterpret_cast<std::uintptr_t>(Tooltip);
        if constexpr (Paint != nullptr) result[10] = reinterpret_cast<std::uintptr_t>(Paint);
        if constexpr (Display != nullptr) result[11] = reinterpret_cast<std::uintptr_t>(Display);
        return result;
    }();
    object->vtable = table.data() + 2;
    object->rect.vtable = table.data();
}

void construct_preview_frame(ScrollBitmapObject* object, const std::array<const char*, 4>& images,
                             int x, int idle_y, int width, int height) {
    const int frame_y[]{idle_y, idle_y + height, idle_y + 2 * height, idle_y + 2 * height};
    Bitmap frame[4]{};
    for (int i = 3; i >= 0; --i) {
        String filename;
        ConstructString(&filename, nullptr, images[3 - i]);
        const auto rect = MakeNativeRect({x, frame_y[i], width, height});
        ConstructBitmap(&frame[i], nullptr, &filename, &rect, 0);
        DestroyString(&filename);
    }
    const auto size = MakeNativePoint(width, height);
    ConstructScrollBitmapObject(object, nullptr, &frame[0], &frame[1], &frame[2], &frame[3], &size);
    for (auto& bitmap : frame) DestroyBitmap(&bitmap, nullptr);
}

void draw_terrain_preview(ScrollBitmapObject* object, const NativePoint* point, const NativeRect* clip,
                          unsigned state, const TILE_BITMAP& bitmap) {
    DrawScrollBitmapObject(object, nullptr, point, clip, state);
    const auto& bounds = clip->coordinates;
    const GRAPH_CLIP_RECT graphic_clip{bounds.x, bounds.y, bounds.width, bounds.height};
    const int inset = (object->flags & 1U) || (state & 2U) ? 4 : 3;
    Graph_BmpCopy(Backbuf_GetBackbuffer(), &graphic_clip, nullptr,
                 bounds.x + point->x + inset, bounds.y + point->y + inset,
                 &bitmap, 0, 0, 24, 24);
}

GRAPH_CLIP_RECT graph_clip(const LayerRect& rect) { return {rect.x, rect.y, rect.width, rect.height}; }

void print_shadowed_number(const NativeRect* clip, int x, int y, const char* shadow_format,
                           const char* format, int value) {
    me_font::PrintFormat(map_editor.fonts[0], x + 3, y + 3, clip, shadow_format, value);
    me_font::PrintFormat(map_editor.fonts[1], x + 2, y + 2, clip, format, value);
}

std::uint8_t selected_team() { return static_cast<std::uint8_t>(::dk::g_editor_selected_team); }

const std::uint8_t* team_remap() {
    return palette_remaps + static_cast<unsigned>(g_editor_selected_team) * 256U;
}

void draw_row_sprite(ScrollBitmapObject* row, SPRITE* sprite, const NativeRect* clip, int x, int y) {
    const auto* pixels = Sprite_Pixmap(sprite, 0, 0);
    const int height = Sprite_YSize(sprite);
    const int width = Sprite_XSize(sprite);
    const auto region = graph_clip(clip->coordinates);
    const int capabilities = Sprite_Caps(sprite);
    Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), &region, nullptr,
                             x + row->rect.coordinates.width / 2 - width / 2,
                             y + row->rect.coordinates.height / 2 - height / 2, pixels,
                             width, height, team_remap(), capabilities, 0);
}

NativePoint mouse_tile(Mouse* mouse) {
    NativePoint tile;
    ::dk::Me_ScreenToMapTile(&tile, reinterpret_cast<const dk::mm_instant::NativePoint*>(mouse));
    return tile;
}

NativePoint display_tile(const NativePoint& tile) {
    return MakeNativePoint((tile.x - ::dk::view_tile_coordinates.x) * 24 - ::dk::view_subtile_offset.x,
                           (tile.y - ::dk::view_tile_coordinates.y) * 24 - ::dk::view_subtile_offset.y + 32);
}

int signed_nibble(unsigned packed, unsigned shift) {
    const auto value = static_cast<int>((packed >> shift) & 15U);
    return value < 8 ? value : value - 16;
}

NativePoint mouse_building_tile(Mouse* mouse, BUILDING_TYPE* type) {
    const auto flags = type->placement;
    const auto& position = reinterpret_cast<const DesktopMouseState*>(mouse);
    const auto point = MakeNativePoint(position->x - signed_nibble(flags, 16) * 12,
                                       position->y - signed_nibble(flags, 20) * 12);
    NativePoint tile;
    ::dk::Me_ScreenToMapTile(&tile, &point);
    return tile;
}

void count_editor_unit(UNIT* unit) {
    auto& stats = map_editor.teams[g_editor_selected_team];
    ++stats.units;
    stats.worth += unit->type->material_cost;
}

MeMiniMap* minimap() { return map_editor.minimap; }

void draw_build_footprint(int x, int y, int width, int height, const std::uint8_t* status) {
    const auto map_to_screen = &::dk::Me_MapTileToScreen;
    for (int row = 0; row < height; ++row) {
        for (int column = 0; column < width; ++column) {
            const auto cell = status[row * width + column];
            if (!cell) continue;
            const auto tile = MakeNativePoint(x + column, y + row);
            NativePoint screen;
            map_to_screen(&screen, &tile);
            const auto* remap = cell == 1 ? ::dk::active_shade_palette + 0x1900
                                          : (::dk::palette_remaps + 0xA00);
            Graph_BmpRemap(Backbuf_GetBackbuffer(), view_clip(), nullptr,
                           screen.x - 12, screen.y - 12, 24, 24, remap);
        }
    }
}
}

void ShowMapEffects() {
    auto* buffer = Backbuf_GetBackbuffer();
    for (int row = 0; row <= Map_ViewTileYSize(); ++row) {
        for (int column = 0; column <= Map_ViewTileXSize(); ++column) {
            const int x = ::dk::view_tile_coordinates.x + column;
            const int y = ::dk::view_tile_coordinates.y + row;
            const int left = column * kTileSize - ::dk::view_subtile_offset.x - 12;
            const int top = row * kTileSize - ::dk::view_subtile_offset.y + 20;
            if (!in_map(x, y)) continue;
            const auto ground = (Line_GetElement(x, y, original_data::str_005FFEDC, 0x31)->height_word >> 5) & 31;
            const auto remaining = Line_GetElement(x, y, original_data::str_005FFF10, 0x35)->tile_variants & 15;
            if (remaining ? ground == 31 : ground == 2) continue;
            auto color = rgb555_palette_indices[0x6400];
            if (remaining) {
                if (ground == 2) color = rgb555_palette_indices[0x320];
                if (ground == 5) color = rgb555_palette_indices[0x19];
            }
            Graph_BmpFilledBox(buffer, view_clip(), nullptr, left, top, kTileSize, kTileSize, color);
        }
    }
}

void ShowMapAngles() {
    auto* buffer = Backbuf_GetBackbuffer();
    const auto color = rgb555_palette_indices[0x19];
    const auto to_screen = &::dk::Me_MapTileToScreen;
    for (int row = 0; row <= Map_ViewTileYSize(); ++row) {
        for (int column = 0; column <= Map_ViewTileXSize(); ++column) {
            const auto tile = MakeNativePoint(column + ::dk::view_tile_coordinates.x, row + ::dk::view_tile_coordinates.y);
            NativePoint screen;
            to_screen(&screen, &tile);
            if (!in_map(tile.x, tile.y)) continue;
            const int right = screen.x + kTileSize;
            const int bottom = screen.y + kTileSize;
            Graph_BmpLine(buffer, view_clip(), nullptr, screen.x, screen.y, right, screen.y, color);
            Graph_BmpLine(buffer, view_clip(), nullptr, screen.x, screen.y, screen.x, bottom, color);
            if ((tile.x + tile.y) & 1) {
                Graph_BmpLine(buffer, view_clip(), nullptr, screen.x, screen.y, right, bottom, color);
            } else {
                Graph_BmpLine(buffer, view_clip(), nullptr, screen.x, bottom, right, screen.y, color);
            }
        }
    }
}

void RaiseMap() {
    constexpr int raised[]{2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 15, 15, 15};
    for (int y = 0; y < ::dk::g_map_height; ++y) {
        for (int x = 0; x < ::dk::g_map_width; ++x) {
            const auto packed = Line_GetElement(x, y, original_data::str_005FFF44, 0x85)->height_word;
            const int altitude = (packed >> 10) & 31;
            const int index = altitude <= 15 ? altitude : 0;
            if (index != raised[index]) Terrain_SetAltitude(x, y, raised[index]);
        }
    }
    Terrain_AltitudeChanged(0, 0, ::dk::g_map_width, ::dk::g_map_height, nullptr, nullptr, nullptr, nullptr);
    ::dk::MeBigMap_Draw(
        static_cast<dk::MeBigMap*>(big_map()), nullptr, 1, 0, 0, 0, 0);
}

void DesktopKeyUpdate(DesktopKey* key, Mouse*) {
    auto& flags = g_editor_mode_flags;
    if (!(flags & 4U)) return;
    auto* desktop = editor_desktop();
    if (method<Layer* (*)(Desktop*, void*)>(desktop, 0x68)(desktop, nullptr)) return;

    const int scan = key->scan;
    const auto modifiers = static_cast<unsigned>(key->modifiers);
    const bool shift = (modifiers & 3U) != 0;
    const bool control = (modifiers & 4U) != 0;
    const bool alt = (modifiers & 8U) != 0;
    if (scan >= 2 && scan <= 10) {
        ::dk::g_editor_selected_team = scan - 2;
        UpdateTeam(&me_editor_prefix(), nullptr);
    } else {
        switch (scan) {
        case 0x0C: change_zoom(1); break;
        case 0x0D: change_zoom(-1); break;
        case 0x10:
            if (control) {
                if (flags & 2U) exit_from_editor(2);
            } else if (shift) {
                exit_from_editor(0);
            } else if (alt) {
                exit_from_editor(6);
            }
            break;
        case 0x13: RandomiseMap(&me_editor_prefix(), nullptr); break;
        case 0x14: editor_method(shift ? &::dk::me_terrain::PreviousTerrain : &::dk::me_terrain::NextTerrain); break;
        case 0x18: if (control) editor_method(&::dk::me_menu_file::LoadFile); break;
        case 0x1E: flags ^= alt ? 0x20U : shift ? 0x10U : 8U; break;
        case 0x1F: if (control) editor_method(&::dk::me_menu_file::SaveFile); break;
        case 0x20:
        case 0xD3: invoke(active_editor_brush, control ? 0xA4 : 0x70); break;
        case 0x2C: if (shift) save_screenshot(); break;
        case 0x2D:
            if (control) {
                ::dk::me_terrain::ToggleBrushMode(
                    &me_editor_prefix(), nullptr, 1);
            } else {
                invoke(active_editor_brush, shift ? 0x98 : 0x94);
            }
            invoke(map_editor.terrain_brush_menu, 0x3C);
            invoke(map_editor.object_brush_menu, 0x3C);
            break;
        case 0x2E:
            invoke(active_editor_brush, control ? 0x9C : shift ? 0x90 : 0x8C);
            refresh_editor();
            break;
        case 0x31: editor_method(&::dk::me_menu_file::CreateScenarioFile); break;
        case 0x39: {
            auto* brush = active_editor_brush;
            method<void (*)(void*, void*, int)>(brush, 0x5C)(brush, nullptr, 1);
            break;
        }
        }
    }
    key->scan = 0;
}

NativePoint* SpriteTileOrigin(NativePoint* screen, const SPRITE* sprite, const NativePoint* tile) {
    int hotspot_x, hotspot_y;
    Sprite_Hotspot(sprite, 0, 0, 0, &hotspot_x, &hotspot_y);
    const auto origin = display_tile(*tile);
    *screen = MakeNativePoint(origin.x - hotspot_x, origin.y - hotspot_y);
    return screen;
}

void AddBannerText(ME_EDITOR_PREFIX*, void*, Layer* box, const char* path) {
    auto* font = map_editor.fonts[1];
    const bool proportional = ::dk::g_latin_fonts != 0;
#ifdef _WIN32
    const auto fopen = &std::fopen;
#else
    const auto fopen = &posix::OpenAsset;
#endif
    const auto fgets = &std::fgets;
    const auto strtok = &std::strtok;
    auto* file = fopen(path, proportional ? original_data::str_005FFF88 : original_data::str_005FFFE0);
    if (!file) {
        me_log_source() = proportional ? original_data::str_005FFF9C : original_data::str_005FFFE8;
        me_log_line() = proportional ? 0x187 : 0x1C3;
        ::dk::tlog(
            1, proportional ? original_data::str_005FFFD0 : original_data::str_0060001C, path);
        box->flags |= 0x200U;
        return;
    }
    const int width = box->rect.coordinates.width;
    char line[1024];
    while (fgets(line, 1023, file)) {
        auto length = std::strlen(line);
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (proportional) {
            std::string row;
            const int space = ::dk::font_width_bytes(font->index)[' '];
            for (auto* word = strtok(line, original_data::str_005FFF8C); word; word = strtok(nullptr, original_data::str_005FFF94)) {
                if (Font_Width(word, font->index) + Font_Width(row.c_str(), font->index) + space > width) {
                    append_banner_row(box, font, row.c_str());
                    row = word;
                } else {
                    if (!row.empty()) row += original_data::str_005FFF90;
                    row += word;
                }
            }
            append_banner_row(box, font, row.c_str());
        } else if (!length) {
            append_banner_row(box, font, original_data::str_005FFFE4);
        } else {
            auto* remaining = reinterpret_cast<const std::uint8_t*>(line);
            while (*remaining) {
                std::uint8_t row[1024];
                const auto* before = remaining;
                Font_MakeRowWidth(font->index, &remaining, row, static_cast<int>(sizeof(row)), width, nullptr);
                append_banner_row(box, font, reinterpret_cast<const char*>(row));
                if (remaining == before) break;
            }
        }
    }
    std::fclose(file);
    box->flags |= 0x200U;
}

void ShowBanner(ME_EDITOR_PREFIX* editor, void*) {
    auto* desktop = static_cast<Desktop*>(editor->desktop);
    desktop->poll = DesktopUpdate;
    auto* font = map_editor.fonts[0];
    auto* highlight = map_editor.fonts[1];
    const auto size = MakeNativePoint(380, 260);
    auto* popup = static_cast<Layer*>(AllocateObject(popup_size));
    if (popup) {
        ConstructMenuTextPopup(popup, nullptr, original_data::str_00600048, nullptr, &size, font, original_data::str_0060002C);
    }
    add_child(map_editor.root, popup);
    const int font_height = banner_font_height(font);
    struct BannerButton { const char* title; const char* name; int slot; };
    constexpr BannerButton buttons[]{
        {original_data::str_00600050, original_data::str_00600054, 3},
        {original_data::str_00600060, original_data::str_00600064, 2},
    };
    for (const auto& descriptor : buttons) {
        const auto bounds = MakeNativeRect({0, 0, 64, font_height + 6});
        auto* button = static_cast<TIButton*>(AllocateObject(ti_button_size));
        if (button) {
            ConstructTextTIButton(button, nullptr, descriptor.name, nullptr, &bounds, descriptor.title,
                                  font, highlight, nullptr);
        }
        AddPopupButton(popup, nullptr, reinterpret_cast<Layer*>(button), descriptor.slot);
    }

    const auto popup_bounds = popup->rect.coordinates;
    const auto add_label = [&](const char* name, const char* title, LayerRect bounds) {
        auto* label = static_cast<StaticLabel*>(AllocateObject(static_label_size));
        if (label) {
            const auto rect = MakeNativeRect(bounds);
            ConstructStaticLabel(label, nullptr, name, nullptr, &rect, title, font, 0);
        }
        add_child(popup, label);
        return label;
    };
    add_label(original_data::str_00600080, original_data::str_00600070,
              {popup_bounds.x + 16, popup_bounds.y + popup_bounds.height - 28,
               popup_bounds.width - 20, font_height});
    auto* version = add_label(original_data::str_00600094, original_data::str_0060008C,
                              {popup_bounds.x + 12, popup_bounds.y + 10, 100, font_height});
    version->base.flags &= ~0x20000U;

    const auto rect = MakeNativeRect({popup_bounds.x + 14, popup_bounds.y + 36, popup_bounds.width - 39,
                                      (popup_bounds.height - 86) / font_height * font_height});
    const ButtonPoint cell{MakeNativePoint(0, 0).vtable, 500, banner_font_height(highlight)};
    auto* box = static_cast<Layer*>(AllocateObject(io_scrollbox_size));
    if (box) ConstructIOScrollBox(box, nullptr, original_data::str_006000A4, nullptr, &rect, &cell, 1, nullptr, nullptr);
    add_child(popup, box);
    reinterpret_cast<ScrollBox*>(box)->state |= 0x300U;
    auto* slider = make_banner_slider();
    ScrollBoxAddVerticalSlider(box, nullptr, slider);
    me_menu_file::AddArrows(editor, nullptr, slider);

    String path{};
    FormatString(&path, 512, original_data::str_006000B0, ::dk::tactics_save_state.messages_directory);
    AddBannerText(editor, nullptr, box, path.data);
    g_editor_mode_flags &= ~4U;
    me_menu_file::BlueScreen(editor, nullptr);
    desktop = static_cast<Desktop*>(editor->desktop);
    method<void (*)(Desktop*, void*, Layer*)>(desktop, 0x48)(desktop, nullptr, popup);
    desktop = static_cast<Desktop*>(editor->desktop);
    const auto result = method<int (*)(Desktop*, void*, Layer*, int)>(desktop, 0x3C)(
        desktop, nullptr, popup, 1);
    g_editor_mode_flags |= 4U;
    me_menu_file::ClosePopup(editor, nullptr, popup, 1);
    if (result == 0x1C) {
        auto* active = editor_desktop();
        active->result = 0;
        active->flags &= ~1U;
        ::dk::g_video_state = 0;
    }
    DestroyString(&path);
}

void DesktopBanner(Mouse*) { ShowBanner(&me_editor_prefix(), nullptr); }

void DesktopUpdate(Mouse* mouse) {
    if ((g_editor_mode_flags & 2U) &&
        (map_editor.map_object->flags & 0x2000U) &&
        (g_editor_mode_flags & 4U)) {
        if (editor_big_map.zoom != 1) {
            Graph_BmpCopy(Backbuf_GetBackbuffer(), nullptr, nullptr, 0, 32,
                          &map_terrain_buffer, 0, 0, 448, 448);
            draw_minimap();
            static char status[64]{};
            brush_status(mouse, status, original_data::str_006000D0);
        } else {
            do {
                Map_DisplayMapView();
            } while (!Map_ReadyToDraw());
            invoke(active_editor_brush, 0x2C);
            draw_minimap();
            Ovl_UpdateOverlayAndMiniBuildingVisibility();
            Ovl_ProcessOverlaysOnScreen();
            Sortdisp_DisplayLists();
            if (g_editor_mode_flags & 0x10U) IGI_DisplayGridOnMap();
            if (g_editor_mode_flags & 0x20U) ShowMapAngles();
            if (g_editor_mode_flags & 8U) DrawAltitude(&me_editor_prefix(), nullptr);
            editor_method(&::dk::me_brush_region::DisplayRegions);
            editor_method(&::dk::me_brush_start::DisplayLocations);
            static char status[64]{};
            brush_status(mouse, status, original_data::str_006000C0);
            invoke(active_editor_brush, 0x28);
            if (map_editor.show_object_owners || map_editor.show_object_ids) invoke(active_editor_brush, 0xB8);
        }
    }
    if (editor_desktop()->pointer_leaf == map_editor.map_object ||
        !(reinterpret_cast<const DesktopMouseState*>(mouse)->buttons & 3U)) {
        ::dk::MeBigMap_EdgeScroll(
            static_cast<dk::MeBigMap*>(big_map()), nullptr, reinterpret_cast<const dk::MeMouse*>(mouse), 0, 0, 479, 639);
    }
}

ScrollBitmapObject* ConstructScrollTexture(ScrollBitmapObject* object, void*, int terrain,
                                                       int variation, int* selection) {
    construct_preview_frame(object, {original_data::str_006000E0, original_data::str_006000EC,
        original_data::str_006000F8, original_data::str_00600104}, 490, 98, 32, 32);
    install_preview_table<DeleteScrollTexture, DrawScrollTexture, SelectScrollTexture>(object);
    auto& preview = *reinterpret_cast<TexturePreview*>(object);
    preview.terrain = terrain;
    preview.selection = selection;
    Graph_BmpCreate(&preview.bitmap, 24, 24, preview.pixels);
    const auto nibble = static_cast<unsigned>(terrain) & 15U;
    const auto packed = nibble * 0x1111U | (static_cast<unsigned>(variation) & 7U) << 18;
    Tile_Pixmap(&preview.bitmap, 0, packed);
    return object;
}

ScrollBitmapObject* ConstructScrollMask(ScrollBitmapObject* object, void*, int mask, int*) {
    construct_preview_frame(object, {original_data::str_00600110, original_data::str_0060011C,
        original_data::str_00600128, original_data::str_00600134}, 490, 98, 32, 32);
    install_preview_table<DeleteScrollMask, DrawScrollMask>(object);
    auto& preview = *reinterpret_cast<MaskPreview*>(object);
    Graph_BmpCreate(&preview.bitmap, 24, 24, const_cast<std::uint8_t*>(Tile_MaskPixmap(mask)));
    return object;
}

void DestroyScrollTexture(ScrollBitmapObject* object, void*) {
    Graph_BmpDispose(&reinterpret_cast<TexturePreview*>(object)->bitmap);
    DeleteScrollBitmapObject(object, nullptr, 0);
}

void DestroyScrollMask(ScrollBitmapObject* object, void*) {
    Graph_BmpDispose(&reinterpret_cast<MaskPreview*>(object)->bitmap);
    DeleteScrollBitmapObject(object, nullptr, 0);
}

ScrollBitmapObject* DeleteScrollTexture(ScrollBitmapObject* object, void*, unsigned flags) {
    DestroyScrollTexture(object, nullptr);
    if (flags & 1U) DeleteObject(object);
    return object;
}

ScrollBitmapObject* DeleteScrollMask(ScrollBitmapObject* object, void*, unsigned flags) {
    DestroyScrollMask(object, nullptr);
    if (flags & 1U) DeleteObject(object);
    return object;
}

void SelectScrollTexture(ScrollBitmapObject* object, void*, const NativePoint*, int event) {
    const auto& preview = *reinterpret_cast<TexturePreview*>(object);
    if (preview.selection && event == 3) *preview.selection = preview.terrain;
}

void DrawScrollTexture(ScrollBitmapObject* object, void*, const NativePoint* point,
                                   const NativeRect* clip, unsigned state) {
    draw_terrain_preview(object, point, clip, state, reinterpret_cast<TexturePreview*>(object)->bitmap);
}

void DrawScrollMask(ScrollBitmapObject* object, void*, const NativePoint* point,
                                const NativeRect* clip, unsigned state) {
    draw_terrain_preview(object, point, clip, state, reinterpret_cast<MaskPreview*>(object)->bitmap);
}

int UnitIsValidLocation(UNIT_TYPE* type, int x, int y) {
    if (x <= 0 || y <= 0 || !in_map(x, y)) return 0;
    auto* cell = Line_GetElement(x, y, original_data::str_00600140, 0x2C5);
    const int level = type->map_level;
    if (Units_UnitAtMapLevel(level, x, y)) return 0;
    if (level != 1) return 1;
    const auto ground = cell->height_word & 0x3E0U;
    if (ground == 0x3E0U) return (cell->tile_variants & 15U) != 0;
    return ground == 0x40U || ground == 0xA0U;
}

int BuildingIsValidLocation(BUILDING_TYPE* building, int x, int y) {
    const auto footprint = building->placement;
    if (x <= 0 || y <= 0 || x + signed_nibble(footprint, 16) >= ::dk::g_map_width ||
        y + signed_nibble(footprint, 20) >= ::dk::g_map_height) return 0;

    if (auto* unit = building->associated_unit) {
        const auto offset = building->bay;
        if (!UnitIsValidLocation(unit, x + signed_nibble(offset, 0), y + signed_nibble(offset, 4))) return 0;
    }
    for (const auto& slot : building->active_parts) {
        if (slot.type && !UnitIsValidLocation(slot.type, x + slot.x / 24, y + slot.y / 24)) return 0;
    }
    return 1;
}

int BuildingIsAt(int tile_x, int tile_y) {
    ITERATOR iterator;
    Iterate_BuildInit(&iterator, 0, 7);
    auto* building = Iterate_BuildNext(&iterator);
    while (building) {
        const bool match = building->tile_x == tile_x && building->tile_y == tile_y;
        building = Iterate_BuildNext(&iterator);
        if (match) return 1;
    }
    return 0;
}

ScrollBitmapObject* ConstructScrollUnit(ScrollBitmapObject* row, void*, UNIT_TYPE* type) {
    construct_preview_frame(row, {original_data::str_00600174, original_data::str_00600180,
        original_data::str_0060018C, original_data::str_00600198}, 0, 0, 60, 50);
    install_preview_table<DeleteScrollBitmapObject, DrawScrollUnit, nullptr, ScrollUnitTooltip,
                          PaintScrollUnit, DisplayScrollUnit>(row);
    preview_type<UNIT_TYPE>(row) = type;
    return row;
}

ScrollBitmapObject* ConstructScrollBuilding(ScrollBitmapObject* row, void*, BUILDING_TYPE* type) {
    construct_preview_frame(row, {original_data::str_006001B4, original_data::str_006001C0,
        original_data::str_006001CC, original_data::str_006001D8}, 0, 0, 60, 50);
    install_preview_table<DeleteScrollBitmapObject, DrawScrollBuilding, nullptr, ScrollBuildingTooltip,
                          PaintScrollBuilding, DisplayScrollBuilding>(row);
    preview_type<BUILDING_TYPE>(row) = type;
    return row;
}

ScrollBitmapObject* ConstructScrollOverlay(ScrollBitmapObject* row, void*, OVERLAY_TYPE* type) {
    construct_preview_frame(row, {original_data::str_006001F4, original_data::str_00600200,
        original_data::str_0060020C, original_data::str_00600218}, 0, 0, 60, 50);
    install_preview_table<DeleteScrollBitmapObject, DrawScrollOverlay, nullptr, ScrollOverlayTooltip,
                          PaintScrollOverlay, DisplayScrollOverlay>(row);
    preview_type<OVERLAY_TYPE>(row) = type;
    return row;
}

void DrawScrollUnit(ScrollBitmapObject* row, void*, const NativePoint* point,
                               const NativeRect* clip, unsigned state) {
    DrawScrollBitmapObject(row, nullptr, point, clip, state);
    auto* type = preview_type<UNIT_TYPE>(row);
    const int x = clip->coordinates.x + point->x;
    const int y = clip->coordinates.y + point->y;
    draw_row_sprite(row, type->menu_sprite, clip, x, y);
    const int count = PREREQ_HowMany(type->prerequisite_id, selected_team());
    print_shadowed_number(clip, x, y, original_data::str_006001A4, original_data::str_006001A8, count);
    print_shadowed_number(clip, x, y + 16, original_data::str_006001AC, original_data::str_006001B0,
                          type->tech_level);
}

void DisplayScrollUnit(ScrollBitmapObject* row, void*, Mouse* mouse, const NativeRect*) {
    const auto tile = mouse_tile(mouse);
    auto* type = preview_type<UNIT_TYPE>(row);
    const int sections = type->part_count;
    for (int i = 0; i < sections; ++i) {
        const auto* sprite = type->part_types[i]->sprite;
        if (!sprite) continue;
        NativePoint origin;
        SpriteTileOrigin(&origin, sprite, &tile);
        const int capabilities = Sprite_Caps(sprite);
        const int height = Sprite_YSize(sprite);
        const int width = Sprite_XSize(sprite);
        const auto* pixels = Sprite_Pixmap(sprite, 0, 0);
        Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), view_clip(), nullptr,
                                 origin.x, origin.y, pixels,
                                 width, height, team_remap(), capabilities, 4);
    }
}

void PaintScrollUnit(ScrollBitmapObject* row, void*, Mouse* mouse) {
    const auto tile = mouse_tile(mouse);
    auto* type = preview_type<UNIT_TYPE>(row);
    if (!UnitIsValidLocation(type, tile.x, tile.y)) return;
    auto* unit = Units_NewAt(type, ::dk::g_editor_selected_team, -1, tile.x, tile.y);
    auto& stats = map_editor.teams[g_editor_selected_team];
    ++stats.units;
    stats.worth += type->material_cost;
    const auto& defaults = ::dk::me_orders::EditorOrders().defaults;
    const int aggression = defaults.tenacity;
    const int pursuit = 2 - defaults.preservation_position;
    const int independence = defaults.autonomy;
    unit->default_behavior[0] = unit->behavior[0] = static_cast<unsigned>(aggression);
    unit->default_behavior[1] = unit->behavior[1] = static_cast<unsigned>(independence);
    unit->default_behavior[2] = unit->behavior[2] = static_cast<unsigned>(pursuit);
    MeMiniMap_DrawUnit(minimap(), nullptr, unit);
}

void DrawScrollBuilding(ScrollBitmapObject* row, void*, const NativePoint* point,
                                   const NativeRect* clip, unsigned state) {
    DrawScrollBitmapObject(row, nullptr, point, clip, state);
    auto* type = preview_type<BUILDING_TYPE>(row);
    const int x = clip->coordinates.x + point->x;
    const int y = clip->coordinates.y + point->y;
    draw_row_sprite(row, type->damaged_sprite, clip, x, y);
    int count = PREREQ_HowMany(type->prerequisite_id, selected_team());
    if (auto* alternate = type->upgrade) {
        count -= PREREQ_HowMany(alternate->prerequisite_id, selected_team());
    }
    print_shadowed_number(clip, x, y, original_data::str_006001E4, original_data::str_006001E8, count);
    print_shadowed_number(clip, x, y + 16, original_data::str_006001EC, original_data::str_006001F0,
                          type->tech_level);
}

void DisplayScrollBuilding(ScrollBitmapObject* row, void*, Mouse* mouse, const NativeRect*) {
    auto* type = preview_type<BUILDING_TYPE>(row);
    const auto tile = mouse_building_tile(mouse, type);
    const auto origin = display_tile(tile);
    static std::uint8_t status[0x190]{};
    Build_CanBuildHere(type, tile.x, tile.y, status, nullptr);
    for (const auto* sprite : std::span{type->overlay_sprites}.first<2>()) {
        const int capabilities = Sprite_Caps(sprite);
        const int height = Sprite_YSize(sprite);
        const int width = Sprite_XSize(sprite);
        const auto* pixels = Sprite_Pixmap(sprite, 1, 0);
        Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), view_clip(), nullptr,
                                 origin.x - 12, origin.y - 12, pixels, width, height,
                                 team_remap(), capabilities, 0);
    }
    const auto footprint = type->placement;
    draw_build_footprint(tile.x, tile.y, signed_nibble(footprint, 16), signed_nibble(footprint, 20), status);
}

void PaintScrollBuilding(ScrollBitmapObject* row, void*, Mouse* mouse) {
    auto* type = preview_type<BUILDING_TYPE>(row);
    const auto tile = mouse_building_tile(mouse, type);
    if (!Build_CanBuildHere(type, tile.x, tile.y, nullptr, nullptr) ||
        !BuildingIsValidLocation(type, tile.x, tile.y)) return;
    auto* building = Build_NewAtCompleted(type, ::dk::g_editor_selected_team, -1, tile.x, tile.y);
    ++map_editor.teams[g_editor_selected_team].buildings;
    map_editor.teams[building->team].worth += Me_TotalBuildingValue(type);
    if (building->type->resources[0].generation > 0) ++::dk::map_editor.water_count;
    if (building->type->resources[1].generation > 0) ++::dk::map_editor.crystal_count;
    MeMiniMap_DrawBuilding(minimap(), nullptr, building);

    const auto update_unit = [](UNIT_ID& handle) {
        if (auto* unit = UnitId_Ptr(&handle)) {
            count_editor_unit(unit);
            MeMiniMap_DrawUnit(minimap(), nullptr, unit);
        }
    };
    update_unit(building->service_unit);
    for (auto& occupant : building->occupants) update_unit(occupant);
}

void DrawScrollOverlay(ScrollBitmapObject* row, void*, const NativePoint* point,
                                  const NativeRect* clip, unsigned state) {
    DrawScrollBitmapObject(row, nullptr, point, clip, state);
    auto* type = preview_type<OVERLAY_TYPE>(row);
    const int x = clip->coordinates.x + point->x;
    const int y = clip->coordinates.y + point->y;
    const auto& bitmap = type->menu_image;
    const auto region = graph_clip(clip->coordinates);
    Graph_BmpOverlay(Backbuf_GetBackbuffer(), &region, nullptr,
                     x + (row->rect.coordinates.width - bitmap.width - 1) / 2,
                     y + (row->rect.coordinates.height - bitmap.height - 1) / 2,
                     &bitmap, 0, 0, bitmap.width, bitmap.height);
    print_shadowed_number(clip, x, y, original_data::str_00600224, original_data::str_00600228,
                          type->instances);
}

void DisplayScrollOverlay(ScrollBitmapObject* row, void*, Mouse* mouse, const NativeRect* clip) {
    const auto tile = mouse_tile(mouse);
    auto* type = preview_type<OVERLAY_TYPE>(row);
    const char* name = type->name;
    auto* effect = Effects_FindOvlEffect(name);
    if (!effect) Debug_Assert(0x446, original_data::str_00600234, original_data::str_0060022C);

    int left, top;
    Ovl_GetEffectsPosAt(name, tile.x, tile.y, &left, &top);
    static std::uint8_t status[0x190]{};
    Ovl_CanBuildHere(name, left, top, status, 0);
    const auto* sprite = type->sprite;
    NativePoint origin;
    SpriteTileOrigin(&origin, sprite, &tile);
    const auto region = clip ? graph_clip(clip->coordinates) : GRAPH_CLIP_RECT{};
    const int capabilities = Sprite_Caps(sprite);
    const auto* pixels = Sprite_Pixmap(sprite, 0, 0);
    Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), clip ? &region : nullptr, nullptr,
                             origin.x, origin.y, pixels,
                             type->x_extent, type->y_extent,
                             ::dk::palette_remaps, capabilities, 4);
    draw_build_footprint(left, top, effect->width, effect->height, status);
}

void PaintScrollOverlay(ScrollBitmapObject* row, void*, Mouse* mouse) {
    const auto tile = mouse_tile(mouse);
    // Preserve the stock conjunction; effect placement applies the remaining bounds checks.
    if (tile.x <= 0 && tile.y <= 0 && tile.x > ::dk::g_map_width && tile.y > ::dk::g_map_height) return;
    auto* type = preview_type<OVERLAY_TYPE>(row);
    const char* effect = type->name;
    int effect_x, effect_y;
    if (auto* old = Mapgrid_IsOvlAt(tile.x, tile.y)) {
        if (old->type >= 0 && &overlay_types()[old->type] == type) return;
        Ovl_GetEffectsPos(old, &effect_x, &effect_y);
        Ovl_ReplaceEffects(effect, effect_x, effect_y);
        Ovl_Delete(old);
        --::dk::map_editor.overlay_count;
    }
    Ovl_GetEffectsPosAt(effect, tile.x, tile.y, &effect_x, &effect_y);
    if (!Ovl_CanBuildHere(effect, effect_x, effect_y, nullptr, 0)) return;
    const int id = Id_New();
    auto* overlay = Ovl_New(type->index, id, -1, type->display_layer, type->sprite, type->x_extent, type->y_extent,
                            tile.x, tile.y);
    Ovl_GetEffectsPos(overlay, &effect_x, &effect_y);
    Ovl_GetEffects(effect, effect_x, effect_y);
    if (overlay->type != -1) ++::dk::map_editor.overlay_count;
    MeMiniMap_DrawOverlay(minimap(), nullptr, overlay);
}

const char* ScrollUnitTooltip(ScrollBitmapObject* row, void*) {
    return preview_type<UNIT_TYPE>(row)->description;
}

const char* ScrollBuildingTooltip(ScrollBitmapObject* row, void*) {
    return preview_type<BUILDING_TYPE>(row)->description;
}

const char* ScrollOverlayTooltip(ScrollBitmapObject* row, void*) {
    return preview_type<OVERLAY_TYPE>(row)->lookup_name;
}

}
