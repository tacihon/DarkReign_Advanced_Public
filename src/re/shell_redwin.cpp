#include "shell_redwin.h"
#ifdef DARKREIGN_PORTMASTER
#include "handheld_input.h"
#include "sdl_input.h"
#include <tuple>
#include <vector>
#endif
#include "dk_globals.h"
#include "dk_data.h"

#include "backbuf.h"
#include "debug.h"
#include "dk_platform.h"
#include "dk_structs.h"
#include "event.h"
#include "font.h"
#include "graph.h"
#include "mouse.h"
#include "shell_chunks.h"
#include "tactics.h"
#include "tlog.h"
#include "video.h"

#include <algorithm>
#include <cstring>

namespace dk {


namespace {

struct Pixl {
    std::uint8_t header[12];
    std::uint16_t width, height;
    std::uint8_t pixels[1];
};

struct WindowClass {
    WindowClass* next;
    std::uint32_t type;
    RedwinProc proc;
};


using PaletteEntry = std::uint8_t[4];
PaletteEntry palette_storage[256]{};
inline auto& palette() noexcept { return palette_storage; }
auto& fonts() noexcept { return shell_fonts; }
inline int& bitmap_fonts() noexcept { return ::dk::g_latin_fonts; }
const void* saved_palette_storage{};
inline auto& saved_palette() noexcept { return saved_palette_storage; }
int fade_storage{};
inline auto& fade() noexcept { return fade_storage; }
int fade_step_storage{};
inline auto& fade_step() noexcept { return fade_step_storage; }
WindowClass* classes_storage{};
inline auto& classes() noexcept { return classes_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& scrollbar_width() noexcept {
    static int value = original_data::scrollbar_width_initial;
    return value;
}
inline auto& scrollbar_height() noexcept {
    static int value = original_data::scrollbar_height_initial;
    return value;
}
#else
int scrollbar_width_storage = original_data::scrollbar_width_initial;
inline auto& scrollbar_width() noexcept { return scrollbar_width_storage; }
int scrollbar_height_storage = original_data::scrollbar_height_initial;
inline auto& scrollbar_height() noexcept { return scrollbar_height_storage; }
#endif
void* widget_art_storage[4]{};
inline auto& widget_art() noexcept { return widget_art_storage; }
unsigned key_sequence_storage{};
inline auto& key_sequence() noexcept { return key_sequence_storage; }
REDWIN_WINDOW* directory_window_storage{};
inline auto& directory_window() noexcept { return directory_window_storage; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }


template<class T>
T* word_ptr(RedwinWord value) { return reinterpret_cast<T*>(value); }

RedwinWord word(const void* ptr) { return reinterpret_cast<RedwinWord>(ptr); }

bool contains(const REDWIN_WINDOW* w, int x, int y) {
    return x >= w->x && y >= w->y && x < w->x + w->width && y < w->y + w->height;
}

void hover(REDWIN_WINDOW* w, int x, int y) {
    if (contains(w, x, y)) w->flags |= 4;
    else w->flags &= ~4U;
}

bool callable(const REDWIN_WINDOW* w) { return w && w->proc; }

void close_children(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    while (w->children) {
        if (callable(w->children)) w->children->proc(w->children, message, a, b, c, d);
    }
}

void add_directory_item(const char* name, void* context, int directory, std::uintptr_t argument) {
    const auto flags = word(context);
    if (!(flags & (directory ? 4 : 2))) return;
    if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2] && !(flags & 1)))) return;
    using Filter = int (*)(const char*);
    if (argument && !reinterpret_cast<Filter>(argument)(name)) return;
    redwinSendMsg(directory_window(), 0x63, word(name), 0, 0, 0);
}

void release(void*& allocation) {
    if (allocation) dk_free(&allocation);
    allocation = nullptr;
}

void advance_fade() {
    if (fade_step() > 0) {
        fade() += fade_step();
        redwinPaletteSet(nullptr, 0, 0);
        if (fade() == 256) fade_step() = 0;
    }
    if (fade_step() < 0) {
        fade() += fade_step();
        redwinPaletteSet(nullptr, 0, 0);
        if (fade() == 0) {
            fade_step() = 0;
            Graph_ScreenClear();
        }
    }
}

void fade_out() {
    fade_step() = -16;
    do {
        Graph_PageUpdate();
        advance_fade();
    } while (fade_step());
}

TILE_BITMAP bitmap(const void* data) {
    auto* image = static_cast<const Pixl*>(data);
    return {const_cast<std::uint8_t*>(image->pixels), 0, image->width, image->height};
}

void draw_font_bitmap(ShellFont& font, int x, int y, const char* text, const GRAPH_CLIP_RECT* clip) {
    if (!text || !font.allocation) return;
    TILE_BITMAP source{font.pixels, 0, font.width, font.height};
    auto* dest = Backbuf_GetBackbuffer();
    int dx = 0;
    for (const auto* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        if (*p == '\t') {
            dx = dx - dx % 60 + 60;
        } else if (const int width = font.widths[*p]) {
            Graph_BmpOverlay(dest, clip, nullptr, x + dx, y, &source, font.offsets[*p], 0, width, font.height);
            dx += width;
        }
    }
}

} // namespace

void redwinPaletteSet(const void* rgb, int first, int count) {
    auto* input = static_cast<const std::uint8_t*>(rgb);
    if (input) {
        for (int i = first; i < first + count; ++i, input += 3) {
            std::memcpy(palette()[i], input, 3);
            palette()[i][3] = 0;
        }
    }
    fade() = std::clamp(fade(), 0, 256);
    PaletteEntry colors[256]{};
    for (int i = 0; i < 256; ++i)
        for (int channel = 0; channel < 3; ++channel)
            colors[i][channel] = static_cast<std::uint8_t>(palette()[i][channel] * fade() >> 8);
    Video_SetPalette(colors, 0, 256);
}

void redwinPaletteUpdate() {
    advance_fade();
}

void redwinScreenUpdate() {
    Graph_PageUpdate();
    advance_fade();
}

void redwinPaletteChange(const void* rgb, int first, int end) {
    if (!fade()) {
        redwinPaletteSet(rgb, first, end);
        fade_step() = 32;
        return;
    }
    auto* input = static_cast<const std::uint8_t*>(rgb);
    int i = first;
    // The native comparison starts at 8*first; setting starts at 4*first.
    for (; i < end; ++i, input += 3)
        if (std::memcmp(palette()[i + first], input, 3)) break;
    if (i == end) return;
    fade_out();
    redwinPaletteSet(rgb, first, end);
    fade_step() = 16;
}

void redwinPaletteSaveTemp(const void* rgb) {
    saved_palette() = rgb;
}

void redwinPaletteRestoreTemp() {
    fade() = 256;
    fade_step() = 16;
    if (saved_palette()) redwinPaletteChange(saved_palette(), 0, 256);
}

void redwinFontKill(int index) {
    if (bitmap_fonts()) release(fonts()[index].allocation);
}

void redwinFontInit(int index, const char* name) {
    if (!bitmap_fonts()) return;
    auto& font = fonts()[index];
    release(font.allocation);
    font.allocation = chunkLoad(name, 0x2E464C54U, nullptr);
    if (index == 10 || index == 13) {
        standalone_startup_stage(name);
        standalone_startup_stage(font.allocation ? "Shell font chunk loaded" : "Shell font chunk missing");
    }
    if (!font.allocation) return;
    auto* image = static_cast<const Pixl*>(chunkFind(font.allocation, 0x5049584CU));
    if (!image) {
        if (bitmap_fonts()) release(font.allocation);
        return;
    }
    font.pixels = const_cast<std::uint8_t*>(image->pixels);
    font.width = image->width;
    font.height = image->height;
    const auto marker = font.pixels[0];
    unsigned x = 1;
    for (unsigned i = 0; i < 256; ++i) {
        font.offsets[i] = static_cast<std::uint16_t>(x);
        while (x < font.width && font.pixels[x] != marker) ++x;
        font.widths[i] = static_cast<std::uint16_t>(x - font.offsets[i]);
        if (x < font.width) ++x;
    }
}

void redwinFontSize(int index, const char* text, int* width, int* height) {
    if (!bitmap_fonts()) {
        if (height) *height = Font_Height(index);
        const int pixels = Font_Width(text, index);
        if (width) *width = pixels;
        return;
    }
    int pixels = 0, rows = 0;
    const auto& font = fonts()[index];
    if (text && font.allocation) {
        for (const auto* p = reinterpret_cast<const unsigned char*>(text); *p; ++p)
            pixels += font.widths[*p];
        rows = font.height;
    }
    if (width) *width = pixels;
    if (height) *height = rows;
}

void redwinFontDrawClip(int index, int x, int y, const char* text, const GRAPH_CLIP_RECT* clip) {
    if (bitmap_fonts()) {
        draw_font_bitmap(fonts()[index], x, y, text, clip);
        return;
    }
    if (index < 0) Debug_Assert(0xE3, original_data::str_0060F0A8, original_data::str_0060F09C);
    if (index >= 20) Debug_Assert(0xE4, original_data::str_0060F0E8, original_data::str_0060F0D4);
    if (y <= 480 && y >= -64) {
        auto* target = Backbuf_GetBackbuffer();
        Font_XPrint(x, y, text, 0, index, ::dk::palette_remaps, clip, target);
    }
}

void redwinFontDraw(int index, int x, int y, const char* text) {
    if (bitmap_fonts())
        draw_font_bitmap(fonts()[index], x, y, text, nullptr);
    else
        redwinFontDrawClip(index, x, y, text, nullptr);
}

void redwinDrawPIXL(const void* image, int x, int y, int width, int height, int sx, int sy) {
    const auto source = bitmap(image);
    Graph_BmpCopy(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, &source, sx, sy, width, height);
}

void redwinDrawBox(REDWIN_WINDOW* w, int color) {
    Graph_BmpHollowBox(Backbuf_GetBackbuffer(), nullptr, nullptr, w->x, w->y, w->width, w->height, color);
}

void redwinDraw(REDWIN_WINDOW* w) {
    const bool active = (w->flags & 4) != 0;
    const bool pressed = (w->flags & 8) != 0;
    if (!w->picture) {
        const int color = active ? (pressed ? w->pressed_x : w->active_x) : w->normal_x;
        if (color >= 0 && !w->children) redwinDrawBox(w, color);
        return;
    }
    // Both active picture states use +0x2C for the horizontal source.
    const int sx = active ? w->pressed_x : w->normal_x;
    const int sy = active ? (pressed ? w->pressed_y : w->active_y) : w->normal_y;
    if (sx < 0 || sy < 0) return;
    redwinDrawPIXL(w->picture, w->x + w->draw_x, w->y + w->draw_y, w->draw_width, w->draw_height, sx, sy);
}

std::intptr_t redwinSendMsg(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    return w && w->proc ? w->proc(w, message, a, b, c, d) : -2;
}

REDWIN_WINDOW* redwinFindWindow(REDWIN_WINDOW* w, int x, int y) {
    while (w && (x < w->x || y < w->y || x >= w->x + w->width || y >= w->y + w->height))
        w = w->next;
    if (!w) return nullptr;
    if (w->children)
        if (auto* child = redwinFindWindow(w->children, x, y)) return child;
    return w->flags & 1 ? nullptr : w;
}

std::intptr_t redwinProcDefault(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if ((message & 0x80000000U) && callable(w->children))
        w->children->proc(w->children, message | 0x40000000U, a, b, c, d);
    if ((message & 0x40000000U) && callable(w->next))
        w->next->proc(w->next, message, a, b, c, d);
    switch (static_cast<std::uint16_t>(message)) {
        case 2: {
            close_children(w, message, a, b, c, d);
            if (w->parent) {
                auto** current = &w->parent->children;
                while (*current && *current != w) current = &(*current)->next;
                if (*current) *current = w->next;
            }
            release(w->owned);
            void* allocation = w;
            dk_free(&allocation);
            return 0;
        }
        case 3:
            if ((w->flags & 2) && w->parent) {
                w->flags = (w->flags & ~12U) | (w->parent->flags & 12U);
                return static_cast<int>(w->parent->flags & 12U);
            }
            return static_cast<int>(w->flags);
        case 0x11:
            w->picture = word_ptr<const void>(a);
            w->normal_x = static_cast<std::int16_t>(b);
            w->normal_y = static_cast<std::int16_t>(b >> 16);
            w->active_x = static_cast<std::int16_t>(c);
            w->active_y = static_cast<std::int16_t>(c >> 16);
            w->pressed_x = static_cast<std::int16_t>(d);
            w->pressed_y = static_cast<std::int16_t>(d >> 16);
            return w->pressed_y;
        case 0x12:
            w->draw_x = static_cast<int>(a) - w->x;
            w->draw_y = static_cast<int>(b) - w->y;
            w->draw_width = static_cast<int>(c);
            w->draw_height = static_cast<int>(d);
            return reinterpret_cast<std::intptr_t>(w);
        case 0x29: {
            auto result = reinterpret_cast<std::intptr_t>(w);
            for (auto* child = w->children; child; child = child->next)
                result = child->proc ? child->proc(child, 0x29, a, b, c, d) : 0;
            return result;
        }
        case 0x2C:
            if (!w->parent) return reinterpret_cast<std::intptr_t>(w);
            return w->parent->proc ? w->parent->proc(w->parent, 0x2C, a, b, c, d) : 0;
        case 0x80:
            w->owned = word_ptr<void>(a);
            return reinterpret_cast<std::intptr_t>(w);
        default:
            return 0;
    }
}

std::intptr_t redwinProcRECT(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if (static_cast<std::uint16_t>(message) == 0x10) {
        redwinDrawBox(w, w->normal_x);
        Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, w->x + 1, w->y + 1, w->width - 2, w->height - 2, 4);
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcBTTN(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    switch (static_cast<std::uint16_t>(message)) {
        case 1:
        case 0x32: w->action = a; break;
        case 3: if (!c) w->flags &= ~8U; break;
        case 0x10: redwinDraw(w); break;
        case 0x20: hover(w, static_cast<int>(a), static_cast<int>(b)); break;
        case 0x28:
            if (w->flags & 4) w->flags |= 8;
            redwinSendMsg(w->parent, 0x31, w->action, 0, 0, 0);
            break;
        case 0x29: {
            auto* parent = w->parent;
            if ((w->flags & 12) == 12) redwinSendMsg(parent, 0x30, w->action, 0, 0, 0);
            auto* child = parent->children;
            while (child && child != w) child = child->next;
            if (!child) return 1;
            w->flags &= ~8U;
            break;
        }
        case 0x2A: w->flags |= 0x80000000U; break;
        case 0x70: if (w->children) return redwinSendMsg(w->children, message, a, b, c, d); break;
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcGRAB(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& low_x = w->drag_low_x;
    auto& low_y = w->drag_low_y;
    auto& high_x = w->drag_high_x;
    auto& high_y = w->drag_high_y;
    auto& offset_x = w->drag_offset_x;
    auto& offset_y = w->drag_offset_y;
    switch (static_cast<std::uint16_t>(message)) {
        case 1:
            w->action = a;
            low_x = w->x;
            low_y = w->y;
            high_x = w->x + static_cast<int>(b) - w->width;
            high_y = w->y + static_cast<int>(c) - w->height;
            break;
        case 0x10: redwinDraw(w); break;
        case 0x20:
            hover(w, static_cast<int>(a), static_cast<int>(b));
            if (c && (w->flags & 8)) {
                w->x = (std::min)((std::max)(static_cast<int>(a) + offset_x, low_x), high_x);
                w->y = (std::min)((std::max)(static_cast<int>(b) + offset_y, low_y), high_y);
                redwinSendMsg(w->parent, 0x44, w->y - low_y, high_y - low_y, 0, 0);
            }
            break;
        case 0x28:
            if (w->flags & 4) w->flags |= 8;
            redwinSendMsg(w->parent, 0x31, w->action, 0, 0, 0);
            offset_x = w->x - static_cast<int>(a);
            offset_y = w->y - static_cast<int>(b);
            break;
        case 3:
            if (c) break;
            [[fallthrough]];
        case 0x29:
            if (w->flags & 8) {
                w->flags &= ~8U;
                redwinSendMsg(w->parent, 0x30, w->action, 0, 0, 0);
            }
            break;
        case 0x45:
            if (!(w->flags & 8)) {
                const int scroll = (std::max)(static_cast<int>(a) - static_cast<int>(b), 0);
                w->y = low_y + (scroll ? (high_y - low_y) * static_cast<int>(c) / scroll : 0);
                return 0;
            }
            break;
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcSCRL(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& total = w->widget_total;
    auto& visible = w->widget_visible;
    auto& position = w->widget_position;
    auto& grab = w->widget_scroll;
    auto& up = w->scroll_up;
    auto& down = w->scroll_down;
    auto& up_held = w->scroll_up_held;
    auto& down_held = w->scroll_down_held;
    const auto change = [&](int value) { redwinSendMsg(w->parent, 0x50, value, 0, 0, 0); };
    switch (static_cast<std::uint16_t>(message)) {
        case 1: {
            total = static_cast<int>(a);
            visible = static_cast<int>(b);
            position = static_cast<int>(c);
            const auto picture = word(chunkFind(widget_art()[d ? 1 : 0], 0x5049584CU));
            const int sw = scrollbar_width(), sh = scrollbar_height();
            const auto row = static_cast<unsigned>(sh) << 16;
            up = redwinInit(0x4254544EU, w, 0, 0, 0, sw, sh, 1, 0, 0, 0);
            redwinSendMsg(up, 0x11, picture, 0, 0, row);
            down = redwinInit(0x4254544EU, w, 0, 0, w->height - sh, sw, sh, 2, 0, 0, 0);
            redwinSendMsg(down, 0x11, picture, row * 3, row * 3, row * 4);
            grab = redwinInit(0x47524142U, w, 0, 0, sh, sw, sh, 3, sw, w->height - 2 * sh, 0);
            redwinSendMsg(grab, 0x11, picture, row * 2, row * 2, row * 2);
            up_held = down_held = 0;
            break;
        }
        case 3:
            if (contains(up, static_cast<int>(a), static_cast<int>(b)) && up_held) change(position - 1);
            else if (contains(down, static_cast<int>(a), static_cast<int>(b)) && down_held) change(position + 1);
            break;
        case 0x10: redwinDraw(w); break;
        case 0x29:
        case 0x30: up_held = down_held = 0; break;
        case 0x2C: redwinSendMsg(w->parent, 0x2C, a, b, c, d); break;
        case 0x31:
            if (a == 1 || a == 2) {
                up_held = a == 1;
                down_held = a == 2;
                change(position + (a == 1 ? -1 : 1));
            } else if (a == 3) {
                change(position);
            }
            break;
        case 0x44: {
            const int travel = total - visible;
            const int span = static_cast<int>(b);
            const int half = travel > 0 ? (span / travel) / 2 : 0;
            d = (static_cast<int>(a) + half) * (std::max)(travel, 0) / span;
            c = (std::max)(travel, 0);
            change(static_cast<int>(d));
            break;
        }
        case 0x45:
            if (static_cast<int>(a) >= 0) total = static_cast<int>(a);
            if (static_cast<int>(b) >= 0) visible = static_cast<int>(b);
            if (static_cast<int>(c) >= 0) position = static_cast<int>(c);
            redwinSendMsg(grab, 0x45, total, visible, position, 0);
            break;
        case 0x46: return position;
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcTEXT(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto* text = w->text;
    switch (static_cast<std::uint16_t>(message)) {
        case 1:
            if (a) {
                const auto* source = word_ptr<const char>(a);
                std::memmove(text, source, std::strlen(source) + 1);
            }
            else *text = 0;
            w->normal_x = static_cast<std::int16_t>(b);
            w->active_x = static_cast<std::int16_t>(c);
            w->pressed_x = static_cast<std::int16_t>(d);
            break;
        case 0x10: {
            auto* parent = w->parent;
            const bool clipped = parent && (w->flags & 0x100);
            if (clipped && (parent->x + parent->width <= w->x || parent->y + parent->height <= w->y ||
                            w->x + w->width <= parent->x || w->y + w->height <= parent->y))
                break;
            int font = w->normal_x;
            if (w->flags & 4) font = w->flags & 8 ? w->pressed_x : w->active_x;
            if (w->flags & 0x200) font = w->pressed_x;
            int x = 0, y = 0;
            if (w->flags & 0xF0) {
                int width{}, height{};
                redwinFontSize(font, text, &width, &height);
                if (w->flags & 0x20) x = (w->width - width) / 2;
                else if (w->flags & 0x10) x = w->width - width;
                if (w->flags & 0x80) y = (w->height - height) / 2;
                else if (w->flags & 0x40) y = w->height - height;
            }
            if (clipped) {
                const GRAPH_CLIP_RECT clip{parent->x, parent->y, parent->width, parent->height};
                if (w->flags & 8)
                    Graph_BmpHollowBox(Backbuf_GetBackbuffer(), &clip, nullptr, parent->x, w->y, parent->width, w->height, 0xAA);
                redwinFontDrawClip(font, w->x + x, w->y + y, text, &clip);
            } else {
                redwinFontDraw(font, w->x + x, w->y + y, text);
            }
            break;
        }
        case 0x70:
            if (a) {
                const auto* source = word_ptr<const char>(a);
                std::memmove(text, source, std::strlen(source) + 1);
            }
            if (static_cast<int>(b) >= 0) w->normal_x = static_cast<std::int16_t>(b);
            if (static_cast<int>(c) >= 0) w->active_x = static_cast<std::int16_t>(c);
            if (static_cast<int>(d) >= 0) w->pressed_x = static_cast<std::int16_t>(d);
            break;
        case 0x71:
            if (a) std::memmove(word_ptr<char>(a), text, std::strlen(text) + 1);
            break;
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcLIST(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& total = w->widget_total;
    auto& visible = w->widget_visible;
    auto& scroll = w->widget_position;
    auto& scroll_window = w->widget_scroll;
    auto& row_height = w->widget_row_height;
    auto& font = w->widget_font;
    auto& selection = w->widget_selection;
    const auto update_scroll = [&] { redwinSendMsg(scroll_window, 0x45, total, visible, scroll, 0); };
    const auto position_rows = [&] {
        int y = w->y + (total - scroll - 1) * row_height;
        for (auto* row = w->children; row; row = row->next, y -= row_height) row->y = y;
    };
    switch (static_cast<std::uint16_t>(message)) {
        case 1:
            font = static_cast<int>(a);
            redwinFontSize(static_cast<int>(font), original_data::str_0060F114, nullptr, &row_height);
            total = scroll = 0;
            selection = nullptr;
            visible = w->height / row_height;
            scroll_window = word_ptr<REDWIN_WINDOW>(b);
            break;
        case 0x2C: redwinSendMsg(w->parent, 0x2C, a, b, c, d); break;
        case 0x50: {
            const int requested = static_cast<int>(a);
            a = (std::max)(total - visible, 0);
            scroll = std::clamp(requested, 0, static_cast<int>(a));
            update_scroll();
            position_rows();
            break;
        }
        case 0x51: return scroll;
        case 0x60:
        case 0x63: {
            ++total;
            auto* row = redwinInit(0x54455854U, w, 0x101, 2, 0, w->width - 2, row_height, a, font, font, font);
            update_scroll();
            if (static_cast<std::uint16_t>(message) == 0x63) {
                if (total == 1) break;
                auto* previous = w->children;
                for (; previous->next; previous = previous->next) {
                    char previous_text[256]{};
                    redwinSendMsg(previous->next, 0x71, word(previous_text), 0, 0, 0);
                    if (!a || std::strcmp(previous_text, word_ptr<const char>(a)) <= 0) break;
                }
                if (row != previous) {
                    w->children = w->children->next;
                    row->next = previous->next;
                    previous->next = row;
                }
            }
            position_rows();
            break;
        }
        case 0x61:
            close_children(w, 2, 0, 0, 0, 0);
            total = scroll = 0;
            update_scroll();
            break;
        case 0x68: {
            auto* row = w->children;
            while (row && !contains(row, static_cast<int>(a), static_cast<int>(b))) row = row->next;
            if (row) selection = row;
            for (row = w->children; row; row = row->next) row->flags &= ~12U;
            if (selection) {
                selection->flags = (selection->flags & ~4U) | 8;
                redwinSendMsg(w->parent, 0x6B, word(selection), 0, 0, 0);
            }
            break;
        }
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcSBOX(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& scroll = w->widget_scroll;
    auto& list = w->widget_list;
    switch (static_cast<std::uint16_t>(message)) {
        case 1: {
            const int width = w->width - scrollbar_width();
            scroll = redwinInit(0x5343524CU, w, 0, width, 0, scrollbar_width(), w->height, 0, 0, 0,
                               static_cast<int>(a) >= 8);
            list = redwinInit(0x4C495354U, w, 1, 0, 0, width, w->height, a, word(scroll), 0, 0);
            w->normal_x = 0xF0;
            break;
        }
        case 0x10: redwinDraw(w); break;
        case 0x29: redwinSendMsg(scroll, 0x29, a, b, c, d); break;
        case 0x50: redwinSendMsg(list, 0x50, a, 0, 0, 0); break;
        case 0x60:
        case 0x61:
        case 0x63: redwinSendMsg(list, static_cast<std::uint16_t>(message), a, b, c, d); break;
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

std::intptr_t redwinProcLBOX(REDWIN_WINDOW* w, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    switch (static_cast<std::uint16_t>(message)) {
        case 0x28:
            redwinSendMsg(w->widget_list, 0x68, a, b, 0, 0);
            break;
        case 0x2C:
            redwinSendMsg(w->parent, 0x2C, a, b, c, d);
            break;
        case 0x62:
            directory_window() = w;
            chunkEnumDirectory(add_directory_item, word_ptr<const char>(a), word_ptr<void>(b), c);
            break;
        case 0x6B:
            redwinSendMsg(w->parent, message, a, b, c, d);
            break;
        default:
            return redwinProcSBOX(w, message, a, b, c, d);
    }
    return redwinProcDefault(w, message, a, b, c, d);
}

int redwinClassInit(std::uint32_t type, RedwinProc proc) {
    if (!type || !proc) return -2;
    auto* entry = static_cast<WindowClass*>(dk_malloc(sizeof(WindowClass)));
    if (!entry) return -3;
    *entry = {classes(), type, proc};
    classes() = entry;
    return 0;
}

int redwinStartup() {
    fade() = fade_step() = 0;
    for (auto& font : fonts()) font.allocation = nullptr;
    for (unsigned i = 0; i < 4; ++i) {
        auto*& art = widget_art()[i];
        art = chunkLoad(original_data::redwin_widget_art_names[i].data(), 0x2E464C54U, art);
        if (!i && art) {
            if (auto* image = static_cast<const Pixl*>(chunkFind(art, 0x5049584CU))) {
                scrollbar_width() = image->width;
                scrollbar_height() = image->height / 5;
            }
        }
    }
    redwinClassInit(0x52454354U, redwinProcRECT);
    redwinClassInit(0x4254544EU, redwinProcBTTN);
    redwinClassInit(0x47524142U, redwinProcGRAB);
    redwinClassInit(0x5343524CU, redwinProcSCRL);
    redwinClassInit(0x54455854U, redwinProcTEXT);
    redwinClassInit(0x4C495354U, redwinProcLIST);
    redwinClassInit(0x53424F58U, redwinProcSBOX);
    redwinClassInit(0x4C424F58U, redwinProcLBOX);
    return 0;
}

int redwinShutdown() {
    fade_out();
    while (auto* entry = classes()) {
        classes() = entry->next;
        void* allocation = entry;
        dk_free(&allocation);
    }
    for (auto& art : widget_art()) release(art);
    if (bitmap_fonts())
        for (auto& font : fonts()) release(font.allocation);
    return 0;
}

REDWIN_WINDOW* redwinInit(std::uint32_t type, REDWIN_WINDOW* parent, unsigned flags,
                                    int x, int y, int width, int height, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto* entry = classes();
    if (!entry) return nullptr;
    while (entry->type != type) {
        const auto last_type = entry->type;
        entry = entry->next;
        if (!entry) return word_ptr<REDWIN_WINDOW>(last_type);
    }
    void* allocation = dk_calloc(1, sizeof(REDWIN_WINDOW));
    if (!allocation) return nullptr;
    auto* w = static_cast<REDWIN_WINDOW*>(allocation);
    w->next = nullptr;
    w->parent = parent;
    w->children = nullptr;
    w->type = type;
    w->flags = flags;
    w->x = x + (parent ? parent->x : 0);
    w->y = y + (parent ? parent->y : 0);
    w->width = w->draw_width = width;
    w->height = w->draw_height = height;
    w->draw_x = w->draw_y = 0;
    w->owned = nullptr;
    w->picture = nullptr;
    w->normal_x = 0xF0;
    w->active_x = 0xFA;
    w->pressed_x = 0xD0;
    w->data = 0;
    w->proc = entry->proc;
    if (!w->proc || w->proc(w, 1, a, b, c, d)) {
        dk_free(&allocation);
        return nullptr;
    }
    if (parent) {
        w->next = parent->children;
        parent->children = w;
    }
    return w;
}

int redwinDialogParse(REDWIN_WINDOW*) {
    // The pinned implementation is XOR EAX,EAX; RET.
    return 0;
}

#ifdef DARKREIGN_PORTMASTER
namespace {

bool PadList(const REDWIN_WINDOW* w) { return w->type == 0x4C495354U; }

void CollectPadWindows(REDWIN_WINDOW* first, std::vector<REDWIN_WINDOW*>& targets) {
    for (auto* child = first; child; child = child->next) {
        if (child->width <= 0 || child->height <= 0) continue;
        if (PadList(child)) {
            if (child->widget_total > 0) targets.push_back(child);
        } else if (child->type == 0x4254544EU) {
            if (!(child->flags & 1U)) targets.push_back(child);
        } else {
            CollectPadWindows(child->children, targets);
        }
    }
}

REDWIN_WINDOW* ActivePadRoot(REDWIN_WINDOW* root) {
    while (true) {
        auto* next = root->children;
        while (next && (next->type != 0x504F5050U || (next->flags & 1U))) next = next->next;
        if (!next) return root;
        root = next;
    }
}

bool SelectPadRow(REDWIN_WINDOW* list, int delta) {
    std::vector<REDWIN_WINDOW*> rows;
    for (auto* row = list->children; row; row = row->next) rows.push_back(row);
    if (rows.empty() || list->widget_visible <= 0) return false;
    std::reverse(rows.begin(), rows.end());
    const auto selected = std::find(rows.begin(), rows.end(), list->widget_selection);
    const int from = selected == rows.end() ? -1 : static_cast<int>(selected - rows.begin());
    const auto row = from < 0 ? (delta < 0 ? static_cast<int>(rows.size()) - 1 : 0) : from + delta;
    if (row < 0 || row >= static_cast<int>(rows.size())) return false;
    const int scroll = std::clamp(list->widget_position, std::max(0, row - list->widget_visible + 1), row);
    redwinSendMsg(list, 0x50, scroll, 0, 0, 0);
    auto* target = rows[row];
    redwinSendMsg(list, 0x68, target->x, target->y, 0, 0);
    return true;
}

REDWIN_WINDOW* pad_dialog{};
REDWIN_WINDOW* pad_focused{};
bool pad_visible{};

bool RedwinPadHasFocus() {
    if (!pad_dialog || pad_dialog->data) return false;
    return ActivePadRoot(pad_dialog) != pad_dialog || (pad_visible && pad_focused);
}

void RedwinPadAction(PadAction action) {
    if (!pad_dialog || pad_dialog->data) return;
    auto* root = ActivePadRoot(pad_dialog);
    if (action == PadAction::back) {
        redwinSendMsg(root, 0x2C, 27, 1, 0, key_sequence()++);
        return;
    }
    if (action == PadAction::activate) {
        if (!pad_visible || !pad_focused) return;
        std::vector<REDWIN_WINDOW*> targets;
        CollectPadWindows(root->children, targets);
        if (std::find(targets.begin(), targets.end(), pad_focused) == targets.end()) return;
        auto* target = pad_focused;
        if (PadList(target)) {
            if (!target->widget_selection) SelectPadRow(target, 1);
            else redwinSendMsg(target, 0x2C, 13, 0x1C, 0, key_sequence()++);
        } else {
            const auto x = target->x + target->width / 2;
            const auto y = target->y + target->height / 2;
            redwinSendMsg(target, 0x20, x, y, 0, 0);
            redwinSendMsg(target, 0x28, x, y, 1, 0);
            redwinSendMsg(target, 0x29, x, y, 0, 0);
        }
        return;
    }
    if (action < PadAction::up || action > PadAction::right) return;
    if (pad_visible && pad_focused && PadList(pad_focused) &&
        (action == PadAction::up || action == PadAction::down) &&
        SelectPadRow(pad_focused, action == PadAction::up ? -1 : 1)) return;
    pad_focused = RedwinPadNext(root, pad_visible ? pad_focused : nullptr, action);
    pad_visible = pad_focused != nullptr;
}

bool RedwinPadRepeat() { return pad_visible; }
void RedwinPadPointer() { pad_visible = false; pad_focused = nullptr; }

} // namespace

REDWIN_WINDOW* RedwinPadNext(REDWIN_WINDOW* root, REDWIN_WINDOW* current, PadAction direction) {
    std::vector<REDWIN_WINDOW*> targets;
    if (root) CollectPadWindows(ActivePadRoot(root)->children, targets);
    if (targets.empty()) return nullptr;
    if (std::find(targets.begin(), targets.end(), current) == targets.end()) {
        return *std::min_element(targets.begin(), targets.end(), [](auto* a, auto* b) {
            return std::pair{a->y, a->x} < std::pair{b->y, b->x};
        });
    }
    const bool vertical = direction == PadAction::up || direction == PadAction::down;
    const int sign = direction == PadAction::up || direction == PadAction::left ? -1 : 1;
    const auto metric = [&](const REDWIN_WINDOW* w) {
        const auto dx = w->x + w->width / 2 - current->x - current->width / 2;
        const auto dy = w->y + w->height / 2 - current->y - current->height / 2;
        const auto main = (vertical ? dy : dx) * sign;
        const auto cross = std::abs(vertical ? dx : dy);
        return std::tuple{main <= 0, main <= 0 ? main : main + 2 * cross, cross};
    };
    auto* best = current;
    for (auto* candidate : targets) {
        if (candidate == current) continue;
        if (best == current || metric(candidate) < metric(best)) best = candidate;
    }
    return best;
}
#endif

int redwinDialogRun(REDWIN_WINDOW* w) {
    if (!w || Tactics_WindowCloseRequested()) return 0;
#ifdef DARKREIGN_PORTMASTER
    const auto previous_callbacks = Handheld_GetFocusCallbacks();
    const auto previous_dialog = pad_dialog;
    const auto previous_focus = pad_focused;
    const auto previous_visible = pad_visible;
    pad_dialog = w;
    RedwinPadPointer();
    Handheld_SetFocusCallbacks({
        .action = RedwinPadAction,
        .repeat = RedwinPadRepeat,
        .pointer = RedwinPadPointer,
        .has_focus = RedwinPadHasFocus,
        .secondary_uses_back = true,
    });
#endif
    redwinSendMsg(w, 0x80000010U, 0, 0, 0, 0);
    Graph_PageUpdate();
    redwinPaletteUpdate();
    int recent_x = -1, recent_y = -1;
    unsigned recent_buttons = 0;
    do {
        int x{}, y{};
        unsigned buttons{};
#ifndef DARKREIGN_PORTMASTER
        Mouse_Current(&x, &y, &buttons);
        if (x != recent_x || y != recent_y) redwinSendMsg(w, 0x80000020U, x, y, buttons, 0);
        if (buttons != recent_buttons) {
            auto send_button = [&](unsigned message) {
                redwinSendMsg(redwinFindWindow(w, x, y), message, x, y, buttons, 0);
            };
            if ((buttons & 1) && !(recent_buttons & 1)) send_button(0x28);
            if (!(buttons & 1) && (recent_buttons & 1)) send_button(0x29);
            if ((buttons & 2) && !(recent_buttons & 2)) send_button(0x2A);
            if (!(buttons & 2) && (recent_buttons & 2)) send_button(0x2B);
        }
#else
        const auto move_pointer = [&](int px, int py) {
            if (px != recent_x || py != recent_y)
                redwinSendMsg(w, 0x80000020U, px, py, recent_buttons, 0);
            recent_x = px;
            recent_y = py;
        };
#endif
        INPUT_EVENT* tail{};
        INPUT_EVENT* head{};
        INPUT_EVENT event{};
        Event_PushEvent(&tail, &head);
        while (Event_GetEvent(&tail, &head, &event)) {
#ifdef DARKREIGN_PORTMASTER
            // Polling the final button state misses a press and release in the
            // same SDL batch. Deliver each edge at its own cursor position.
            unsigned message{};
            switch (event.flags) {
            case 0x40: case 0x800: message = 0x28; break;
            case 0x200: case 0x2000: message = 0x29; break;
            case 0x20: case 0x1000: message = 0x2A; break;
            case 0x400: case 0x4000: message = 0x2B; break;
            }
            if (message) {
                move_pointer(event.x, event.y);
                const unsigned mask = message < 0x2A ? 1U : 2U;
                if (message & 1U) recent_buttons &= ~mask;
                else recent_buttons |= mask;
                redwinSendMsg(redwinFindWindow(w, event.x, event.y), message,
                              event.x, event.y, recent_buttons, 0);
                continue;
            }
#endif
            if (event.flags != 0x80) continue;
            const auto sequence = key_sequence()++;
#ifdef DARKREIGN_PORTMASTER
            if (Input_TextFocused()) {
                redwinSendMsg(w, 0x2C, event.key, event.scan, event.modifiers, sequence);
                continue;
            }
#endif
            redwinSendMsg(redwinFindWindow(w, event.x, event.y), 0x2C,
                          event.key, event.scan, event.modifiers, sequence);
        }
#ifdef DARKREIGN_PORTMASTER
        Mouse_Current(&x, &y, &buttons);
        move_pointer(x, y);
#endif
        recent_x = x;
        recent_y = y;
        recent_buttons = buttons;
        redwinSendMsg(w, 0x80000003U, x, y, buttons, 0);
        redwinSendMsg(w, 0x80000010U, 0, 0, 0, 0);
#ifdef DARKREIGN_PORTMASTER
        if (pad_visible && pad_focused) {
            auto* focus = pad_focused;
            if (PadList(focus) && focus->widget_selection) focus = focus->widget_selection;
            redwinDrawBox(focus, 239);
        }
#endif
        Graph_PageUpdate();
        redwinPaletteUpdate();
    } while (!w->data && !Tactics_WindowCloseRequested());
#ifdef DARKREIGN_PORTMASTER
    Handheld_SetFocusCallbacks(previous_callbacks);
    pad_dialog = previous_dialog;
    pad_focused = previous_focus;
    pad_visible = previous_visible;
#endif
    if (Tactics_WindowCloseRequested()) return 0;
    return static_cast<int>(w->data);
}

int redwinEvent() {
    INPUT_EVENT* tail{};
    INPUT_EVENT* head{};
    INPUT_EVENT event{};
    int result = 0;
    Event_PushEvent(&tail, &head);
    while (Event_GetEvent(&tail, &head, &event)) {
        switch (event.flags) {
            case 0x40:
                log_file() = original_data::str_0060F178;
                log_line() = 0x536;
                tlog(0x200, original_data::str_0060F1A4);
                result = 1;
                break;
            case 0x80:
                log_file() = original_data::str_0060F1B8;
                log_line() = 0x53A;
                tlog(0x200, original_data::str_0060F1E4, static_cast<int>(event.key));
                result = 1;
                break;
            case 0x200:
                log_file() = original_data::str_0060F138;
                log_line() = 0x532;
                tlog(0x200, original_data::str_0060F164);
                result = 1;
                break;
        }
    }
    return result || Tactics_WindowCloseRequested();
}

} // namespace dk
