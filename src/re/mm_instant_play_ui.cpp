#include "mm_instant_poll.h"
#include "mm_instant_entry.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cstdio>

#include "cursor.h"
#include "dk_platform.h"
#include "graph.h"
#include "mm_chat.h"
#include "mm_mouse.h"
#include "mlstring.h"
#include "mm_instant_button.h"
#include "mm_instant_desktop.h"
#include "mm_instant_layers.h"
#include "mm_instant_scrolltext.h"
#include "net_slot.h"
#include "net_trans.h"
#include "tlog.h"

#include <array>
#include <cstdarg>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk::mm_instant {
namespace {

StaticLabel *transfer_row_light{}, *transfer_progress_light{};
StaticLabel* transfer_player_rows[8][2]{};
#ifdef DARKREIGN_RUNTIME_DATA
int& runtime_transfer_progress_x() noexcept {
    static int value = original_data::menu_transfer_progress_initial;
    return value;
}
#else
int transfer_progress_x = original_data::menu_transfer_progress_initial;
#endif

const std::uintptr_t* table(const Desktop& desktop) { return desktop.table; }
const std::uintptr_t* table(const Layer& layer) { return layer.vtable; }
const std::uintptr_t* table(const StaticLabel& label) { return label.base.vtable; }

template<class R = void, class Object, class... Args>
R call_slot(Object* object, std::size_t offset, Args... args) {
    using Method = R (*)(Object*, void*, Args...);
    return reinterpret_cast<Method>(table(*object)[offset / 4])(object, nullptr, args...);
}

void attach(Layer* parent, void* child) {
    using namespace mm_instant_ui;
    object_add(reinterpret_cast<Object*>(parent), nullptr, static_cast<Object*>(child));
}

struct Art {
    Bitmap bitmap{};

    Art(const char* filename, LayerRect extent, int flags = 0) {
        String name{};
        ConstructString(&name, nullptr, filename);
        const auto bounds = MakeNativeRect(extent);
        ConstructBitmap(&bitmap, nullptr, &name, &bounds, flags);
        DestroyString(&name);
    }
    ~Art() { DestroyBitmap(&bitmap, nullptr); }
};

Layer* make_popup(const char* name, const char* art, int height, int width = 390) {
    const auto size = MakeNativePoint(width, height);
    Art background(art, {0, 0, width, height});
    auto* popup = ConstructPopup(static_cast<Layer*>(AllocateObject(popup_size)), nullptr, name, nullptr,
                                 &size, &background.bitmap);
    attach(::dk::mm_instant::active_menu.backdrop, popup);
    return popup;
}

void add_modal_button(Layer* popup, int slot, const char* name, const char* caption,
    const std::array<const char*, 4>& art, LayerRect source, int y_offset = 0) {
    const auto origin = popup->rect.coordinates;
    const auto geometry = MakeNativeRect(
        {origin.x + source.x, origin.y + source.y + y_offset, source.width, source.height});
    Art normal(art[0], source), focus(art[1], source), active(art[2], source), active_focus(art[3], source);
    auto* button = ConstructTIButton(static_cast<TIButton*>(AllocateObject(ti_button_size)), nullptr,
        name, nullptr, &geometry, &normal.bitmap, &focus.bitmap, &active.bitmap, &active_focus.bitmap,
        caption, ::dk::mm_instant::active_menu.fonts[6], ::dk::mm_instant::active_menu.fonts[7],
        ::dk::mm_instant::active_menu.fonts[8]);
    AddPopupButton(popup, nullptr, reinterpret_cast<Layer*>(button), slot);
}

StaticLabel* add_label(Layer* popup, const char* name, const char* caption, LayerRect bounds, int font = 4) {
    const auto rect = MakeNativeRect(bounds);
    auto* label = ConstructStaticLabel(static_cast<StaticLabel*>(AllocateObject(static_label_size)), nullptr,
                                       name, nullptr, &rect, caption, ::dk::mm_instant::active_menu.fonts[font], 1);
    attach(popup, label);
    return label;
}

struct ErrorPopupArt {
    const char* background;
    const char* name;
    const char* caption;
    std::array<const char*, 4> buttons;
    const char* button_name;
};

// Shared control geometry at 005207C1 and 005216AF.
void show_error(const char* title, const char* description_name, const char* description, const ErrorPopupArt& assets) {
    auto* popup = make_popup(assets.name, assets.background, 202);
    const auto origin = popup->rect.coordinates;
    add_label(popup, title, title, {origin.x + 37, origin.y + 4, 316, 16});
    auto* label = add_label(popup, description_name, description, {origin.x + 37, origin.y + 39, 316, 70});
    label->base.flags &= ~0x20000U;

    const auto rect = MakeNativeRect({origin.x + 120, origin.y + 132, 138, 44});
    const LayerRect source{120, 132, 138, 44};
    auto* button = [&] {
        Art normal(assets.buttons[0], source), focus(assets.buttons[1], source);
        Art active(assets.buttons[2], source), active_focus(assets.buttons[3], source);
        return ConstructTIButton(static_cast<TIButton*>(AllocateObject(ti_button_size)), nullptr,
            assets.button_name, nullptr, &rect, &normal.bitmap, &focus.bitmap, &active.bitmap, &active_focus.bitmap,
            assets.caption, ::dk::mm_instant::active_menu.fonts[6], ::dk::mm_instant::active_menu.fonts[7],
            ::dk::mm_instant::active_menu.fonts[8]);
    }();
    AddPopupButton(popup, nullptr, reinterpret_cast<Layer*>(button), 0);
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    call_slot(desktop, 0x48, popup);
    call_slot<int>(desktop, 0x3C, popup, 1);
    call_slot(desktop, 0x44, popup, 1);
}

DWORD WINAPI update_wait_cursor(void*) {
    const auto wait = &::WaitForSingleObject;
    while (wait(menu_cursor_events.stop, 10) != WAIT_OBJECT_0) {
        Cursor_UpdateFrame();
        Graph_PageUpdate();
    }
    ::SetEvent(menu_cursor_events.stopped);
    return 1;
}

void start_wait_cursor() {
    auto& worker = menu_cursor_worker;
    if (worker) return;
    Cursor_SetCursor(0x36);
    auto* storage = static_cast<MenuCursorWorker*>(AllocateObject(sizeof(MenuCursorWorker)));
    storage->id = 0;
#ifdef _WIN32
    storage->thread = ::CreateThread(
        nullptr, 0, update_wait_cursor, nullptr, 0, &storage->id);
#else
    storage->thread = dk_create_thread(update_wait_cursor, nullptr);
#endif
    worker = storage;
}

void stop_wait_cursor() {
    auto& worker = menu_cursor_worker;
    if (!worker) return;
    ::SetEvent(menu_cursor_events.stop);
    ::WaitForSingleObject(menu_cursor_events.stopped, INFINITE);
#ifndef _WIN32
    dk_join_thread(worker->thread);
#endif
    DeleteObject(worker);
    worker = nullptr;
    Cursor_SetCursor(0x35);
}

} // namespace

void ShowChatPlayMessage(const char* key, const char* fallback, ...) {
    // 00520460 appends "Desc" before localization; the title remains the key.
    auto* name = static_cast<char*>(AllocateObject(0x100));
    auto* localized = static_cast<char*>(AllocateObject(0x100));
    const auto length = std::strlen(key);
    std::memcpy(name, key, length);
    std::memcpy(name + length, original_data::str_00601C18, 5);
    const char* format = localized;
    if (!MLString_KeyLookup(name, localized, 0xFF, 1)) {
        ::dk::g_trace_file = original_data::str_00601C20;
        ::dk::g_trace_line = 0x162;
        tlog(2, original_data::str_00601C4C, name, fallback);
        format = fallback;
    }
    std::array<char, 0x100> description{};
    std::va_list arguments;
    va_start(arguments, fallback);
    std::vsprintf(description.data(), format, arguments);
    va_end(arguments);
    constexpr ErrorPopupArt art{original_data::str_00601C5C, original_data::str_00601C6C,
        original_data::str_00601C78, {original_data::str_00601C7C, original_data::str_00601C8C,
            original_data::str_00601C9C, original_data::str_00601CAC}, original_data::str_00601CBC};
    show_error(key, name, description.data(), art);
    DeleteObject(localized);
    DeleteObject(name);
}

void ShowChatPlayMessageText(const char* title, const char* description) {
    constexpr ErrorPopupArt art{original_data::str_00601D70, original_data::str_00601D80,
        original_data::str_00601D8C, {original_data::str_00601D90, original_data::str_00601DA0,
            original_data::str_00601DB0, original_data::str_00601DC0}, original_data::str_00601DD0};
    show_error(title, description, description, art);
}

void AppendChatNotice(const char* caption, unsigned remap_offset) {
    String value{};
    ConstructString(&value, nullptr, caption);
    const InterfaceRemap remap{::dk::palette_remaps, remap_offset};
    auto* row = ConstructChatMessage(AllocateObject(chat_message_size), nullptr,
                                    ::dk::mm_instant::active_menu.fonts[5], &remap, &value, 0);
    DestroyString(&value);
    auto* list = ::dk::mm_instant::lobby_transcript;
    call_slot(list, 0x4C, row);
    call_slot(list, 0x5C);
}

void CheckChatPlayMedia() {
    auto* popup = make_popup(original_data::str_006053CC, original_data::str_006053C0, 140);
    const auto origin = popup->rect.coordinates;
    add_label(popup, original_data::str_006053F8, original_data::str_006053DC, {origin.x + 37, origin.y + 39, 316, 70});
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    call_slot(desktop, 0x48, popup);
    start_wait_cursor();
    RequestLocalChatMedia();
    WaitForLocalChatMedia();
    stop_wait_cursor();
    call_slot(desktop, 0x44, popup, 1);
}

Layer* OpenChatMinimapTransfer(bool sending) {
    auto* popup = make_popup(sending ? original_data::str_00603CC0 : original_data::str_00603E44,
                             sending ? original_data::str_00603CB4 : original_data::str_00603E38, 140);
    const auto origin = popup->rect.coordinates;
    add_label(popup, sending ? original_data::str_00603CE8 : original_data::str_00603E68, sending ? original_data::str_00603CD0 : original_data::str_00603E54,
              {origin.x + 37, origin.y + 39, 316, 70});
    call_slot(::dk::mm_instant::active_menu.desktop, 0x48, popup);
    return popup;
}

Layer* CreateChatTransferPopup() {
    auto* popup = make_popup(original_data::str_00608168, original_data::str_00608158, 259, 400);
    const auto origin = popup->rect.coordinates;
    add_modal_button(popup, 1, original_data::str_006081BC, original_data::str_00608174,
        {original_data::str_0060817C, original_data::str_0060818C, original_data::str_0060819C,
         original_data::str_006081AC}, {153, 210, 92, 24}, -1);
    add_label(popup, original_data::str_006081DC, original_data::str_006081CC, {origin.x + 100, origin.y, 200, 20}, 0);
    add_label(popup, original_data::str_006081F0, original_data::str_006081E8, {origin.x + 50, origin.y + 30, 195, 12}, 1);
    add_label(popup, original_data::str_00608208, original_data::str_00608200, {origin.x + 245, origin.y + 30, 112, 12}, 1);
    add_label(popup, original_data::str_0060822C, original_data::str_00608218, {origin.x + 100, origin.y + 162, 200, 12}, 1);
    const auto add_light = [&](const char* name, const char* art, int source_x, int x, int y) {
        auto* label = add_label(popup, name, "", {origin.x + x, origin.y + y, 19, 13});
        const Art bitmap(art, {source_x, 0, 19, 13}, 1);
        call_slot(label, 0x3C, static_cast<const Bitmap*>(&bitmap.bitmap));
        return label;
    };
    add_light(original_data::str_0060824C, original_data::str_00608240, 19, 32, 48);
    transfer_row_light = add_light(original_data::str_00608268, original_data::str_0060825C, 0, 32, 48);
    transfer_progress_light = add_light(original_data::str_00608284, original_data::str_00608278, 19, 51, 182);
    auto& rows = transfer_player_rows;
    for (int index = 0; index < 8; ++index) {
        rows[index][0] = rows[index][1] = nullptr;
        const int slot = NET_TRANS_status_player_slot(index);
        if (slot == -1)
            continue;
        const int y = origin.y + 49 + index * 13;
        rows[index][0] = add_label(popup, original_data::str_0060829C, NET_SLOT_get_name(slot),
                                   {origin.x + 50, y, 195, 13});
        String status{};
        ChatFileTransferStatusText(&status, static_cast<unsigned>(NET_TRANS_status_player(index)));
        rows[index][1] = add_label(popup, original_data::str_006082B4, status.data, {origin.x + 245, y, 112, 13});
        DestroyString(&status);
    }
    return popup;
}

void RefreshChatTransferPopup() {
    auto* popup = lobby_transfer_popup;
    const auto origin = popup->rect.coordinates;
    auto* row_light = transfer_row_light;
    auto& rows = transfer_player_rows;
    for (int index = 0; index < 8; ++index) {
        const int slot = NET_TRANS_status_player_slot(index);
        if (slot == -1 || !rows[index][0])
            continue;
        SetStaticLabelText(rows[index][0], nullptr, NET_SLOT_get_name(slot));
        const auto player_status = NET_TRANS_status_player(index);
        String status{};
        ChatFileTransferStatusText(&status, static_cast<unsigned>(player_status));
        SetStaticLabelText(rows[index][1], nullptr, status.data);
        DestroyString(&status);
        if (player_status == 3)
            row_light->base.rect.coordinates.y = origin.y + 48 + index * 13;
    }
#ifdef DARKREIGN_RUNTIME_DATA
    auto& progress = runtime_transfer_progress_x();
#else
    auto& progress = transfer_progress_x;
#endif
    auto* progress_light = transfer_progress_light;
    progress_light->base.rect.coordinates.x = origin.x + progress;
    progress += 10;
    if (progress >= 328)
        progress = 51;
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    call_slot(desktop, 0x78, static_cast<const NativeRect*>(&popup->rect));
}

int ConfirmChatOverwrite() {
    String description{};
    FormatChatPlayString(original_data::str_006085D8, &description, original_data::str_006085B0,
                         ::dk::scenario_paths.name);
    auto* popup = make_popup(original_data::str_00601FD8, original_data::str_00601FC8, 202);
    const auto origin = popup->rect.coordinates;
    add_label(popup, original_data::str_006085F0, original_data::str_006085F0, {origin.x + 37, origin.y + 4, 316, 16});
    add_label(popup, original_data::str_006085D8, description.data, {origin.x + 37, origin.y + 39, 316, 70});
    add_modal_button(popup, 2, original_data::str_00602028, original_data::str_00601FE4,
        {original_data::str_00601FE8, original_data::str_00601FF8, original_data::str_00602008,
         original_data::str_00602018}, {48, 132, 138, 44});
    add_modal_button(popup, 3, original_data::str_00602074, original_data::str_00602030,
        {original_data::str_00602034, original_data::str_00602044, original_data::str_00602054,
         original_data::str_00602064}, {204, 132, 138, 44});
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    auto& poll = desktop->poll;
    const auto previous = poll;
    poll = ChatPopupPoll;
    call_slot(desktop, 0x48, popup);
    const int result = call_slot<int>(desktop, 0x3C, popup, 0);
    call_slot(desktop, 0x44, popup, 1);
    poll = previous;
    DestroyString(&description);
    return result;
}

void InitializeChatWaitEvents() {
#ifdef _WIN32
    const auto create = &::CreateEventA;
    const auto last_error = &::GetLastError;
    menu_cursor_events.stop = create(nullptr, FALSE, FALSE, original_data::str_0060BFB0);
    menu_cursor_events.created_stop = last_error() != ERROR_ALREADY_EXISTS;
    menu_cursor_events.stopped = create(nullptr, FALSE, FALSE, original_data::str_0060BFC0);
    menu_cursor_events.created_stopped = last_error() != ERROR_ALREADY_EXISTS;
#else
    menu_cursor_events.stop = dk_create_auto_reset_event();
    menu_cursor_events.created_stop = true;
    menu_cursor_events.stopped = dk_create_auto_reset_event();
    menu_cursor_events.created_stopped = true;
#endif
}

void DestroyChatWaitEvents() {
#ifdef _WIN32
    const auto close = &::CloseHandle;
#else
    const auto close = &dk_close_event;
#endif
    auto& flags = menu_cursor_events.cleanup_flags;
    if (!(flags & 2U)) {
        flags |= 2U;
        close(menu_cursor_events.stopped);
    }
    if (!(flags & 1U)) {
        flags |= 1U;
        close(menu_cursor_events.stop);
    }
}

} // namespace dk::mm_instant
