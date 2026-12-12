#include "mm_instant_minimap.h"
#include <bit>
#include "mm_instant_chat_state.h"
#include "mm_instant_entry.h"
#include "dk_globals.h"
#include "dk_data.h"

#include "backbuf.h"
#include "dk_platform.h"
#include "font.h"
#include "graph.h"
#include "mlstring.h"
#include "mm_chat.h"
#include "mm_instant_desktop.h"
#include "mm_instant_match.h"
#include "mm_instant_poll.h"
#include "mm_instant_rules.h"
#include "mm_instant_scenario.h"
#include "mm_instant_scrolltext.h"
#include "net_slot.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <iterator>

namespace dk::mm_instant {
namespace {

using mm_instant_ui::Object;

using Marker = MapResourceMarker;
static_assert(sizeof(Marker) == 8);

InstantScenarioHeader& scenario() noexcept { return selected_scenario; }
inline auto& resource_markers() noexcept { return ::dk::mm_instant::active_menu.map_markers; }
inline auto& chat_slots() noexcept { return ::dk::mm_instant::lobby_chat_controls; }
inline auto& selected_slot() noexcept { return ::dk::mm_instant::chat_lobby.selected_slot; }
inline auto& map_type() noexcept { return reinterpret_cast<int&>(::dk::g_lobby_map_type); }
inline auto& manual_starts() noexcept { return ::dk::g_manual_starts; }
inline auto& marker_font() noexcept { return ::dk::mm_instant::active_menu.fonts[4]; }
inline auto& message_font() noexcept { return ::dk::mm_instant::active_menu.fonts[5]; }
inline auto& message_list() noexcept { return ::dk::mm_instant::lobby_transcript; }
auto& player_colors() noexcept { return lobby_player_colors; }
struct resource_colors_array_layout { int values[5]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& resource_colors() noexcept {
    static auto value = std::bit_cast<resource_colors_array_layout>(original_data::menu_resource_colors);
    return value.values;
}
#else
auto resource_colors_storage = std::bit_cast<resource_colors_array_layout>(original_data::menu_resource_colors);
inline auto& resource_colors() noexcept { return resource_colors_storage.values; }
#endif


template<class Fn>
std::uintptr_t address(Fn fn) { return reinterpret_cast<std::uintptr_t>(fn); }

auto& vtable(Layer* layer) { return layer->vtable; }
auto& bounds(Layer* layer) { return layer->rect; }
auto& minimap(Layer* layer) { return *reinterpret_cast<ChatMinimap*>(layer); }

void init_minimap(Layer* layer, void*) {
    auto& bitmap = minimap(layer).bitmap;
    using Init = void (*)(Bitmap*, void*);
    reinterpret_cast<Init>(bitmap.rect.vtable[2])(&bitmap, nullptr);
}

void redraw(Layer* layer) {
    if (mm_instant_ui::object_is_hidden(reinterpret_cast<Object*>(layer), nullptr)) return;
    using Draw = decltype(&DrawChatMinimap);
    reinterpret_cast<Draw>(vtable(layer)[0x20 / 4])(layer, nullptr, nullptr);
}

void set_bitmap(Layer* layer, void*, const Bitmap* bitmap) {
    Bitmap assigned;
    AssignBitmap(&minimap(layer).bitmap, nullptr, &assigned, bitmap);
    DestroyBitmap(&assigned, nullptr);
    redraw(layer);
}

void set_title(Layer* layer, void*, const char* title) {
    String assigned;
    AssignString(&minimap(layer).title, nullptr, &assigned, title);
    DestroyString(&assigned);
    redraw(layer);
}

void localize_title(Layer* layer, void*) {
    auto& title = minimap(layer).title;
    if (!title.length) return;
    const auto& name = layer->name;
    char key[0x4C];
    std::memcpy(key, name.data, name.length);
    std::memcpy(key + name.length, original_data::str_00612D0C, 12);
    String assigned;
    AssignString(&title, nullptr, &assigned, MLString_KeyLookupPtrDef(key, 1, title.data));
    DestroyString(&assigned);
}

void move_minimap(Layer* layer, void*, const NativeRect* rect) {
    bounds(layer).coordinates = rect->coordinates;
}

const std::uintptr_t* minimap_vtable(const std::uintptr_t* object_table) {
    // Pinned 005B3038/005B3040: inherited IRect and IObj slots, with
    // TIStatic's four extra methods and the minimap's final drawone slot.
    static const auto table = [object_table] {
        std::array<std::uintptr_t, 2 + 19> result{};
        std::memcpy(result.data(), object_table - 2, (2 + 15) * sizeof(std::uintptr_t));
        auto* primary = result.data() + 2;
        primary[0x00 / 4] = address(DeleteChatMinimap);
        primary[0x14 / 4] = address(UpdateChatMinimap);
        primary[0x20 / 4] = address(DrawChatMinimap);
        primary[0x24 / 4] = address(init_minimap);
        primary[0x34 / 4] = address(localize_title);
        primary[0x3C / 4] = address(set_bitmap);
        primary[0x40 / 4] = address(set_title);
        primary[0x44 / 4] = address(move_minimap);
        primary[0x48 / 4] = address(DrawChatMinimapStart);
        return result;
    }();
    return table.data() + 2;
}

TILE_BITMAP* backbuffer() {
    return ::dk::Backbuf_GetBackbuffer();
}

void fill_marker(const NativeRect* clip, int x, int y, int extent, int color) {
    GRAPH_CLIP_RECT rectangle{};
    if (clip) {
        const auto& r = clip->coordinates;
        rectangle = {r.x, r.y, r.width, r.height};
    }
    ::dk::Graph_BmpFilledBox(
        backbuffer(), clip ? &rectangle : nullptr, nullptr, x, y, extent, extent, color);
}

bool has_start(const InstantScenarioPlace& place) { return place.x != 0 || place.y != 0; }

Marker start_position(const InstantScenarioPlace& place) {
    // The +0/+4 words indicate an available place; its draw coordinates
    // are the distinct signed DWORDs at +8/+C.
    return {place.marker_x, place.marker_y};
}

bool has_start_slot(int type) { return type >= 1 && type <= 4; }

ChatSlot* assigned_slot(int start) {
    for (auto* slot : chat_slots()) {
        if (has_start_slot(slot->requested_type) &&
            (static_cast<std::int8_t>(slot->side_and_start) >> 4) == start) return slot;
    }
    return nullptr;
}

int slot_color(const ChatSlot* slot) { return player_colors()[slot->colour & 0xF]; }

// The stock notification is queued as an MMChatMessage, not a modal Play error.
void queue_ai_only_message() {
    String message{};
    FormatChatPlayString(original_data::str_006025D0, &message, original_data::str_006025AC);
    const InterfaceRemap remap{::dk::palette_remaps, 0x500};
    auto* entry = ConstructChatMessage(AllocateObject(chat_message_size), nullptr, message_font(), &remap, &message, 0);
    auto* list = message_list();
    using Append = void (*)(void*, void*, void*);
    reinterpret_cast<Append>(list->vtable[0x4C / 4])(list, nullptr, entry);
    DestroyString(&message);
}

} // namespace

std::size_t ChatMinimapStorageSize() noexcept { return sizeof(ChatMinimap); }

Layer* ConstructChatMinimap(Layer* layer, void*, const char* name, LayerEvent event,
                                       const NativeRect* rect) {
    ConstructIObj(layer, nullptr, name, event);
    auto& members = minimap(layer);
    members.title = {};
    members.font = nullptr;
    // The original clears the two bitmap flag bits used by TIStatic. Other
    // bits are unwritten and never consumed by the minimap.
    members.bitmap = {{BitmapVtable(), {}}, {}, nullptr, 0,
                      ::dk::palette_remaps, 0};
    String assigned;
    AssignString(&members.title, nullptr, &assigned, nullptr);
    DestroyString(&assigned);
    vtable(layer) = minimap_vtable(vtable(layer));
    layer->flags &= ~0x10000U;
    bounds(layer).vtable = vtable(layer) - 2;
    bounds(layer).coordinates = rect->coordinates;
    members.show_bitmap = 0;
    members.markers = 0;
    // Scenario refresh sets the two center offsets before the first map draw.
    return layer;
}

Layer* DeleteChatMinimap(Layer* layer, void*, unsigned flags) {
    DestroyStaticLabel(reinterpret_cast<StaticLabel*>(layer), nullptr);
    if (flags & 1U) DeleteObject(layer);
    return layer;
}

void EnableChatMinimap(Layer* layer, void*) {
    minimap(layer).show_bitmap = 1;
}

void DrawChatMinimapStart(Layer* layer, void*, int x, int y, int color, int group,
                                     const NativeRect* clip) {
    const auto& r = bounds(layer).coordinates;
    const auto& members = minimap(layer);
    const int px = r.x + members.center_x + x;
    const int py = r.y + members.center_y + y;
    fill_marker(clip, px - 2, py - 2, 7, color);
    if (map_type() != 1) return;

    // The mission drawing variant formats exactly one character ("%c").
    const char label[]{static_cast<char>(group + 'A'), '\0'};
    const auto* font = marker_font();
    ::dk::Font_XPrint(
        px + (x > 113 ? -10 : 7), py - (y == 0 ? 4 : 5), label, 0, font->index,
        font->remap + font->remap_offset, nullptr, backbuffer());
}

void DrawChatMinimap(Layer* layer, void*, const NativeRect*) {
    const auto& map = scenario();
    if (!map.available) return;
    const auto& members = minimap(layer);
    const auto& rect = bounds(layer);
    if (members.show_bitmap && (members.bitmap.pixels || (members.bitmap.flags & 2U))) {
        DrawBitmap(&members.bitmap, nullptr, rect.coordinates.x + members.center_x,
                   rect.coordinates.y + members.center_y);
    }
    if (members.markers > 0 && map.has_markers) {
        const int x = rect.coordinates.x + members.center_x;
        const int y = rect.coordinates.y + members.center_y;
        const auto& groups = resource_markers();
        for (std::size_t group = 0; group < std::size(groups); ++group) {
            for (unsigned i = 0; i < map.marker_counts[group]; ++i) {
                const auto& p = groups[group][i];
                fill_marker(&rect, x + p.x - 1, y + p.y - 1, 3, resource_colors()[group]);
            }
        }
    }
    if (members.markers < 1 || members.markers > 3) return;
    const auto draw_start = reinterpret_cast<decltype(&DrawChatMinimapStart)>(vtable(layer)[0x48 / 4]);
    for (int start = 0; start < 8; ++start) {
        const auto& place = map.places[start];
        if (!has_start(place)) continue;
        auto* slot = assigned_slot(start);
        if (slot && members.markers != 3) {
            const int local = LocalSlot();
            const bool mine = local == slot->index;
            if (members.markers == 1 && !mine) continue;
            if (members.markers == 2 && !mine &&
                (local < 0 || slot->relations[local] != 4)) {
                continue;
            }
        }
        const int color = place.occupied ? 24 : slot ? slot_color(slot) : 15;
        const auto position = start_position(place);
        draw_start(layer, nullptr, position.x, position.y, color, place.group, &rect);
    }
}

void UpdateChatMinimap(Layer* layer, void*, Layer**, int event, mm_instant_ui::Mouse* mouse) {
    const auto& map = scenario();
    const int mode = map_type();
    if (!map.available || event != 3 || !manual_starts() || (mode != 0 && mode != 1) || LocalSlot() < 0)
        return;
    const auto& point = *reinterpret_cast<const DesktopMouseState*>(mouse);
    const auto& rect = bounds(layer).coordinates;
    const auto& members = minimap(layer);
    const int x = point.x - rect.x - members.center_x;
    const int y = point.y - rect.y - members.center_y;
    for (int start = 0; start < 8; ++start) {
        const auto& place = map.places[start];
        const auto position = mode == 0 ? start_position(place) : Marker{place.x, place.y};
        const int left = position.x - 2;
        const int top = position.y - 2;
        if (x < left || x >= left + 8 || y < top || y >= top + 8 ||
            assigned_slot(start) || !has_start(place)) continue;
        if (place.occupied) {
            queue_ai_only_message();
            continue;
        }
        const int selected = selected_slot();
        const auto type = chat_slots()[selected]->flags & 7;
        const bool computer = IsLocalHost() && type >= 2 && type <= 4;
        if (mode == 1) {
            const int team = place.group + 1;
            const auto original_team = computer
                ? ::dk::NET_SLOT_get_team(selected)
                : ::dk::NET_SLOT_console_get_team();
            if (!ChatTeamAvailable(team) && original_team != team)
                continue;
            const auto side = place.side;
            if (computer) {
                mm_instant_rules::SetSlotTeam(selected, team);
                mm_instant_rules::SetSlotSide(selected, side);
            } else {
                mm_instant_rules::SetLocalTeam(team);
                mm_instant_rules::SetLocalSide(side);
            }
        }
        if (computer) mm_instant_rules::SetSlotStart(selected, start);
        else mm_instant_rules::SetLocalStart(start);
        mm_instant_rules::PublishLocalSlot();
    }
}

void DisableChatMinimap(Layer* layer, void*) {
    minimap(layer).show_bitmap = 0;
}

void SetChatMinimapScenario(Layer* layer, void*, const Bitmap* bitmap) {
    auto& members = minimap(layer);
    members.show_bitmap = 0;
    using SetBitmap = void (*)(Layer*, void*, const Bitmap*);
    reinterpret_cast<SetBitmap>(vtable(layer)[0x3C / 4])(layer, nullptr, bitmap);
    members.center_x = (bounds(layer).coordinates.width - bitmap->rect.coordinates.width) / 2;
    members.center_y = (bounds(layer).coordinates.height - bitmap->rect.coordinates.height) / 2;
}

void SetChatMinimapLocations(Layer* layer, void*, int markers) {
    minimap(layer).markers = markers;
}

} // namespace dk::mm_instant
