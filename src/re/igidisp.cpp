#include "igidisp.h"
#include "adv_rally.h"
#include <unordered_map>
#include "adv_settings.h"
#include "adv_help.h"
#include "adv_selection.h"
#include "adv_attackmove.h"
#include "unitproc.h"
#include "parts.h"
#ifdef DARKREIGN_PORTMASTER
#include "handheld_input.h"
#endif
#include "dk_data.h"
#include <cmath>
#include <cstdio>
#include "audio_backend.h"
#include "bmp.h"
#include "briefing.h"
#include "debug.h"
#include "edit.h"
#include "error.h"
#include "net.h"
#include "net_round.h"
#include "net_slot.h"
#include "ovl.h"
#include "pathsrch.h"
#include "timer.h"
#include "tlog.h"
#include "utils.h"

#include "ap.h"
#include "backbuf.h"
#include "blip.h"
#include "build.h"
#include "buildid.h"
#include "cursor.h"
#include "dk_globals.h"
#include "endcond.h"
#include "fog.h"
#include "font.h"
#include "gamemsg.h"
#include "gameplay_layout.h"
#include "graph.h"
#include "igievnt.h"
#include "igizone.h"
#include "iterate.h"
#include "key.h"
#include "line.h"
#include "map.h"
#include "mlstring.h"
#include "mouse.h"
#include "prereq.h"
#include "random.h"
#include "slist.h"
#include "sortdisp.h"
#include "sound.h"
#include "sprite.h"
#include "swave.h"
#include "team.h"
#include "terrain.h"
#include "trail.h"
#include "unitid.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "video.h"
#include "vortex.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <type_traits>

namespace dk {
namespace {

using BitmapDefinition = original_data::IgiBitmapRecord;
struct Message { char line[256]; std::uint32_t deadline; };
static_assert(sizeof(Message) == 0x104 && offsetof(Message, deadline) == 0x100);
static_assert(sizeof(SListRect) == sizeof(GRAPH_CLIP_RECT) &&
    offsetof(SListRect, x) == offsetof(GRAPH_CLIP_RECT, x) &&
    offsetof(SListRect, y) == offsetof(GRAPH_CLIP_RECT, y) &&
    offsetof(SListRect, width) == offsetof(GRAPH_CLIP_RECT, width) &&
    offsetof(SListRect, height) == offsetof(GRAPH_CLIP_RECT, height));
static_assert(std::is_same_v<decltype(&IGI_SListDisplayText), SListDrawCallback>);
static_assert(std::is_same_v<decltype(&IGI_SListDisplayUnit), SListDrawCallback>);
static_assert(std::is_same_v<decltype(&IGI_SListDisplayBld), SListDrawCallback>);
static_assert(std::is_same_v<decltype(&TxtWnd_DrawItem), SListDrawCallback>);

#ifdef DARKREIGN_RUNTIME_DATA
auto& mutable_bitmap_definitions() noexcept {
    static auto definitions = original_data::igi_bitmap_records;
    return definitions;
}
auto& runtime_timing_marker_direction() noexcept {
    static int direction = original_data::igi_timing_marker_direction;
    return direction;
}
const auto& bitmap_definitions() noexcept { return mutable_bitmap_definitions(); }

#ifdef DARKREIGN_PORTMASTER
void draw_pad_focus(const HudFocusTarget& target) {
    const auto luminance = [](const SavedVideoColor& color) {
        return 54 * color.red + 183 * color.green + 19 * color.blue;
    };
    int dark = 0, light = 0, accent = -1;
    for (int i = 1; i < 256; ++i) {
        const auto& color = saved_video_palette[i];
        const int brightness = luminance(color);
        if (brightness < luminance(saved_video_palette[dark])) dark = i;
        if (brightness > luminance(saved_video_palette[light])) light = i;
        // Prefer a bright white, cyan or yellow over a saturated primary.
        if (color.green >= 160 && std::max(color.red, color.blue) >= 160 &&
            (accent < 0 || brightness > luminance(saved_video_palette[accent]))) accent = i;
    }
    if (accent >= 0) light = accent;
    auto* buffer = Backbuf_GetBackbuffer();
    const int width = target.right - target.left, height = target.bottom - target.top;
    const bool double_outline = width > 2 && height > 2;
    Graph_BmpHollowBox(buffer, nullptr, nullptr, target.left, target.top, width, height,
                       double_outline ? dark : light);
    if (double_outline)
        Graph_BmpHollowBox(buffer, nullptr, nullptr, target.left + 1, target.top + 1, width - 2, height - 2, light);
}
#endif
#else
auto igi_bitmap_definitions = original_data::igi_bitmap_records;
const auto& bitmap_definitions() noexcept { return igi_bitmap_definitions; }
int timing_marker_direction = original_data::igi_timing_marker_direction;
#endif
int resource_segment_scale{}, reservoir_size{}, maximum_reservoir_capacity{};
int previous_tooltip_x{}, previous_tooltip_y{};
std::uint32_t tooltip_deadline_tick{};
char prerequisite_names_buffer[30 * 64]{};
char timing_text[0x50]{}, tooltip_text[0x100]{};
std::uint8_t building_placement_status[0x190]{};

struct HighlightScratch {
    int color, center_x, top_y, half_width, bottom_offset, bar_half_width;
    int size, stride, start_x, counter;
    char label[0x100];
};
HighlightScratch unit_highlight{}, building_highlight{};
int building_world_x{}, building_world_y{};
TILE_BITMAP graphics_storage[29]{};
inline auto& graphics() noexcept { return graphics_storage; }
TILE_BITMAP static_frames_storage[8]{};
inline auto& static_frames() noexcept { return static_frames_storage; }
Message messages_storage[5]{};
inline auto& messages() noexcept { return messages_storage; }
inline auto& message_count() noexcept { return ::dk::igi_shared.message_count; }
std::uint8_t redraw_storage{};
inline auto& redraw() noexcept { return redraw_storage; }
std::uint8_t redraw_backdrop_storage{};
inline auto& redraw_backdrop() noexcept { return redraw_backdrop_storage; }
inline int& view_x() noexcept { return ::dk::view_pixel_origin.x; }
inline int& view_y() noexcept { return ::dk::view_pixel_origin.y; }
inline int& tile_view_x() noexcept { return ::dk::view_tile_coordinates.x; }
inline int& tile_view_y() noexcept { return ::dk::view_tile_coordinates.y; }
inline int& local_team() noexcept { return ::dk::g_viewing_team; }
inline auto& bridges_hidden() noexcept { return ::dk::igi_shared.bridges_hidden; }
inline auto& bridge_override() noexcept { return ::dk::g_igi_action_mode; }
inline auto& hover_zone() noexcept { return ::dk::igi_shared.hover_zone; }
unsigned mouse_buttons_storage{};
inline auto& mouse_buttons() noexcept { return mouse_buttons_storage; }
inline auto& popup() noexcept { return ::dk::igi_shared.popup; }
int text_width_storage{};
inline auto& text_width() noexcept { return text_width_storage; }
SList* text_list_storage{};
inline auto& text_list() noexcept { return text_list_storage; }
inline int& japanese() noexcept { return ::dk::g_latin_fonts; }
inline auto& message_clip() noexcept { return ::dk::map_clip_rectangle; }
inline auto& minimap_ref() noexcept { return ::dk::igi_shared.minimap_origin_y; }
inline auto& minimap_left() noexcept { return ::dk::igi_shared.minimap_screen_y; }
inline auto& minimap_origin_x() noexcept { return ::dk::igi_shared.minimap_origin_x; }
inline auto& minimap_screen_x() noexcept { return ::dk::igi_shared.minimap_screen_x; }
inline auto& warning_percent() noexcept { return ::dk::health_thresholds[1]; }
inline auto& critical_percent() noexcept { return ::dk::health_thresholds[0]; }
std::uint8_t scroll_latch_storage{};
inline auto& scroll_latch() noexcept { return scroll_latch_storage; }
inline auto& scroll_speed() noexcept { return ::dk::igi_shared.scroll_speed; }
struct EdgeScrollState {
    bool initialized = false;
    std::chrono::steady_clock::time_point last_time{};
    double accum_x = 0.0;
    double accum_y = 0.0;
    double ramp = 0.0;
};
EdgeScrollState edge_scroll_state{};
inline auto& mouse_x() noexcept { return ::dk::igi_shared.mouse_x; }
inline auto& mouse_y() noexcept { return ::dk::igi_shared.mouse_y; }
inline auto& display_flags() noexcept { return ::dk::igi_shared.display_flags; }
inline auto& mfd_mode() noexcept { return ::dk::igi_shared.mfd_mode; }
std::uint32_t next_minimap_update_storage{};
inline auto& next_minimap_update() noexcept { return next_minimap_update_storage; }
inline auto& mfd_tab() noexcept { return ::dk::igi_shared.mfd_tab; }
inline auto& multiplayer_message() noexcept { return ::dk::game_message_slots[19]; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }
inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }

void require(bool valid, int line, const char* file, const char* expression) {
    if (!valid) ::dk::Debug_Assert(line, file, expression);
}

template<class... Args>
void error(int severity, int line, const char* file, const char* format, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(severity, format, args...);
}

int add(int a, int b) { return std::bit_cast<int>(static_cast<unsigned>(a) + static_cast<unsigned>(b)); }
int sub(int a, int b) { return std::bit_cast<int>(static_cast<unsigned>(a) - static_cast<unsigned>(b)); }
int mul(int a, int b) { return std::bit_cast<int>(static_cast<unsigned>(a) * static_cast<unsigned>(b)); }
int magnitude(int value) { return value < 0 ? sub(0, value) : value; }

int health_color(int hp, int maximum) {
    if (maximum <= 0 || mul(warning_percent(), maximum) / 100 < hp) return 25;
    return mul(critical_percent(), maximum) / 100 < hp ? 24 : 22;
}

bool unit_on_screen(const UNIT* unit) {
    require(unit != nullptr, 0x24E, original_data::str_005D0A9C, original_data::str_005D0A98);
    const int max_x = add(tile_view_x(), Map_ViewTileXSize());
    const int max_y = add(tile_view_y(), Map_ViewTileYSize());
    const auto visible = [max_x, max_y](int x, int y) {
        return x >= tile_view_x() && x <= max_x && y >= tile_view_y() && y <= max_y;
    };
    return visible(unit->tile_x, unit->tile_y) ||
        visible(unit->movement_words[5], unit->movement_words[6]);
}

int screen_to_x(int x) {
    const unsigned combined = (static_cast<unsigned>(view_x()) & 0xFFFF0000U) |
        static_cast<std::uint16_t>(add(view_x(), x));
    if (static_cast<int>(static_cast<std::uint16_t>(combined)) < mul(map_width(), 24)) return std::bit_cast<int>(combined);
    const unsigned clamped = (static_cast<unsigned>(map_width()) & 0xFFFF0000U) |
        static_cast<std::uint16_t>(mul(map_width(), 24));
    return std::bit_cast<int>(clamped - 1U);
}

int screen_to_y(int y) {
    const int value = sub(add(view_y(), y), 32);
    const int limit = map_height();
    if (static_cast<std::uint16_t>(value) < mul(limit, 24)) return value;
    const unsigned clamped = (static_cast<unsigned>(limit) & 0xFFFF0000U) |
        static_cast<std::uint16_t>(mul(limit, 24));
    return std::bit_cast<int>(clamped - 1U);
}

void copy(const TILE_BITMAP* source, int x, int y, int sx, int sy, int width, int height) {
    Graph_BmpCopy(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, source, sx, sy, width, height);
}

void line(int x, int y, int end_x, int end_y, int color, const GRAPH_CLIP_RECT* clip = nullptr) {
    Graph_BmpLine(Backbuf_GetBackbuffer(), clip, nullptr, x, y, end_x, end_y, color);
}

void point(int x, int y, int color) {
    Graph_BmpPoint(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, color);
}

void fill(int x, int y, int width, int height, int color) {
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, width, height, color);
}

void draw_build_background(const GameplayLayout& layout) {
    fill(448 + layout.right_dx, 64, 192, layout.build_list_h, 0);
    const auto& bar = bitmap_definitions()[15];
    copy(&graphics()[15], 448 + layout.right_dx, layout.build_bar_y, 0, 0, bar.width, bar.height);
}

void draw_sidebar_filler(const GameplayLayout& layout, int start_y) {
    const int end_y = 342 + layout.bottom_dy;
    constexpr int slice_h = 150;
    for (int y = start_y; y < end_y; y += slice_h)
        copy(&graphics()[7], layout.view_w, y, 0, 70, 192, (std::min)(slice_h, end_y - y));
}

void sunken_frame(int left, int top, int right, int bottom) {
    line(left, top, right, top, 7);
    line(left, top, left, bottom, 7);
    line(right, top, right, bottom, 12);
    line(left, bottom, right, bottom, 12);
    point(left, bottom, 9);
    point(right, top, 9);
    point(right, bottom, 14);
}

void tip_box(int x, int y, int width, int height) {
    const int right = sub(add(x, width), 1), bottom = sub(add(y, height), 1);
    line(x, y, right, y, 68);
    line(x, y, x, bottom, 68);
    line(right, y, right, bottom, 66);
    line(x, bottom, right, bottom, 66);
    fill(add(x, 1), add(y, 1), sub(width, 2), sub(height, 2), 0);
}

template<class... Args>
void trace(int severity, int line, const char* file, const char* format, Args... args) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(severity, format, args...);
}

int standard_display_offset(int index) {
    require(index >= 0 && index < 99, 0x272, original_data::str_005D0AD8, original_data::str_005D0AC0);
    const auto& zone = igi_zones()[index];
    require(!zone.kind, 0x273, original_data::str_005D0B24, original_data::str_005D0AFC);
    if (!zone.available) return 3;
    if (zone.value == 1) return 2;
    if (index == hover_zone()) return (mouse_buttons() & 1) ? 2 : 1;
    return 0;
}

bool minimap_available(const TEAM& team) {
    return team.command_point_load > 0 && team.resources[2].supply >= team.resources[2].usage;
}

const std::uint8_t* team_palette(int team) {
    const auto index = static_cast<unsigned>(teams()[team].colour);
    return palette_remaps + (index << 8);
}

struct ListIcon {
    const std::uint8_t* pixels;
    int width, height, encoding;
};

ListIcon list_icon(const SPRITE* sprite) {
    return {Sprite_Pixmap(sprite, 0, 0), Sprite_XSize(sprite), Sprite_YSize(sprite), Sprite_Caps(sprite)};
}

void draw_list_icon(const ListIcon& art, int x, int y, const GRAPH_CLIP_RECT* clip, const std::uint8_t* palette, int effect) {
    Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), clip, nullptr, add(x, 9), add(y, 2), art.pixels,
        art.width, art.height, palette, art.encoding, effect);
}

UNIT* list_builder(BUILDING* building) {
    return UnitId_Ptr(&building->team_units[local_team()]);
}

void draw_builder_plan(const ListIcon& art, int x, int y, const GRAPH_CLIP_RECT* clip, PrereqId id,
                       UNIT* builder, const std::uint8_t* palette) {
    // Both original callers forward EAX from UnitId_Ptr directly into EDX.
    const int plan = ::dk::IGI_GetPlanType(id, builder);
    const int effect = plan == 0 || plan == 2;
    if (plan == 0) palette = (::dk::palette_remaps + 0xC00);
    else if (plan == 2) palette = (::dk::palette_remaps + 0xA00);
    draw_list_icon(art, x, y, clip, palette, effect);
    if (builder && builder->current_order.kind == 4) {
        const auto& spy = builder->current_order.data.spy;
        if (spy.command == 3 && spy.prerequisite == id)
            IGI_HorizBar(add(x, 16), add(y, 5), 32, 5, sub(spy.remaining, spy.duration), spy.remaining, 0, 24, clip);
    }
}

void list_frame(int x, int y, const GRAPH_CLIP_RECT* clip, int source_x, bool hovered) {
    Graph_BmpOverlay(Backbuf_GetBackbuffer(), clip, nullptr, x, y, &graphics()[16], source_x, 0, 64, 50);
    if (::dk::igi_hover.show_tooltip && hovered) {
        ::dk::igi_hover.item_x = x;
        ::dk::igi_hover.item_y = y;
        ::dk::igi_hover.item_visible = 1;
    }
}

void remove_first_message() {
    for (int i = 1; i < message_count(); ++i) {
        const char* source = messages()[i].line;
        std::memcpy(messages()[i - 1].line, source, std::strlen(source) + 1);
        messages()[i - 1].deadline = messages()[i].deadline;
    }
    if (message_count() > 0) --message_count();
}

std::uint32_t milliseconds() { return ::dk::Timer_get_ms(); }

void free_bitmap(TILE_BITMAP* bitmap) {
    dk_free(reinterpret_cast<void**>(bitmap));
    Graph_BmpDispose(bitmap);
}

} // namespace

#ifdef DARKREIGN_RUNTIME_DATA
const std::array<original_data::IgiBitmapRecord, 29>&
original_data::RuntimeIgiBitmapDefinitions() noexcept { return bitmap_definitions(); }
#endif

void IGI_DisplayMultiplayerMessages(std::uint32_t, const char* sender, const char* message) {
    GameMsg_TriggerVar(multiplayer_message(), sender, message);
    if (!(&::_stricmp)(message, original_data::str_005D0A84)) {
        ::dk::IGI_TurnDebugModeOn();
    }
}

void IGI_SetUpdateForEntireScreen() {
    IGI_SetUpdateForAllActives();
    redraw() = 1;
    redraw_backdrop() = 1;
}

#ifndef DARKREIGN_PORTMASTER
void overlay_palette_rgb(int index, float& r, float& g, float& b) noexcept {
    const int i = std::clamp(index, 0, 255);
    r = static_cast<float>(palette_components.red[i]) / 63.0f;
    g = static_cast<float>(palette_components.green[i]) / 63.0f;
    b = static_cast<float>(palette_components.blue[i]) / 63.0f;
}

void overlay_line(int x0, int y0, int x1, int y1, int color, const GRAPH_CLIP_RECT* clip) {
    if (!clip) return;
    float r{}, g{}, b{};
    overlay_palette_rgb(color, r, g, b);
    Video_AddOverlayLine(static_cast<float>(x0) + 0.5f, static_cast<float>(y0) + 0.5f,
                         static_cast<float>(x1) + 0.5f, static_cast<float>(y1) + 0.5f,
                         1.15f, r, g, b, 0.92f,
                         clip->x, clip->y, clip->width, clip->height);
}
#endif

void IGI_VertBar(int x, int y, int width, int height, int value, int maximum, int color, const GRAPH_CLIP_RECT* clip) {
    maximum = (std::max)(0, maximum);
    value = std::clamp(value, 0, maximum);
#ifndef DARKREIGN_PORTMASTER
    if (clip && clip == message_clip() && width > 2 && height > 2) {
        float r{}, g{}, b{};
        overlay_palette_rgb(color, r, g, b);
        Video_AddOverlayBox(static_cast<float>(x), static_cast<float>(y),
                            static_cast<float>(width), static_cast<float>(height),
                            0.0f, 0.0f, 0.0f, 0.92f,
                            0.06f, 0.06f, 0.08f, 0.78f,
                            clip->x, clip->y, clip->width, clip->height);
        const int inner_w = width - 2;
        const int inner_h = height - 2;
        int filled = maximum ? mul(value, inner_h) / maximum : 0;
        if (value > 0 && filled <= 1) filled = 1;
        if (filled > 0) {
            Video_AddOverlayBox(static_cast<float>(x + 1), static_cast<float>(y + 1 + inner_h - filled),
                                static_cast<float>(inner_w), static_cast<float>(filled),
                                r, g, b, 0.96f, r, g, b, 0.96f,
                                clip->x, clip->y, clip->width, clip->height);
        }
        return;
    }
#endif
    Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, x, y, width, height, 0);
    width = sub(width, 2);
    height = sub(height, 2);
    if (width <= 0 || height <= 0) return;
    x = add(x, 1);
    y = add(y, 1);
    int filled = maximum ? mul(value, height) / maximum : 0;
    if (value > 0 && filled <= 1) filled = 1;
    if (filled > 0) Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, x, add(y, sub(height, filled)), width, filled, color);
    if (filled < height) Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, x, y, width, sub(height, filled), 14);
}

void IGI_HorizBar(int x, int y, int width, int height, int value, int maximum, int limit, int color, const GRAPH_CLIP_RECT* clip) {
    maximum = (std::max)(0, maximum);
    value = std::clamp(value, 0, maximum);
#ifndef DARKREIGN_PORTMASTER
    if (clip && clip == message_clip() && width > 2 && height > 2) {
        float r{}, g{}, b{};
        overlay_palette_rgb(color, r, g, b);
        Video_AddOverlayBox(static_cast<float>(x), static_cast<float>(y),
                            static_cast<float>(width), static_cast<float>(height),
                            0.0f, 0.0f, 0.0f, 0.92f,
                            0.06f, 0.06f, 0.08f, 0.78f,
                            clip->x, clip->y, clip->width, clip->height);
        const int inner_w = width - 2;
        const int inner_h = height - 2;
        int filled{};
        if (maximum > 0) {
            filled = mul(value, inner_w) / maximum;
            if (value > 0 && filled <= 1) filled = 1;
            filled = (std::max)(filled, limit);
        }
        if (filled > 0) {
            Video_AddOverlayBox(static_cast<float>(x + 1), static_cast<float>(y + 1),
                                static_cast<float>(filled), static_cast<float>(inner_h),
                                r, g, b, 0.96f, r, g, b, 0.96f,
                                clip->x, clip->y, clip->width, clip->height);
        }
        return;
    }
#endif
    Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, x, y, width, height, 0);
    width = sub(width, 2);
    height = sub(height, 2);
    if (width <= 0 || height <= 0) return;
    x = add(x, 1);
    y = add(y, 1);
    int filled{};
    if (maximum > 0) {
        filled = mul(value, width) / maximum;
        if (value > 0 && filled <= 1) filled = 1;
        filled = (std::max)(filled, limit);
    }
    if (filled > 0) Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, x, y, filled, height, color);
    if (filled < width) Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, add(x, filled), y, sub(width, filled), height, 14);
}

void IGI_PlaceGraphic(int index, int x, int y) {
    const auto& definition = bitmap_definitions()[index];
    copy(&graphics()[index], x, y, 0, 0, definition.width, definition.height);
}

void IGI_DisplaySubTitle(int y, const char* title) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto& definition = bitmap_definitions()[8];
    const int x = layout.frame_w - 1 - definition.width;
    copy(&graphics()[8], x, add(y, 3), 0, 0, definition.width, definition.height);
    Font_XPrint(x + 5, y, title, 0, 1, (::dk::palette_remaps + 0x200), nullptr, nullptr);
}

int IGI_ScreenToMapX(int y) {
    return screen_to_y(y);
}

// 0x00428AA0
int IGI_ScreenToMapHorizontal(int x) {
    return screen_to_x(x);
}

// 0x00428770
void IGI_ApproachResourceValue(int target, int* displayed) {
    const int current = *displayed;
    if (target == current) return;
    const int difference = sub(target, current);
    const int step = difference >> 4;
    *displayed = add(current, step ? step : difference > 0 ? 1 : -1);
}

int IGI_MapToScreenX(int x) {
    return sub(x, view_x());
}

int IGI_MapToScreenY(int y) {
    return add(sub(y, view_y()), 32);
}

void IGI_ScrToMapTile(int x, int y, std::uint16_t* tile_x, std::uint16_t* tile_y) {
    *tile_x = static_cast<std::uint16_t>(screen_to_x(x)) / 24;
    *tile_y = static_cast<std::uint16_t>(screen_to_y(y)) / 24;
}

UNIT* IGI_GetUnitAtMapXY(int x, int y) {
    const int min_x = sub(x, 12), min_y = sub(y, 12);
    const int max_x = add(x, 12), max_y = add(y, 12);
    const int xc = max_x / 24, yc = max_y / 24;
    for (int column = xc - 1; column < xc + 1; ++column) {
        for (int row = yc - 1; row < yc + 1; ++row) {
            if (!Map_ValidLocation(column, row)) continue;
            for (int level = 0; level < 3; ++level) {
                auto* unit = Units_UnitAtMapLevel(level, column, row);
                if (!unit) continue;
                const int px = unit->pixel_x, py = unit->pixel_y;
                if (px >= min_x && px <= max_x && py >= min_y && py <= max_y) return unit;
            }
        }
    }
    return nullptr;
}

BUILDING* IGI_GetBuildingAtMapXY(int x, int y) {
    if (!Fog_Visible(add(x, 12) / 24, add(y, 12) / 24, local_team())) return nullptr;
    auto* building = Build_IsBuildingAtXY(x, y);
    if (building && (building->type->flags & 0x100U) && bridges_hidden() && !bridge_override()) return nullptr;
    return building;
}

int IGI_UnitOnScreen(const UNIT* unit) {
    return unit_on_screen(unit);
}

void IGI_CentredText(const char* string, int x, int y, int font, const GRAPH_CLIP_RECT* clip) {
    Font_XPrint(sub(x, Font_Width(string, font) / 2), y, string, 0, font, ::dk::palette_remaps, clip, nullptr);
}

int IGI_GetStandardDisplayOffset(int index) {
    return standard_display_offset(index);
}

std::uint8_t IGI_NeedsUpdate(int index) {
    return igi_zones()[index].update;
}

void IGI_ZoneUpdateOn(int index) {
    igi_zones()[index].update = 1;
}

void IGI_ZoneUpdateOff(int index) {
    igi_zones()[index].update = 0;
}

void IGI_DispSunkenBox(int x, int y, int width, int height, int color) {
    const int right = sub(add(x, width), 1), bottom = sub(add(y, height), 1);
    sunken_frame(x, y, right, bottom);
    fill(add(x, 1), add(y, 1), sub(width, 2), sub(height, 2), color);
}

void IGI_DispTipBox(int x, int y, int width, int height) {
    tip_box(x, y, width, height);
}

void IGI_BoxedText(int x, int y, const char* string) {
    const int height = add(Font_Height(1), 4);
    const int width = add(Font_Width(string, 1), 6);
    IGI_DispSunkenBox(x, y, width, height, 0);
    Font_XPrint(add(x, 3), add(y, 2), string, 0, 0, ::dk::palette_remaps, nullptr, nullptr);
}

void IGI_TipBoxToLeftPlusPrereqs(int x, int y, int tip_x, const char* string, std::uint16_t prerequisite) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    char* names[30]{};
    auto* buffer = ::dk::prerequisite_names_buffer;
    for (unsigned i = 0; i < std::size(names); ++i) names[i] = buffer + i * 64;
    int required{}, makers{};
    PREREQ_GetRequirements(prerequisite, static_cast<std::uint8_t>(local_team()), names, &required, &makers);
    int prereq_width = 0, prereq_height = 2;
    const auto measure = [&](int i) {
        if (!names[i]) return;
        const auto* name = buffer + i * 64;
        if (Font_Width(name, 1) > prereq_width) prereq_width = Font_Width(name, 1);
        prereq_height = add(prereq_height, add(Font_Height(1), 2));
    };
    int first_maker = 0;
    for (; first_maker < required; ++first_maker) measure(first_maker);
    for (int i = 0; i < makers; ++i) measure(first_maker + i);
    const int width = add(Font_Width(string, 1), 6);
    const int height = add(Font_Height(1), 4);
    const int left = std::clamp(x - width, 0, (std::max)(0, layout.frame_w - width));
    const int top = std::clamp(y - height / 2, 0, (std::max)(0, layout.frame_h - height));
    tip_box(left, top, width, height);
    Font_XPrint(add(left, 3), add(top, 2), string, 0, 1, (::dk::palette_remaps + 0x300), nullptr, nullptr);
    line(x, y, tip_x, y, 66);
    if (required || makers) {
        prereq_width = add(prereq_width, 6);
        const int right = sub(left, 11);
        const int details_x = std::clamp(right - prereq_width, 0, (std::max)(0, layout.frame_w - prereq_width));
        const int details_y = std::clamp(top, 0, (std::max)(0, layout.frame_h - 6 - prereq_height));
        tip_box(details_x, details_y, prereq_width, prereq_height);
        line(right, y, left, y, 66);
        int row = 0;
        const auto print = [&](int i) {
            if (!names[i]) return;
            const int step = add(Font_Height(1), 2);
            const int line_y = add(add(details_y, 2), mul(step, row++));
            Font_XPrint(add(details_x, 3), line_y, names[i], 0, 1, (::dk::palette_remaps + 0x100), nullptr, nullptr);
        };
        for (int i = 0; i < required; ++i) print(i);
        for (int i = 0; i < makers; ++i) print(first_maker + i);
    }
    IGI_SetUpdateForEntireScreen();
}

void IGI_TipBoxToLeft(int x, int y, int tip_x, const char* string) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const int width = add(Font_Width(string, 1), 6);
    const int height = add(Font_Height(1), 4);
    const int left = std::clamp(x - width, 0, (std::max)(0, layout.frame_w - width));
    const int top = std::clamp(y - height / 2, 0, (std::max)(0, layout.frame_h - height));
    IGI_DispTipBox(left, top, width, height);
    Font_XPrint(add(left, 3), add(top, 2), string, 0, 1, (::dk::palette_remaps + 0x300), nullptr, nullptr);
    line(x, y, tip_x, y, 66);
    IGI_SetUpdateForEntireScreen();
}

void IGI_ButtonBarTip(int index, const char* string) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto& zone = igi_zones()[index];
    const int width = add(Font_Width(string, 1), 6);
    const int height = add(Font_Height(1), 4);
    const int anchor_x = zone.left + (zone.right - zone.left + 1) / 3;
    const int x = std::clamp(anchor_x, 0, (std::max)(0, layout.frame_w - width));
    const int y = std::clamp(zone.bottom + 20, 0, (std::max)(0, layout.frame_h - height));
    IGI_DispTipBox(x, y, width, height);
    Font_XPrint(add(x, 3), add(y, 2), string, 0, 1, (::dk::palette_remaps + 0x300), nullptr, nullptr);
    line(add(anchor_x, 5), zone.bottom, add(x, 5), y, 66);
    IGI_SetUpdateForEntireScreen();
}

void IGI_DisplayBorder(int left, int top, int right, int bottom, int mode) {
    const int width = sub(right, left), height = sub(bottom, top);
    const int inner_x = add(left, 3), inner_y = add(top, 3);
    const int inner_width = sub(width, 6), inner_height = sub(height, 6);
    switch (mode) {
    case 0: break;
    case 1:
        Graph_BmpRemap(Backbuf_GetBackbuffer(), nullptr, nullptr, inner_x, inner_y, inner_width, inner_height,
            (::dk::palette_remaps + 0xB00));
        break;
    case 2: copy(&graphics()[7], inner_x, inner_y, 0, 0, inner_width, inner_height); break;
    case 3: fill(inner_x, inner_y, inner_width, inner_height, 0); break;
    default: trace(2, 0x3BC, original_data::str_005D0B48, original_data::str_005D0B6C); break;
    }
    const int last_x = sub(right, 24), last_y = sub(bottom, 24);
    const auto tile = [](int x, int y, int source_y) {
        Graph_BmpOverlay(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, &graphics()[9], 0, source_y, 24, 24);
    };
    for (int offset = 24; offset < sub(width, 24); offset = add(offset, 24)) {
        tile(add(left, offset), top, 96);
        tile(add(left, offset), last_y, 168);
    }
    for (int offset = 24; offset < sub(height, 24); offset = add(offset, 24)) {
        tile(left, add(top, offset), 120);
        tile(last_x, add(top, offset), 144);
    }
    tile(left, top, 0);
    tile(last_x, top, 24);
    tile(left, last_y, 48);
    tile(last_x, last_y, 72);
}

namespace { std::uint8_t nearest_colour(int r, int g, int b); }

void IGI_SListDisplayText(int, int x, int y, char* string, void*, int, int selected, SListRect* clip) {
    // Advanced: the selected row (save list, mission list, paths) gets a dark orange bar.
    if (string && selected && clip && clip->width > 0)
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), reinterpret_cast<const GRAPH_CLIP_RECT*>(clip), nullptr, clip->x, y,
                           clip->width, 12, nearest_colour(120, 60, 24));
    if (string) Font_XPrint(add(x, 2), y, string, 0, selected == 0, ::dk::palette_remaps,
        reinterpret_cast<const GRAPH_CLIP_RECT*>(clip), nullptr);
}

void IGI_SListDisplayUnit(int, int x, int y, char*, void* data, int, int, SListRect* rect) {
    const auto* type = static_cast<const UNIT_TYPE*>(data);
    const auto* clip = reinterpret_cast<const GRAPH_CLIP_RECT*>(rect);
    if (type) {
        const auto art = list_icon(type->menu_sprite);
        const auto* palette = team_palette(local_team());
        const auto id = type->prerequisite_id;
        bool has_progress = false;
        // Advanced: with several buildings selected (say a barracks and a vehicle
        // factory) every unit any of them can make is available, shown for that maker.
        BUILDING* selected = ::dk::igi_shared.building;
        if (::dk::igi_build_panel.mode != 2 && selected && selected->team == local_team() &&
            !PREREQ_CanThisMakeThat(selected->type->prerequisite_id, id, selected->team)) {
            BUILDING* maker = nullptr;
            adv::ForEachExtraBuilding(local_team(), [&](BUILDING* other) {
                if (!maker && PREREQ_CanThisMakeThat(other->type->prerequisite_id, id, other->team)) maker = other;
            });
            if (maker) selected = maker;
        }
        if (::dk::igi_build_panel.mode == 2 && selected) {
            if (auto* builder = list_builder(selected)) draw_builder_plan(art, x, y, clip, id, builder, palette);
        } else {
            int effect = 0;
            if (!PREREQ_CanMake(id, static_cast<std::uint8_t>(local_team()))) {
                palette = (::dk::palette_remaps + 0xA00);
                effect = 1;
            } else if (selected && selected->team == local_team() &&
                !PREREQ_CanThisMakeThat(selected->type->prerequisite_id, id, selected->team)) {
                palette = (::dk::palette_remaps + 0xB00);
                effect = 1;
            }
            draw_list_icon(art, x, y, clip, palette, effect);
            const int progress = AP_GetConstructionProgress(selected && selected->team == local_team() ? selected : nullptr, type->index);
            has_progress = progress > 0;
            if (has_progress) {
                Graph_BmpRadar(Backbuf_GetBackbuffer(), clip, nullptr, x, y, (&::dk::igi_static_radar), 64, 50, progress);
            }
        }
        int count{}, paused{}, any_paused{};
        bool priority = false;
        if (::dk::primary_production_queue) {
            auto* factory = selected && selected->team == local_team() ? selected : nullptr;
            AP_QueueStatus(factory, type->index, &count, &paused);
            if (!factory) {
                any_paused = AP_IsAnyConstructQueuePaused(type->index);
                factory = AP_PrimaryMakerOfThisUnitType(local_team(), type->index);
            }
            priority = factory && factory->production_paused && factory->product == type;
        } else {
            count = Units_NumberOnConstructQueue(type->index);
        }
        if (has_progress) count = add(count, 1);
        if (count > 0 || priority) {
            char label[256]{};
            const auto format = &std::sprintf;
            if (count) {
                format(label, original_data::str_005D0B94, count, paused || priority ? original_data::str_005D0B80 : any_paused ? original_data::str_005D0B88 : original_data::str_005D0B90);
            } else {
                format(label, original_data::str_005D0BA8, paused || priority ? original_data::str_005D0B9C : any_paused ? original_data::str_005D0BA0 : original_data::str_005D0BA4);
            }
            Font_XPrint(add(x, 11), add(y, 2), label, 0, 0, ::dk::palette_remaps, clip, nullptr);
        }
    }
    const bool hovered = Mouse_Shown() && data && ::dk::igi_hover.item == data;
    list_frame(x, y, clip, hovered ? (mouse_buttons() & 1U ? 128 : 64) : 0, hovered);
}

void IGI_SListDisplayBld(int, int x, int y, char*, void* data, int, int, SListRect* rect) {
    const auto* type = static_cast<const BUILDING_TYPE*>(data);
    const auto* clip = reinterpret_cast<const GRAPH_CLIP_RECT*>(rect);
    if (type) {
        const auto art = list_icon(type->damaged_sprite);
        const auto* palette = team_palette(local_team());
        const auto id = type->prerequisite_id;
        if (::dk::igi_build_panel.mode == 3) {
            if (auto* selected = ::dk::igi_shared.building) {
                if (auto* builder = list_builder(selected)) draw_builder_plan(art, x, y, clip, id, builder, palette);
            }
        } else {
            auto*& selected = ::dk::igi_shared.first_unit;
            require(selected != nullptr, 0x54F, original_data::str_005D0BC0, original_data::str_005D0BAC);
            int effect = 1;
            if (!PREREQ_CanMake(id, static_cast<std::uint8_t>(local_team()))) {
                palette = (::dk::palette_remaps + 0xA00);
            } else if (!PREREQ_CanThisMakeThat(selected->type->prerequisite_id, id, selected->team)) {
                palette = (::dk::palette_remaps + 0xB00);
            } else {
                palette = team_palette(local_team());
                effect = 0;
            }
            draw_list_icon(art, x, y, clip, palette, effect);
        }
    }
    const bool placing = bridge_override() == 9 && type && type == &native_building_types()[::dk::igi_build_panel.selected_type];
    const bool hovered = Mouse_Shown() && data && ::dk::igi_hover.item == data;
    const int source_x = placing ? 128 : hovered ? (mouse_buttons() & 1U ? 128 : 64) : 0;
    list_frame(x, y, clip, source_x, hovered);
}

void IGI_RemoveFirstMessage() {
    remove_first_message();
}

void IGI_AddMessage(const char* message) {
    if (message_count() > 0 && std::strcmp(message, messages()[message_count() - 1].line) == 0) return;
    if (message_count() >= 5) remove_first_message();
    const auto copy_message = &std::strncpy;
    copy_message(messages()[message_count()].line, message, 254);
    const auto deadline = milliseconds() + 15000U;
    messages()[message_count()].deadline = deadline;
    ++message_count();
}

void IGI_DisplayMessages() {
    if (!message_count()) return;
    if (milliseconds() > messages()[0].deadline) remove_first_message();
    for (int i = 0; i < message_count(); ++i) {
        const bool use_japanese = japanese() != 0;
        Font_XPrint(use_japanese ? 20 : 10, add(mul(Font_Height(1), i), 50), messages()[i].line,
            use_japanese ? 0 : 432, 1, ::dk::palette_remaps, message_clip(), nullptr);
    }
}

void TxtWnd_DrawItem(int, int x, int y, char* string, void*, int, int selected, SListRect* clip) {
    if (!string || !*string || !Font_Width(string, japanese() == 0)) return;
    const int start_x = x;
    const int space_width = japanese() ? ::dk::font_width_bytes(1)[0x57] : Font_Width(original_data::str_005D0BE4, 1);
    char* owned = dk_strdup(string);
    auto* cursor = owned;
    int tabs = 0;
    while (*cursor) {
        auto* field = cursor;
        while (*cursor && *cursor != '\t') ++cursor;
        if (*cursor == '\t') {
            ++tabs;
            *cursor++ = '\0';
        }
        const auto* colors = !japanese() && selected ? (::dk::palette_remaps + 0x300) : ::dk::palette_remaps;
        Font_XPrint(x, y, field, 700, japanese() == 0, colors, reinterpret_cast<const GRAPH_CLIP_RECT*>(clip), nullptr);
        if (*cursor) {
            int advance = sub(static_cast<int>(cursor - field), tabs);
            if (!advance || (advance & 7)) advance = add(advance & ~7, 8);
            x = add(start_x, mul(space_width, advance));
        }
    }
    dk_free(reinterpret_cast<void**>(&owned));
}

void TxtWnd_CreateWindowFromFile(int index, const char* path, const char* fallback) {
    if (IGI_ZoneEnabled(index)) TxtWnd_CloseWindow(0);
    auto& zone = igi_zones()[index];
    const int height = Font_Height(0);
    auto* list = SList_Create(zone.left + 20, zone.top + 28, zone.right - 20, zone.bottom - 26,
        0, height, &::dk::TxtWnd_DrawItem, nullptr);
    SList_Clear(list);
    struct NativeFile;
    const auto open = &std::fopen;
    const auto get_line = &std::fgets;
    const auto close = &std::fclose;
    int widest = 0;
    if (auto* file = open(path, original_data::str_005D0BE8)) {
        char buffer[256]{};
        while (get_line(buffer, sizeof(buffer), file)) {
            const auto length = std::strlen(buffer);
            if (length && buffer[length - 1] == '\n') buffer[length - 1] = '\0';
            const int width = add(Font_Width(buffer, 0), 5);
            widest = (std::max)(widest, width);
            SList_Add(list, -4, buffer, nullptr, 0, width);
        }
        close(file);
    } else {
        SList_Add(list, -4, fallback, nullptr, 0, 140);
    }
    SList_SetColumns(list, 1, widest);
    zone.list = list;
    IGI_ChangeZoneEnabled(index, 1);
    popup() = index;
}

void TxtWnd_CreateWindowFromBRFFile(const char* path, int briefing) {
    if (IGI_ZoneEnabled(3)) TxtWnd_CloseWindow(0);
    auto& zone = igi_zones()[3];
    const int left = zone.left + 20, right = zone.right - 20;
    text_width() = right - left;
    const int height = Font_Height(0);
    auto* list = SList_Create(left, zone.top + 25, right, zone.bottom - 20,
                              0, height, &::dk::TxtWnd_DrawItem, nullptr);
    text_list() = list;
    SList_Clear(list);
    if (!::dk::brf_loadbriefing(
            path, briefing, text_width(), (japanese() ? &::dk::TxtWnd_BrfFontWidth : &::dk::TxtWnd_BrfJapaneseFontWidth),
            &::dk::TxtWnd_BrfAddLine)) {
        SList_Add(text_list(), -4, ::dk::igi_localized_labels[49], nullptr, 0, text_width());
    }
    if (::dk::NET_multiplay()) {
        if (::dk::brf_rulecount() > 0) {
            SList_Add(text_list(), -4, original_data::str_005D0BEC, nullptr, 0, text_width());
        }
        SList_Add(text_list(), -4, original_data::str_005D0BF0, nullptr, 0, text_width());
        SList_Add(text_list(), -4, original_data::str_005D0BF8, nullptr, 0, text_width());
        ::dk::brf_enumrules(&::dk::TxtWnd_AddRules);
    }
    zone.list = text_list();
    IGI_ChangeZoneEnabled(3, 1);
    popup() = 3;
}

int TxtWnd_BrfFontWidth(int character) {
    return ::dk::font_width_bytes(1)[character];
}

int TxtWnd_BrfJapaneseFontWidth(int character) {
    return Font_WidthChar(1, static_cast<std::uint8_t>(character), 0);
}

void TxtWnd_BrfAddLine(const char* line) {
    SList_Add(text_list(), -4, line, nullptr, 0, text_width());
}

int TxtWnd_AddRules(const char* line, int) {
    SList_Add(text_list(), -4, line, nullptr, 0, text_width());
    return 1;
}

void TxtWnd_CloseWindow(int) {
    auto& zone = igi_zones()[3];
    SList_Destroy(zone.list);
    zone.list = nullptr;
    IGI_ChangeZoneEnabled(3, 0);
    popup() = 0;
}

int IGI_IsPopupWindowActive() {
    return popup() == 3;
}

void IGI_TotalUnitsInGame(char* output) {
    int total{};
    for (const auto& team : teams()) total = add(total, team.unit_count);
    const auto format = &std::sprintf;
    if (display_flags() & 1U) {
        format(output, original_data::str_005D0BFC, teams()[0].unit_count, teams()[1].unit_count, teams()[2].unit_count,
            teams()[3].unit_count, teams()[4].unit_count, teams()[5].unit_count, teams()[6].unit_count,
            teams()[7].unit_count, teams()[8].unit_count, total);
    } else {
        format(output, original_data::str_005D0C40, total);
    }
}

void IGI_DisplayFpsInfo() {
    auto& last_tick = ::dk::igi_frame_timing.last_tick;
    auto& samples = ::dk::igi_frame_timing.samples;
    auto& elapsed = ::dk::igi_frame_timing.elapsed;
    auto& total_elapsed = ::dk::igi_frame_timing.total_elapsed;
    auto& frame_ms = ::dk::igi_frame_timing.frame_ms;
    auto& frame_rate = ::dk::igi_frame_timing.frame_rate;
    auto& average_frame_rate = ::dk::igi_frame_timing.average_frame_rate;
    if (!last_tick) last_tick = milliseconds();
    const auto elapsed_ticks = milliseconds() - last_tick;
    elapsed = static_cast<float>(elapsed_ticks);
    if (elapsed_ticks > 0) {
        total_elapsed += elapsed;
        ++samples;
        if (samples && samples % 15 == 0) {
            frame_ms = elapsed;
            frame_rate = static_cast<float>(1000.0 / elapsed);
            average_frame_rate = static_cast<float>(1000.0 / (static_cast<double>(total_elapsed) / samples));
        }
    }
    if (display_flags() & 8U) {
        const auto format = &std::sprintf;
        auto* buffer = ::dk::timing_text;
        auto print = [buffer](int y) {
            Font_XPrint(10, y, buffer, 0, 0, ::dk::palette_remaps, message_clip(), nullptr);
        };
        const auto allocated = ::dk::Debug_MemoryAllocated();
        format(buffer, original_data::str_005D0C50, allocated);
        print(300);
        IGI_TotalUnitsInGame(buffer);
        print(315);
        format(buffer, original_data::str_005D0C60, native_building_count());
        print(330);
        format(buffer, original_data::str_005D0C70, static_cast<double>(frame_ms));
        print(395);
        format(buffer, original_data::str_005D0C80, static_cast<double>(frame_rate));
        print(410);
        format(buffer, original_data::str_005D0C90, static_cast<double>(average_frame_rate));
        print(425);
        if (Sound_CdTrack()) {
            const auto seconds = audio::music_seconds_remaining();
            format(buffer, original_data::str_005D0CA0, Sound_CdTrack(), seconds / 60U, seconds % 60U);
            print(440);
        }
#ifdef DARKREIGN_RUNTIME_DATA
        auto& marker = mutable_bitmap_definitions().back().other;
        auto& direction = runtime_timing_marker_direction();
#else
        auto& marker = igi_bitmap_definitions.back().other;
        auto& direction = timing_marker_direction;
#endif
        const int marker_x = mul(marker, 10);
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, marker_x, 477, 10, 3, 22);
        const int delta = direction;
        marker = add(marker, delta);
        if (marker > 43 || marker < 0) direction = sub(0, delta);
    }
    last_tick = milliseconds();
}

void IGI_DisplayLine(const int* x, int* y, const char* line) {
    if (line) Font_XPrint(*x, *y, line, 0, 0, ::dk::palette_remaps, nullptr, nullptr);
    *y = add(*y, add(Font_Height(0), 2));
}

void IGI_DisplayNetworkInfo() {
    if (!(display_flags() & 0x40U)) return;
    const auto print = [](int x, int y, const char* line) {
        Font_XPrint(x, y, line, 0, 0, ::dk::palette_remaps, nullptr, nullptr);
        Font_Height(0);
    };
    if (!::dk::NET_multiplay()) {
        print(10, 467, original_data::str_005D0CF0);
        return;
    }
    char buffer[256]{};
    const auto format = &std::sprintf;
    const int round = ::dk::NET_ROUND_get_number();
    format(buffer, original_data::str_005D0CB8, round);
    print(10, 467, buffer);
    for (int slot = 0; slot < 8; ++slot) {
        const int ping = ::dk::NET_SLOT_get_ping(slot);
        const int future = ::dk::NET_ROUND_get_future(slot);
        const int received = ::dk::NET_ROUND_get_recv(slot);
        const int valid = ::dk::NET_SLOT_valid(slot);
        const bool second = slot >= 4;
        format(buffer, second ? original_data::str_005D0CD8 : original_data::str_005D0CC0, slot, valid, received, future, ping);
        print(100 + (slot % 4) * 80, second ? 467 : 452, buffer);
    }
}

void IGI_DisplayDebugInfo() {
    IGI_DisplayFpsInfo();
    IGI_DisplayNetworkInfo();
    if (!(display_flags() & 0x10U)) return;
    const int tile_x = ::dk::igi_hover.tile_x;
    const auto* hover_unit = ::dk::igi_hover.unit;
    const int tile_y = ::dk::igi_hover.tile_y;
    const auto* selected_unit = ::dk::igi_shared.first_unit;
    const auto* selected_building = ::dk::igi_shared.building;
    const auto* hover_building = ::dk::igi_hover.building;
    const auto format = &std::sprintf;
    char buffer[256]{};
    const auto print = [&buffer](int y) {
        Font_XPrint(100, y, buffer, 0, 0, ::dk::palette_remaps, nullptr, nullptr);
    };
    const auto print_unit = [&](const UNIT* unit, const char* description, int y) {
        const auto flags = unit->flags;
        const auto id = unit->type->prerequisite_id;
        const int type_a = std::bit_cast<int>(unit->behavior[0]), type_b = std::bit_cast<int>(unit->behavior[1]),
            type_c = std::bit_cast<int>(unit->behavior[2]);
        const int equivalents = PREREQ_HowManyEquivalent(id, unit->team);
        const int count = PREREQ_HowMany(id, unit->team);
        format(buffer, description, unit->tile_x, unit->tile_y, unit->id,
            std::bit_cast<int>(unit->detection_state[1]), std::bit_cast<int>(unit->detection_state[0]),
            unit->movement_order, unit->current_order.kind, count, equivalents,
            type_a, type_b, type_c, -static_cast<int>((flags >> 6) & 1U), -static_cast<int>((flags >> 7) & 1U),
            -static_cast<int>((flags >> 8) & 1U));
        print(y);
    };
    const auto print_building = [&](const BUILDING* building, const char* description, int y, bool selected) {
        const auto id = building->type->prerequisite_id;
        const int extra = selected ? std::bit_cast<int>(building->health_flags) : 0;
        const auto team = static_cast<std::uint8_t>(building->team);
        const int equivalents = PREREQ_HowManyEquivalent(id, team);
        const int count = PREREQ_HowMany(id, team);
        if (selected) {
            format(buffer, description, building->tile_x, building->tile_y, building->id,
                building->resources[0].stored, building->resources[1].stored, building->category, count, equivalents, extra);
        } else {
            format(buffer, description, building->tile_x, building->tile_y, building->id,
                building->resources[0].stored, building->resources[1].stored, building->category, count, equivalents);
        }
        print(y);
    };
    const auto& team = teams()[local_team()];
    format(buffer, original_data::str_005D0D0C, team.side, team.command_point_supply, team.command_point_capacity,
        team.command_point_percent, static_cast<unsigned long>(team.credits),
        team.resources[2].supply, team.resources[2].usage);
    print(330);
    int y = add(Font_Height(0), 332);
    if (Mouse_Shown() && hover_zone() == 37) {
        if (tile_x < map_width() && tile_y < map_height()) {
            const auto effect = (Line_GetElement(tile_x, tile_y, original_data::str_005D0D38, 0x7B1)->height_word & 0x3E0) >> 5;
            const auto altitude = Line_GetElement(tile_x, tile_y, original_data::str_005D0D5C, 0x7B1)->height_word & 0x1F;
            format(buffer, original_data::str_005D0D80, tile_x, tile_y, altitude, effect);
            print(y);
        }
        y = add(y, add(Font_Height(0), 2));
        if (hover_unit) print_unit(hover_unit, original_data::str_005D0DB0, y);
        y = add(y, add(Font_Height(0), 2));
        if (hover_building) print_building(hover_building, original_data::str_005D0E00, y, false);
        Font_Height(0);
    }
    if (selected_unit) print_unit(selected_unit, original_data::str_005D0E30, 390);
    y = add(Font_Height(0), 392);
    if (selected_building) print_building(selected_building, original_data::str_005D0E80, y, true);
    y = add(y, add(Font_Height(0), 2));
    format(buffer, original_data::str_005D0EB8, static_cast<unsigned long>(::dk::display_cycle_count),
        static_cast<unsigned long>(g_timer_cycles));
    print(y);
    y = add(y, add(Font_Height(0), 2));
    format(buffer, original_data::str_005D0ED8, std::bit_cast<int>(tactics_timing.network_interval),
        tactics_timing.frame_interval, std::bit_cast<int>(tactics_timing.round_elapsed),
        tactics_timing.budget, tactics_timing.last_frame, tactics_timing.frame_delta);
    print(y);
    Font_Height(0);
}

void IGI_DisplayResourceBars() {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto& team = teams()[::dk::igi_resource_team];
    auto& resource = ::dk::igi_resource_supply;
    auto& capacity = ::dk::maximum_reservoir_capacity;
    capacity = 0;
    resource = 0;
    for (auto* building = team.building_head; building; building = building->team_next) {
        if (!building->type->resources[0].generation) {
            resource = (std::max)(building->resources[0].stored, resource);
            capacity = (std::max)(building->type->resources[0].capacity, capacity);
        }
    }
    const auto smooth = [](int& current, int target) {
        if (target == current) return;
        const int difference = sub(target, current);
        const int step = difference >> 4;
        current = add(current, step ? step : (difference > 0 ? 1 : -1));
    };
    auto& displayed_head = ::dk::igi_resource_bar_head;
    auto& displayed_tail = ::dk::igi_resource_bar_tail;
    auto& displayed_resource = ::dk::igi_resource_bar_displayed;
    smooth(displayed_head, team.resources[2].usage);
    smooth(displayed_tail, team.resources[2].supply);
    smooth(displayed_resource, resource);
    const int increment = mul(::dk::resource_segment_scale, 5);
    int segments = 5, scale = increment;
    while (scale < displayed_head || scale < displayed_tail) {
        segments = add(segments, 5);
        scale = add(scale, increment);
    }
    require(scale > 0, 0x823, original_data::str_005D0F20, original_data::str_005D0F14);
    require(segments > 0, 0x824, original_data::str_005D0F50, original_data::str_005D0F44);
    int color = 138;
    if (displayed_head > displayed_tail) color = mul(displayed_head / 100, 70) < displayed_tail ? 24 : 22;
    const int left = 596 + layout.right_dx;
    const int bottom = 473 + layout.bottom_dy;
    const int level = sub(bottom, (std::max)(1, mul(displayed_tail, 81) / scale));
    const int source_x = displayed_head > 0 && level == bottom - 1 && color == 22 &&
        ::dk::display_cycle_count % 40 < 10 ? 52 : 0;
    const auto& zone = igi_zones()[39];
    copy(&graphics()[5], zone.left, zone.top, source_x, 0, 52, 104);
    fill(left, bottom - 81, 17, 81, 14);
    fill(left, level, 17, sub(bottom, level), color);
    const int unit = mul(scale / segments, 81);
    if (unit / scale >= 4 && segments > 1) {
        int target = unit;
        for (int i = 1; i < segments; ++i, target = add(target, unit)) {
            const int y = sub(bottom, (std::max)(1, target / scale));
            line(left, y, left + 3, y, 93);
            if (y < bottom - 1) line(left, add(y, 1), left + 3, add(y, 1), 0);
        }
    }
    const int mark = sub(bottom, (std::max)(1, mul(displayed_head, 81) / scale));
    line(left, mark, left + 16, mark, 15);
    if (mark < bottom - 1) line(left, add(mark, 1), left + 16, add(mark, 1), 0);
    IGI_VertBar(624 + layout.right_dx, 391 + layout.bottom_dy, 11, 83, displayed_resource, capacity, 26, nullptr);
}

void IGI_DisplayFlagMap(int label, int tile_x, int tile_y) {
    const int x = IGI_MapToScreenX(mul(tile_x, 24)), y = IGI_MapToScreenY(mul(tile_y, 24));
    line(sub(x, 15), y, add(x, 15), y, 22, message_clip());
    line(x, sub(y, 15), x, add(y, 15), 22, message_clip());
    const auto* string = Team_GetPlayerNameString(label);
    Font_XPrint(sub(x, 15), sub(y, 15), string, 0, 1, ::dk::palette_remaps, message_clip(), nullptr);
}

void IGI_DisplayWaypoint(const WAYPOINT* waypoint, std::uint8_t style) {
    require(waypoint != nullptr, 0x8AC, original_data::str_005D0F78, original_data::str_005D0F74);
    int color{};
    if (waypoint->action == 0) color = 138;
    else if (waypoint->action == 1) color = 22;
    else trace(1, 0x8B3, original_data::str_005D0F9C, original_data::str_005D0FC0);
    const int x = IGI_MapToScreenX(mul(waypoint->x, 24)), y = IGI_MapToScreenY(mul(waypoint->y, 24));
    const auto* clip = message_clip();
    Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, x - 6, y - 6, 12, 12, 0);
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, x - 5, y - 5, 10, 10, color);
    if (style) Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, x - 10, y - 10, 20, 20, style == 2 ? 15 : color);
}

void IGI_DisplayTrail(const TRAIL* trail, std::uint8_t style) {
    require(trail != nullptr, 0x8DF, original_data::str_005D0FDC, original_data::str_005D0FD8);
    int previous_x{}, previous_y{}, color{}, index = 1;
    bool connected = false;
    for (const auto* waypoint = trail->head; waypoint; waypoint = waypoint->next, ++index) {
        if (waypoint->action == 0) color = 138;
        else if (waypoint->action == 1) color = 22;
        else trace(1, 0x8EA, original_data::str_005D1000, original_data::str_005D1024);
        const int x = IGI_MapToScreenX(mul(waypoint->x, 24)), y = IGI_MapToScreenY(mul(waypoint->y, 24));
        if (connected) line(x, y, previous_x, previous_y, style == 1 ? 22 : 24, message_clip());
        if (waypoint->action == 0) {
            previous_x = x;
            previous_y = y;
            connected = true;
        }
        const auto* box_clip = message_clip();
        Graph_BmpHollowBox(Backbuf_GetBackbuffer(), box_clip, nullptr, x - 6, y - 6, 12, 12, 0);
        const auto* fill_clip = message_clip();
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), fill_clip, nullptr, x - 5, y - 5, 10, 10, color);
        char buffer[16]{};
        (&std::sprintf)(buffer, original_data::str_005D103C, index);
        Font_XPrint(x + 9, y - 5, buffer, 0, 1, ::dk::palette_remaps, message_clip(), nullptr);
    }
}

int IGI_GetMMX(int coordinate) {
    const int value = (std::max)(1, add(minimap_ref(), sub(coordinate, minimap_left())));
    return value < map_height() ? value : sub(map_height(), 1);
}

// 0x0042BDD0
int IGI_GetMinimapTileX(int coordinate) {
    const int position = (std::max)(1, add(minimap_origin_x(), sub(coordinate, minimap_screen_x())));
    return position < map_width() ? position : sub(map_width(), 1);
}

void IGI_InitMiniMap() {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    auto* terrain = &igi_terrain_minimap;
    auto* minimap = &igi_minimap;
    if (!Graph_BmpCreate(terrain, map_width(), map_height(), nullptr)) error(3, 0x95B, original_data::str_005D10A8, original_data::str_005D10CC);
    if (!Graph_BmpCreate(minimap, map_width(), map_height(), nullptr)) error(3, 0x960, original_data::str_005D10E4, original_data::str_005D1108);
    const auto width = static_cast<std::uint16_t>((std::min)(map_width(), 130));
    const auto height = static_cast<std::uint16_t>((std::min)(map_height(), 127));
    ::dk::igi_minimap_width = width;
    ::dk::igi_minimap_height = height;
    const auto x = static_cast<std::uint16_t>((130 - width) / 2 + 453 + layout.right_dx);
    const auto y = static_cast<std::uint16_t>((127 - height) / 2 + 348 + layout.bottom_dy);
    minimap_screen_x() = x;
    minimap_left() = y;
    auto* clip = (&::dk::igi_minimap_clip);
    clip->width = width;
    clip->x = x;
    clip->y = y;
    clip->height = height;
    minimap_origin_x() = 0;
    minimap_ref() = 0;
    for (int tile_x = 0; tile_x < map_width(); ++tile_x) {
        for (int tile_y = 0; tile_y < map_height(); ++tile_y) {
            const auto color = static_cast<std::uint8_t>(Terrain_ShadedAverageSeenTileColor(tile_x, tile_y));
            terrain->pixels[add(mul(tile_y, map_width()), tile_x)] = color;
        }
    }
    Graph_BmpFill(minimap, nullptr, nullptr, 0);
}

void IGI_BuildingOnSmallMap(MINI_BUILDING* mini) {
    const auto& item = *mini;
    const auto* building = BuildId_Ptr(&mini->building);
    const auto* selected = ::dk::igi_shared.building;
    const int color = building && building == selected ? 15 :
        item.team < 8 ? teams()[item.team].palette_colour : 24;
    const auto* bitmap = &igi_minimap;
    for (int x = item.x; x < add(item.x, item.width); ++x) {
        for (int y = item.y; y < add(item.y, item.height); ++y) {
            bitmap->pixels[add(mul(y, map_width()), x)] = static_cast<std::uint8_t>(color);
        }
    }
}

namespace {
// Advanced: screen point just above a unit's selection box (same maths as
// IGI_DoUnitBorder), for marks drawn over units.
bool unit_head_point(UNIT* unit, int& x, int& y) {
    if (!unit || !unit->primary_part || !unit->primary_part->element || !unit_on_screen(unit)) return false;
    const auto* element = unit->primary_part->element;
    const auto* sprite = Sortdisp_GetSprite(element);
    int hotspot_x{}, hotspot_y{};
    Sprite_Hotspot(sprite, 0, Sortdisp_GetFrame(element), Sortdisp_GetOrientation(element), &hotspot_x, &hotspot_y);
    x = unit->pixel_x - tile_view_x() * 24 - ::dk::view_subtile_offset.x - hotspot_x + Sprite_XSize(sprite) / 2;
    y = unit->pixel_y - tile_view_y() * 24 - ::dk::view_subtile_offset.y - hotspot_y + 28;
    return true;
}

// A small shield (the user's hold icon) over units that hold position.
#include "adv_holdmark.inc"
void draw_icon(const std::uint32_t* pixels, int sheet_width, int frame_width, int height, int frame, int x, int y);

void display_hold_marks() {
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, local_team(), 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) {
        int x{}, y{};
        if (unit->current_order.kind == 18 && unit_head_point(unit, x, y)) {
            // Advanced: the unit's mission (patrol / harass / search and destroy) over its head.
            const auto mode = unit->current_order.data.words[0];
            if (mode < 3) {
                const char* name = igi_zones()[0x2F + mode].caption;
                const int top = y - Font_Height(1) - (adv::Hold_Active(unit) ? kHoldMarkHeight + 5 : 2);
                Font_XPrint(x - Font_Width(name, 1) / 2, top, name, 0, 1, (::dk::palette_remaps + 0x300),
                            message_clip(), nullptr);
            }
        }
        if (!adv::Hold_Active(unit) || !unit_head_point(unit, x, y)) continue;
        // Keep off the top bar and the side panel (they are not redrawn every frame).
        if (y - kHoldMarkHeight - 3 < 32 || x + kHoldMarkWidth / 2 >= Video_OffScreenXSize() - 192) continue;
        // Frames 1-2-3-2, one cycle a second.
        constexpr int kSequence[]{0, 1, 2, 1};
        const int frame = kSequence[(Timer_get_ms() / 250U) % 4U];
        draw_icon(kHoldMark, kHoldMarkWidth * kHoldMarkFrames, kHoldMarkWidth, kHoldMarkHeight, frame,
                  x - kHoldMarkWidth / 2, y - kHoldMarkHeight - 3);
    }
}

// Advanced: range circle for selected artillery (units that can fire indirectly).
int artillery_range(UNIT* unit) {
    if (!unit || unit->team != local_team()) return 0;
    for (auto* part = unit->primary_part; part; part = part->next)
        if (part->type && Parts_CanTypeFireIndirect(part->type)) return Units_UnitMaxWeaponRange(unit);
    return 0;
}

void draw_smooth_translucent_circle(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                    int cx, int cy, int radius, std::uint8_t color, float max_alpha) {
    if (!bitmap || !bitmap->pixels || !clip || radius <= 0 || max_alpha <= 0.0f) return;
    const int left = std::max(clip->x, 0);
    const int top = std::max(clip->y, 0);
    const int right = std::min(clip->x + clip->width, bitmap->width);
    const int bottom = std::min(clip->y + clip->height, bitmap->height);
    if (left >= right || top >= bottom) return;

    constexpr float half_width = 1.25f;
    const float r = static_cast<float>(radius);
    const float inner_r = std::max(0.0f, r - half_width);
    const float outer_r = r + half_width;
    const int outer_int = static_cast<int>(std::ceil(outer_r));
    if (right <= cx - outer_int || left > cx + outer_int || bottom <= cy - outer_int || top > cy + outer_int) return;

    const int fg_r = palette_components.red[color] >> 1;
    const int fg_g = palette_components.green[color] >> 1;
    const int fg_b = palette_components.blue[color] >> 1;
    const auto plot = [&](int px, int py, float alpha) {
        if (px < left || px >= right || py < top || py >= bottom) return;
        auto& dst = bitmap->pixels[py * bitmap->width + px];
        const std::uint8_t bg = dst;
        const int bg_r = palette_components.red[bg] >> 1;
        const int bg_g = palette_components.green[bg] >> 1;
        const int bg_b = palette_components.blue[bg] >> 1;
        const float inv = 1.0f - alpha;
        const int r5 = std::clamp(static_cast<int>(bg_r * inv + fg_r * alpha + 0.5f), 0, 31);
        const int g5 = std::clamp(static_cast<int>(bg_g * inv + fg_g * alpha + 0.5f), 0, 31);
        const int b5 = std::clamp(static_cast<int>(bg_b * inv + fg_b * alpha + 0.5f), 0, 31);
        dst = rgb555_palette_indices[(r5 << 10) | (g5 << 5) | b5];
    };

    const int u_limit = static_cast<int>(std::ceil(outer_r * 0.70710678f)) + 1;
    for (int u = 0; u <= u_limit; ++u) {
        const float u_sq = static_cast<float>(u * u);
        const float v_max_sq = outer_r * outer_r - u_sq;
        if (v_max_sq < 0.0f) break;
        const float v_min_sq = inner_r * inner_r - u_sq;
        const int v_start = std::max(u, v_min_sq > 0.0f ? static_cast<int>(std::floor(std::sqrt(v_min_sq))) : 0);
        const int v_end = static_cast<int>(std::ceil(std::sqrt(v_max_sq)));
        for (int v = v_start; v <= v_end; ++v) {
            const float dist = std::abs(std::sqrt(u_sq + static_cast<float>(v * v)) - r);
            if (dist >= half_width) continue;
            const float t = 1.0f - dist / half_width;
            const float alpha = max_alpha * t * t * (3.0f - 2.0f * t);
            if (alpha <= 0.01f) continue;
            plot(cx + u, cy + v, alpha);
            if (v != 0) plot(cx + u, cy - v, alpha);
            if (u != 0) plot(cx - u, cy + v, alpha);
            if (u != 0 && v != 0) plot(cx - u, cy - v, alpha);
            if (u != v) {
                plot(cx + v, cy + u, alpha);
                if (u != 0) plot(cx + v, cy - u, alpha);
                if (v != 0) plot(cx - v, cy + u, alpha);
                if (u != 0 && v != 0) plot(cx - v, cy - u, alpha);
            }
        }
    }
}

void display_artillery_ranges() {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &g_selected_units);
    const auto* clip = message_clip();
#ifndef DARKREIGN_PORTMASTER
    const float r = static_cast<float>(palette_components.red[92]) / 63.0f;
    const float g = static_cast<float>(palette_components.green[92]) / 63.0f;
    const float b = static_cast<float>(palette_components.blue[92]) / 63.0f;
#endif
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        const int range = artillery_range(unit);
        if (range <= 0) continue;
        const int x = unit->pixel_x - tile_view_x() * 24 - ::dk::view_subtile_offset.x;
        const int y = unit->pixel_y - tile_view_y() * 24 - ::dk::view_subtile_offset.y + 32;
#ifndef DARKREIGN_PORTMASTER
        if (clip) {
            Video_AddOverlayRing(static_cast<float>(x), static_cast<float>(y),
                                 static_cast<float>(range * 24 + 12), 1.6f,
                                 r, g, b, 0.5f,
                                 clip->x, clip->y, clip->width, clip->height);
        }
#else
        draw_smooth_translucent_circle(Backbuf_GetBackbuffer(), clip, x, y, range * 24 + 12, 92, 0.5f);
#endif
    }
}

void display_artillery_ranges_on_minimap(int left, int top) {
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &g_selected_units);
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        const int range = artillery_range(unit);
        if (range > 0)
            Graph_BmpCircle(Backbuf_GetBackbuffer(), &::dk::igi_minimap_clip, nullptr, left + unit->tile_x,
                            top + unit->tile_y, range, 92);
    }
}
} // namespace

void IGI_UpdateMiniMap() {
    auto* bitmap = &igi_minimap;
    if (Key_Pressed(0x2C)) {
        Graph_BmpFilledBox(bitmap, nullptr, nullptr, 0, 0, map_width(), map_height(), 0);
    } else {
        Graph_BmpCopy(bitmap, nullptr, nullptr, 0, 0, &igi_terrain_minimap, 0, 0, map_width(), map_height());
    }
    Swaves_DrawMini(bitmap);
    VORTEX_UpdateMinimap(bitmap);
    Build_IterateDisplayableMiniBuildings(IGI_BuildingOnSmallMap);
    ITERATOR iterator{};
    const auto index = [](const UNIT* unit) {
        return add(mul(unit->tile_y, map_width()), unit->tile_x);
    };
    Iterate_UnitInitAll(&iterator);
    while (const auto* unit = Iterate_UnitNext(&iterator)) {
        const int team = local_team();
        if (!unit->visibility[team]) continue;
        if (unit->action_state[0] == 3 && unit->team != local_team()) continue;
        bitmap->pixels[index(unit)] = static_cast<std::uint8_t>(teams()[unit->known_team[team]].palette_colour);
    }
    Iterate_UnitInitList(&iterator, &g_selected_units);
    while (const auto* unit = Iterate_UnitNextList(&iterator)) bitmap->pixels[index(unit)] = 15;
    Fog_DisplaySmall(bitmap, 16, local_team());
}

int IGI_GetHealthColour(int hp, int maximum) {
    return health_color(hp, maximum);
}

void IGI_DoUnitBorder(UNIT* unit, std::uint8_t hovered) {
    if (auto* building = BuildId_Ptr(&unit->service_building)) {
        IGI_DoBuildingBorder(building, hovered);
        return;
    }
    if (!unit_on_screen(unit)) return;
    const auto* type = unit->type;
    auto& color = ::dk::unit_highlight.color;
    color = 0;
    const int team = unit->team;
    if (team == local_team()) {
        const auto& side = teams()[team];
        if ((unit->flags & 0x80U) && (!side.emp_active || side.emp_cooldown)) {
            color = hovered || unit == ::dk::igi_shared.first_unit ? 15 : 93;
        } else {
            color = 138;
        }
    } else {
        switch (Team_GetRelation(local_team(), team)) {
        case 1: color = 22; break;
        case 2: color = 24; break;
        case 4: color = 138; break;
        }
    }
    require(unit->primary_part->element != nullptr, 0x100F, original_data::str_005D12BC, original_data::str_005D12A4);
    const int width = Sprite_XSize(Sortdisp_GetSprite(unit->primary_part->element));
    const int height = Sprite_YSize(Sortdisp_GetSprite(unit->primary_part->element));
    const auto* element = unit->primary_part->element;
    int hotspot_x{}, hotspot_y{};
    const int rotation = Sortdisp_GetOrientation(element);
    const int frame = Sortdisp_GetFrame(element);
    const auto* sprite = Sortdisp_GetSprite(element);
    Sprite_Hotspot(sprite, 0, frame, rotation, &hotspot_x, &hotspot_y);
    auto& center_x = ::dk::unit_highlight.center_x;
    auto& top_y = ::dk::unit_highlight.top_y;
    auto& half_width = ::dk::unit_highlight.half_width;
    auto& bottom_offset = ::dk::unit_highlight.bottom_offset;
    auto& bar_half_width = ::dk::unit_highlight.bar_half_width;
    center_x = add(sub(sub(sub(unit->pixel_x, mul(tile_view_x(), 24)), ::dk::view_subtile_offset.x), hotspot_x), width / 2);
    half_width = width / 2;
    top_y = add(sub(sub(sub(unit->pixel_y, mul(tile_view_y(), 24)), ::dk::view_subtile_offset.y), hotspot_y), 28);
    bottom_offset = add(height, 4);
    bar_half_width = mul(half_width / 3, 2);
    auto* label = ::dk::unit_highlight.label;
    const auto format = &std::sprintf;
    const auto print = [label](int x, int y) {
        Font_XPrint(x, y, label, 0, 1, ::dk::palette_remaps, message_clip(), nullptr);
    };
    const auto print_centered = [&](int y) {
        const auto* clip = message_clip();
        const int x = center_x;
        Font_XPrint(sub(x, Font_Width(label, 1) / 2), y, label, 0, 1, ::dk::palette_remaps, clip, nullptr);
    };
    if (hovered && ::dk::igi_hover.show_tooltip) {
        format(label, original_data::str_005D12E0, type->description);
        print_centered(sub(top_y, 14));
    }
    const int left = sub(center_x, half_width), right = add(center_x, half_width);
    const int bar_left = sub(center_x, bar_half_width), bar_right = add(center_x, bar_half_width);
    const int bar_width = add(mul(bar_half_width, 2), 1);
    const int bottom = add(top_y, bottom_offset);
#ifndef DARKREIGN_PORTMASTER
    const auto border_line = overlay_line;
#else
    const auto border_line = line;
#endif
    border_line(left, add(top_y, 1), sub(bar_left, 1), add(top_y, 1), color, message_clip());
    border_line(right, add(top_y, 1), add(bar_right, 1), add(top_y, 1), color, message_clip());
    border_line(left, add(top_y, 2), left, add(top_y, 8), color, message_clip());
    border_line(right, add(top_y, 2), right, add(top_y, 8), color, message_clip());
    border_line(left, add(bottom, 2), sub(bar_left, 1), add(bottom, 2), color, message_clip());
    border_line(right, add(bottom, 2), add(bar_right, 1), add(bottom, 2), color, message_clip());
    border_line(left, add(bottom, 1), left, sub(bottom, 5), color, message_clip());
    border_line(right, add(bottom, 1), right, sub(bottom, 5), color, message_clip());
    const int hp = unit->hp, max_hp = type->max_hp;
    const int hp_color = unit->action_state[3] ? 27 : health_color(hp, max_hp);
    IGI_HorizBar(bar_left, top_y, bar_width, 4, hp, max_hp, 1, hp_color, message_clip());

    int value{}, maximum{}, extra_color{};
    const int owner = unit->team;
    if (owner == local_team() || Team_AgreedRelation(owner, local_team(), 4)) {
        const auto* live_type = unit->type;
        const auto flags = live_type->flags;
        if (live_type->decoy_mode == 1) {
            value = std::bit_cast<int>(unit->health_state[1]);
            maximum = live_type->decoy_duration;
            extra_color = 27;
        } else if (flags & 0x20U) {
            maximum = live_type->spike_cooldown;
            value = sub(maximum, unit->control_cooldown);
            extra_color = 93;
        } else if ((flags & 0x400000U) && (unit->flags & 0x20U)) {
            maximum = live_type->weapon_charge_time;
            value = sub(maximum, std::bit_cast<int>(unit->health_state[2]));
            extra_color = 93;
        } else {
            value = Units_AmmoLeft(unit);
            maximum = Units_AmmoMax(unit);
            extra_color = 26;
        }
    }
    if (maximum) IGI_HorizBar(bar_left, bottom, bar_width, 4, value, maximum, 0, extra_color, message_clip());
    else border_line(bar_left, add(bottom, 2), bar_right, add(bottom, 2), color, message_clip());
    if (unit->team == local_team()) {
        const int resource = unit->detection_state[1] ? 1 : 0;
        maximum = type->resource_transport[resource][0];
        if (maximum) {
            value = std::bit_cast<int>(unit->detection_state[resource]);
            IGI_VertBar(sub(left, 1), add(top_y, 9), 4, sub(bottom_offset, 14), value, maximum, resource ? 24 : 26, message_clip());
        }
        if (unit->action_state[0] == 1) {
            if (Units_HoldHowMany(unit) > 0) {
                if (const auto* cargo = Units_ListGetFirst(&unit->targets)) {
                    const int cargo_color = teams()[cargo->team].palette_colour;
                    maximum = unit->action_state[1];
                    IGI_HorizBar(bar_left, add(bottom, 7), bar_width, 4, sub(maximum, unit->action_state[2]), maximum, 0,
                        cargo_color, message_clip());
                }
            }
        } else if (const int slots = type->hold_slots) {
            auto& size = ::dk::unit_highlight.size;
            auto& stride = ::dk::unit_highlight.stride;
            auto& start_x = ::dk::unit_highlight.start_x;
            auto& counter = ::dk::unit_highlight.counter;
            size = std::clamp(mul(half_width, 2) / slots, 3, 20);
            stride = add(size, 2);
            start_x = add(center_x, sub(2, mul(slots, stride)) / 2);
            const int held = Units_HoldHowMany(unit);
            for (counter = 0; counter < slots; ++counter) {
                const int x = add(start_x, mul(stride, counter)), y = add(add(top_y, bottom_offset), 7);
                Graph_BmpFilledBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, x, y, size, 4, held > counter ? 22 : 138);
                Graph_BmpHollowBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, x, y, size, 4, 0);
            }
        }
    }
    int group = -1;
    for (int i = 0; i < 10 && group != -2; ++i) {
        if (unit->group_flags[i]) group = group == -1 ? i : -2;
    }
    *label = '\0';
    if (group >= 0) format(label, original_data::str_005D12E8, (group + 1) % 10);
    else if (group == -2) std::memcpy(label, original_data::str_005D12EC, 2);
    if (*label) print(add(add(center_x, half_width), 4), sub(add(top_y, bottom_offset), 8));
    if (display_flags() & 0x10U) {
        const int ammo = Units_AmmoLeft(unit);
        format(label, original_data::str_005D12F0, unit->hp, ammo);
        print(add(add(center_x, half_width), 5), add(top_y, bottom_offset / 2));
        format(label, original_data::str_005D12F8, type->mass);
        print_centered(add(add(top_y, bottom_offset), 12));
        if (const auto slots = type->hold_slots) {
            format(label, original_data::str_005D12FC, slots, type->hold_mass);
            print_centered(add(add(top_y, bottom_offset), 24));
        }
    }
}

void IGI_DoBuildingBorder(BUILDING* building, std::uint8_t hovered) {
    auto& color = ::dk::building_highlight.color;
    color = 0;
    if (!Build_OnScreen(building)) return;
    const auto* type = building->type;
    if (building->team == local_team()) {
        // Advanced: buildings selected together with the primary one look selected too.
        bool extra = false;
        adv::ForEachExtraBuilding(local_team(), [&](BUILDING* other) { extra = extra || other == building; });
        color = building == ::dk::igi_shared.building || extra ? 93 : 7;
    } else {
        switch (Team_GetRelation(local_team(), building->team)) {
        case 1: color = 22; break;
        case 2: color = 24; break;
        case 4: color = 138; break;
        }
    }
    auto& world_x = ::dk::building_world_x;
    auto& world_y = ::dk::building_world_y;
    auto& center_x = ::dk::building_highlight.center_x;
    auto& top_y = ::dk::building_highlight.top_y;
    auto& half_width = ::dk::building_highlight.half_width;
    auto& bottom_offset = ::dk::building_highlight.bottom_offset;
    auto& bar_half_width = ::dk::building_highlight.bar_half_width;
    auto& counter = ::dk::building_highlight.counter;
    int right{}, bottom{};
    Sortdisp_GetExtent(building->overlays[0]->element, &world_x, &world_y, &right, &bottom);
    center_x = add(sub(building->overlays[0]->x_extent / 2, view_x()), world_x);
    top_y = add(sub(world_y, view_y()), 32);
    if (building->team == local_team() && color == 93) {
        // Advanced: a selected building gets the same white corner box as a selected unit.
        const int box_left = sub(world_x, view_x()), box_top = add(sub(world_y, view_y()), 32);
        const int box_right = add(box_left, building->overlays[0]->x_extent);
        const int box_bottom = add(box_top, building->overlays[0]->y_extent);
        const std::uint8_t corner = building == ::dk::igi_shared.building || !::dk::igi_shared.building ? 15 : 93;
        const int arm_x = (std::min)(10, building->overlays[0]->x_extent / 4);
        const int arm_y = (std::min)(10, building->overlays[0]->y_extent / 4);
#ifndef DARKREIGN_PORTMASTER
        const auto corner_line = overlay_line;
#else
        const auto corner_line = line;
#endif
        corner_line(box_left, box_top, add(box_left, arm_x), box_top, corner, message_clip());
        corner_line(box_left, box_top, box_left, add(box_top, arm_y), corner, message_clip());
        corner_line(box_right, box_top, sub(box_right, arm_x), box_top, corner, message_clip());
        corner_line(box_right, box_top, box_right, add(box_top, arm_y), corner, message_clip());
        corner_line(box_left, box_bottom, add(box_left, arm_x), box_bottom, corner, message_clip());
        corner_line(box_left, box_bottom, box_left, sub(box_bottom, arm_y), corner, message_clip());
        corner_line(box_right, box_bottom, sub(box_right, arm_x), box_bottom, corner, message_clip());
        corner_line(box_right, box_bottom, box_right, sub(box_bottom, arm_y), corner, message_clip());
    }
    const auto hotspot = [building](int id) {
        const auto* element = building->overlays[0]->element;
        const int rotation = Sortdisp_GetOrientation(element);
        const int frame = Sortdisp_GetFrame(element);
        const auto* sprite = Sortdisp_GetSprite(element);
        SPRITE_HOTSPOT place{};
        Sprite_HotspotInfo(sprite, id, frame, rotation, &place);
        return place;
    };
    if (const int id = building->type->status_id; id != -1) {
        const auto place = hotspot(id);
        center_x = add(sub(place.x, view_x()), world_x);
        top_y = add(add(sub(place.y, view_y()), world_y), 32);
    }
    half_width = building->overlays[0]->x_extent / 2;
    bottom_offset = building->overlays[0]->y_extent;
    bar_half_width = mul(half_width / 3, 2);
    if (const int id = building->type->status_detail_id; id != -1) {
        const auto place = hotspot(id);
        bar_half_width = magnitude(add(sub(sub(view_x(), place.x), world_x), center_x));
        bottom_offset = magnitude(sub(add(sub(sub(view_y(), place.y), world_y), top_y), 32));
        half_width = mul(bar_half_width / 2, 3);
    }

    auto* label = ::dk::building_highlight.label;
    const auto format = &std::sprintf;
    const auto print_label = [&](int y, const GRAPH_CLIP_RECT* clip) {
        const int x = center_x;
        Font_XPrint(sub(x, Font_Width(label, 1) / 2), y, label, 0, 1, ::dk::palette_remaps, clip, nullptr);
    };
    // Advanced: an own factory that is producing shows only the product's name
    // (display_production_labels), not its own name on top of it.
    const bool producing = building->team == local_team() && building->category == 6 && building->product;
    if (hovered && ::dk::igi_hover.show_tooltip && !producing) {
        if (building->team == local_team()) {
            format(label, original_data::str_005D1310, type->description,
                building->primary_maker ? original_data::str_005D1304 : original_data::str_005D130C);
        } else {
            const auto* name_type = type->unpack_version;
            format(label, original_data::str_005D1318, (name_type ? name_type : type)->description);
        }
        const auto* clip = message_clip();
        const int y = top_y;
        const int height = Font_Height(1);
        print_label(sub(y, height), clip);
    }
    const int left = sub(center_x, half_width), right_x = add(center_x, half_width);
    const int y = add(top_y, bottom_offset);
#ifndef DARKREIGN_PORTMASTER
    const auto bld_line = overlay_line;
#else
    const auto bld_line = line;
#endif
    bld_line(left, add(y, 2), sub(sub(center_x, bar_half_width), 1), add(y, 2), color, message_clip());
    bld_line(right_x, add(y, 2), add(add(center_x, bar_half_width), 1), add(y, 2), color, message_clip());
    bld_line(left, add(y, 2), sub(left, 3), sub(y, 5), color, message_clip());
    bld_line(right_x, add(y, 2), add(right_x, 3), sub(y, 5), color, message_clip());
    if (building->team == local_team()) {
        // Advanced: an own building shows its group number (M: several) like a unit.
        const int group = IGI_AdvBuildingGroupOf(building);
        char group_label[8]{};
        if (group >= 0) format(group_label, original_data::str_005D12E8, (group + 1) % 10);
        else if (group == -2) std::memcpy(group_label, original_data::str_005D12EC, 2);
        if (*group_label)
            Font_XPrint(add(right_x, 6), sub(y, 14), group_label, 0, 1, ::dk::palette_remaps, message_clip(), nullptr);
    }
    int maximum = type->max_hp;
    const int badge_width = add(mul(bar_half_width, 2), 1);
    const int badge_left = sub(center_x, bar_half_width);
    IGI_HorizBar(badge_left, y, badge_width, 4, building->hp, maximum, 0, health_color(building->hp, maximum), message_clip());
    if (building->team == local_team() || Team_AgreedRelation(building->team, local_team(), 4)) {
        counter = 0;
        for (; counter < 4; ++counter) {
            const auto* unit = UnitId_Ptr(&building->occupants[counter]);
            if (!unit || !(unit->type->flags & 0x400000U) || !(unit->flags & 0x20U)) continue;
            maximum = unit->type->weapon_charge_time;
            if (maximum > 0) {
                IGI_HorizBar(badge_left, sub(y, 6), badge_width, 4, sub(maximum, std::bit_cast<int>(unit->health_state[2])), maximum, 0, 93, message_clip());
            }
            break;
        }
    }
    maximum = type->resources[0].capacity;
    if (maximum > 0 && (building->team == local_team() || type->resources[0].generation > 0)) {
        const int height = bottom_offset / 2;
        IGI_VertBar(sub(left, 4), sub(add(top_y, height), 5), 4, height, building->resources[0].stored, maximum, 26, message_clip());
    }
    maximum = type->resources[1].capacity;
    if (maximum > 0 && (building->team == local_team() || type->resources[1].generation > 0)) {
        const int height = bottom_offset / 2;
        IGI_VertBar(add(right_x, 1), sub(add(top_y, height), 5), 4, height, building->resources[1].stored, maximum, 24, message_clip());
    }
    if (Team_AgreedRelation(building->team, local_team(), 4)) {
        if (const int slots = type->hold_slots) {
            auto& size = ::dk::building_highlight.size;
            auto& stride = ::dk::building_highlight.stride;
            auto& start_x = ::dk::building_highlight.start_x;
            size = std::clamp(mul(half_width, 2) / slots, 3, 20);
            stride = add(size, 2);
            start_x = add(center_x, sub(2, mul(slots, stride)) / 2);
            const int held = Build_HoldHowMany(building);
            for (counter = 0; counter < slots; ++counter) {
                const int x = add(start_x, mul(stride, counter)), top = add(add(top_y, bottom_offset), 9);
                Graph_BmpFilledBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, x, top, size, 4, held > counter ? 22 : 138);
                Graph_BmpHollowBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, x, top, size, 4, 0);
            }
        }
        bool progress = true;
        bool format_status = true;
        const char* status{};
        switch (building->category) {
        case 1: status = ::dk::igi_localized_labels[27]; break;
        case 2: status = ::dk::igi_localized_labels[26]; break;
        case 3: case 12: case 13: status = ::dk::igi_localized_labels[28]; break;
        case 4: status = ::dk::igi_localized_labels[31]; break;
        case 5: status = ::dk::igi_localized_labels[32]; break;
        case 6:
            format_status = false;
            *label = '\0'; // Advanced: drawn by display_production_labels for every producing factory
            break;
        case 7: status = ::dk::igi_localized_labels[29]; break;
        case 8: status = ::dk::igi_localized_labels[30]; progress = false; break;
        case 9: status = ::dk::igi_localized_labels[34]; progress = false; break;
        case 10: status = ::dk::igi_localized_labels[35]; break;
        case 11: status = ::dk::igi_localized_labels[33]; break;
        default: format_status = false; *label = '\0'; break;
        }
        if (format_status) format(label, status);
        if (*label) {
            print_label(top_y, message_clip());
            if (progress) {
                maximum = building->action_total_ticks;
                const int value = sub(maximum, building->action_remaining_ticks);
                const auto* clip = message_clip();
                const int height = Font_Height(0);
                IGI_HorizBar(sub(center_x, bar_half_width), add(add(top_y, height), 2), add(mul(bar_half_width, 2), 1),
                    4, value, maximum, 0, 24, clip);
            }
        }
    }
    if (building->team == local_team()) {
        const int queued = Units_QueuedOrdersForBuilding(building->id);
        if (queued > 0) {
            format(label, ::dk::igi_localized_labels[36], queued);
            const auto* clip = message_clip();
            const int height = Font_Height(1);
            print_label(add(add(top_y, height), 6), clip);
        }
        if (building->category != 7 && building->category != 2 && Build_HavePrereqsForUpgrade(building)) {
            const auto* upgrade = building->type->upgrade;
            format(label, ::dk::igi_localized_labels[37], upgrade->cost);
            print_label(sub(add(top_y, bottom_offset), 17), message_clip());
        }
    }
    if ((display_flags() & 0x10U) && type->resources[0].capacity > 0) {
        format(label, original_data::str_005D1330, type->resources[0].generation, type->resources[0].capacity,
            building->resources[0].production_percent, building->resources[0].stored);
        const auto* clip = message_clip();
        const int height = Font_Height(1);
        print_label(add(add(top_y, height), 21), clip);
    }
}

bool IGI_MiniMapAvailable() {
    return minimap_available(teams()[local_team()]);
}

void IGI_DisplayMiniMap() {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    Blip_UpdateInstances();
    const auto& team = teams()[local_team()];
    const auto& width = ::dk::igi_minimap_width;
    const auto& height = ::dk::igi_minimap_height;
    if (team.emp_active && !team.emp_cooldown) {
        const int h = height, w = width;
        const auto index = Random_NonSync(8);
        copy(&static_frames()[index], minimap_screen_x(), minimap_left(), 0, 0, w, h);
        return;
    }
    auto& origin_x = minimap_origin_x();
    auto& origin_y = minimap_ref();
    if (origin_x < 0) origin_x = 0;
    else if (origin_x > sub(map_width(), width)) origin_x = sub(map_width(), width);
    if (origin_y < 0) origin_y = 0;
    else if (origin_y > sub(map_height(), height)) origin_y = sub(map_height(), height);
    const auto* source = &igi_minimap;
    if (minimap_available(team)) {
        copy(source, minimap_screen_x(), minimap_left(), origin_x, origin_y, width, height);
    } else {
        Graph_BmpCopyXlate(Backbuf_GetBackbuffer(), nullptr, nullptr, minimap_screen_x(), minimap_left(), source,
            origin_x, origin_y, width, height, (::dk::palette_remaps + 0xA00));
    }
    if (width < 130 || height < 127) {
        const auto x = minimap_screen_x(), y = minimap_left();
        sunken_frame(static_cast<std::uint16_t>(x - 1), static_cast<std::uint16_t>(y - 1),
            static_cast<std::uint16_t>(x + width), static_cast<std::uint16_t>(y + height));
    }
    const auto arrow = [&layout](int index, int x, int y, bool vertical, bool available) {
        const auto& definition = bitmap_definitions()[index];
        const int w = vertical ? definition.width : definition.width / 2;
        const int h = vertical ? definition.height / 2 : definition.height;
        copy(&graphics()[index], x + layout.right_dx, y + layout.bottom_dy,
             available && !vertical ? w : 0, available && vertical ? h : 0, w, h);
    };
    arrow(11, 448, 403, false, origin_x > 0);
    arrow(12, 583, 403, false, origin_x < sub(map_width(), width));
    arrow(13, 510, 343, true, origin_y > 0);
    arrow(14, 510, 475, true, origin_y < sub(map_height(), height));
    const auto* clip = (&::dk::igi_minimap_clip);
    if (minimap_available(teams()[local_team()])) {
        const int x = minimap_screen_x(), y = minimap_left(), sx = origin_x, sy = origin_y;
        Blip_DrawInstances(Backbuf_GetBackbuffer(), clip, x, y, sx, sy);
    }
    if (mfd_mode() == 3) {
        if (const auto* trail = ::dk::igi_trail_panel.selected_trail) IGI_DisplayTrailOnMiniMap(trail, 1);
        const auto* draft = &g_editing_trail;
        if (Trail_PeekFirst(draft, nullptr, nullptr, nullptr, nullptr)) IGI_DisplayTrailOnMiniMap(draft, 2);
    }
    if (minimap_available(teams()[local_team()]))
        display_artillery_ranges_on_minimap(sub(minimap_screen_x(), origin_x), sub(minimap_left(), origin_y));
    const int y = add(sub(minimap_left(), origin_y), tile_view_y());
    const int x = add(sub(minimap_screen_x(), origin_x), tile_view_x());
    const int camera_w = std::min(Map_ViewTileXSize(), (Map_ViewPixelXSize() + 23) / 24);
    const int camera_h = std::min(Map_ViewTileYSize(), (Map_ViewPixelYSize() + 23) / 24);
    if (camera_w > 0 && camera_h > 0) {
        Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, x, y, camera_w, camera_h, 15);
    }
}

void IGI_DisplayTestZone(int index) {
    auto& zone = igi_zones()[index];
    if (!zone.update) return;
    IGI_DispSunkenBox(zone.left, zone.top, zone.right - zone.left + 1, zone.bottom - zone.top + 1, 0);
    zone.update = 0;
}

void IGI_DispStdBtn(int index) {
    require(index >= 0 && index < 99, 0xAC1, original_data::str_005D1138, original_data::str_005D1120);
    auto& zone = igi_zones()[index];
    require(zone.kind == 0, 0xAC2, original_data::str_005D1184, original_data::str_005D115C);
    if (!zone.update) return;
    const auto kind = static_cast<unsigned>(zone.style);
    require(kind <= 2, 0xACD, original_data::str_005D11C8, original_data::str_005D11A8);
    const int state = standard_display_offset(index);
    const auto& art = igi_button_art[kind];
    copy(&graphics()[0], zone.left, zone.top, art.source_x + art.width * state, 0, art.width, art.height);
    const auto width = static_cast<std::uint16_t>(static_cast<int>(art.text_right) - art.text_left);
    const auto* label = zone.caption;
    const auto label_width = static_cast<std::uint16_t>(Font_Width(label, 0));
    const int shift = state == 2;
    const auto x = static_cast<std::uint16_t>(zone.left + art.text_left + shift + (static_cast<int>(width) - label_width) / 2);
    const auto y = static_cast<std::uint16_t>(zone.top + art.text_y + shift);
    const auto* palette = state == 3 ? (::dk::palette_remaps + 0x500) : ::dk::palette_remaps;
    Font_XPrint(x, y, label, (std::max)(width, label_width), 1, palette, nullptr, nullptr);
    zone.update = 0;
}

void IGI_DispTopBtn(int index) {
    auto& zone = igi_zones()[index];
    if (!zone.update) return;
    int column;
    switch (index) {
    case 23: column = 0; break;
    case 24: column = 1; break;
    case 25: column = 2; break;
    case 27: column = 3; break;
    case 28: column = 4; break;
    case 29: column = 5; break;
    default: trace(1, 0xB17, original_data::str_005D11EC, original_data::str_005D1210, index); return;
    }
    const int source_x = 49 * column + 294 * standard_display_offset(index);
    copy(&graphics()[1], zone.left, 0, source_x, 0, 49, 32);
    zone.update = 0;
}

void IGI_DispMfdBtn(int index) {
    auto& zone = igi_zones()[index];
    if (!zone.update) return;
    const unsigned button = static_cast<unsigned>(sub(index, 30));
    if (button >= 6) {
        trace(1, 0xB42, original_data::str_005D1224, original_data::str_005D1248, index);
        return;
    }
    const int source_x = 64 * (button / 2) + 192 * standard_display_offset(index);
    // The pinned jump table puts Trails below Comms in the middle column.
    constexpr int source_rows[]{0, 1, 1, 0, 0, 1};
    const int source_y = 32 * source_rows[button];
    copy(&graphics()[3], zone.left, zone.top, source_x, source_y, 64, 32);
    zone.update = 0;
}

namespace {
std::uint8_t nearest_colour(int r, int g, int b);

// Advanced: Korean behaviour (Low/Medium/High) buttons drawn by the user - the
// pixels that differ from ORLMH.BMP (0.7.1's lmh_kr.h), written into the loaded
// button art in the current palette's colours when the game language is Korean.
#include "adv_lmh_kr.inc"
void apply_korean_behaviour_buttons() {
    static const bool korean = adv::GetString("Game", "Language", "en") == "ko";
    if (!korean) return;
    auto& art = graphics()[25];
    if (!art.pixels || art.width != 270 || art.height != 22) return;
    static const std::uint8_t* patched = nullptr;
    static std::uint32_t palette_sum = 0;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    std::uint32_t sum = 0;
    for (const auto value : palette) sum = sum * 31U + value;
    if (patched == art.pixels && sum == palette_sum) return;
    patched = art.pixels;
    palette_sum = sum;
    for (const auto& pixel : g_lmhkr)
        if (pixel.off < 270 * 22) art.pixels[pixel.off] = nearest_colour(pixel.r, pixel.g, pixel.b);
}
// Advanced: an orange copy of any palette colour (same brightness), for
// behaviour buttons a mission has fixed. Remap tables must be 256-byte aligned.
const std::uint8_t* orange_remap() {
    alignas(256) static std::uint8_t table[256]{};
    static std::uint32_t palette_sum = 1;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    std::uint32_t sum = 0;
    for (const auto value : palette) sum = sum * 31U + value;
    if (sum != palette_sum) {
        palette_sum = sum;
        for (int i = 0; i < 256; ++i) {
            const int lum = (palette[i * 3] * 30 + palette[i * 3 + 1] * 59 + palette[i * 3 + 2] * 11) * 4 / 100;
            table[i] = i == 0 ? 0 : nearest_colour((std::min)(255, lum * 13 / 10), lum * 3 / 4, lum / 5);
        }
    }
    return table;
}
} // namespace

void IGI_DispMiscZone(int index) {
    auto& zone = igi_zones()[index];
    if (!zone.update) return;
    const auto border = [&zone](int mode) { IGI_DisplayBorder(zone.left, zone.top, zone.right, zone.bottom, mode); };
    const auto sunken = [&zone](int expansion, int inclusive) {
        IGI_DispSunkenBox(zone.left - expansion, zone.top - expansion, zone.right - zone.left + 2 * expansion + inclusive,
            zone.bottom - zone.top + 2 * expansion + inclusive, 0);
    };
    const auto print = [](int x, int y, const char* label, int font, const std::uint8_t* palette = ::dk::palette_remaps) {
        Font_XPrint(x, y, label, 0, font, palette, nullptr, nullptr);
    };
    const auto centered = [&](int y, const char* label) {
        const int x = zone.left + (zone.right - zone.left + 1) / 2;
        print(sub(x, Font_Width(label, 1) / 2), y, label, 1);
    };
    switch (index) {
    case 1:
        border(1);
        if (zone.text.editing) {
            EDIT_ZONE_draw(&zone.text.editor);
        } else {
            print(zone.text.x, zone.text.y, zone.text.buffer, zone.text.font);
        }
        if (!japanese()) {
            const int font = zone.text.font;
            const auto* label = MLString_KeyLookupPtrDef(original_data::str_005D1278, 1, original_data::str_005D1264);
            print(zone.text.x, zone.text.y - 32, label, font);
        }
        break;
    case 2: {
        const auto* label = ::dk::igi_localized_labels[38];
        const int width = Font_Width(label, 0);
        const int height = Font_Height(0);
        IGI_DisplayBorder(zone.left, zone.top, zone.right + 1, zone.bottom + 1, 1);
        print(zone.left + (zone.right - zone.left + 1 - width) / 2,
              zone.top + (zone.bottom - zone.top + 1 - height) / 2, label, 0);
        break;
    }
    case 3:
        IGI_DisplayTextWndZone(index);
        break;
    case 4:
        border(1);
        SList_Display(zone.list);
        break;
    case 9:
        sunken(0, 1);
        SList_Display(::dk::igi_shared.saved_games);
        break;
    case 10: case 11: case 40: case 41: {
        const int art = index == 10 || index == 40 ? 17 : 18;
        const int source_x = index == hover_zone() ? (mouse_buttons() & 1U ? 44 : 22) : 0;
        copy(&graphics()[art], zone.left, zone.top, source_x, 0, 22, 22);
        break;
    }
    case 12:
        border(2);
        break;
    case 14: {
        border(2);
        const int offset = ::dk::igi_dialogs.notice_second[0] ? 15 : 25;
        centered(zone.top + offset, ::dk::igi_dialogs.notice_first);
        centered(zone.top + 32, ::dk::igi_dialogs.notice_second);
        break;
    }
    case 17:
        border(2);
        centered(zone.top + 20, ::dk::igi_dialogs.confirmation);
        centered(zone.top + (::dk::igi_dialogs.confirmation[0] ? 45 : 32), ::dk::igi_localized_labels[56]);
        break;
    case 18:
        sunken(0, 0);
        SList_Display(::dk::igi_dialogs.mission_list);
        break;
    case 20: case 22: {
        border(2);
        const auto* palette = (::dk::palette_remaps + 0x200);
        print(zone.left + 15, zone.top + 8, ::dk::igi_localized_labels[45], 1, palette);
        const auto* second = index == 20 ? ::dk::igi_localized_labels[46] : ::dk::igi_localized_labels[47];
        const int second_y = add(zone.top + 10, Font_Height(1));
        print(zone.left + 15, second_y, second, 1, palette);
        if (index == 22) {
            const auto* third = ::dk::igi_localized_labels[48];
            const int third_y = add(zone.top + 12, mul(Font_Height(1), 2));
            print(zone.left + 15, third_y, third, 1, palette);
        }
        break;
    }
    case 26: {
        auto& amount = ::dk::igi_resource_amount;
        zone.value = amount;
        copy(&graphics()[2], zone.left, 0, 6, 0, 141, 32);
        char value[20]{};
        const auto format = &std::sprintf;
        format(value, original_data::str_005D125C, amount);
        for (int i = 0; i < 8 && value[i] == '0'; ++i) value[i] = ':';
        if (japanese()) print(zone.left + 25, zone.top + 6, value, 2);
        else Font_PrintDigi(zone.left + 25, zone.top + 6, value);
        break;
    }
    case 36:
        IGI_DisplayMiniMap();
        break;
    case 38: {
        int hovered = -1;
        if (hover_zone() == 38) hovered = add(mul(sub(mouse_y(), zone.top) / 17, 4), sub(mouse_x(), zone.left) / 13);
        for (int i = 0; i < 8; ++i) {
            int state = 0;
            if (::dk::igi_resource_team == i) state = 3;
            else if (i == hovered) state = (mouse_buttons() & 1U) ? 3 : 2;
            else if (i == local_team()) state = 1;
            else {
                const int status = teams()[local_team()].seen_resources[i];
                if (status || Team_AgreedRelation(i, local_team(), 4)) state = 1;
            }
            const int column = i % 4, row = i / 4;
            Graph_BmpCopyXlate(Backbuf_GetBackbuffer(), nullptr, nullptr, zone.left + column * 13, zone.top + row * 17,
                &graphics()[6], (column + state * 4) * 13, row * 17, 13, 17, team_palette(i));
        }
        break;
    }
    case 39:
        IGI_DisplayResourceBars();
        break;
    case 44: {
        const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
        draw_build_background(layout);
        SList_Display(::dk::igi_build_panel.lists[::dk::igi_build_panel.mode]);
        // The reverse zone pass draws these buttons after the list redraws their background.
        for (int button = 0x28; button <= 0x2B; ++button) igi_zones()[button].update = 1;
        break;
    }
    case 53: case 54: case 55: {
        // Advanced: zone 55 is pursuit (behaviour 0), 54 independence (1) and 53 damage
        // tolerance (2, drawn high-to-low). A unit on a mission (scout, harass, search and
        // destroy) shows the values the mission runs with instead of nothing lit.
        const int slot = index == 55 ? 0 : index == 54 ? 1 : 2;
        int selected = -1;
        {
            ITERATOR units{};
            Iterate_UnitInitList(&units, &g_selected_units);
            while (auto* unit = Iterate_UnitNextList(&units)) {
                const int value = static_cast<int>(unit->current_order.kind == 18 ? unit->behavior[slot]
                                                                                 : unit->default_behavior[slot]);
                if (selected == -1) selected = value;
                else if (selected != value) selected = 3;
            }
        }
        if (selected < 0 || selected > 2) selected = 3;
        else if (index == 53) selected = sub(2, selected);
        apply_korean_behaviour_buttons();
        // Advanced: a mission fixes pursuit and independence - their chosen value is
        // shown in orange (damage tolerance stays changeable, in the usual colour).
        const auto* leader = ::dk::igi_shared.first_unit;
        const bool fixed = leader && leader->current_order.kind == 18 && (index == 55 || index == 54);
        for (int i = 0; i < 3; ++i) {
            // Each of Low / Medium / High has its own 30 px picture in the strip:
            // normal at i*30, hover at 90 + i*30, chosen (or pressed) at 180 + i*30.
            int source_x = i * 30;
            if (selected == i) source_x = 180 + i * 30;
            else if (index == hover_zone() && sub(mouse_x(), zone.left) / 30 == i) {
                source_x = i * 30 + ((mouse_buttons() & 1U) ? 180 : 90);
            }
            if (fixed && selected == i) {
                Graph_BmpCopyXlate(Backbuf_GetBackbuffer(), nullptr, nullptr, zone.left + i * 30, zone.top, &graphics()[25],
                                   source_x, 0, 30, 22, orange_remap());
                continue;
            }
            copy(&graphics()[25], zone.left + i * 30, zone.top, source_x, 0, 30, 22);
        }
        break;
    }
    case 63: {
        const auto& sizes = original_data::igi_speed_button_geometry;
        for (int i = 0; i < 3; ++i) {
            const int offset = sizes[2 * i];
            int source_x = offset;
            if (igi_trail_panel.waypoint_modes[i] == ::dk::igi_trail_panel.waypoint_mode) source_x += 142;
            else if (index == hover_zone() && sub(mouse_x(), zone.left) / 23 == i) source_x += (mouse_buttons() & 1U) ? 142 : 71;
            copy(&graphics()[26], zone.left + offset, zone.top, source_x, 0, sizes[2 * i + 1], 22);
        }
        break;
    }
    case 66:
        sunken(0, 1);
        SList_Display(::dk::igi_trail_panel.list);
        break;
    case 80: case 81: case 82: case 83: case 98: {
        const int state = index == 82 ? ::dk::igi_display_skip : 0;
        sunken(1, 1);
        copy(&graphics()[27], zone.left, zone.top, mul(state, 103), 0, zone.slider.offset, 15);
        break;
    }
    }
    zone.update = 0;
}

void IGI_DispToolTip(int index) {
    if (index >= 23 && index <= 29) {
        // Advanced: the top-bar buttons name their hotkey.
        static constexpr const char* keys[]{"Y", "T", "R", nullptr, "A", "Shift+A", "S"};
        const char* label = (&::dk::igi_localized_labels[17])[index - 23];
        if (const char* key = keys[index - 23]; key && label) {
            static char with_key[0x100];
            std::snprintf(with_key, sizeof(with_key), "%s (%s)", label, key);
            label = with_key;
        }
        IGI_ButtonBarTip(index, label);
        return;
    }
    const auto format = &std::sprintf;
    auto* buffer = ::dk::tooltip_text;
    switch (index) {
    case 43: {
        const auto& zone = igi_zones()[43];
        const int x = zone.left - 5, y = zone.top + (zone.bottom - zone.top + 1) / 2;
        auto* building = ::dk::igi_shared.building;
        if (!building || building->team != local_team()) {
            IGI_TipBoxToLeft(x, y, zone.left, ::dk::igi_localized_labels[25]);
        } else if (const auto* upgrade = building->type->upgrade) {
            format(buffer, original_data::str_005D129C, upgrade->description, upgrade->cost);
            if (Build_HavePrereqsForUpgrade(::dk::igi_shared.building)) {
                IGI_TipBoxToLeft(x, y, zone.left, buffer);
            } else {
                const auto* latest = (::dk::igi_shared.building)->type->upgrade;
                IGI_TipBoxToLeftPlusPrereqs(x, y, zone.left, buffer, latest->prerequisite_id);
            }
        } else {
            IGI_TipBoxToLeft(x, y, zone.left, ::dk::igi_localized_labels[24]);
        }
        break;
    }
    case 44: {
        if (!::dk::igi_hover.item_visible) return;
        const int mode = ::dk::igi_build_panel.mode;
        if (mode < 0 || mode > 3) return;
        const auto& zone = igi_zones()[44];
        const int anchor_y = static_cast<std::uint16_t>((std::min)(
            (std::max)(add(::dk::igi_hover.item_y, 16), static_cast<int>(zone.top)), static_cast<int>(zone.bottom)));
        const auto* item = ::dk::igi_hover.item;
        std::uint16_t prerequisite{};
        if (mode & 1) {
            const auto* type = static_cast<const BUILDING_TYPE*>(item);
            format(buffer, original_data::str_005D1294, type->description, type->cost);
            prerequisite = type->prerequisite_id;
        } else {
            const auto* type = static_cast<const UNIT_TYPE*>(item);
            format(buffer, original_data::str_005D128C, type->description, type->material_cost);
            prerequisite = type->prerequisite_id;
        }
        const bool available = PREREQ_CanMake(prerequisite, static_cast<std::uint8_t>(local_team())) != 0;
        const int item_x = ::dk::igi_hover.item_x;
        if (available) IGI_TipBoxToLeft(sub(item_x, 5), anchor_y, add(item_x, 7), buffer);
        else IGI_TipBoxToLeftPlusPrereqs(sub(item_x, 5), anchor_y, add(item_x, 7), buffer, prerequisite);
        break;
    }
    case 82: {
        const auto& zone = igi_zones()[82];
        const int speed = ::dk::tactics_settings.speed;
        const char* label = speed <= 15 ? "Slow (76ms)"
                          : speed <= 20 ? "Normal (55ms)"
                          : speed <= 24 ? "Fast (45ms)"
                                        : "Very Fast (38ms)";
        IGI_TipBoxToLeft(zone.left - 5, zone.top + (zone.bottom - zone.top + 1) / 2, zone.left, label);
        break;
    }
    case 95: {
        const int amount = ::dk::reservoir_size;
        if (amount <= 0) return;
        format(buffer, ::dk::igi_localized_labels[4], amount);
        const auto& zone = igi_zones()[95];
        const int y = zone.top + (zone.bottom - zone.top + 1) / 2;
        IGI_TipBoxToLeft(zone.left - 5, y, zone.left, buffer);
        break;
    }
    }
}

void IGI_DispCommsZone(int index) {
    auto& zone = igi_zones()[index];
    if (!zone.update) return;
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto* rows = igi_comms_slots;
    if (index == 68) {
        const int link_x = 464 + layout.right_dx;
        line(link_x, 104, link_x, 220, 1);
        for (int i = 0; i < 7; ++i) {
            const int y = 95 + 18 * i;
            const int art = i ? 20 : 19;
            int state = 0;
            if (i == ::dk::igi_shared.first_comms_box) state = 2;
            else if (rows[i].active && hover_zone() == 68 && sub(mouse_y(), zone.top) / 18 == i) {
                state = (mouse_buttons() & 1U) ? 2 : 1;
            }
            copy(&graphics()[art], zone.left, y, 95 * state, 0, 95, 18);
            if (state == 2) line(link_x, y + 9, link_x, 220, 51);
            if (rows[i].active) {
                const int team = static_cast<std::uint8_t>(rows[i].team);
                const auto* palette = team_palette(team);
                const auto* name = Team_GetPlayerNameString(team);
                Font_XPrint(zone.left + 11, y + 3, name, 81, 1, palette, nullptr, nullptr);
            }
        }
    } else if (index == 69) {
        for (int i = 0; i < 7; ++i) {
            int source_x = rows[i].active && rows[i].checked ? 0 : 22;
            if (hover_zone() == 69 && sub(mouse_y(), zone.top) / 18 == i) source_x += 11;
            copy(&graphics()[21], zone.left, 95 + 18 * i, source_x, 0, 11, 18);
        }
    } else if (index == 70) {
        const int column = sub(mouse_x(), zone.left) / 22;
        const int row = sub(mouse_y(), zone.top) / 18;
        int outgoing{}, incoming{};
        const auto relation_index = [](int relationship, int& result) {
            if (relationship == 1) result = 0;
            else if (relationship == 2) result = 1;
            else if (relationship == 4) result = 2;
        };
        for (int i = 0; i < 7; ++i) {
            relation_index(Team_GetRelation(local_team(), rows[i].team), outgoing);
            relation_index(Team_GetRelation(rows[i].team, local_team()), incoming);
            for (int j = 0; j < 3; ++j) {
                const int x = zone.left + 22 * j, y = 95 + 18 * i;
                int source_x = 22 * j;
                if (rows[i].active && outgoing == j) {
                    source_x += 132;
                } else if (rows[i].active) {
                    if (hover_zone() == 70 && i == row && j == column) source_x += 66;
                    if (incoming == j) {
                        Graph_BmpOverlayXlate(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, &graphics()[22], source_x,
                            0, 22, 18, (::dk::palette_remaps + 0xD00));
                        continue;
                    }
                }
                copy(&graphics()[22], x, y, source_x, 0, 22, 18);
            }
        }
    }
    zone.update = 0;
}

void IGI_DisplayEditZone(int index) {
    auto& zone = igi_zones()[index];
    IGI_DispSunkenBox(zone.left - 1, zone.top - 1, zone.right - zone.left + 3, zone.bottom - zone.top + 3, 0);
    if (zone.text.editing) {
        EDIT_ZONE_draw(&zone.text.editor);
    } else {
        Font_XPrint(zone.text.x, zone.text.y, zone.text.buffer, 0, zone.text.font, ::dk::palette_remaps, nullptr, nullptr);
    }
}

void IGI_DisplayTextWndZone(int index) {
    const auto& zone = igi_zones()[index];
    IGI_DisplayBorder(zone.left, zone.top, zone.right, zone.bottom, 1);
    Graph_BmpOverlay(Backbuf_GetBackbuffer(), nullptr, nullptr, zone.right - 24, zone.top, &graphics()[9], 0, 192, 24, 24);
    SList_Display(zone.list);
}

void IGI_DisplayBuildingPreview() {
    const auto& type = native_building_types()[::dk::igi_build_panel.selected_type];
    const auto signed_nibble = [](std::uint32_t value, int shift) {
        return static_cast<int>(((value >> shift) & 0xFU) ^ 8U) - 8;
    };
    const int tile_x = ::dk::igi_hover.tile_x - signed_nibble(type.placement, 16) / 2;
    const int tile_y = ::dk::igi_hover.tile_y - signed_nibble(type.placement, 20) / 2;
    const int x = add(sub(mul(sub(tile_x, tile_view_x()), 24), ::dk::view_subtile_offset.x), 12);
    const int y = add(sub(mul(sub(tile_y, tile_view_y()), 24), ::dk::view_subtile_offset.y), 44);
    auto* status = ::dk::building_placement_status;
    Build_CanUnitBuildHere(::dk::igi_shared.first_unit, &type, add(tile_x, 1), add(tile_y, 1), status);
    for (int i = 0; i < 2; ++i) {
        const auto* sprite = type.overlay_sprites[i];
        const int encoding = Sprite_Caps(sprite);
        const auto* palette = team_palette(local_team());
        const int height = Sprite_YSize(sprite);
        const int width = Sprite_XSize(sprite);
        const auto* pixmap = Sprite_Pixmap(sprite, 1, 0);
        const auto* clip = message_clip();
        Graph_BmpRleSpriteRender(Backbuf_GetBackbuffer(), clip, nullptr, x, y, pixmap, width, height, palette, encoding, 0);
    }
    for (int row = 0; row < signed_nibble(type.placement, 20); ++row) {
        for (int column = 0; column < signed_nibble(type.placement, 16); ++column) {
            const int mask = status[row * signed_nibble(type.placement, 16) + column];
            if (!mask) continue;
            const auto* palette = mask == 1 ? ::dk::active_shade_palette + 0x1800 :
                (::dk::palette_remaps + 0xA00);
            const auto* clip = message_clip();
            Graph_BmpRemap(Backbuf_GetBackbuffer(), clip, nullptr, add(x, mul(column, 24)), add(y, mul(row, 24)), 24, 24, palette);
        }
    }
}

void IGI_DisplayTrailOnMiniMap(const TRAIL* trail, std::uint8_t style) {
    require(trail != nullptr, 0x925, original_data::str_005D1048, original_data::str_005D1044);
    int previous_x{}, previous_y{}, color{};
    bool connected = false;
    const auto* clip = (&::dk::igi_minimap_clip);
    for (const auto* waypoint = trail->head; waypoint; waypoint = waypoint->next) {
        const int kind = waypoint->action;
        if (kind == 0) color = 138;
        else if (kind == 1) color = 22;
        else trace(1, 0x930, original_data::str_005D106C, original_data::str_005D1090);
        const int x = sub(add(waypoint->x, minimap_screen_x()), minimap_origin_x());
        const int y = sub(add(waypoint->y, minimap_left()), minimap_ref());
        if (connected) line(x, y, previous_x, previous_y, style == 1 ? 22 : 24, clip);
        if (kind == 0) {
            previous_x = x;
            previous_y = y;
            connected = true;
        }
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), clip, nullptr, x - 1, y - 1, 3, 3, color);
    }
}

namespace {

bool show_building_exit_point = true;

void display_building_exit_point(const BUILDING* building) {
    if (!IGI_ShowBuildingExitPoint()) return;

    const auto* type = building->type;
    if (building->team != local_team() || !(type->flags & 0xD8U)) return;

    const auto& tile = (type->flags & 0x40U) ? building->rally : building->exit;
    if (tile.x < 0 || tile.y < 0 || tile.x >= map_width() || tile.y >= map_height()) return;

    const auto bay_offset = [bay = type->bay](unsigned shift) {
        const int nibble = (bay >> shift) & 0xF;
        return nibble < 8 ? nibble : nibble - 16;
    };
    const int bx = IGI_MapToScreenX((building->tile_x + bay_offset(0)) * 24 + 12);
    const int by = IGI_MapToScreenY((building->tile_y + bay_offset(4)) * 24 + 12);
    const int rx = IGI_MapToScreenX(tile.x * 24 + 12);
    const int ry = IGI_MapToScreenY(tile.y * 24 + 12);
    // Advanced: the 0.x patch's marker - a dashed orange line flowing towards a
    // fluttering yellow flag (adv_rally.cpp), kept inside the battle view.
    auto* bitmap = Backbuf_GetBackbuffer();
    if (!bitmap || !bitmap->pixels) return;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    for (auto& value : palette) value = static_cast<std::uint8_t>(value << 2);
    adv::rm_set_palette(palette, 3, nullptr);
    const auto* clip = message_clip();
    adv::RmSurf surface{bitmap->pixels, bitmap->width, (std::max)(clip->x, 0), (std::max)(clip->y, 32),
                        (std::min)({clip->x + clip->width, bitmap->width, Video_OffScreenXSize() - 192}),
                        (std::min)(clip->y + clip->height, bitmap->height)};
    adv::rm_draw(&surface, bx, by, rx, ry, Timer_get_ms());
}

} // namespace

bool IGI_ShowBuildingExitPoint() {
    return show_building_exit_point;
}

void IGI_SetShowBuildingExitPoint(bool show) {
    show_building_exit_point = show;
}

namespace {
// Advanced: over each own factory that is producing, the product's name and a progress bar (grey while paused).
void display_production_labels() {
    const int x0 = tile_view_x(), y0 = tile_view_y();
    ITERATOR iterator{};
    Iterate_BuildInitMapGrid(&iterator, local_team(), 0, x0 - 4, y0 - 4, x0 + Map_ViewTileXSize() + 4,
                             y0 + Map_ViewTileYSize() + 4);
    while (auto* building = Iterate_BuildNextMapGrid(&iterator)) {
        if (building->team != local_team() || building->category != 6 || !building->product ||
            !building->overlays[0] || !building->overlays[0]->element || !Build_OnScreen(building)) continue;
        int left{}, top{}, right{}, bottom{};
        Sortdisp_GetExtent(building->overlays[0]->element, &left, &top, &right, &bottom);
        const int cx = building->overlays[0]->x_extent / 2 - view_x() + left;
        // The product's name (with the game's own "paused" mark) and the progress bar, just above the building.
        const int total = building->action_total_ticks;
        const int done = total > 0 ? std::clamp(total - building->action_remaining_ticks, 0, total) : 0;
        constexpr int width = 40;
        const int bar_y = top - view_y() + 32 - 6;
        const int name_y = bar_y - Font_Height(1) - 1;
        if (name_y < 33 || cx + width / 2 >= Video_OffScreenXSize() - 192) continue; // keep off the top bar and panel
        char name[128];
        std::snprintf(name, sizeof(name), original_data::str_005D1320, building->product->description);
        if (building->production_paused && std::strlen(name) + 10 < sizeof(name))
            std::memcpy(name + std::strlen(name), original_data::str_005D1324, 10);
        Font_XPrint(cx - Font_Width(name, 1) / 2, name_y, name, 0, 1, ::dk::palette_remaps, message_clip(), nullptr);
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, cx - width / 2, bar_y, width, 3, 0);
        if (const int filled = total > 0 ? width * done / total : 0; filled > 0)
            Graph_BmpFilledBox(Backbuf_GetBackbuffer(), message_clip(), nullptr, cx - width / 2, bar_y, filled, 3,
                               Build_IsPaused(building) ? 7 : 93);
    }
}
} // namespace

void IGI_DisplayMainViewDetail() {
    Video_ClearOverlays();
    Fog_Display(local_team());
    if (::dk::igi_shared.current_operation == 1 && ::dk::igi_input.dragging) {
        const int anchor_x = sub(::dk::igi_selection_anchor_x, view_x());
        const int anchor_y = add(sub(::dk::igi_selection_anchor_y, view_y()), 32);
        const int cursor_x = mouse_x(), cursor_y = mouse_y();
        const int left = (std::min)(anchor_x, cursor_x), top = (std::min)(anchor_y, cursor_y);
        const int width = sub((std::max)(anchor_x, cursor_x), left), height = sub((std::max)(anchor_y, cursor_y), top);
        const auto* clip = message_clip();
#ifndef DARKREIGN_PORTMASTER
        if (clip && width > 0 && height > 0) {
            const float r = static_cast<float>(palette_components.red[92]) / 63.0f;
            const float g = static_cast<float>(palette_components.green[92]) / 63.0f;
            const float b = static_cast<float>(palette_components.blue[92]) / 63.0f;
            Video_AddOverlayBox(static_cast<float>(left), static_cast<float>(top),
                                static_cast<float>(width), static_cast<float>(height),
                                r, g, b, 0.85f,
                                r, g, b, 0.14f,
                                clip->x, clip->y, clip->width, clip->height);
        }
#else
        Graph_BmpHollowBox(Backbuf_GetBackbuffer(), clip, nullptr, left, top, width, height, 92);
#endif
    }
    display_artillery_ranges();
    display_hold_marks();
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &g_selected_units);
    while (auto* unit = Iterate_UnitNextList(&iterator)) IGI_DoUnitBorder(unit, 0);
    if (auto* building = ::dk::igi_shared.building) {
        IGI_DoBuildingBorder(building, 0);
        display_building_exit_point(building);
        adv::ForEachExtraBuilding(local_team(), [building](BUILDING* other) {
            if (other == building) return;
            IGI_DoBuildingBorder(other, 0);
            display_building_exit_point(other); // Advanced: every selected building shows its point
        });
    } else {
        // Advanced: buildings recalled with a mixed unit/building group stay highlighted.
        adv::ForEachExtraBuilding(local_team(), [](BUILDING* other) { IGI_DoBuildingBorder(other, 0); });
    }
    display_production_labels();

    auto& hover_unit = ::dk::igi_hover.unit;
    auto& hover_building = ::dk::igi_hover.building;
    auto& hover_waypoint = ::dk::igi_hover.waypoint;
    auto& tooltip = ::dk::igi_hover.show_tooltip;
    auto& force_tooltip = ::dk::igi_hover.force_tooltip;
    auto& previous_x = ::dk::previous_tooltip_x;
    auto& previous_y = ::dk::previous_tooltip_y;
    auto& tooltip_deadline = ::dk::tooltip_deadline_tick;
    auto* draft = &g_editing_trail;
    const auto find_waypoint = [](const TRAIL* trail) {
        return Trail_FindWaypoint(trail, ::dk::igi_hover.tile_x, ::dk::igi_hover.tile_y);
    };
    if (hover_zone() == 37 && Mouse_Shown()) {
        if (bridge_override() == 9) IGI_DisplayBuildingPreview();
        hover_waypoint = mfd_mode() == 3 ? find_waypoint(draft) : nullptr;
        const int y = static_cast<std::uint16_t>(screen_to_y(mouse_y()));
        const int x = static_cast<std::uint16_t>(screen_to_x(mouse_x()));
        hover_unit = IGI_GetUnitAtMapXY(x, y);
        hover_building = nullptr;
        if (hover_waypoint || bridge_override() == 9) {
            hover_unit = nullptr;
        } else if (hover_unit && (hover_unit->visibility[local_team()] || hover_unit->team == local_team())) {
            IGI_DoUnitBorder(hover_unit, 1);
        } else {
            hover_unit = nullptr;
            const int building_y = static_cast<std::uint16_t>(screen_to_y(mouse_y()));
            const int building_x = static_cast<std::uint16_t>(screen_to_x(mouse_x()));
            hover_building = IGI_GetBuildingAtMapXY(building_x, building_y);
            if (hover_building) IGI_DoBuildingBorder(hover_building, 1);
        }
    }
    if (!::dk::igi_input.mouse_changed &&
        (tooltip || ((hover_zone() != 37 || hover_unit || hover_building) && previous_x == mouse_x() && previous_y == mouse_y()))) {
        if (milliseconds() > tooltip_deadline) tooltip = 1;
    } else {
        const auto now = milliseconds();
        tooltip = 0;
        tooltip_deadline = now + ::dk::tactics_settings.tooltip_delay;
    }
    if (force_tooltip) {
        tooltip = 1;
        force_tooltip = 0;
    }
    previous_x = mouse_x();
    previous_y = mouse_y();

    if (mfd_mode() == 3) {
        auto*& selected_trail = ::dk::igi_trail_panel.selected_trail;
        selected_trail = nullptr;
        int value{};
        if (SList_GetSelected(::dk::igi_trail_panel.list, nullptr, nullptr, &value) != -1) {
            selected_trail = &teams()[local_team()].trails[value];
        } else {
            const UNIT* unit{};
            if (hover_unit && hover_unit->team == local_team()) unit = hover_unit;
            else if (::dk::IGI_SelUnitsJustOne()) unit = ::dk::igi_shared.first_unit;
            if (unit) selected_trail = unit->current_order.kind == 9 ? unit->current_order.data.trail.trail : unit->local_trail;
        }
        if (selected_trail) IGI_DisplayTrail(selected_trail, 1);
        if (Trail_PeekFirst(draft, nullptr, nullptr, nullptr, nullptr)) IGI_DisplayTrail(draft, 2);
        auto& current_waypoint = ::dk::igi_trail_panel.current_waypoint;
        if (current_waypoint) IGI_DisplayWaypoint(current_waypoint, 2);
        if (hover_zone() == 37 && Mouse_Shown()) {
            if (!Trail_PeekFirst(draft, nullptr, nullptr, nullptr, nullptr) && selected_trail) {
                hover_waypoint = find_waypoint(selected_trail);
            }
            if (hover_waypoint && hover_waypoint != current_waypoint) IGI_DisplayWaypoint(hover_waypoint, 1);
        }
    }
    for (int team = 0; team < 8; ++team) {
        const auto& row = teams()[team];
        if (row.map_flag && Team_AgreedRelation(local_team(), team, 4)) {
            IGI_DisplayFlagMap(team, row.map_flag_x, row.map_flag_y);
        }
    }
    IGI_DisplayMessages();
    const int time = Endcond_TimeRemaining(local_team());
    if (time != -1) {
        const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
        const int seconds = time / 36;
        char buffer[20]{};
        const auto format = &std::sprintf;
        format(buffer, original_data::str_005D133C, seconds / 3600, (seconds / 60) % 60, seconds % 60);
        const bool is_japanese = japanese() != 0;
        const int x = layout.view_w - 84;
        const int y = layout.frame_h - 3 - Font_Height(2);
        if (is_japanese) Font_XPrint(x, y, buffer, 0, 2, ::dk::palette_remaps, nullptr, nullptr);
        else Font_PrintDigi(x, y, buffer);
    }
}

void IGI_DoEdgeScroll(int left, int right, int top, int bottom) {
    if (scroll_latch()) return;
    const auto now = std::chrono::steady_clock::now();
    double dt = 0.0;
    if (edge_scroll_state.initialized) {
        dt = std::chrono::duration<double>(now - edge_scroll_state.last_time).count();
        // Clamp dt so Alt+Tab, loading stalls, or pause never teleport the camera.
        dt = std::clamp(dt, 0.0, 0.05);
    } else {
        edge_scroll_state.initialized = true;
    }
    edge_scroll_state.last_time = now;

    int dir_x = 0;
    int dir_y = 0;
#ifdef DARKREIGN_PORTMASTER
    if (!Handheld_StickOwnsPointer())
#endif
    {
        if (left >= mouse_x()) dir_x = -1;
        else if (right <= mouse_x()) dir_x = 1;
        if (top >= mouse_y()) dir_y = -1;
        else if (bottom <= mouse_y()) dir_y = 1;
    }
    if (!popup()) {
        if (Key_Pressed(0xCB)) dir_x = -1;
        else if (Key_Pressed(0xCD)) dir_x = 1;
        if (Key_Pressed(0xC8)) dir_y = -1;
        else if (Key_Pressed(0xD0)) dir_y = 1;
    }

    const double base_speed = static_cast<double>(scroll_speed());
    if ((dir_x == 0 && dir_y == 0) || base_speed <= 0.0) {
        edge_scroll_state.accum_x = 0.0;
        edge_scroll_state.accum_y = 0.0;
        edge_scroll_state.ramp = 0.0;
        Video_ClearSubpixelScroll();
        ::dk::IGI_SliderUpdateUserValue(83);
        return;
    }

    double vx = static_cast<double>(dir_x);
    double vy = static_cast<double>(dir_y);
    if (dir_x != 0 && dir_y != 0) {
        constexpr double kInvSqrt2 = 0.7071067811865475244;
        vx *= kInvSqrt2;
        vy *= kInvSqrt2;
    }

    // Match the classic ~30 FPS scroll pace (1 speed unit = 30 px/sec) smoothly at any Hz.
    constexpr double kPixelsPerSpeedUnitPerSec = 30.0;
    const double effective_speed = (std::min)(50.0, base_speed + edge_scroll_state.ramp);
    const double px_per_sec = effective_speed * kPixelsPerSpeedUnitPerSec;

    if ((dir_x > 0 && edge_scroll_state.accum_x < 0.0) || (dir_x < 0 && edge_scroll_state.accum_x > 0.0) || dir_x == 0) {
        edge_scroll_state.accum_x = 0.0;
    }
    if ((dir_y > 0 && edge_scroll_state.accum_y < 0.0) || (dir_y < 0 && edge_scroll_state.accum_y > 0.0) || dir_y == 0) {
        edge_scroll_state.accum_y = 0.0;
    }

    edge_scroll_state.accum_x += vx * px_per_sec * dt;
    edge_scroll_state.accum_y += vy * px_per_sec * dt;

    const int step_x = static_cast<int>(std::trunc(edge_scroll_state.accum_x));
    const int step_y = static_cast<int>(std::trunc(edge_scroll_state.accum_y));
    const int prev_px = ::dk::view_pixel_origin.x;
    const int prev_py = ::dk::view_pixel_origin.y;
    if (step_x != 0 || step_y != 0) {
        edge_scroll_state.accum_x -= static_cast<double>(step_x);
        edge_scroll_state.accum_y -= static_cast<double>(step_y);
        Map_ScrollBy(step_x, step_y);
    }

    const bool moved_x = ::dk::view_pixel_origin.x != prev_px;
    const bool moved_y = ::dk::view_pixel_origin.y != prev_py;
    if (step_x != 0 && !moved_x) edge_scroll_state.accum_x = 0.0;
    if (step_y != 0 && !moved_y) edge_scroll_state.accum_y = 0.0;

    if (base_speed > 5.0 && (moved_x || moved_y || (step_x == 0 && step_y == 0))) {
        edge_scroll_state.ramp = (std::min)(50.0 - base_speed, edge_scroll_state.ramp + 30.0 * dt);
    } else if (step_x != 0 || step_y != 0) {
        edge_scroll_state.ramp = 0.0;
    }
    if (adv::Help_IsOpen()) {
        Video_ClearSubpixelScroll();
    } else {
        const int view_w = Map_ViewPixelXSize();
        const int view_h = Map_ViewPixelYSize();
        const int max_px = (std::max)(0, map_width() * 24 - view_w);
        const int max_py = (std::max)(0, map_height() * 24 - view_h);
        float sub_x = static_cast<float>(edge_scroll_state.accum_x);
        float sub_y = static_cast<float>(edge_scroll_state.accum_y);
        if ((::dk::view_pixel_origin.x <= 0 && sub_x < 0.0f) ||
            (::dk::view_pixel_origin.x >= max_px && sub_x > 0.0f)) sub_x = 0.0f;
        if ((::dk::view_pixel_origin.y <= 0 && sub_y < 0.0f) ||
            (::dk::view_pixel_origin.y >= max_py && sub_y > 0.0f)) sub_y = 0.0f;
        Video_SetSubpixelScroll(sub_x, sub_y, 0, 32, view_w, view_h);
    }
    scroll_latch() = 1;
}

void IGI_DisplayGridOnMap() {
    auto* bitmap = Backbuf_GetBackbuffer();
    const auto format = &std::sprintf;
    for (int row = 0; row <= Map_ViewTileYSize(); ++row) {
        for (int column = 0; column <= Map_ViewTileXSize(); ++column) {
            const int tile_x = add(tile_view_x(), column), tile_y = add(tile_view_y(), row);
            const int x = sub(sub(mul(column, 24), ::dk::view_subtile_offset.x), 12);
            const int y = add(sub(mul(row, 24), ::dk::view_subtile_offset.y), 20);
            if (tile_x < 0 || tile_x >= map_width() || tile_y < 0 || tile_y >= map_height()) continue;
            const auto* cell = Line_GetElement(tile_x, tile_y, original_data::str_005D134C, 0x13DB);
            const int terrain = (cell->height_word & 0x3E0) >> 5;
            int color{};
            switch (terrain) {
            case 2: color = rgb555_palette_indices[0x3E0]; break;
            case 3: color = rgb555_palette_indices[0x7C00]; break;
            case 5: color = rgb555_palette_indices[0x1F]; break;
            case 31:
                if (Line_GetElement(tile_x, tile_y, original_data::str_005D1370, 0x13E4)->tile_variants & 0xFU) continue;
                color = rgb555_palette_indices[0x3E0];
                break;
            }
            char label[32]{};
            format(label, original_data::str_005D1394, terrain);
            const auto* clip = message_clip();
            Font_XPrint(add(sub(x, Font_Width(label, 1) / 2), 12), add(y, 4),
                label, 0, 1, ::dk::palette_remaps, clip, nullptr);
            Graph_BmpHollowBox(bitmap, message_clip(), nullptr, x, y, 24, 24, color);
        }
    }
}

void IGI_UpdateGameView() {
    if (::dk::Mouse_Shown()) IGI_DoEdgeScroll(0, Video_OffScreenXSize() - 1, 0, Video_OffScreenYSize() - 1);
    ::dk::Map_DisplayMapView();
    if (display_flags() & 0x80U) ::dk::Pathsrch_DebugShow();
    if (!::dk::Map_ReadyToDraw()) return;
    ::dk::Ovl_ProcessOverlaysOnScreen();
    ::dk::Sortdisp_DisplayLists();
    ::dk::VORTEX_UpdateDisplay();
    if (display_flags() & 0x20U) IGI_DisplayGridOnMap();
    IGI_DisplayMainViewDetail();
}

void IGI_DisplayTabBar(int mode) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const bool high = static_cast<unsigned>(mode) >= 1U;
    copy(&graphics()[10], 448 + layout.right_dx, 64, high ? 192 : 0, 0, 192, 32);
    const auto* colors = (::dk::palette_remaps + 0x600);
    Font_XPrint((high ? 462 : 461) + layout.right_dx, high ? 78 : 75, ::dk::igi_localized_labels[15], 0, 1, colors, nullptr, nullptr);
    Font_XPrint((high ? 561 : 560) + layout.right_dx, high ? 78 : 77, ::dk::igi_localized_labels[16], 0, 1, colors, nullptr, nullptr);
}

namespace { void draw_voice_slider_icon(int x, int y); }

void IGI_UpdateMfdBackground(int mode) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto background = [&layout](int index, int x, int y) {
        const auto& definition = bitmap_definitions()[index];
        copy(&graphics()[index], x + layout.right_dx, y, 0, 0, definition.width, definition.height);
    };
    const auto print = [](int x, int y, const char* label, int font = 1) {
        Font_XPrint(x, y, label, 0, font, ::dk::palette_remaps, nullptr, nullptr);
    };
    switch (mode) {
    case 1:
        draw_build_background(layout);
        break;
    case 2: {
        background(7, 448, 64);
        auto& tab = ::dk::igi_build_panel.advanced_orders;
        // Advanced: the orders tab always shows its merged advanced view without a Basic/Advanced bar.
        tab = 1;
        IGI_DisplaySubTitle(97, ::dk::igi_localized_labels[11]);
        IGI_DisplaySubTitle(169, ::dk::igi_localized_labels[12]);
        if (tab) {
            print(475 + layout.right_dx, 246, ::dk::igi_localized_labels[41]);
            // Advanced: when the second line is blank (the Korean damage label is one line),
            // the first sits between the two lines.
            const auto* second = ::dk::igi_localized_labels[43];
            bool blank = true;
            for (const char* c = second; c && *c; ++c) blank = blank && *c == ' ';
            print((japanese() ? 490 : 475) + layout.right_dx, blank ? 272 : 265, ::dk::igi_localized_labels[42]);
            print((japanese() ? 486 : 487) + layout.right_dx, 278, ::dk::igi_localized_labels[43]);
            print(476 + layout.right_dx, 298, ::dk::igi_localized_labels[44]);
        }
        break;
    }
    case 3: {
        background(7, 448, 64);
        auto& tab = ::dk::igi_trail_panel.advanced;
        // Advanced: the trail tab always shows its merged advanced view without a Basic/Advanced bar.
        tab = 1;
        if (tab) {
            const int bottom_1 = igi_zones()[63].top;
            const int y_1 = sub(sub(bottom_1, Font_Height(1)), 2);
            const auto* label = ::dk::igi_localized_labels[5];
            print(sub(544 + layout.right_dx, Font_Width(label, 0) / 2), y_1, label, 0);
            const auto* label_2 = ::dk::igi_localized_labels[6];
            const int bottom_2 = igi_zones()[65].top;
            const int y_2 = sub(sub(bottom_2, Font_Height(0)), 2);
            print(igi_zones()[65].left, y_2, label_2);
            const auto* label_3 = ::dk::igi_localized_labels[7];
            const int bottom_3 = igi_zones()[66].top;
            const int y_3 = sub(sub(bottom_3, Font_Height(0)), 2);
            print(igi_zones()[66].left, y_3, label_3);
        }
        break;
    }
    case 4:
        background(7, 448, 64);
        background(24, 448, 74);
        background(23, 464, 221);
        IGI_DisplaySubTitle(73, ::dk::igi_localized_labels[8]);
        break;
    case 5:
        background(7, 448, 64);
        copy(&graphics()[28], 474 + layout.right_dx, 96, 0, 0, 50, 18);
        draw_voice_slider_icon(474 + layout.right_dx, 116);
        copy(&graphics()[28], 474 + layout.right_dx, 136, 0, 23, 50, 18);
        copy(&graphics()[28], 474 + layout.right_dx, 156, 0, 46, 50, 18);
        copy(&graphics()[28], 474 + layout.right_dx, 176, 0, 71, 50, 18);
        IGI_DisplaySubTitle(78, ::dk::igi_localized_labels[10]);
        break;
    case 6:
        background(7, 448, 64);
        IGI_DisplaySubTitle(80, ::dk::igi_localized_labels[13]);
        IGI_DisplaySubTitle(225, ::dk::igi_localized_labels[14]);
        break;
    default:
        error(4, 0x14B1, original_data::str_005D1398, original_data::str_005D13BC, mode);
        break;
    }
    draw_sidebar_filler(layout, mfd_mode() == 1 ? 342 + layout.build_extra_h : 342);
}

void IGI_UpdateStaticScreenRegions() {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto* top_bar = &graphics()[2];
    copy(top_bar, 0, 0, 0, 0, 6, 32);
    for (int x = 6; x < layout.top_bar_dx + 6; ++x)
        copy(top_bar, x, 0, 3, 0, 1, 32);
    for (int x = layout.top_bar_dx + 441; x < layout.view_w - 7; ++x)
        copy(top_bar, x, 0, 147, 0, 1, 32);
    copy(top_bar, layout.view_w - 7, 0, 147, 0, 7, 32);

    draw_sidebar_filler(layout, mfd_mode() == 1 ? 342 + layout.build_extra_h : 342);
    const int minimap_y = 342 + layout.bottom_dy;
    copy(&graphics()[4], 448 + layout.right_dx, minimap_y, 0, 0, 140, 138);
}

void IGI_AdvRedrawAll() {
    redraw_backdrop() = 1;
    redraw() = 1;
    for (auto& zone : igi_zones()) zone.update = 1;
}

void IGI_UpdateScreenRegions() {
    IGI_UpdateNonZones();
    IGI_ActiveZoneOperationReverse(0);
}

void IGI_UpdateNonZones() {
    if (redraw_backdrop()) {
        IGI_UpdateStaticScreenRegions();
        redraw_backdrop() = 0;
    }
    if (redraw()) {
        IGI_UpdateMfdBackground(mfd_mode());
        redraw() = 0;
    }
    if (minimap_available(teams()[local_team()]) && milliseconds() > next_minimap_update()) {
        IGI_UpdateMiniMap();
        next_minimap_update() = milliseconds() + 1000U;
    }
    if (mfd_mode() == 2) {
        for (int i = 0; i < 3; ++i) {
            const auto& zone = igi_zones()[47 + i];
            IGI_DispSunkenBox(zone.left - 9, zone.top + 6, 9, 10, mfd_tab() == i ? 25 : 0);
        }
    }
}

void IGI_UpdateCursor() {
    int cursor{};
    if (hover_zone() == 36) {
        if (!(::dk::igi_hover.modifiers & 3) &&
            !(::dk::igi_shared.current_operation == 4 && ::dk::igi_input.dragging) &&
            (::dk::igi_shared.first_unit || bridge_override())) {
            const int mode = bridge_override();
            if (mode == 6) cursor = 34;
            else if (mode == 7) cursor = 35;
            else if (::dk::igi_shared.first_unit) cursor = mode == 3 || mode == 4 ? 4 : 1;
        }
    } else if (hover_zone() == 37) {
        constexpr std::uint8_t action_cursors[] = {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 56, 57, 12, 13,
            14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
            30, 31, 31, 31, 32, 33, 1, 1, 0, 34, 35, 36, 37, 34,
        };
        const int keys = Key_CustomKeyState();
        const int action = IGI_GetEventAction(
            ::dk::igi_hover.unit, ::dk::igi_hover.building, ::dk::igi_hover.waypoint,
            ::dk::igi_hover.tile_x, ::dk::igi_hover.tile_y, keys);
        if (static_cast<unsigned>(action) < std::size(action_cursors)) cursor = action_cursors[action];
        else trace(2, 0x1566, original_data::str_005D13D4, original_data::str_005D13F8, action);
    }
    if (Mouse_Shown()) {
        const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
        if (mouse_x() <= 0) cursor = tile_view_x() > 0 ? 41 : 49;
        else if (mouse_x() >= layout.frame_w - 1) cursor = view_x() + layout.view_w < map_width() * 24 ? 42 : 50;
        if (mouse_y() <= 0) {
            if (tile_view_y() <= 0) cursor = 51;
            else if (cursor == 41) cursor = 45;
            else cursor = cursor == 42 ? 46 : 43;
        } else if (mouse_y() >= layout.frame_h - 1) {
            if (view_y() + layout.view_h >= map_height() * 24) cursor = 52;
            else if (cursor == 41) cursor = 47;
            else cursor = cursor == 42 ? 48 : 44;
        }
    }
    Cursor_SetCursor(cursor);
    Cursor_UpdateFrame();
}

namespace {
// Advanced: the user's top bar buttons - help (left end of the bar) and hold
// position (right after Stop), drawn over the bar's filler where there is room.
#include "adv_topbar_icons.inc"
#include "adv_voice_icon.inc"

struct TopIcon { int x, y, w, h; bool shown; };

TopIcon help_icon_rect(const GameplayLayout& layout) {
    return {4, 0, kHelpIconFrameWidth, kHelpIconHeight, layout.top_bar_dx >= 34};
}
TopIcon hold_icon_rect(const GameplayLayout& layout) {
    const int x = layout.top_bar_dx + 441;
    return {x, 0, kHoldIconFrameWidth, kHoldIconHeight, x + kHoldIconFrameWidth <= layout.view_w - 7};
}
bool inside(const TopIcon& icon, int x, int y) {
    return icon.shown && x >= icon.x && x < icon.x + icon.w && y >= icon.y && y < icon.y + icon.h;
}

std::uint8_t nearest_colour(int r, int g, int b) {
    static std::uint8_t palette[768]{};
    static std::uint32_t palette_sum = 0;
    static std::unordered_map<std::uint32_t, std::uint8_t> cache;
    std::uint8_t current[768];
    Graph_PaletteGet(current, 0, 256);
    std::uint32_t sum = 0;
    for (const auto value : current) sum = sum * 31U + value;
    static std::uint32_t built_ms = 0;
    if (sum != palette_sum && (palette_sum == 0 || Timer_get_ms() - built_ms >= 1000)) { // colour cycling: once a second
        palette_sum = sum;
        built_ms = Timer_get_ms();
        std::memcpy(palette, current, sizeof(palette));
        cache.clear();
    }
    const std::uint32_t key = (static_cast<std::uint32_t>(r) << 16) | (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(b);
    if (const auto hit = cache.find(key); hit != cache.end()) return hit->second;
    int best = 0, best_distance = 1 << 30;
    for (int i = 0; i < 256; ++i) {
        const int dr = palette[i * 3] * 4 - r, dg = palette[i * 3 + 1] * 4 - g, db = palette[i * 3 + 2] * 4 - b;
        const int distance = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    return cache[key] = static_cast<std::uint8_t>(best);
}

void draw_icon(const std::uint32_t* pixels, int sheet_width, int frame_width, int height, int frame, int x, int y) {
    auto* screen = Backbuf_GetBackbuffer();
    if (!screen || !screen->pixels) return;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    for (int row = 0; row < height; ++row) {
        const int sy = y + row;
        if (sy < 0 || sy >= screen->height) continue;
        for (int column = 0; column < frame_width; ++column) {
            const int sx = x + column;
            if (sx < 0 || sx >= screen->width) continue;
            const std::uint32_t argb = pixels[row * sheet_width + frame * frame_width + column];
            const int alpha = static_cast<int>(argb >> 24);
            if (alpha < 16) continue;
            int r = static_cast<int>((argb >> 16) & 255), g = static_cast<int>((argb >> 8) & 255), b = static_cast<int>(argb & 255);
            auto& target = screen->pixels[sy * screen->width + sx];
            if (alpha < 240) {
                const int br = palette[target * 3] * 4, bg = palette[target * 3 + 1] * 4, bb = palette[target * 3 + 2] * 4;
                r = (r * alpha + br * (255 - alpha)) / 255;
                g = (g * alpha + bg * (255 - alpha)) / 255;
                b = (b * alpha + bb * (255 - alpha)) / 255;
            }
            target = nearest_colour(r, g, b);
        }
    }
}

void draw_voice_slider_icon(int x, int y) {
    draw_icon(kVoiceIcon, kVoiceIconWidth, kVoiceIconWidth, kVoiceIconHeight, 0, x, y);
}

const char* topbar_tip(int which) {
    const auto language = adv::GetString("Game", "Language", "en");
    struct Tip { const char* code; const char* help; const char* hold; };
    static constexpr Tip tips[]{
        {"de", "Hilfe (F1)", "Position halten (H)"}, {"fr", "Aide (F1)", "Tenir la position (H)"},
        {"es", "Ayuda (F1)", "Mantener posici\xF3n (H)"}, {"it", "Aiuto (F1)", "Mantieni posizione (H)"},
        {"pt", "Ajuda (F1)", "Manter posi\xE7\xE3o (H)"},
        {"ko", "\x84\xEF\x8E\xE0\x89\x92 (F1)", "\x8E\xF3\x91\xE8 \x81\xCE\x8C\xC8 (H)"},
    };
    for (const auto& tip : tips)
        if (language == tip.code) return which == 1 ? tip.help : tip.hold;
    return which == 1 ? "Help (F1)" : "Hold position (H)";
}

void draw_topbar_icons() {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    const auto* bar = &graphics()[2];
    const bool pointer = Mouse_Shown() != 0;
    const int mx = mouse_x(), my = mouse_y();
    static int hover_which = 0;
    static std::uint32_t hover_since = 0;
    int hovered = 0;
    if (const auto help = help_icon_rect(layout); help.shown) {
        for (int column = help.x; column < help.x + help.w; ++column) copy(bar, column, 0, column < 6 ? column : 3, 0, 1, 32);
        const bool over = pointer && inside(help, mx, my);
        if (over) hovered = 1;
        draw_icon(kHelpIcon, kHelpIconWidth, kHelpIconFrameWidth, kHelpIconHeight,
                  adv::Help_IsOpen() ? 2 : over ? 1 : 0, help.x, help.y);
    }
    if (const auto hold = hold_icon_rect(layout); hold.shown) {
        for (int column = hold.x; column < hold.x + hold.w; ++column) copy(bar, column, 0, 147, 0, 1, 32);
        const bool over = pointer && inside(hold, mx, my);
        if (over) hovered = 2;
        bool holding = false;
        ITERATOR iterator{};
        Iterate_UnitInitList(&iterator, &g_selected_units);
        while (auto* unit = Iterate_UnitNextList(&iterator)) holding = holding || adv::Hold_Active(unit);
        draw_icon(kHoldIcon, kHoldIconWidth, kHoldIconFrameWidth, kHoldIconHeight,
                  holding ? 2 : over ? 1 : 0, hold.x, hold.y);
    }
    if (hovered != hover_which) {
        hover_which = hovered;
        hover_since = Timer_get_ms();
    }
    if (hovered && !adv::Help_IsOpen() && Timer_get_ms() - hover_since >= 400) {
        const char* tip = topbar_tip(hovered);
        const auto icon = hovered == 1 ? help_icon_rect(layout) : hold_icon_rect(layout);
        int x = icon.x + icon.w / 2 - Font_Width(tip, 1) / 2;
        if (x < 2) x = 2;
        Font_XPrint(x, 36, tip, 0, 1, (::dk::palette_remaps + 0x300), message_clip(), nullptr);
    }
}
} // namespace

int IGI_AdvTopBarButtonAt(int x, int y) {
    const auto layout = ComputeGameplayLayout(Video_OffScreenXSize(), Video_OffScreenYSize());
    if (inside(help_icon_rect(layout), x, y)) return 1;
    if (inside(hold_icon_rect(layout), x, y)) return 2;
    return 0;
}

void IGI_UpdateDisplay() {
    // Advanced: under the see-through help screen everything is drawn fresh each
    // frame, so the darkening does not pile up on panels that are not redrawn.
    if (adv::Help_IsOpen()) IGI_AdvRedrawAll();
    {   // Advanced: redraw the behaviour buttons when the selection's mission starts or ends.
        static bool on_mission = false;
        const auto* unit = ::dk::igi_shared.first_unit;
        const bool now = unit && unit->current_order.kind == 18;
        if (now != on_mission) {
            on_mission = now;
            ::dk::IGI_SelUnitsRefreshInfo(); // the summary shows the mission's pursuit / independence
            for (int zone = 53; zone <= 55; ++zone) igi_zones()[zone].update = 1;
        }
    }
    ::dk::IGI_SelUnitsValidate();
    ::dk::IGI_SelBuildValidate();
    auto& building_mode = ::dk::igi_build_panel.mode;
    if (!igi_shared.first_unit) {
        const int mode = bridge_override();
        if ((mode >= 1 && mode <= 5) || mode == 9 || mode == 10) {
            ::dk::IGI_SetActionMode(0);
        }
        if (mfd_mode() == 1 && building_mode == 1) ::dk::IGI_SetBuildMfdMode(0);
    }
    auto& buttons = ::dk::igi_hover.buttons;
    Mouse_Current(&mouse_x(), &mouse_y(), &buttons);
    ::dk::igi_hover.modifiers = Key_CustomKeyState();
    auto& mouse_changed = ::dk::igi_input.mouse_changed;
    if (mouse_changed) mouse_buttons() = buttons;
    const int previous_zone = hover_zone();
    hover_zone() = IGI_GetActiveZoneAt(mouse_x(), mouse_y());
    auto& tile_x = ::dk::igi_hover.tile_x;
    auto& tile_y = ::dk::igi_hover.tile_y;
    auto& item = ::dk::igi_hover.item;
    tile_x = 0;
    item = nullptr;
    tile_y = 0;
    ::dk::igi_hover.item_visible = 0;
    ::dk::igi_hover.unit = nullptr;
    ::dk::igi_hover.building = nullptr;
    igi_hover.waypoint = nullptr;
    switch (hover_zone()) {
    case 36: {
        const int x = (std::max)(1, add(sub(mouse_x(), minimap_screen_x()), minimap_origin_x()));
        const int y = (std::max)(1, add(sub(mouse_y(), minimap_left()), minimap_ref()));
        tile_x = static_cast<std::uint16_t>(x < map_width() ? x : sub(map_width(), 1)) / 24;
        tile_y = static_cast<std::uint16_t>(y < map_height() ? y : sub(map_height(), 1)) / 24;
        break;
    }
    case 37: {
        const int x = (static_cast<std::uint16_t>(screen_to_x(mouse_x())) + 12) / 24;
        tile_x = static_cast<std::uint16_t>((std::max)(1, (std::min)(x, sub(map_width(), 1))));
        const int y = (static_cast<std::uint16_t>(screen_to_y(mouse_y())) + 12) / 24;
        tile_y = static_cast<std::uint16_t>((std::max)(1, (std::min)(y, sub(map_height(), 1))));
        break;
    }
    case 44:
        SList_PeekAtXY(::dk::igi_build_panel.lists[building_mode], mouse_x(), mouse_y(), nullptr, &item, nullptr);
        break;
    }
    igi_zones()[hover_zone()].update = 1;
    igi_zones()[previous_zone].update = 1;
    IGI_UpdateNonZones();
    IGI_ActiveZoneOperationReverse(0);
    if (::dk::igi_hover.show_tooltip && hover_zone()) {
        IGI_DispToolTip(hover_zone());
    }
    IGI_DisplayDebugInfo();
    // Advanced: long tips for the order tab's buttons after 400 ms over one,
    // and the F1 help screen over everything.
    {
        static int tip_zone = 0;
        static std::uint32_t tip_since = 0;
        const int zone = hover_zone();
        const bool order_button = mfd_mode() == 2 && zone >= 0x2F && zone <= 0x38 && !adv::Help_IsOpen();
        if (!order_button) tip_zone = 0;
        else if (zone != tip_zone) {
            tip_zone = zone;
            tip_since = Timer_get_ms();
        } else if (Timer_get_ms() - tip_since >= 400) {
            const auto& rect = igi_zones()[zone];
            adv::Help_DrawOrderTip(zone, rect.left, rect.top, rect.right, rect.bottom);
        }
        draw_topbar_icons();
        adv::Help_Draw();
    }
#ifdef DARKREIGN_PORTMASTER
    if (const auto target = IGI_PadFocusedTarget()) draw_pad_focus(*target);
#endif
    if (Mouse_Shown()) IGI_UpdateCursor();
    Graph_PageUpdate();
    mouse_changed = 0;
    scroll_latch() = 0;
}

void IGI_LoadFont(const char* name, int slot) {
    char path[0x104]{};
    ::dk::Utils_MakeFN(
        path, ::dk::tactics_save_state.interface_directory, ::dk::tactics_save_state.briefing_directory, name, original_data::str_005D1418, original_data::str_005D1414);
    if (!Font_Open(path, slot)) {
        error_file() = original_data::str_005D141C;
        error_line() = 0x1655;
        ::dk::_error(0, original_data::str_005D1440, path);
    }
}

void IGI_LoadBmp(TILE_BITMAP* bitmap, const char* name, int width, int height) {
    char path[0x104]{};
    ::dk::Utils_MakeFN(
        path, ::dk::tactics_save_state.interface_directory, ::dk::tactics_save_state.briefing_directory, name, original_data::str_005D1454, original_data::str_005D1450);
    std::uint8_t* pixels{};
    int actual_width{}, actual_height{}, depth{};
    const int result = ::dk::BMP_Read(
        path, &pixels, nullptr, &actual_width, &actual_height, &depth);
    if (result) error(0, 0x166A, original_data::str_005D1458, original_data::str_005D147C, result, path);
    if (depth != 8) error(4, 0x1670, original_data::str_005D1490, original_data::str_005D14B4, path);
    if (actual_width != width || actual_height != height) error(4, 0x1676, original_data::str_005D14CC, original_data::str_005D14F0, path, width, height);
    if (!Graph_BmpCreate(bitmap, width, height, pixels)) error(3, 0x167C, original_data::str_005D1518, original_data::str_005D153C, path);
}

void IGI_FreeBmp(TILE_BITMAP* bitmap) {
    free_bitmap(bitmap);
}

void IGI_LoadDefinedBitmaps() {
    for (int i = 0; i < 29; ++i) {
        const auto& definition = bitmap_definitions()[i];
        IGI_LoadBmp(&graphics()[i], definition.name, definition.width, definition.height);
    }
}

void IGI_FreeDefinedBitmaps() {
    for (auto& bitmap : graphics()) free_bitmap(&bitmap);
}

void IGI_LoadStaticAnimation() {
    const auto make_path = &::dk::Utils_MakeFN;
    const auto read_bitmap = &::dk::BMP_Read;
    for (int i = 0; i < 8; ++i) {
        char name[13];
        std::strcpy(name, original_data::str_005D08E8);
        name[6] = static_cast<char>('0' + i / 10);
        name[7] = static_cast<char>('0' + i % 10);
        char path[0x104]{};
        make_path(path, ::dk::tactics_save_state.interface_directory, ::dk::tactics_save_state.briefing_directory, name, original_data::str_005D154C, original_data::str_005D1548);
        std::uint8_t* pixels{};
        int width{}, height{}, depth{};
        auto* frame = &static_frames()[i];
        if (read_bitmap(path, &pixels, nullptr, &width, &height, &depth)) {
            pixels = static_cast<std::uint8_t*>(dk_malloc(0x407EU));
            Graph_BmpCreate(frame, 130, 127, pixels);
            const auto color = Random_NonSync(256);
            Graph_BmpFill(frame, nullptr, nullptr, color);
        } else if (depth != 8 || width != 130 || height != 127) {
            error(4, 0x16C1, original_data::str_005D1550, original_data::str_005D1574, path, 130, 127);
        } else if (!Graph_BmpCreate(frame, width, height, pixels)) {
            error(3, 0x16C8, original_data::str_005D15B4, original_data::str_005D15D8, path);
        }
    }
}

void IGI_FreeStaticAnimation() {
    for (auto& bitmap : static_frames()) free_bitmap(&bitmap);
}

void IGI_LoadGraphics() {
    for (int i = 0; i < 29; ++i) {
        const auto& definition = bitmap_definitions()[i];
        IGI_LoadBmp(&graphics()[i], definition.name, definition.width, definition.height);
    }
    IGI_LoadStaticAnimation();
    if (japanese()) {
        Font_Init(0x9600U);
        IGI_LoadFont(original_data::str_005D15E4, 0);
        IGI_LoadFont(original_data::str_005D15F0, 1);
        IGI_LoadFont(original_data::str_005D15FC, 2);
    } else {
        Font_SetColour(0, static_cast<std::uint8_t>(*MLString_KeyLookupPtrDef(original_data::str_005D160C, 1, original_data::str_005D1608)));
        Font_SetColour(1, static_cast<std::uint8_t>(*MLString_KeyLookupPtrDef(original_data::str_005D1628, 1, original_data::str_005D1624)));
    }
}

void IGI_FreeGraphics() {
    Graph_BmpDispose(&igi_minimap);
    Graph_BmpDispose(&igi_terrain_minimap);
    for (auto& frame : static_frames()) free_bitmap(&frame);
    if (japanese()) {
        Font_Close(2);
        Font_Close(1);
        Font_Close(0);
        Font_Shutdown();
    }
    for (auto& bitmap : graphics()) free_bitmap(&bitmap);
}

void IGI_InitDisplayInfo() {
    redraw() = 1;
    redraw_backdrop() = 1;
    ::dk::igi_button_art[0].height = 22;
    ::dk::igi_button_art[0].source_x = 0;
    scroll_latch() = 0;
    edge_scroll_state = {};
    Video_ClearSubpixelScroll();
    ::dk::igi_display_skip = 0;
    ::dk::igi_button_art[0].width = 71;
    ::dk::igi_button_art[0].text_y = 5;
    ::dk::igi_button_art[1].height = 22;
    ::dk::igi_button_art[0].text_left = 7;
    ::dk::igi_button_art[0].text_right = 63;
    ::dk::igi_button_art[1].width = 103;
    ::dk::igi_button_art[1].text_left = 9;
    ::dk::igi_button_art[1].text_y = 5;
    ::dk::igi_button_art[2].height = 22;
    ::dk::igi_button_art[1].text_right = 96;
    ::dk::igi_button_art[2].width = 153;
    ::dk::igi_button_art[2].text_left = 11;
    ::dk::igi_button_art[2].text_y = 5;
    auto& maximum_a = ::dk::resource_segment_scale;
    auto& maximum_b = ::dk::reservoir_size;
    maximum_a = 0;
    maximum_b = 0;
    ::dk::igi_resource_supply = 0;
    const int count = ::dk::g_building_type_count;
    ::dk::maximum_reservoir_capacity = 0;
    ::dk::igi_button_art[2].text_right = 145;
    ::dk::igi_button_art[1].source_x = 284;
    ::dk::igi_button_art[2].source_x = 696;
    if (count <= 0) return;
    for (int i = 0; i < count; ++i) {
        const auto* type = &building_definitions[i];
        const int a = type->resources[1].initial_amount;
        const int b = type->resources[0].sale_cost;
        maximum_a = (std::max)(a, maximum_a);
        maximum_b = (std::max)(b, maximum_b);
    }
}

void IGI_InitClocks() {
    auto* bitmap = (&::dk::igi_static_radar);
    if (!Graph_BmpCreate(bitmap, 64, 50, nullptr)) {
        error_file() = original_data::str_005D163C;
        error_line() = 0x175C;
        ::dk::_error(4, original_data::str_005D1660);
    }
    Graph_SetupRadar(bitmap);
}

void IGI_DoneClocks() {
    Graph_BmpDispose((&::dk::igi_static_radar));
}

void IGI_InitDisp() {
    IGI_InitDisplayInfo();
    IGI_LoadGraphics();
    IGI_InitMiniMap();
    IGI_InitClocks();
    if (::dk::NET_multiplay()) {
        ::dk::NET_register_message(&IGI_DisplayMultiplayerMessages);
        ::dk::IGI_InitPauseHandler();
        ::dk::NET_register_pause(&::dk::IGI_HandlePause);
    }
    Mouse_SetPosition(224, 256);
}

void IGI_CloseDisp() {
    Video_ClearSubpixelScroll();
    IGI_FreeGraphics();
    IGI_DoneClocks();
    if (::dk::NET_multiplay()) {
        ::dk::NET_register_pause(nullptr);
        ::dk::IGI_DonePauseHandler();
    }
}

} // namespace dk
