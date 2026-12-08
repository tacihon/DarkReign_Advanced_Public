#include "mm_instant_edit.h"
#include "mm_instant_entry.h"
#include "dk_globals.h"
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#include <SDL3/SDL.h>
#endif
#include "mlstring.h"

#include "backbuf.h"
#include "dk_platform.h"
#include "font.h"
#include "graph.h"
#include "mm_instant_desktop_live.h"
#ifdef DARKREIGN_PORTMASTER
#include "sdl_input.h"
#endif
#include "tlog.h"


#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iterator>

namespace dk::mm_instant {

namespace {

constexpr unsigned hot = 0x400U;
constexpr unsigned focused = 0x800U;
constexpr unsigned show_caret = 0x1000U;
constexpr unsigned owns_backing = 1U;
constexpr unsigned clear_on_type = 2U;


int add(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) + static_cast<unsigned>(b));
}

int subtract(int a, int b) {
    return std::bit_cast<int>(static_cast<unsigned>(a) - static_cast<unsigned>(b));
}

template<class Function, class Object>
Function virtual_slot(Object* object, unsigned offset) {
    const auto* table = *reinterpret_cast<const std::uintptr_t* const*>(object);
    return reinterpret_cast<Function>(table[offset / 4]);
}

char* edit_buffer() { return desktop_edit_buffer; }

void copy_text(char* destination, const char* source) {
    std::memcpy(destination, source, std::strlen(source) + 1);
}

std::uint32_t ticks() {
    return ::timeGetTime();
}

void redraw(Edit& edit) {
    virtual_slot<decltype(&DrawEdit)>(&edit, 0x20)(&edit, nullptr, nullptr);
}

void send_event(Edit& edit, int event, mm_instant_ui::Mouse* mouse) {
    using Event = void (*)(Edit*, void*, int, mm_instant_ui::Mouse*);
    virtual_slot<Event>(&edit, 4)(&edit, nullptr, event, mouse);
}

// Only the stock initialized IMouse fields are written. The position is
// the primary IPoint; the second IPoint starts at +1C.
void send_key_event(Edit& edit, int event) {
    struct SyntheticMouse {
        const std::uintptr_t* table;
        int fields[5];
        unsigned time;
        NativePoint press;
    } mouse;
    const auto& services = LiveDesktopConstructionServices();
    mouse.table = services.list_table;
    std::fill(std::begin(mouse.fields), std::end(mouse.fields), 0);
    mouse.press.vtable = services.list_base_table;
    send_event(edit, event, reinterpret_cast<mm_instant_ui::Mouse*>(&mouse));
}

void key_focus(Edit& edit, int enabled) {
    auto* desktop = ::dk::mm_instant::active_native_desktop;
    using Focus = void (*)(Desktop*, void*, Edit*, int);
    virtual_slot<Focus>(desktop, 0x64)(desktop, nullptr, &edit, enabled);
}

void log_edit(const char* file, int line, const char* text) {
    ::dk::g_trace_file = file;
    ::dk::g_trace_line = line;
    tlog(1, text);
}

void align_text(Edit& edit) {
    switch (edit.justification) {
        case 0: edit.text_x = edit.inset.x; break;
        case 1: edit.text_x = subtract(edit.rect.coordinates.width / 2,
                                     Font_Width(edit.text, edit.font->index) / 2); break;
        case 2: edit.text_x = subtract(subtract(edit.rect.coordinates.width, Font_Width(edit.text, edit.font->index)),
                                     edit.inset.x); break;
        default:
            log_edit("D:\\Dev\\Projects\\DarkReign\\IfTactics\\TiEdit.cpp",
                     0x65, "TIEdit::just invalid justification");
            break;
    }
}

void gain_focus(Edit& edit) {
    if (edit.backing) copy_text(edit.text, edit.backing->data);
    copy_text(edit_buffer(), edit.text);
    edit.caret = static_cast<int>(std::strlen(edit_buffer()));
    edit.object_flags |= focused | show_caret;
#ifdef DARKREIGN_PORTMASTER
    Input_SetTextFocus(true);
#endif
    redraw(edit);
}

void finish_edit(Edit& edit, bool commit) {
    if (commit) {
        copy_text(edit.text, edit_buffer());
        if (edit.backing) {
            String result;
            AssignString(edit.backing, nullptr, &result, edit.text);
            DestroyString(&result);
        }
    }
    edit.caret = 0;
    edit.object_flags &= ~(focused | show_caret);
#ifdef DARKREIGN_PORTMASTER
    Input_SetTextFocus(false);
#endif
    redraw(edit);
}

void update_io_edit(Edit* widget, void*, Layer**, int event, mm_instant_ui::Mouse* mouse) {
    auto& edit = *widget;
    switch (event) {
        case 1:
            edit.object_flags |= hot;
            redraw(edit);
            break;
        case 2:
            edit.object_flags &= ~hot;
            redraw(edit);
            break;
        case 3:
            if (!(edit.object_flags & (focused | 1U))) {
                key_focus(edit, 1);
                gain_focus(edit);
            }
            break;
        case 0xF:
            if (!(edit.object_flags & (focused | 1U))) {
                gain_focus(edit);
                edit.edit_flags |= clear_on_type;
            }
            break;
        case 0x10:
            if (edit.object_flags & focused) {
                finish_edit(edit, true);
                send_event(edit, event, mouse);
            }
            break;
    }
}

void discard_selection(Edit& edit) {
    edit.edit_flags &= ~clear_on_type;
    edit.caret = 0;
    *edit_buffer() = '\0';
}

bool contains(const char* list, char ch) {
    for (auto* next = list; *next; ++next) {
        if (*next == ch) return true;
    }
    return false;
}

bool admitted_character(unsigned filter, char ch) {
    const char* const lists[]{
        character_sets.lowercase, character_sets.uppercase, character_sets.digits,
        character_sets.space, character_sets.period, character_sets.punctuation,
        character_sets.hexadecimal, character_sets.backslash, character_sets.colon,
    };
    constexpr unsigned masks[]{1, 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80};
    bool allowed = false;
    for (std::size_t i = 0; i < std::size(lists); ++i) {
        if (filter & masks[i]) allowed |= contains(lists[i], ch);
    }
    return allowed;
}

constexpr auto io_edit_file = "D:\\Dev\\Projects\\DarkReign\\Interface\\IOEdit.cpp";

bool copy_to_clipboard(int allocation_line, int lock_line) {
#ifdef _WIN32
    const auto memory = GlobalAlloc(GMEM_DDESHARE, 0x200);
    if (!memory) {
        log_edit(io_edit_file, allocation_line, "Could no allocate global memory");
        return false;
    }
    OpenClipboard(nullptr);
    EmptyClipboard();
    if (auto* buffer = static_cast<char*>(GlobalLock(memory))) {
        copy_text(buffer, edit_buffer());
        GlobalUnlock(memory);
        SetClipboardData(CF_TEXT, memory);
    } else {
        log_edit(io_edit_file, lock_line, "Could not lock global memory");
    }
    CloseClipboard();
    return true;
#else
    (void)lock_line;
    if (SDL_SetClipboardText(edit_buffer())) return true;
    log_edit(io_edit_file, allocation_line, SDL_GetError());
    return false;
#endif
}

bool paste_from_clipboard(Edit& edit, Layer** route, int handle_line, int lock_line) {
#ifdef _WIN32
    OpenClipboard(nullptr);
    const auto memory = static_cast<HGLOBAL>(GetClipboardData(CF_TEXT));
    if (!memory) {
        // Stock exits this path without a CloseClipboard call.
        log_edit(io_edit_file, handle_line, "Could not get handle to clipboard");
        return false;
    }
    if (const auto* buffer = static_cast<const char*>(GlobalLock(memory))) {
        const auto key_update = virtual_slot<decltype(&KeyUpdateEdit)>(&edit, 0x30);
        for (const auto* next = buffer; *next; ++next) {
            DesktopKey key{static_cast<signed char>(*next), 0x1E, 0};
            key_update(&edit, nullptr, route, &key);
        }
        GlobalUnlock(memory);
    } else {
        log_edit(io_edit_file, lock_line, "Could not lock clipboard memory");
    }
    CloseClipboard();
    return true;
#else
    (void)lock_line;
    auto* text = SDL_GetClipboardText();
    if (!text) {
        log_edit(io_edit_file, handle_line, SDL_GetError());
        return false;
    }
    const auto key_update = virtual_slot<decltype(&KeyUpdateEdit)>(&edit, 0x30);
    for (const auto* next = text; *next; ++next) {
        DesktopKey key{static_cast<signed char>(*next), 0x1E, 0};
        key_update(&edit, nullptr, route, &key);
    }
    SDL_free(text);
    return true;
#endif
}

bool type_character(Edit& edit, DesktopKey& key) {
    if (!key.character || !admitted_character(edit.filter, static_cast<char>(key.character))) return false;
    if (edit.edit_flags & clear_on_type) discard_selection(edit);
    auto* buffer = edit_buffer();
    const auto length = static_cast<int>(std::strlen(buffer));
    if (length == edit.capacity) return false;
    if ((edit.filter & 0x1000U) && contains(character_sets.lowercase, static_cast<char>(key.character))) {
        key.character = subtract(key.character, 0x20);
    }
    if ((edit.filter & 0x2000U) && contains(character_sets.uppercase, static_cast<char>(key.character))) {
        key.character = add(key.character, 0x20);
    }
    if (edit.caret <= length) {
        std::memmove(buffer + edit.caret + 1, buffer + edit.caret,
                     static_cast<std::size_t>(length - edit.caret) + 1);
    }
    buffer[(std::min)(edit.caret, length + 1)] = static_cast<char>(key.character);
    ++edit.caret;
    return true;
}

void key_update_io_edit(Edit* widget, void*, Layer** route, DesktopKey* key) {
    auto& edit = *widget;
    auto* buffer = edit_buffer();
    const bool control = (key->modifiers & 4) != 0;
    bool changed = false;
    switch (key->scan) {
        case 0x01:
            finish_edit(edit, false);
            key_focus(edit, 0);
            return;
        case 0x0E:
            if ((edit.edit_flags & clear_on_type) || control) {
                discard_selection(edit);
            } else if (edit.first < edit.caret) {
                if (buffer[edit.caret - 1]) {
                    std::memmove(buffer + edit.caret - 1, buffer + edit.caret,
                                 std::strlen(buffer + edit.caret) + 1);
                }
                --edit.caret;
            }
            changed = true;
            break;
        case 0x1C: case 0x9C:
            finish_edit(edit, true);
            key_focus(edit, 0);
            send_key_event(edit, 0x13);
            return;
        case 0x2E:
            changed = control ? copy_to_clipboard(0x10B, 0x125) : type_character(edit, *key);
            break;
        case 0x2F:
            changed = control ? paste_from_clipboard(edit, route, 0x142, 0x157) : type_character(edit, *key);
            break;
        case 0x47: case 0xC7:
            edit.caret = edit.first;
            edit.edit_flags &= ~clear_on_type;
            return;
        case 0x4B: case 0xCB:
            while (edit.first < edit.caret) {
                --edit.caret;
                if (!control || contains(character_sets.word_break, buffer[edit.caret - 1])) break;
            }
            edit.edit_flags &= ~clear_on_type;
            return;
        case 0x4D: case 0xCD:
            while (edit.caret < static_cast<int>(std::strlen(buffer))) {
                ++edit.caret;
                if (!control || contains(character_sets.word_break, buffer[edit.caret])) break;
            }
            edit.edit_flags &= ~clear_on_type;
            return;
        case 0x4F: case 0xCF:
            edit.caret = static_cast<int>(std::strlen(buffer));
            edit.edit_flags &= ~clear_on_type;
            return;
        case 0x52: case 0xD2:
            if (control) changed = copy_to_clipboard(0x171, 0x18B);
            else if (key->modifiers & 3) changed = paste_from_clipboard(edit, route, 0x19F, 0x1B4);
            else changed = true;
            break;
        case 0x53: case 0xD3:
            if (edit.edit_flags & clear_on_type) discard_selection(edit);
            else if (control) buffer[edit.caret] = '\0';
            else if (edit.caret < static_cast<int>(std::strlen(buffer))) {
                std::memmove(buffer + edit.caret, buffer + edit.caret + 1, std::strlen(buffer + edit.caret));
            }
            changed = true;
            break;
        default:
            changed = type_character(edit, *key);
            break;
    }
    if (changed) send_key_event(edit, 0x14);
}

void init_edit(Edit*, void*) {} // Exactly RET at 005AE850.

template<class Function>
std::uintptr_t address(Function function) {
    return reinterpret_cast<std::uintptr_t>(function);
}

using EditTable = std::array<std::uintptr_t, 17>;

const EditTable& io_table(const std::uintptr_t* base) {
    static const auto table = [base] {
        EditTable underlying;
        std::copy_n(base - 2, underlying.size(), underlying.begin());
        underlying[2] = address(DeleteIOEdit);
        underlying[2 + 0x14 / 4] = address(update_io_edit);
        underlying[2 + 0x18 / 4] = address(MessageEdit);
        underlying[2 + 0x30 / 4] = address(key_update_io_edit);
        return underlying;
    }();
    return table;
}

const EditTable& tactics_table(const EditTable& base) {
    static const auto table = [&base] {
        auto derived = base;
        derived[2] = address(DeleteEdit);
        derived[2 + 0x14 / 4] = address(UpdateEdit);
        derived[2 + 0x20 / 4] = address(DrawEdit);
        derived[2 + 0x24 / 4] = address(init_edit);
        derived[2 + 0x30 / 4] = address(KeyUpdateEdit);
        return derived;
    }();
    return table;
}

void set_table(Edit& edit, const EditTable& table) {
    edit.table = table.data() + 2;
    edit.rect.vtable = table.data();
}

void construct_base(Edit& edit, const char* name, LayerEvent event, const NativeRect& rect,
                    unsigned filter, int first, int capacity) {
    ConstructIObj(reinterpret_cast<Layer*>(&edit), nullptr, name, event);
    set_table(edit, io_table(edit.table));
    edit.rect.coordinates = rect.coordinates;
    edit.filter = filter;
    edit.capacity = capacity;
    edit.caret = 0;
    edit.first = first;
    edit.object_flags |= 0x8000U;
}

void construct_tactics(Edit& edit, const NativePoint& inset, int justification, int caret_colour,
                       InterfaceFont* font) {
    set_table(edit, tactics_table(io_table(edit.table)));
    edit.inset = MakeNativePoint(inset.x, inset.y);
    edit.justification = justification;
    edit.caret_colour = caret_colour;
    edit.font = font;
    align_text(edit);
}

void draw_line(int x1, int y1, int x2, int y2, int colour, const GRAPH_CLIP_RECT* clip = nullptr) {
    Graph_BmpLine(Backbuf_GetBackbuffer(), clip, nullptr, x1, y1, x2, y2, colour);
}

// TIEdit invokes draw_bbox with either style 2 or 3 and the fill bit set.
void draw_edit_box(const LayerRect& rect, bool highlight) {
    const auto* colours = ::dk::interface_frame_palette;
    const auto right = add(rect.x, rect.width);
    const auto bottom = add(rect.y, rect.height);
    draw_line(rect.x, rect.y, right, rect.y, colours[2]);
    draw_line(rect.x, rect.y, rect.x, bottom, colours[2]);
    draw_line(right, rect.y, right, bottom, colours[0]);
    draw_line(rect.x, bottom, right, bottom, colours[0]);
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, add(rect.x, 1), add(rect.y, 1),
                       subtract(rect.width, 1), subtract(rect.height, 1), colours[highlight ? 3 : 4]);
}

} // namespace

void SetupIOEditLanguage() {
    InitializeIOEditLanguage(::dk::MLString_KeyLookupPtrDef);
}

void GainIOEditFocus(Edit* edit, void*) {
    gain_focus(*edit);
}

void LoseIOEditFocus(Edit* edit, void*, int commit) {
    finish_edit(*edit, commit != 0);
}

void UpdateIOEdit(Edit* edit, void*, Layer** route, int event, mm_instant_ui::Mouse* mouse) {
    update_io_edit(edit, nullptr, route, event, mouse);
}

Edit* ConstructIOEditBuffer(Edit* widget, void*, const char* name, LayerEvent event,
                                      const NativeRect* rect, char* buffer, unsigned filter, int first,
                                      int capacity) {
    auto& edit = *widget;
    construct_base(edit, name, event, *rect, filter, first, capacity);
    edit.text = buffer;
    edit.backing = nullptr;
    edit.edit_flags = (edit.edit_flags & ~owns_backing) | clear_on_type;
    return widget;
}

Edit* ConstructIOEditString(Edit* widget, void*, const char* name, LayerEvent event,
                                      const NativeRect* rect, String* value, unsigned filter, int first,
                                      int capacity) {
    auto& edit = *widget;
    construct_base(edit, name, event, *rect, filter, first, capacity);
    edit.text = static_cast<char*>(AllocateObject(static_cast<unsigned>(capacity) + 1U));
    copy_text(edit.text, value->data);
    edit.backing = value;
    edit.edit_flags = (edit.edit_flags & ~owns_backing) | clear_on_type;
    return widget;
}

Edit* ConstructOwnedIOEdit(Edit* widget, void*, const char* name, LayerEvent event,
                                     const NativeRect* rect, unsigned filter, int first, int capacity) {
    auto& edit = *widget;
    construct_base(edit, name, event, *rect, filter, first, capacity);
    edit.text = static_cast<char*>(AllocateObject(static_cast<unsigned>(capacity) + 1U));
    edit.backing = static_cast<String*>(AllocateObject(sizeof(String)));
    ConstructString(edit.backing, nullptr, original_data::str_006128CC);
    copy_text(edit.text, edit.backing->data);
    edit.edit_flags |= owns_backing | clear_on_type;
    return widget;
}

Edit* ConstructEditBuffer(Edit* widget, void*, const char* name, LayerEvent event,
                                     const NativeRect* rect, const NativePoint* inset, int justification,
                                     char* buffer, unsigned filter, int first, int capacity, int caret_colour,
                                     InterfaceFont* font) {
    ConstructIOEditBuffer(widget, nullptr, name, event, rect, buffer, filter, first, capacity);
    construct_tactics(*widget, *inset, justification, caret_colour, font);
    return widget;
}

Edit* ConstructEditString(Edit* widget, void*, const char* name, LayerEvent event,
                                     const NativeRect* rect, const NativePoint* inset, int justification,
                                     String* value, unsigned filter, int first, int capacity, int caret_colour,
                                     InterfaceFont* font) {
    ConstructIOEditString(widget, nullptr, name, event, rect, value, filter, first, capacity);
    construct_tactics(*widget, *inset, justification, caret_colour, font);
    return widget;
}

Edit* ConstructOwnedEdit(Edit* widget, void*, const char* name, LayerEvent event, const NativeRect* rect,
                                    const NativePoint* inset, int justification, unsigned filter, int first,
                                    int capacity, int caret_colour, InterfaceFont* font) {
    ConstructOwnedIOEdit(widget, nullptr, name, event, rect, filter, first, capacity);
    construct_tactics(*widget, *inset, justification, caret_colour, font);
    return widget;
}

void UpdateEditJustification(Edit* widget, void*) {
    align_text(*widget);
}

void DrawEdit(Edit* widget, void*, const NativeRect*) {
    auto& edit = *widget;
    align_text(edit);
    const auto& rect = edit.rect.coordinates;
    const auto& font = *edit.font;
    const bool editing = (edit.object_flags & focused) != 0;
    const char* text = editing ? edit_buffer() : edit.backing ? edit.backing->data : edit.text;
    draw_edit_box(rect, (edit.object_flags & hot) && !editing);

    const auto width = subtract(rect.width, add(edit.inset.x, edit.inset.x));
    const auto limit = subtract(width, 10);
    auto caret_width = edit.caret ? Font_WidthN(text, font.index, edit.caret) : 0;
    const GRAPH_CLIP_RECT clip{add(rect.x, edit.inset.x), rect.y, width, rect.height};
    auto x = add(rect.x, edit.text_x);
    const auto y = add(rect.y, edit.inset.y);
    if (limit < caret_width) {
        x = add(x, subtract(limit, caret_width));
        caret_width = limit;
    }
    const auto remap = reinterpret_cast<std::uintptr_t>(font.remap) + font.remap_offset;
    Font_XPrint(x, y, text, 0, font.index, reinterpret_cast<const std::uint8_t*>(remap),
                &clip, Backbuf_GetBackbuffer());

    if (!(edit.object_flags & show_caret) || (ticks() - edit.blink_tick) % 1000U > 666U) return;
    const auto height = ::dk::g_latin_fonts
        ? ::dk::font_slot_height(font.index)
        : ::dk::japanese_font_height_word();
    const auto bottom = add(y, subtract(height, 2));
    const auto caret_x = add(clip.x, caret_width);
    draw_line(caret_x, y, caret_x, bottom, edit.caret_colour, &clip);
    if (edit.caret_flags & 1U) {
        const auto second = add(caret_x, 1);
        draw_line(second, y, second, bottom, edit.caret_colour, &clip);
    }
}

void UpdateEdit(Edit* widget, void*, Layer** route, int event, mm_instant_ui::Mouse* mouse) {
    if (event == 0xE) redraw(*widget);
    else update_io_edit(widget, nullptr, route, event, mouse);
}

void KeyUpdateEdit(Edit* widget, void*, Layer** route, DesktopKey* key) {
    widget->blink_tick = ticks();
    key_update_io_edit(widget, nullptr, route, key);
    align_text(*widget);
    redraw(*widget);
}

void MessageEdit(Edit* widget, void*, int message, mm_instant_ui::Mouse*, void*) {
    if (message == 2 && !(widget->object_flags & focused)) {
        key_focus(*widget, 1);
        gain_focus(*widget);
    }
}

void ClearEdit(Edit* widget, void*) {
    discard_selection(*widget);
}

void DestroyEdit(Edit* widget, void*) {
    auto& edit = *widget;
    set_table(edit, io_table(edit.table));
    if (edit.backing) {
        DeleteObject(edit.text);
        edit.text = nullptr;
        if (edit.edit_flags & owns_backing) {
            DestroyString(edit.backing);
            DeleteObject(edit.backing);
        }
        edit.backing = nullptr;
    }
    DestroyIObj(reinterpret_cast<Layer*>(widget), nullptr);
}

Edit* DeleteEdit(Edit* widget, void*, unsigned flags) {
    return DeleteIOEdit(widget, nullptr, flags);
}

Edit* DeleteIOEdit(Edit* widget, void*, unsigned flags) {
    DestroyEdit(widget, nullptr);
    if (flags & 1U) DeleteObject(widget);
    return widget;
}

} // namespace dk::mm_instant
