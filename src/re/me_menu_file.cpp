#include "me_menu_file.h"
#ifdef DARKREIGN_RUNTIME_DATA
#include "dk_data.h"
#endif
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#endif
#include "me_desktop.h"
#include "me_orders.h"
#include "tlog.h"

#include "ai.h"
#include "backbuf.h"
#include "crc32.h"
#include "cre.h"
#include "display.h"
#include "dk_globals.h"
#include "endcond.h"
#include "fog.h"
#include "font.h"
#include "graph.h"
#include "iterate.h"
#include "line.h"
#include "map.h"
#include "me.h"
#include "me_minimap.h"
#include "me_stats.h"
#include "me_terrain.h"
#include "mlstring.h"
#include "mm_instant_dropdown.h"
#include "mm_instant_edit.h"
#include "mm_instant_poll.h"
#include "mm_instant_scrollbox.h"
#include "mm_instant_scrolltext.h"
#include "mm_instant_slider.h"
#include "mouse.h"
#include "ovl.h"
#include "prereq.h"
#include "region.h"
#include "tactics.h"
#include "team.h"
#include "tfscen.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#endif
#include <string>

namespace dk::me_menu_file {
namespace {

using namespace mm_instant;

constexpr unsigned changed_flag = 1;
constexpr unsigned loaded_flag = 2;
constexpr unsigned redraw_flag = 4;
constexpr int release_event = 0x12;
constexpr int ok_event = 0x17;
constexpr int cancel_event = 0x18;
constexpr int yes_event = 0x1B;
constexpr char original_source[] = "D:\\Dev\\Projects\\DarkReign\\MapEditor\\MeMenuFile.cpp";

char* selected_file_buffer{};

template<class Result = void, class... Args>
Result dispatch(void* object, unsigned slot, Args... args) {
    using Method = Result (*)(void*, void*, Args...);
    return reinterpret_cast<Method>((*static_cast<const std::uintptr_t* const*>(object))[slot / 4])(
        object, nullptr, args...);
}

ME_EDITOR_PREFIX* editor() {
    return &me_editor_prefix();
}

unsigned& flags(ME_EDITOR_PREFIX*) { return g_editor_mode_flags; }
unsigned& baseline(ME_EDITOR_PREFIX*) { return map_editor.scenario_crc; }
int& loaded_mode(ME_EDITOR_PREFIX*) { return map_editor.loaded_mode; }
int& selected_mode(ME_EDITOR_PREFIX*) { return map_editor.selected_mode; }
Layer* scenario_list(ME_EDITOR_PREFIX*) { return map_editor.scenario_list; }
String* pending_name(ME_EDITOR_PREFIX*) { return map_editor.pending_name; }
String* loaded_name(ME_EDITOR_PREFIX*) { return map_editor.loaded_name; }
MeMiniMap* minimap(ME_EDITOR_PREFIX*) { return map_editor.minimap; }
InterfaceFont* heading_font(ME_EDITOR_PREFIX*) { return map_editor.fonts[0]; }
InterfaceFont* body_font(ME_EDITOR_PREFIX*) { return map_editor.fonts[1]; }
Progress& progress() { return editor_progress; }

struct LocalString {
    String value{};
    ~LocalString() { DestroyString(&value); }
};

struct LocalBitmap {
    Bitmap value{};
    ~LocalBitmap() { DestroyBitmap(&value, nullptr); }
};

void make_art(LocalBitmap& bitmap, const char* filename, LayerRect bounds, bool explicit_remap) {
    LocalString name;
    ConstructString(&name.value, nullptr, filename);
    const auto rect = MakeNativeRect(bounds);
    ConstructBitmap(&bitmap.value, nullptr, &name.value, &rect, 0);
    if (explicit_remap) {
        bitmap.value.flags &= ~3U;
        bitmap.value.remap = ::dk::palette_remaps;
        bitmap.value.remap_offset = 0;
    }
}

void assign(String* destination, const char* value) {
    LocalString result;
    AssignString(destination, nullptr, &result.value, value);
}

void assign(String* destination, const String* value) {
    LocalString result;
    AssignStringObject(destination, nullptr, &result.value, value);
}

ScrollItem* selected_row(void* box) {
    const auto& scroll = *reinterpret_cast<const ScrollBox*>(box);
    auto* row = scroll.selected < 0 ? nullptr : scroll.items.first;
    for (int index = scroll.selected; row && index > 0; --index)
        row = row->next;
    return row;
}

void attach(Layer* parent, Layer* child) {
    mm_instant_ui::object_add(reinterpret_cast<Object*>(parent), nullptr,
                               reinterpret_cast<Object*>(child));
}

void refresh(ME_EDITOR_PREFIX* self) {
    dispatch(self->desktop, 0x78, static_cast<const NativeRect*>(nullptr));
}

int font_height(const InterfaceFont* font) {
    if (!::dk::g_latin_fonts)
        return ::dk::japanese_font_height_word();
    return ::dk::font_slot_height(font->index);
}

std::uint32_t milliseconds() {
    return ::timeGetTime();
}

bool scenario_exists(ME_EDITOR_PREFIX* self, const char* name) {
    return me::ScenarioExists(self, nullptr, name) != 0;
}

void read_scenarios(ME_EDITOR_PREFIX* self) {
    ::dk::me::ReadScenarioNames(self, nullptr, 0);
}

void save_map_and_preview() {
    Map_SaveMap(scenario_paths.map);
    CRE_Recalc();
    CRE_Save(scenario_paths.map);
    SaveMenuPreview(scenario_paths.preview, &MeMiniMap_Terrain(*minimap(editor())));
}

void exit_editor(int result) {
    auto* desktop = editor()->desktop;
    static_cast<Desktop*>(desktop)->result = 0;
    static_cast<Desktop*>(desktop)->flags &= ~1U;
    ::dk::g_video_state = result;
}

void add_text_button(ME_EDITOR_PREFIX* self, Layer* popup, int slot, const char* name,
                     const char* caption) {
    const auto rect = MakeNativeRect({0, 0, 64, font_height(heading_font(self)) + 6});
    auto* button = ConstructTextTIButton(static_cast<TIButton*>(AllocateObject(ti_button_size)),
        nullptr, name, nullptr, &rect, caption, heading_font(self), body_font(self), nullptr);
    AddPopupButton(popup, nullptr, reinterpret_cast<Layer*>(button), slot);
}

Layer* make_popup(ME_EDITOR_PREFIX* self, const char* name, const char* heading, int width, int height) {
    const auto size = MakeNativePoint(width, height);
    auto* popup = ConstructMenuTextPopup(static_cast<Layer*>(AllocateObject(popup_size)),
        nullptr, name, nullptr, &size, heading_font(self), heading);
    attach(map_editor.root, popup);
    return popup;
}

Layer* add_popup_list(ME_EDITOR_PREFIX* self, Layer* popup, const char* name, LayerEvent event,
                     int width_inset, int height_inset, int cell_width) {
    const auto bounds = popup->rect.coordinates;
    const int line_height = font_height(heading_font(self));
    const auto rect = MakeNativeRect({bounds.x + 14, bounds.y + 36, bounds.width - width_inset,
        (bounds.height - height_inset) / line_height * line_height});
    const ButtonPoint cell{MakeNativePoint(0, 0).vtable, cell_width, font_height(body_font(self))};
    auto* box = ConstructIOScrollBox(static_cast<Layer*>(AllocateObject(io_scrollbox_size)),
        nullptr, name, event, &rect, &cell, 1, nullptr, nullptr);
    attach(popup, box);
    reinterpret_cast<ScrollBox*>(box)->state |= 0x300U;
    const auto empty_rect = MakeNativeRect({0, 0, 0, 0});
    auto* slider = ConstructTISlider(static_cast<Layer*>(AllocateObject(slider_size)),
        nullptr, "", nullptr, &empty_rect, 1, nullptr, nullptr, nullptr, nullptr);
    ScrollBoxAddVerticalSlider(box, nullptr, slider);
    AddArrows(self, nullptr, slider);
    return box;
}

void show_modal(ME_EDITOR_PREFIX* self, Layer* popup) {
    flags(self) &= ~redraw_flag;
    BlueScreen(self, nullptr);
    dispatch(self->desktop, 0x48, popup);
}

void close_modal(ME_EDITOR_PREFIX* self, Layer* popup, int modal) {
    flags(self) |= redraw_flag;
    ClosePopup(self, nullptr, popup, modal);
}

int run_popup(ME_EDITOR_PREFIX* self, Layer* popup, int modal = 0) {
    show_modal(self, popup);
    const int result = dispatch<int>(self->desktop, 0x3C, popup, modal);
    close_modal(self, popup, modal);
    return result;
}

void popup_message(char (&message)[256], const char* key, const char* fallback, std::va_list args, int line) {
    const std::string description = std::string(key) + "Desc";
    char translated[256]{};
    const char* format = translated;
    if (!MLString_KeyLookup(description.c_str(), translated, 255, 0)) {
        ::dk::g_trace_file = original_source;
        ::dk::g_trace_line = line;
        ::dk::tlog(
            2, "#define %s \"%s\"", description.c_str(), fallback);
        format = fallback;
    }
    std::vsnprintf(message, sizeof(message), format, args);
}

void redraw_edit_value(void* edit, const String& value) {
    auto* entry = reinterpret_cast<Edit*>(edit);
    std::memcpy(entry->text, value.data, std::strlen(value.data) + 1);
    if (auto* output = entry->backing)
        assign(output, &value);
    entry->caret = 0;
    dispatch(edit, 0x20, static_cast<const NativeRect*>(nullptr));
}


void reset_common_systems() {
    CloseMap();
    Team_SetDefaults();
    AI_FSMNew();
}

void restore_map_display(ME_EDITOR_PREFIX* self, unsigned activation_flags) {
    PREREQ_Init();
    Fog_DebugHide(1);
    dispatch(editor()->desktop, 0x44, progress().popup, 0);
    flags(self) |= activation_flags;
    Ovl_DisplayAll();
    Display_UseTilePalette();
    me::InitializeBrushes(self, nullptr);
    auto& team = teams()[g_editor_selected_team];
    map_editor.selected_side = team.side;
    dispatch(map_editor.side_menu, 0x3C);
    ::dk::me::UpdateDesktop(self, nullptr);
    Mouse_FlushBuffer();
    me_terrain::ResetTerrain(self, nullptr);
    Me_UpdateStats();
    MeMiniMap_Create(minimap(self), nullptr);
}

MeBigMap* reset_map_zoom(ME_EDITOR_PREFIX*) {
    auto* big_map = &editor_big_map;
    me_terrain::SetZoom(big_map, nullptr, 1);
    me_terrain::SetZoomLimit();
    return big_map;
}

void publish_loaded_scenario(ME_EDITOR_PREFIX* self) {
    ResetScenarioCrc(self, nullptr);
    loaded_mode(self) = selected_mode(self);
    assign(loaded_name(self), pending_name(self));
    ::dk::me_orders::OnNewScenario(&::dk::me_orders::EditorOrders(), nullptr);
    refresh(self);
}

} // namespace

int RandomTerrain(Object* object, int event, Mouse* mouse) {
    me_terrain::RandomTerrainEvent(editor(), nullptr, object, event, mouse);
    return 0;
}

int AutoEdgeTerrain(Object* object, int event, Mouse* mouse) {
    me_terrain::AutoEdge(editor(), nullptr, object, event, mouse);
    return 0;
}

void BlueScreen(ME_EDITOR_PREFIX*, void*) {
    dispatch(editor()->desktop, 0x74, static_cast<Layer*>(nullptr));
    Graph_BmpRemap(Backbuf_GetBackbuffer(), nullptr, nullptr, 0, 0, 640, 480,
                  (::dk::palette_remaps + 0xB00));
}

void UpdateMode(ME_EDITOR_PREFIX* self, void*) {
    const int mode = selected_mode(self);
    if (mode < 0 || mode > 3) return;
    dispatch(self->desktop, mode < 2 ? 0x6C : 0x70, map_editor.relations_panel);
    dispatch(self->desktop, mode == 3 ? 0x6C : 0x70, map_editor.group_menu);
    dispatch(self->desktop, mode == 2 ? 0x70 : 0x6C, map_editor.condition_panel);
    dispatch(self->desktop, mode == 2 ? 0x70 : 0x6C, map_editor.condition_footer);
}

void AddArrows(ME_EDITOR_PREFIX*, void*, Layer* slider) {
    const auto make_arrow = [](const char* filename, bool down) {
        LocalString name;
        ConstructString(&name.value, nullptr, filename);
        const auto bounds = MakeNativeRect({0, 0, 0, 0});
        const auto normal_rect = MakeNativeRect({0, 0, 13, 13});
        const auto focus_rect = MakeNativeRect({13, 0, 13, 13});
        const auto active_rect = MakeNativeRect({26, 0, 13, 13});
        LocalBitmap normal, focus, active, active_focus;
        ConstructBitmap(&normal.value, nullptr, &name.value, &normal_rect, 0);
        const auto make_state = [&](LocalBitmap& bitmap, const NativeRect& rect) {
            ConstructBitmap(&bitmap.value, nullptr, &name.value, &rect, 0);
            if (!down) {
                bitmap.value.flags &= ~3U;
                bitmap.value.remap = ::dk::palette_remaps;
            }
        };
        make_state(focus, focus_rect);
        make_state(active, active_rect);
        make_state(active_focus, active_rect);
        return ConstructTIButton(static_cast<TIButton*>(AllocateObject(ti_button_size)),
            nullptr, "", nullptr, &bounds, &normal.value, &focus.value, &active.value,
            &active_focus.value, nullptr, nullptr, nullptr, nullptr);
    };
    SliderAddDecreaseButton(slider, nullptr, make_arrow("up.bmp", false));
    SliderAddIncreaseButton(slider, nullptr, make_arrow("dn.bmp", true));
}

int UpdateScenarioList(Object*, int event, Mouse*) {
    if (event == 0x0C) {
        if (auto* row = selected_row(scenario_list(editor())))
            assign(pending_name(editor()), reinterpret_cast<const ScrollText*>(row)->text.data);
    }
    return 0;
}

int Quit(Object*, int event, Mouse*) {
    if (event == release_event && QuerySave(editor(), nullptr) != cancel_event)
        exit_editor(6);
    return 0;
}

int SaveAs(Object*, int event, Mouse*) {
    if (event == release_event)
        SaveFileAs(editor(), nullptr);
    return 0;
}

int Launch(Object*, int event, Mouse*) {
    auto* self = editor();
    if (event == release_event && (flags(self) & loaded_flag) != 0 &&
        QuerySave(self, nullptr) != cancel_event) {
        exit_editor(2);
        Tactics_SetScenarioDir(loaded_mode(self));
    }
    return 0;
}

int ReturnToMenu(Object*, int event, Mouse*) {
    if (event == release_event && QuerySave(editor(), nullptr) != cancel_event)
        exit_editor(0);
    return 0;
}

int GameType(Object*, int event, Mouse*) {
    if (event == 0x16) {
        auto* self = editor();
        Tactics_SetScenarioDir(selected_mode(self));
        UpdateMode(self, nullptr);
        read_scenarios(self);
        dispatch(scenario_list(self), 0x5C);
    }
    return 0;
}

void ScenarioSize(String* result) {
    if ((flags(editor()) & loaded_flag) != 0)
        FormatString(result, 32, "%d x %d", map_width(), map_height());
    else
        assign(result, "");
}

void ScenarioName(String* result) {
    if ((flags(editor()) & loaded_flag) != 0)
        assign(result, loaded_name(editor()));
    else
        assign(result, "");
}

void ScenarioPlayers(String* result) {
    auto* self = editor();
    if ((flags(self) & loaded_flag) != 0) {
        auto& outstanding = editor_outstanding;
        MeOutstanding_UpdateTeams(&outstanding, nullptr);
        const int count = outstanding.team_count;
        FormatString(result, 32, "%d Player%s", count, count == 1 ? "" : "s");
    } else {
        assign(result, "");
    }
}

void InitFileLayer(ME_EDITOR_PREFIX* self, void*) {
    constexpr auto layer_size = sizeof(BitmapLayer);
    auto* title_font = map_editor.fonts[2];
    auto* parent = map_editor.root;
    const auto add_layer = [&](Layer* owner, const char* name, LayerRect bounds,
                               const char* art, LayerRect source) {
        LocalBitmap bitmap;
        make_art(bitmap, art, source, true);
        const auto rect = MakeNativeRect(bounds);
        auto* layer = ConstructTILayer(static_cast<Layer*>(AllocateObject(layer_size)), nullptr,
            name, nullptr, &rect, &bitmap.value);
        attach(owner, layer);
        return layer;
    };
    auto* panel = add_layer(parent, "FileLayer", {448, 32, 192, 300}, "panels.bmp", {192, 0, 192, 300});
    add_layer(panel, "FileLayer2", {448, 396, 58, 72}, "terrain.bmp", {385, 279, 58, 72});
    const auto add_title = [&](const char* key, const char* caption, int y) {
        const auto rect = MakeNativeRect({448, y, 192, 10});
        auto* label = ConstructStaticLabel(static_cast<StaticLabel*>(AllocateObject(static_label_size)),
            nullptr, key, nullptr, &rect, caption, title_font, 1);
        attach(panel, reinterpret_cast<Layer*>(label));
    };
    add_title("ScenarioType", "Scenario Type", 33);

    {
        LocalBitmap closed, closed_focus, open, open_focus;
        make_art(closed, "but_167.bmp", {0, 0, 167, 19}, true);
        make_art(closed_focus, "but_167.bmp", {0, 19, 167, 19}, true);
        make_art(open, "but_167.bmp", {0, 38, 167, 19}, true);
        make_art(open_focus, "but_167.bmp", {0, 38, 167, 19}, true);
        const auto closed_rect = MakeNativeRect({460, 48, 166, 18});
        const auto open_rect = MakeNativeRect({460, 68, 166, 18});
        const ButtonPoint cell{MakeNativePoint(0, 0).vtable, 200, 16};
        auto* dropdown = ConstructTIScrollDropDown(
            static_cast<Layer*>(AllocateObject(ti_scroll_dropdown_size)), nullptr,
            "ScenarioType", GameType, &closed.value, &closed_focus.value, &open.value,
            &open_focus.value, &closed_rect, &open_rect, &cell, 1);
        map_editor.scenario_mode_menu = dropdown;
        attach(panel, dropdown);
        struct Option { const char* key; const char* caption; int value; };
        constexpr Option options[]{
            {"ScenarioTypeLabel1", "Singleplayer Missions", 1},
            {"ScenarioTypeLabel2", "Multiplayer Maps", 2},
            {"ScenarioTypeLabel3", "Multiplayer Missions", 3},
        };
        LocalString caption;
        for (const auto& option : options) {
            FormatChatPlayString(option.key, &caption.value, option.caption);
            auto* row = ConstructScrollDropText(
                static_cast<ScrollDropText*>(AllocateObject(scroll_drop_text_size)), nullptr,
                heading_font(self), body_font(self), body_font(self), &caption.value,
                &selected_mode(self), option.value, 1);
            dispatch(dropdown, 0x4C, reinterpret_cast<ScrollItem*>(row));
        }
        selected_mode(self) = 1;
        Tactics_SetScenarioDir(1);
        dispatch(dropdown, 0x44, 0);
    }

    add_title("ScenarioFiles", "Scenario Files", 79);
    const int cell_height = font_height(body_font(self));
    const auto rect = MakeNativeRect({540, 100, 70, 12 * cell_height});
    const ButtonPoint cell{MakeNativePoint(0, 0).vtable, 200, cell_height};
    auto& defaults = ::dk::g_desktop_default_flags;
    defaults |= 0x100U;
    auto* list = ConstructIOScrollBox(static_cast<Layer*>(AllocateObject(io_scrollbox_size)),
        nullptr, "ScenarioList", UpdateScenarioList, &rect, &cell, 1, nullptr, nullptr);
    map_editor.scenario_list = list;
    attach(panel, list);
    reinterpret_cast<ScrollBox*>(list)->state |= 0x300U;
    const auto slider_rect = MakeNativeRect({0, 0, 0, 0});
    auto* slider = ConstructTISlider(static_cast<Layer*>(AllocateObject(slider_size)),
        nullptr, "", nullptr, &slider_rect, 1, nullptr, nullptr, nullptr, nullptr);
    ScrollBoxAddVerticalSlider(list, nullptr, slider);
    AddArrows(self, nullptr, slider);

    struct Statistic { const char* name; void (* value)(String*); int y; int source_y; };
    constexpr Statistic statistics[]{
        {"ScenarioName", ScenarioName, 94, 62},
        {"ScenarioSize", ScenarioSize, 104, 72},
        {"ScenarioPlrs", ScenarioPlayers, 114, 82},
    };
    for (const auto& stat : statistics) {
        LocalBitmap bitmap;
        make_art(bitmap, "panels.bmp", {206, stat.source_y, 70, 10}, true);
        const auto bounds = MakeNativeRect({462, stat.y, 70, 10});
        auto* label = ConstructBitmapDynamicLabel(
            static_cast<DynamicLabel*>(AllocateObject(dynamic_label_size)), nullptr,
            stat.name, nullptr, &bounds, &bitmap.value, stat.value, title_font, 1);
        attach(panel, reinterpret_cast<Layer*>(label));
    }

    struct FileButton {
        const char* key;
        const char* caption;
        LayerEvent event;
        int x, y;
        bool remap_normal, remap_active_focus;
    };
    constexpr FileButton buttons[]{
        {"Create", "Create", Create, 458, 130, true, true},
        {"FileDelete", "Delete", Delete, 458, 148, true, true},
        {"Load", "Load", Load, 458, 166, true, true},
        {"Save", "Save", Save, 458, 184, false, true},
        {"SaveAs", "Save As ...", SaveAs, 458, 202, false, false},
        {"Launch", "Launch", Launch, 458, 220, false, false},
        {"Menu", "Menu", ReturnToMenu, 458, 238, false, false},
        {"Quit", "Quit", Quit, 458, 256, false, false},
        {"Random", "Random", RandomTerrain, 468, 301, false, false},
        {"AutoRidge", "AutoRidge", AutoEdgeTerrain, 544, 301, false, false},
    };
    for (const auto& button : buttons) {
        if (button.event == RandomTerrain) add_title("MapOptions", "Map Options", 286);
        LocalBitmap normal, focus, active, active_focus;
        make_art(normal, "but_77.bmp", {0, 0, 77, 19}, button.remap_normal);
        make_art(focus, "but_77.bmp", {0, 19, 77, 19}, button.remap_active_focus);
        make_art(active, "but_77.bmp", {0, 38, 77, 19}, button.remap_active_focus);
        make_art(active_focus, "but_77.bmp", {0, 38, 77, 19}, button.remap_active_focus);
        const auto bounds = MakeNativeRect({button.x, button.y, 76, 18});
        auto* control = ConstructTIButton(static_cast<TIButton*>(AllocateObject(ti_button_size)),
            nullptr, button.key, button.event, &bounds, &normal.value, &focus.value,
            &active.value, &active_focus.value, button.caption, heading_font(self), body_font(self), nullptr);
        attach(panel, reinterpret_cast<Layer*>(control));
    }
    defaults &= ~0x100U;
}

void CloseMap() {
    MeMiniMap_Destroy(minimap(editor()), nullptr);
    PREREQ_Done();
    Tactics_CloseCommonGameSystems();
}

void InitMap() {
    Tactics_InitCommonGameSystems();
}

int Create(Object*, int event, Mouse*) {
    if (event == release_event) CreateScenarioFile(editor(), nullptr);
    return 0;
}

int Delete(Object*, int event, Mouse*) {
    if (event == release_event) DeleteScenarioFile(editor(), nullptr);
    return 0;
}

int Load(Object*, int event, Mouse*) {
    if (event == release_event && QuerySave(editor(), nullptr) != cancel_event)
        LoadFile(editor(), nullptr);
    return 0;
}

int Save(Object*, int event, Mouse*) {
    if (event == release_event) SaveFile(editor(), nullptr);
    return 0;
}

Layer* OpenPopup(ME_EDITOR_PREFIX* self, void*, const char* name, const char* heading,
                            const char* caption, int show) {
    const int width = Font_Width(caption, heading_font(self)->index);
    auto* popup = make_popup(self, name, heading, std::max(220, width + 64), 110);
    const auto bounds = popup->rect.coordinates;
    const auto rect = MakeNativeRect({bounds.x - width / 2 + bounds.width / 2 + 2,
        bounds.y + 42, bounds.width - 16, font_height(heading_font(self))});
    auto* label = ConstructStaticLabel(static_cast<StaticLabel*>(AllocateObject(static_label_size)),
        nullptr, name, nullptr, &rect, caption, heading_font(self), 0);
    attach(popup, reinterpret_cast<Layer*>(label));
    label->base.flags &= ~0x20000U;
    if (show != 0) {
        BlueScreen(self, nullptr);
        dispatch(self->desktop, 0x48, popup);
    }
    return popup;
}

void ClosePopup(ME_EDITOR_PREFIX* self, void*, Layer* popup, int modal) {
    dispatch(self->desktop, 0x44, popup, modal);
    refresh(self);
}

void PopupError(ME_EDITOR_PREFIX* self, const char* key, const char* fallback, ...) {
    std::va_list args;
    va_start(args, fallback);
    char message[256];
    popup_message(message, key, fallback, args, 0x25D);
    va_end(args);
    auto* popup = OpenPopup(self, nullptr, key, "Error!", message, 0);
    add_text_button(self, popup, 0, (std::string(key) + "Ok").c_str(), "Ok");
    run_popup(self, popup);
}

int PopupQuery(ME_EDITOR_PREFIX* self, int yes_no, const char* key, const char* fallback, ...) {
    std::va_list args;
    va_start(args, fallback);
    char message[256];
    popup_message(message, key, fallback, args, 0x282);
    va_end(args);
    auto* popup = OpenPopup(self, nullptr, key, "Wait!", message, 0);
    add_text_button(self, popup, 1, (std::string(key) + "Cancel").c_str(), "Cancel");
    if ((yes_no & 1) != 0) {
        add_text_button(self, popup, 3, (std::string(key) + "No").c_str(), "No");
        add_text_button(self, popup, 2, (std::string(key) + "Yes").c_str(), "Yes");
    } else {
        add_text_button(self, popup, 0, (std::string(key) + "Ok").c_str(), "Ok");
    }
    return run_popup(self, popup);
}

void ScanWildcard(ME_EDITOR_PREFIX* self, void*, Layer* box, const char* wildcard) {
    struct _finddata_t entry{};
    const auto search = _findfirst(wildcard, &entry);
    if (search == -1) return;
    do {
        if (IsDirectory(entry.attrib)) continue;
        _strlwr_s(entry.name, sizeof(entry.name));
        entry.name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(entry.name[0])));
        auto* row = static_cast<ScrollText*>(AllocateObject(scroll_text_size));
        if (row) {
            LocalString name;
            ConstructString(&name.value, nullptr, entry.name);
            row = ConstructScrollText(row, nullptr, body_font(self), &name.value);
        }
        dispatch(box, 0x50, reinterpret_cast<ScrollItem*>(row));
    } while (_findnext(search, &entry) == 0);
    _findclose(search);
}

int UpdateFileBox(Object* box, int, Mouse*) {
    if (auto* row = selected_row(box)) {
        const auto* name = reinterpret_cast<const ScrollText*>(row)->text.data;
        std::memcpy(selected_file_buffer, name, std::strlen(name) + 1);
    }
    return 0;
}

int PopupFileBox(ME_EDITOR_PREFIX* self, void*, const char* name, const char* heading,
                           String* selected, const char* wildcards) {
    char filename[256]{};
    selected_file_buffer = filename;
    auto* popup = make_popup(self, name, heading, 160, 300);
    auto* box = add_popup_list(self, popup, (std::string(name) + "FileList").c_str(),
                               UpdateFileBox, 40, 80, 200);

    std::string patterns = wildcards;
    char* context = nullptr;
    for (auto* pattern = strtok_s(patterns.data(), ";", &context); pattern;
         pattern = strtok_s(nullptr, ";", &context))
        ScanWildcard(self, nullptr, box, pattern);

    box->flags |= 0x200U;
    add_text_button(self, popup, 1, (std::string(name) + "Cancel").c_str(), "Cancel");
    add_text_button(self, popup, 0, (std::string(name) + "Ok").c_str(), "Ok");
    const int result = run_popup(self, popup);
    assign(selected, "");
    if (result == ok_event) assign(selected, filename);
    selected_file_buffer = nullptr;
    return result;
}

int EditCreateMapSize(Object* edit, int event, Mouse*) {
    if (event == 0x13 || event == 0x10) {
        const int current = std::atoi(reinterpret_cast<const Edit*>(edit)->text);
        const int clamped = std::clamp(current, 20, 500);
        if (current != clamped) {
            LocalString formatted;
            FormatString(&formatted.value, 16, "%d", clamped);
            redraw_edit_value(edit, formatted.value);
        }
    }
    return 0;
}

std::uint32_t ScenarioCrc(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & loaded_flag) == 0) return 0;

    std::uint32_t crc = 0;
    const auto add = [&crc](const void* data, std::uint32_t bytes) {
        crc = CRC32_buff_cont(crc, data, bytes);
    };
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, 0, 7);
    while (const auto* building = Iterate_BuildNext(&iterator)) {
        add(&building->tile_x, 4);
        add(&building->tile_y, 4);
        add(&building->team, 4);
        add(&building->id, 4);
        add(&building->hp, 4);
    }
    for (const auto* overlay = overlay_head(); overlay; overlay = overlay->next) {
        if (overlay->type == -1) continue;
        add(&overlay->tile_x, sizeof(overlay->tile_x));
        add(&overlay->tile_y, sizeof(overlay->tile_y));
        add(&overlay->type, 4);
    }
    for (int y = 0; y < map_height(); ++y) {
        for (int x = 0; x < map_width(); ++x) {
            const auto* cell = Line_GetElement(x, y, original_source, 0x504);
            const std::uint32_t height = (cell->height_word & 0x7C00U) >> 10;
            const std::uint32_t variant = cell->tile_variants;
            add(&height, 4);
            add(&variant, 4);
        }
    }
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        add(&unit->tile_x, sizeof(unit->tile_x));
        add(&unit->tile_y, sizeof(unit->tile_y));
        add(&unit->team, 1);
        add(&unit->id, 4);
        add(&unit->hp, 4);
        const auto& order = unit->current_order;
        add(&order.kind, sizeof(order.kind));
        if (order.kind == 9) {
            add(&order.data.trail.mode, sizeof(order.data.trail.mode));
            add(&order.data.trail.value, sizeof(order.data.trail.value));
        } else if (order.kind == 18) {
            add(&order.data.words[0], sizeof(order.data.words[0]));
        }
        for (const auto* waypoint = unit->local_trail->head; waypoint; waypoint = waypoint->next) {
            add(&waypoint->action, 4);
            add(&waypoint->delay, 4);
            add(&waypoint->x, 4);
            add(&waypoint->y, 4);
        }
    }
    for (const auto* region = Region_Iterate(1); region; region = Region_Iterate(0)) {
        add(&region->x, 4);
        add(&region->right_or_radius, 4);
        add(&region->y, 4);
        add(&region->bottom, 4);
    }
    for (int index = 0; index < 9; ++index) {
        if (const auto* name = Endcond_GetName(index))
            add(name, static_cast<std::uint32_t>(std::strlen(name)));
        if (const auto* name = AI_FSMGetName(index, 0))
            add(name, static_cast<std::uint32_t>(std::strlen(name)));
        auto& team = teams()[index];
        add(team.relations, 0x24);
        add(&team.side, sizeof(team.side));
        add(&team.type, 4);
        add(&team.credits, sizeof(team.credits));
        add(&team.start.x, sizeof(team.start.x));
        add(&team.start.y, sizeof(team.start.y));
        add(&team.autonomy, sizeof(team.autonomy));
        add(&team.tenacity, sizeof(team.tenacity));
        add(&team.self_preservation, sizeof(team.self_preservation));
        add(&team.group, sizeof(team.group));
    }
    return crc;
}

int ScenarioChanged(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & changed_flag) == 0 && baseline(self) != ScenarioCrc(self, nullptr))
        flags(self) |= changed_flag;
    return static_cast<int>(flags(self) & changed_flag);
}

void ResetScenarioCrc(ME_EDITOR_PREFIX* self, void*) {
    baseline(self) = ScenarioCrc(self, nullptr);
    flags(self) &= ~changed_flag;
}

int QuerySave(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & loaded_flag) == 0 || ScenarioChanged(self, nullptr) == 0)
        return yes_event;
    const int result = PopupQuery(self, 1, "QueryScenarioSave", "Save scenario %s ?", scenario_paths.name);
    if (result == yes_event) {
        if (loaded_mode(self) != 0)
            SaveFile(self, nullptr);
        else
            SaveFileAs(self, nullptr);
    }
    return result;
}

int QueryAutoEdge(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & loaded_flag) == 0 || ScenarioChanged(self, nullptr) == 0)
        return yes_event;
    const int result = PopupQuery(self, 1, "QueryAutoRidge", "AutoRidge Scenrio %s ?", scenario_paths.name);
    if (result == yes_event) {
        Layer object_storage{};
        MeMouse mouse{};
        mouse.position.vtable = MakeNativePoint(0, 0).vtable;
        mouse.press = MakeNativePoint(0, 0);
        auto* object = ConstructEmptyIObj(&object_storage, nullptr);
        AutoEdgeTerrain(reinterpret_cast<Object*>(object), release_event, reinterpret_cast<Mouse*>(&mouse));
        DestroyIObj(object, nullptr);
    }
    return result;
}

void SaveFile(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & loaded_flag) == 0 || QueryAutoEdge(self, nullptr) == cancel_event) return;
    if (selected_mode(self) != loaded_mode(self))
        Tactics_SetScenarioDir(loaded_mode(self));
    const std::string name = scenario_paths.name;
    bool writable;
    if (scenario_exists(self, name.c_str())) {
        writable = _access(scenario_paths.definition, 2) != -1 && _access(scenario_paths.map, 2) != -1;
        if (!writable) PopupError(self, "ErrSavingAccess", "Access denied!");
    } else {
        Tactics_SetScenarioName(name.c_str());
        const std::string directory = std::string(tactics_save_state.scenarios_directory) + '\\' + name;
        writable = _mkdir(directory.c_str()) != -1;
        if (!writable) PopupError(self, "ErrCreatingDir", "Directory %s cannot be created.", directory.c_str());
    }
    if (!writable) {
        if (selected_mode(self) != loaded_mode(self))
            Tactics_SetScenarioDir(selected_mode(self));
        Mouse_FlushBuffer();
        return;
    }

    LocalString caption;
    FormatChatPlayString("ScenarioSavingDesc", &caption.value, "Writing %s .. Please Wait.", name.c_str());
    auto* popup = OpenPopup(self, nullptr, "ScenarioSaving", "Saving Scenario", caption.value.data, 1);
    if (Textfile_ScenarioSave() == 0) {
        read_scenarios(self);
        ClosePopup(self, nullptr, popup, 0);
        refresh(self);
        PopupError(self, "ErrSavingAccess", "Access denied!");
        return;
    }
    save_map_and_preview();
    if (selected_mode(self) != loaded_mode(self))
        Tactics_SetScenarioDir(selected_mode(self));
    read_scenarios(self);
    ClosePopup(self, nullptr, popup, 0);
    ResetScenarioCrc(self, nullptr);
    refresh(self);
    Mouse_FlushBuffer();
}

void SaveFileAs(ME_EDITOR_PREFIX* self, void*) {
    if ((flags(self) & loaded_flag) == 0 || QueryAutoEdge(self, nullptr) == cancel_event) return;
    const std::string previous_directory = scenario_paths.directory;
    const std::string previous_name = scenario_paths.name;
    if (loaded_mode(self) == 0) {
        Tactics_SetScenarioDir(1);
        selected_mode(self) = 1;
        dispatch(map_editor.scenario_mode_menu, 0x44, 1);
    }

    for (;;) {
        auto* popup = make_popup(self, "ScenarioSaveAs", "Save Scenario As", 200, 140);
        add_text_button(self, popup, 1, "ScenarioSaveAsCancel", "Cancel");
        add_text_button(self, popup, 0, "ScenarioSaveAsOk", "Ok");

        const auto bounds = popup->rect.coordinates;
        const auto label_rect = MakeNativeRect({bounds.x + 20, bounds.y + 40,
            64, font_height(heading_font(self))});
        auto* label = ConstructStaticLabel(static_cast<StaticLabel*>(AllocateObject(static_label_size)),
            nullptr, "ScenarioSaveAsName", nullptr, &label_rect, "New Name:", heading_font(self), 0);
        attach(popup, reinterpret_cast<Layer*>(label));
        const auto edit_rect = MakeNativeRect({bounds.x + 84, bounds.y + 39, 64,
            font_height(body_font(self)) + 2});
        const auto inset = MakeNativePoint(2, 1);
        auto* edit = ConstructEditString(static_cast<Edit*>(AllocateObject(edit_size)), nullptr,
            "ScenarioSaveAsNameEdit", nullptr, &edit_rect, &inset, 0, pending_name(self),
            0x4003, 0, 8, ::dk::interface_frame_palette[9], body_font(self));
        attach(popup, reinterpret_cast<Layer*>(edit));
        edit->caret_flags |= 1U;
        if (run_popup(self, popup) != ok_event) break;

        const auto* name = pending_name(self)->data;
        const std::string directory = std::string(tactics_save_state.scenarios_directory) + '\\' + name;
        if ((loaded_mode(self) != selected_mode(self) || _stricmp(name, previous_name.c_str()) != 0) &&
            scenario_exists(self, name)) {
            if (PopupQuery(self, 0, "QueryScenarioOverwrite", "Scenario %s already exists. Overwrite it?", name) != ok_event)
                continue;
            if (Utils_UnlinkBranch(directory.c_str()) == 0) {
                PopupError(self, "ErrRemovingDir", "Existing scenario cannot be removed!");
                continue;
            }
        }
        if (_mkdir(directory.c_str()) == -1) {
            PopupError(self, "ErrCreatingDir", "Directory %s cannot be created.", directory.c_str());
            continue;
        }
        LocalString caption;
        FormatChatPlayString("ScenarioSavingAsDesc", &caption.value, "Writing %s .. Please Wait.", name);
        auto* saving = OpenPopup(self, nullptr, "ScenarioSavingAs", "Saving Scenario As", caption.value.data, 1);
        Tactics_SetScenarioName(name);
        const auto* destination = scenario_paths.directory;
        if (Utils_CopyBranch(previous_directory.c_str(), destination) != 0) {
            for (const char* suffix : {".scn", ".map", ".brf"})
                Utils_ChangeName(destination, previous_name.c_str(), scenario_paths.name, suffix);
            loaded_mode(self) = selected_mode(self);
            assign(loaded_name(self), pending_name(self));
            Textfile_ScenarioSave();
            save_map_and_preview();
            read_scenarios(self);
            ResetScenarioCrc(self, nullptr);
            ClosePopup(self, nullptr, saving, 0);
        } else {
            Utils_UnlinkBranch(directory.c_str());
            read_scenarios(self);
            ClosePopup(self, nullptr, saving, 0);
            PopupError(self, "ErrSavingAs", "Scenario %s cannot be created.", directory.c_str());
        }
        break;
    }
    refresh(self);
}

void DeleteScenarioFile(ME_EDITOR_PREFIX* self, void*) {
    const auto* name = pending_name(self)->data;
    if (!scenario_exists(self, name)) return;
    if (selected_mode(self) == 0) {
        PopupError(self, "ErrFixedDelete", "Fixed scenarios cannot be deleted!");
        return;
    }
    if (_stricmp(name, scenario_paths.name) == 0) {
        PopupError(self, "ErrCurrDelete", "Current scenario cannot be deleted!");
        return;
    }
    LocalString description;
    FormatChatPlayString("ScenarioQueryDeleteDesc", &description.value, "Delete Scenario %s ?", name);
    auto* query = OpenPopup(self, nullptr, "ScenarioQueryDelete", "Delete Scenario", description.value.data, 0);
    add_text_button(self, query, 1, "ScenarioQueryDeleteCancel", "Cancel");
    add_text_button(self, query, 0, "ScenarioQueryDeleteOk", "Ok");
    if (run_popup(self, query) != ok_event) return;

    LocalString caption;
    FormatChatPlayString("ScenarioDeleteDesc", &caption.value, "Deleting Scenario .. %s", name);
    auto* deleting = OpenPopup(self, nullptr, "ScenarioDelete", "Delete Scenario", caption.value.data, 1);
    const std::string directory = std::string(tactics_save_state.scenarios_directory) + '\\' + name;
    Utils_UnlinkBranch(directory.c_str());
    assign(pending_name(self), "");
    read_scenarios(self);
    ClosePopup(self, nullptr, deleting, 0);
    refresh(self);
}

void CreateScenarioFile(ME_EDITOR_PREFIX* self, void*) {
    if (selected_mode(self) == 0) {
        PopupError(self, "ErrFixedCreate", "Fixed scenarios cannot be created!");
        return;
    }

    LocalString name;
    ConstructString(&name.value, nullptr, "");
    auto* popup = make_popup(self, "ScenarioCreate", "Create Scenario", 200, 140);
    add_text_button(self, popup, 1, "ScenarioCreateCancel", "Cancel");
    add_text_button(self, popup, 0, "ScenarioCreateOk", "Ok");

    const auto bounds = popup->rect.coordinates;
    const auto inset = MakeNativePoint(2, 1);
    auto* font = heading_font(self);
    const int row_height = font_height(font);
    const int caret_colour = ::dk::interface_frame_palette[9];
    const int x = bounds.x + 20;
    int y = bounds.y + 40;
    const auto add_label = [&](const char* name_key, const char* caption) {
        const auto rect = MakeNativeRect({x, y, 64, row_height});
        auto* label = ConstructStaticLabel(static_cast<StaticLabel*>(AllocateObject(static_label_size)),
            nullptr, name_key, nullptr, &rect, caption, font, 0);
        attach(popup, reinterpret_cast<Layer*>(label));
    };
    const auto edit_rect = [&] {
        return MakeNativeRect({x + 64, y - 1, 64, font_height(body_font(self)) + 2});
    };
    const auto attach_edit = [&](Edit* edit) {
        attach(popup, reinterpret_cast<Layer*>(edit));
        edit->caret_flags |= 1U;
    };
    add_label("ScenarioCreateName", "Name:");
    const auto name_rect = edit_rect();
    auto* name_edit = ConstructEditString(static_cast<Edit*>(AllocateObject(edit_size)), nullptr,
        "ScenarioCreateNameEdit", nullptr, &name_rect, &inset, 0, &name.value,
        0x4003, 0, 8, caret_colour, body_font(self));
    attach_edit(name_edit);

    char width_text[16]{};
    char height_text[16]{};
    const auto add_dimension = [&](const char* label_key, const char* label, const char* edit_key,
                                   char* buffer, int dimension) {
        y += row_height + 4;
        add_label(label_key, label);
        const auto rect = edit_rect();
        auto* edit = ConstructEditBuffer(static_cast<Edit*>(AllocateObject(edit_size)), nullptr,
            edit_key, EditCreateMapSize, &rect, &inset, 0, buffer, 0x4002, 0, 3,
            caret_colour, body_font(self));
        attach_edit(edit);
        LocalString initial;
        FormatString(&initial.value, 100, "%d", dimension == 0 ? 120 : dimension);
        redraw_edit_value(edit, initial.value);
        return edit;
    };
    auto* width_edit = add_dimension("ScenarioCreateWidth", "Map Width:", "ScenarioCreateWidthEdit",
                                     width_text, map_width());
    auto* height_edit = add_dimension("ScenarioCreateHeight", "Map Height:", "ScenarioCreateHeightEdit",
                                      height_text, map_height());
    show_modal(self, popup);
    dispatch(self->desktop, 0x64, reinterpret_cast<Layer*>(name_edit), 1);
    const int result = dispatch<int>(self->desktop, 0x3C, popup, 0);
    const int width = std::atoi(width_edit->text);
    const int height = std::atoi(height_edit->text);
    close_modal(self, popup, 0);
    if (result != ok_event || name.value.length == 0) return;
    if (scenario_exists(self, name.value.data)) {
        PopupError(self, "ErrScenarioExists", "Scenario %s already exists.", name.value.data);
        return;
    }
    const std::string directory = std::string(tactics_save_state.scenarios_directory) + '\\' + name.value.data;
    if (_mkdir(directory.c_str()) == -1) {
        PopupError(self, "ErrCreatingDir", "Directory %s cannot be created.", directory.c_str());
        return;
    }

    LocalString caption;
    FormatChatPlayString("ScenarioCreatingDesc", &caption.value, "Creating %s .. Please Wait.", name.value.data);
    InitProgress(&progress(), nullptr, 18, "ScenarioCreating", "Creating Scenario", caption.value.data);
    me::ShutdownBrushes(self, nullptr);
    reset_common_systems();
    assign(pending_name(self), &name.value);
    Tactics_SetScenarioName(name.value.data);
    Tactics_SetTerrainName(me_terrain::CurrentTerrainName());
    Textfile_ScenarioSave();
    InitMap();
    Mapsetup_Create(static_cast<unsigned>(width), static_cast<unsigned>(height),
                    map_editor.terrain_brush.altitude, map_editor.terrain_brush.texture);
    Textfile_ScenarioLoad(ProgressUpdate);
    Map_SaveMap(scenario_paths.map);
    restore_map_display(self, loaded_flag);
    read_scenarios(self);
    MeBigMap_MoveTo(reset_map_zoom(self), nullptr, 0, 0);
    publish_loaded_scenario(self);
}

void BannerWarning(ME_EDITOR_PREFIX* self, void*) {
#ifdef DARKREIGN_RUNTIME_DATA
    auto* popup = make_popup(self, "BannerWarning", original_data::str_0060002C, 300, 200);
#else
    auto* popup = make_popup(self, "BannerWarning", "Tactics Construction Kit", 300, 200);
#endif
    add_text_button(self, popup, 0, "BannerWarningOk", "Ok");
    auto* box = add_popup_list(self, popup, "BannerWarningList", nullptr, 39, 86, 500);
    LocalString path;
    FormatString(&path.value, 512, "%s\\ck_warn.txt", ::dk::tactics_save_state.messages_directory);
    ::dk::me::AddBannerText(
        self, nullptr, box, path.value.data);
    run_popup(self, popup, 1);
}

void InitProgress(Progress* self, void*, int total, const char* name, const char* heading,
                            const char* caption) {
    self->popup = nullptr;
    self->slider = nullptr;
    self->completed = 0;
    self->total = total;
    self->thumb_position = 0;
    auto* me = editor();
    self->popup = OpenPopup(me, nullptr, name, heading, caption, 0);
    auto& active = progress();
    const auto bounds = active.popup->rect.coordinates;
    const auto rect = MakeNativeRect({bounds.x + 16, bounds.y + 68, bounds.width - 32, 10});
    // The stock popup grows the thumb from the left by increasing its page size.
    active.slider = ConstructTISlider(static_cast<Layer*>(AllocateObject(slider_size)), nullptr,
        name, nullptr, &rect, 0, &active.thumb_position, &active.total, &active.completed, nullptr);
    attach(active.popup, active.slider);
    BlueScreen(me, nullptr);
    dispatch(me->desktop, 0x48, active.popup);
    self->last_update = milliseconds();
    self->percent_width = 0;
}

void ProgressUpdate(const char* status) {
    auto& active = progress();
    if (!active.popup) return;
    const auto bounds = active.popup->rect.coordinates;
    ++active.completed;
    if (milliseconds() - active.last_update <= 100 && active.completed != active.total && !*status)
        return;

    const int left = bounds.x + 16;
    const int y = bounds.y + 82;
    const int right = left + bounds.width - 32;
    const int erase_from = *status ? left : right - active.percent_width;
    const auto* palette = ::dk::interface_frame_palette;
    auto* font = heading_font(editor());
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, erase_from, y,
                       right - erase_from + 1, font_height(font) + 1, palette[1]);
    if (*status)
        Font_XPrint(left, y, status, 0, font->index, font->remap + font->remap_offset,
                    nullptr, Backbuf_GetBackbuffer());

    LocalString percent;
    FormatString(&percent.value, 32, "%d%%", active.completed * 100 / active.total);
    active.percent_width = Font_Width(percent.value.data, font->index);
    Font_XPrint(right - active.percent_width, y, percent.value.data, 0, font->index,
                font->remap + font->remap_offset, nullptr, Backbuf_GetBackbuffer());
    dispatch(active.slider, 0x20, static_cast<const NativeRect*>(nullptr));
    Graph_PageUpdate();
    active.last_update = milliseconds();
}

void LoadFile(ME_EDITOR_PREFIX* self, void*) {
    const auto* name = pending_name(self);
    if (!scenario_exists(self, name->data)) {
        if (name->length != 0)
            PopupError(self, "ErrScenarioLoading", "Cannot load scenario %s.", name->data);
        return;
    }
    Tactics_SetScenarioName(name->data);
    LocalString caption;
#ifdef DARKREIGN_RUNTIME_DATA
    FormatChatPlayString("ScenarioLoadingDesc", &caption.value, original_data::str_005FDD30, name->data);
#else
    FormatChatPlayString("ScenarioLoadingDesc", &caption.value, "Loading %s .. Please Wait.", name->data);
#endif
    InitProgress(&progress(), nullptr, 18, "ScenarioLoading", "Loading Scenario", caption.value.data);
    me::ShutdownBrushes(editor(), nullptr);
    reset_common_systems();
    InitMap();
    Textfile_ScenarioLoad(ProgressUpdate);
    restore_map_display(self, loaded_flag | redraw_flag);
    auto* big_map = reset_map_zoom(self);
    // Resetting zoom can clamp and rewrite the saved scroll coordinates.
    MeBigMap_MoveTo(big_map, nullptr, ::dk::view_pixel_origin.x, ::dk::view_pixel_origin.y);
    publish_loaded_scenario(self);
    if (loaded_mode(self) == 2 || loaded_mode(self) == 3)
        BannerWarning(self, nullptr);
    refresh(self);
}

} // namespace dk::me_menu_file
