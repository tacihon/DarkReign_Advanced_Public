#include "mm_chat.h"
#include "dk_data.h"
#include "mm_instant_chat_state.h"
#include "mm_instant_entry.h"
#include <cstdlib>
#include "mm_anet.h"
#include "mm_asvr.h"
#include "mm_inet.h"
#include "mm_instant_lan.h"

#include "briefing.h"
#include "cursor.h"
#include "dk_platform.h"
#include "dk_globals.h"
#include "error.h"
#include "graph.h"
#include "mm_instant_chat_start.h"
#include "mm_instant_config.h"
#include "mm_instant_desktop.h"
#include "mm_instant_dropdown.h"
#include "mm_instant_match.h"
#include "mm_instant_minimap.h"
#include "mm_instant_poll.h"
#include "mm_instant_scenario.h"
#include "mm_instant_scrolltext.h"
#include "mm_instant_scrollbox.h"
#include "mm_mouse.h"
#include "net.h"
#include "net_session.h"
#include "net_slot.h"
#include "net_trans.h"
#include "tactics.h"
#include "tlog.h"
#include "video.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk::mm_instant {
namespace {

int rule_recipient_slot{};

struct MessageNode {
    const std::uintptr_t* vtable;
    MessageNode* previous;
    MessageNode* next;
    std::uint32_t flags;
    String text;
};

struct MessageList {
    MessageNode* tail;
    MessageNode* head;
    int count;
};
MessageList messages_storage{};
inline auto& messages() noexcept { return messages_storage; }
int transfer_phase_storage{};
inline auto& transfer_phase() noexcept { return transfer_phase_storage; }
int transfer_player_storage{};
inline auto& transfer_player() noexcept { return transfer_player_storage; }
auto& transfer_popup() noexcept { return lobby_transfer_popup; }

void close_chat_popup(Desktop* desktop, Layer* popup, int modal) {
    using Close = void (*)(Desktop*, void*, Layer*, int);
    const auto* table = desktop->table;
    reinterpret_cast<Close>(table[0x44 / 4])(desktop, nullptr, popup, modal);
}

std::filesystem::path normalize_path(std::string path) {
#ifndef _WIN32
    std::replace(path.begin(), path.end(), '\\', '/');
#endif
    return std::filesystem::path(path);
}

void ensure_directory(const std::filesystem::path& directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
}

void remove_file_if_exists(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || (!std::filesystem::is_regular_file(status) && !std::filesystem::is_symlink(status))) return;
#ifdef _WIN32
    if (std::filesystem::is_regular_file(status))
        std::filesystem::permissions(path, std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::add, error);
#endif
    std::filesystem::remove(path, error);
}

void remove_empty_directory(const std::filesystem::path& directory) {
    std::error_code error;
    if (std::filesystem::is_directory(std::filesystem::symlink_status(directory, error)))
        std::filesystem::remove(directory, error);
}

void send_missing_minimaps() {
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    for (int slot = 0; slot < 8; ++slot) {
        if (!NET_SLOT_valid(slot) || NET_SLOT_get_havemap(slot))
            continue;
        auto* control = ::dk::mm_instant::lobby_chat_controls[static_cast<unsigned>(slot)];
        auto& attempted = control->attempted;
        if (attempted)
            continue;
        // 00536782–00536A4D: latch the attempt before opening the popup. A failed
        // send also stays latched until the map selection or slot type resets it.
        attempted = 1;
        auto* popup = OpenChatMinimapTransfer(true);
        // The pinned filename at 00603CF8 has a double NUL for NET_TRANS_pack.
        NET_TRANS_send(NET_SLOT_get_ID(slot), ::dk::scenario_paths.directory, original_data::str_00603CF8);
        close_chat_popup(desktop, popup, 0);
        if (::dk::g_chat_ended)
            return;
    }
}

void receive_minimap(Desktop* desktop) {
    const auto* directory = ::dk::tactics_save_state.transfers_directory;
    const auto destination = normalize_path(directory);
    ensure_directory(destination);
    const auto path = destination / "tactics.mm";
    remove_file_if_exists(path);
    NET_TRANS_set_recv_dir(directory);
    NET_SLOT_console_set_havemap(0);
    NET_SLOT_send_update();
    auto* popup = OpenChatMinimapTransfer(false);
    MenuMouseStart();
    // 00534E46–00534E9A: check an already-completed receive before the first poll.
    auto last_update = std::chrono::steady_clock::now() - std::chrono::milliseconds(16);
    while (!::dk::g_chat_ended && !NET_TRANS_take_received()) {
        NET_poll();
        if (Video_HasSDLWindow()) {
            if (!Tactics_ProcessWinMessages()) {
                ::dk::g_chat_ended = 1;
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - last_update >= std::chrono::milliseconds(16)) {
                last_update = now;
                Cursor_UpdateFrame();
                Graph_PageUpdate();
            }
        }
        ::Sleep(10);
    }
    if (!::dk::g_chat_ended)
        LoadInstantScenario(path.string().c_str());
    MenuMouseEnd();
    close_chat_popup(desktop, popup, 0);
}

struct ChatLink {
    const std::uintptr_t* vtable;
    ChatLink* next;
    ChatLink* previous;
};
struct ChatList {
    ChatLink* head;
    ChatLink* tail;
    int count;
};

MessageNode* delete_message(MessageNode* node, void*, unsigned flags) {
    DestroyString(&node->text);
    if (flags & 1U)
        DeleteObject(node);
    return node;
}

MessageNode* take_message() {
    auto& list = messages();
    auto* node = list.head;
    if (!node)
        return nullptr;
    list.head = node->next;
    if (list.head)
        list.head->previous = nullptr;
    else
        list.tail = nullptr;
    --list.count;
    node->next = node->previous = nullptr;
    return node;
}

void on_message(std::uint32_t flags, const char* name, const char* message) {
    QueueChatMessage(flags, name, message);
}

void end_chat(const char* key, const char* fallback) {
    ::dk::g_chat_ended = 1;
    ChatStop();
    ShowChatPlayMessage(key, fallback);
    ChatPrevious();
}

void finish_transfer_popup(int result) {
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    desktop->modal_result = result;
    desktop->flags &= ~2U;
}

int run_transfer_popup(DesktopMousePoll callback) {
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    auto*& popup = transfer_popup();
    popup = CreateChatTransferPopup();
    auto& poll = desktop->poll;
    const auto previous = poll;
    poll = callback;
    DesktopOpenLayer(desktop, nullptr, popup);
    const int result = DesktopRunProcess(desktop, nullptr, popup, 0);
    close_chat_popup(desktop, popup, 1);
    popup = nullptr;
    if (!::dk::g_chat_ended)
        poll = previous;
    return result;
}

template<class Visitor>
bool enumerate_transfer_files(const char* directory, Visitor visit) {
#ifdef _WIN32
    const auto first = &::FindFirstFileA;
    const auto next = &::FindNextFileA;
    const auto search = std::string(directory) + "\\*.*";
    WIN32_FIND_DATAA data;
    const HANDLE list = first(search.c_str(), &data);
    if (list == INVALID_HANDLE_VALUE)
        return false;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            visit(data.cFileName);
    } while (next(list, &data));
    FindClose(list);
#else
    for (const auto& name : dk_find_files(directory, "*")) {
        const auto path = std::string(directory) + "/" + name;
        if (GetFileAttributesA(path.c_str()) == FILE_ATTRIBUTE_NORMAL) visit(name.c_str());
    }
#endif
    return true;
}

} // namespace

void ChatStart() {
    if (::dk::g_resume_network_session)
        NET_poll_dethread();
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    desktop->poll = ChatLifecyclePoll;
    if (g_instant_action)
        NET_SESSION_instant_action();
    NET_register_message(on_message);
    NET_register_kick(ChatKicked);
    NET_register_session_lost(ChatHostChanged);
    NET_register_transfer_complete(ChatDisconnected);
    ::dk::g_chat_ended = 0;
    ::dk::mm_instant::chat_lobby.initial_refresh = 1;
    NET_TRANS_reset();
    ChatStartupStrings strings{};
    PopulateNetworkChatStartup(strings);
    DesktopRefreshInterface(desktop, nullptr, nullptr);
    DestroyString(&strings.description);
    DestroyString(&strings.text);
}

void ChatPopupPoll(Mouse*) {
    if (!g_instant_action)
        NET_poll();
}

void ChatLifecyclePoll(Mouse* mouse) {
    if (g_instant_action) {
        ChatPoll(mouse);
        return;
    }
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    DesktopSetTacticsKeyHandler(desktop, nullptr, nullptr);
    NET_poll();
    if (::dk::g_chat_ended)
        return;
    NET_SESSION_player_pingpong();
    const bool handicap_mismatch = NET_take_handicap_changed() != 0;
    const bool togran_mismatch = !handicap_mismatch && NET_take_togran_changed();
    if (handicap_mismatch || togran_mismatch) {
        ::dk::g_chat_ended = 1;
        ChatStop();
        ShowChatPlayMessage(handicap_mismatch ? original_data::str_00603AC4 : original_data::str_00603B00,
                            handicap_mismatch ? original_data::str_00603AA0 : original_data::str_00603AD8);
        ChatPrevious();
        return;
    }
    if (NET_SESSION_current_launched()) {
        Mm_InstantCommitMatch();
        return;
    }
    if (!IsLocalHost() && NET_TRANS_take_required()) {
        RunChatTransferClient();
        if (::dk::g_chat_ended)
            return;
    }
    NET_SESSION_current_change();
    RefreshNetworkChatSettings();
    if (::dk::g_chat_ended)
        return;
    if (NET_SESSION_current_check_crc())
        NET_CRC_generate();
    if (IsLocalHost()) {
        mm_instant_ui::update_credits(nullptr, 0x13, nullptr);
        send_missing_minimaps();
        if (::dk::g_chat_ended)
            return;
    }
    DrainChatMessages();
    RefreshLocalChatSlots();
}

void ChatStop() {
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    desktop->poll = nullptr;
    DesktopSetTacticsKeyHandler(desktop, nullptr, nullptr);
    if (g_instant_action) {
        NET_SESSION_instant_action_done();
    } else {
        NET_register_message(nullptr);
        NET_register_kick(nullptr);
        NET_register_session_lost(nullptr);
        NET_register_transfer_complete(nullptr);
        NET_SESSION_leave();
        NET_done();
    }
}

void ChatPrevious() {
    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    DesktopSetInvisible(desktop, chat_lobby.page);
    if (::dk::g_resume_network_session) {
        ::dk::g_video_state = 6;
        desktop->result = 0;
        desktop->flags &= ~1U;
        return;
    }
    auto*& previous = chat_lobby.return_page;
    bool started = false;
    if (!previous) {
        previous = ::dk::mm_instant::lobby_main_page;
        started = true;
    } else if (previous == ::dk::mm_instant::transport_pages.online_page) {
        const int result = ::dk::mm_instant::anet_page::MM_anet_start(0);
        if (!result && !Tactics_WindowCloseRequested())
            ShowChatPlayMessage(original_data::str_006079B4, original_data::str_006079B0);
        if (result == 2) {
            started = ::dk::mm_instant::MM_anetsvr_start() != 0;
            if (started) previous = ::dk::mm_instant::transport_pages.server_page;
            else ::dk::mm_instant::anet_page::MM_anet_finish();
        } else {
            started = result == 1;
        }
    } else {
        if (previous == ::dk::mm_instant::transport_pages.internet_contact_page)
            started = (MM_internet_start() & 0xFF) != 0;
        else if (previous == lan_setup_page)
            started = (LanStart() & 0xFF) != 0;
    }
    DesktopSetVisible(desktop, started && previous ? previous : ::dk::mm_instant::lobby_main_page);
    previous = nullptr;
}

int ChatBack(mm_instant_ui::Object*, int event, mm_instant_ui::Mouse*) {
    if (event == 0x12) {
        ::dk::g_chat_ended = 1;
        ChatStop();
        ChatPrevious();
    }
    return 0;
}

int ChatKickSelected(mm_instant_ui::Object*, int event, mm_instant_ui::Mouse*) {
    if (event != 0x12 || !IsLocalHost())
        return 0;
    const int selected = ::dk::mm_instant::chat_lobby.selected_slot;
    if (selected == LocalSlot()) {
        String notice{};
        FormatChatPlayString(original_data::str_00605278, &notice, original_data::str_0060525C);
        AppendChatNotice(notice.data, 0x100);
        DestroyString(&notice);
    } else {
        NET_SESSION_kick(NET_SLOT_slot2id(selected));
    }
    return 0;
}

int ChatSessionNameChanged(mm_instant_ui::Object*, int event, mm_instant_ui::Mouse*) {
    if (event == 0x13 && NET_SESSION_console_ishost()) {
        const auto* name = ::dk::mm_instant::lobby_session_name->data;
        if (std::strcmp(name, NET_SESSION_current_get_name()) != 0) {
            NET_SESSION_current_set_name(name);
            NET_SESSION_send_update();
        }
    }
    return 0;
}

namespace {

std::string_view take_chat_argument(std::string_view& rest) {
    if (rest.empty())
        return {};
    const bool quoted = rest.front() == '"';
    if (quoted)
        rest.remove_prefix(1);
    const auto end = rest.find(quoted ? '"' : ' ');
    const auto argument = rest.substr(0, end);
    if (end == std::string_view::npos) {
        rest = {};
    } else {
        rest.remove_prefix(end + 1);
        const auto next = rest.find_first_not_of(' ');
        rest.remove_prefix(next == std::string_view::npos ? rest.size() : next);
    }
    return argument;
}

enum class Transcript { Message, Whisper, Rule };

void append_wrapped_chat(std::string_view remaining, int type, Transcript kind) {
    const bool latin = ::dk::g_latin_fonts != 0;
    const auto* widths = latin ? ::dk::font_width_bytes(active_menu.fonts[4]->index)
        : ::dk::japanese_font_state.widths;
    String delimiters{};
    const bool whisper = kind == Transcript::Whisper;
    const bool rule = kind == Transcript::Rule;
    FormatChatPlayString(whisper ? original_data::str_00607BEC : rule ? original_data::str_006046CC : original_data::str_00604740, &delimiters,
                         whisper ? original_data::str_00607BD8 : rule ? original_data::str_006046B8 : original_data::str_0060472C);
    int width = rule ? 278 : 262;
    auto* list = rule ? ::dk::mm_instant::chat_lobby.description : lobby_transcript;
    while (!remaining.empty()) {
        std::size_t length = 0;
        int pixels = 0;
        while (length < remaining.size()) {
            const auto c = remaining[length];
            pixels += widths[latin ? static_cast<unsigned char>(c) : static_cast<signed char>(c)];
            if (pixels > width)
                break;
            ++length;
        }
        std::size_t consumed = length ? length : 1;
        if (length && length < remaining.size()) {
            const auto delimiter = remaining.substr(0, length).find_last_of(delimiters.data);
            if (delimiter != std::string_view::npos) {
                length = delimiter;
                consumed = delimiter + 1;
            }
        } else {
            length = consumed;
        }
        const std::string line(remaining.substr(0, length));
        String caption{};
        ConstructString(&caption, nullptr, line.c_str());
        auto* font = ::dk::mm_instant::active_menu.fonts[4];
        if (rule) {
            auto* row = ConstructScrollText(static_cast<ScrollText*>(AllocateObject(scroll_text_size)),
                                             nullptr, font, &caption);
            ScrollBoxInsertItem(list, nullptr, reinterpret_cast<ScrollItem*>(row));
        } else if (whisper) {
            const InterfaceRemap remap{::dk::palette_remaps, 0x400};
            auto* row = ConstructRemappedScrollText(static_cast<ScrollText*>(AllocateObject(scroll_text_size)),
                                                    nullptr, ::dk::mm_instant::active_menu.fonts[5], &remap, &caption);
            ScrollBoxAddItem(list, nullptr, reinterpret_cast<ScrollItem*>(row));
        } else {
            auto* row = ConstructPlainChatMessage(AllocateObject(chat_message_size), nullptr, font, &caption, type);
            ScrollBoxAddItem(list, nullptr, row);
        }
        DestroyString(&caption);
        remaining.remove_prefix(consumed);
        width = 278;
        type = 0;
    }
    ScrollBoxGoToEnd(list, nullptr);
    DestroyString(&delimiters);
}

void send_chat_command(const char* input) {
    std::string_view rest(input);
    const auto command = take_chat_argument(rest);
    if (command == original_data::str_00607BB8 || command == original_data::str_00607C18) {
        const bool private_message = command == original_data::str_00607BB8;
        const bool has_name = !rest.empty();
        const std::string name(take_chat_argument(rest));
        if (!has_name || (private_message ? rest.empty() : !rest.empty())) {
            AppendChatNotice(private_message ? original_data::str_00607BC0 : original_data::str_00607C20, 0x100);
            return;
        }
        auto* player = NET_SESSION_player_find_byname(name.c_str());
        String notice{};
        if (!player) {
            FormatInterfaceString(notice, 300, private_message ? original_data::str_00607C04 : original_data::str_00607C54, name.c_str());
            AppendChatNotice(notice.data, 0x100);
        } else if (private_message) {
            const std::string message(rest.front() == '"' ? take_chat_argument(rest) : rest);
            FormatInterfaceString(notice, 300, original_data::str_00607BFC, NET_SESSION_player_name(player), message.c_str());
            append_wrapped_chat(notice.data, 0, Transcript::Whisper);
            NET_send_message2id(NET_SESSION_player_ID(player), 1, message.c_str());
        } else {
            const int ping = NET_SESSION_player_ping(player);
            FormatInterfaceString(notice, 300, ping ? original_data::str_00607C30 : original_data::str_00607C40,
                                  NET_SESSION_player_name(player), ping);
            AppendChatNotice(notice.data, 0x100);
        }
        DestroyString(&notice);
    } else if (command == original_data::str_00607C68) {
        const auto argument = take_chat_argument(rest);
        if (!rest.empty()) {
            AppendChatNotice(original_data::str_00607C70, 0x100);
            return;
        }
        String version{};
        FormatInterfaceString(version, 100, original_data::str_00607C8C, original_data::str_00607C7C);
        AppendChatNotice(version.data, 0x100);
        if (argument == original_data::str_00607C9C)
            NET_send_message2all(0, version.data);
        DestroyString(&version);
    } else if (command == original_data::str_00607CA4) {
        for (const auto line : {original_data::str_00607CAC, original_data::str_00607CB8, original_data::str_00607CD0, original_data::str_00607CE0})
            AppendChatNotice(line, 0x100);
    } else {
        AppendChatNotice(original_data::str_00607CEC, 0x100);
    }
}

} // namespace

int ChatEditSubmit(mm_instant_ui::Object* edit, int event, mm_instant_ui::Mouse*) {
    if (event != 0x13)
        return 0;
    SendChatText(::dk::mm_instant::lobby_chat_input);
    DesktopSetKeyFocus(::dk::mm_instant::active_menu.desktop, nullptr, reinterpret_cast<Layer*>(edit), 1);
    return 0;
}

void SendChatText(String* input) {
    if (!input->length)
        return;
    const int destination = ::dk::mm_instant::chat_lobby.recipient;
    const auto* name = NET_SESSION_console_get_name();
    const char* message = input->data;
    if (message[0] == '/') {
        send_chat_command(message);
    } else if (destination == 0 || destination == 5) {
        const unsigned flags = destination == 5 ? 2U : 0U;
        NET_send_message2all(flags, message);
        QueueChatMessage(flags, name, message);
    } else if (destination == 1) {
        const int slot = ::dk::mm_instant::chat_lobby.selected_slot;
        if (slot >= 0 && slot < 8 && HumanSlot(slot)) {
            NET_send_message2slot(slot, 1, message);
            String recipient{};
            FormatInterfaceString(recipient, 300, original_data::str_00607D38, name);
            QueueChatMessage(1, recipient.data, message);
            DestroyString(&recipient);
        } else {
            String notice{};
            FormatChatPlayString(original_data::str_00607D20, &notice, original_data::str_00607D04);
            AppendChatNotice(notice.data, 0x100);
            DestroyString(&notice);
        }
    } else if (destination >= 2 && destination <= 4 && LocalSlot() >= 0) {
        constexpr unsigned flags[]{4, 8, 16};
        constexpr int relations[]{4, 2, 1};
        const bool teams = NET_SESSION_current_get_teams() != 0;
        const int team = NET_SLOT_console_get_team();
        bool sent = false;
        for (int slot = 0; slot < 8; ++slot) {
            if (slot == LocalSlot() || !HumanSlot(slot))
                continue;
            const bool allowed = !teams || destination == 3
                ? NET_SLOT_get_relation(LocalSlot(), slot) == relations[destination - 2]
                : team != 0 && ((NET_SLOT_get_team(slot) == team) == (destination == 2));
            if (allowed) {
                NET_send_message2slot(slot, flags[destination - 2], message);
                sent = true;
            }
        }
        if (sent) {
            constexpr const char* labels[]{original_data::str_00607D44, original_data::str_00607D8C, original_data::str_00607DD8};
            QueueChatMessage(flags[destination - 2], labels[destination - 2], message);
        } else {
            constexpr const char* keys[]{original_data::str_00607D6C, original_data::str_00607DB8, original_data::str_00607E00};
            constexpr const char* captions[]{original_data::str_00607D54, original_data::str_00607D9C, original_data::str_00607DE8};
            String notice{};
            FormatChatPlayString(keys[destination - 2], &notice, captions[destination - 2]);
            AppendChatNotice(notice.data, 0x100);
            DestroyString(&notice);
        }
    }
    String copy{};
    AssignString(input, nullptr, &copy, "");
    DestroyString(&copy);
}

void QueueChatMessage(std::uint32_t flags, const char* name, const char* message) {
    if (menu_cursor_worker) {
        ::dk::g_trace_file = original_data::str_006077D8;
        ::dk::g_trace_line = 0x1C34;
        tlog(0x1000, original_data::str_00607808);
        return;
    }
    auto* node = static_cast<MessageNode*>(AllocateObject(sizeof(MessageNode)));
    static const std::uintptr_t vtable[]{reinterpret_cast<std::uintptr_t>(delete_message)};
    auto& list = messages();
    *node = {vtable, list.tail, nullptr, flags, {}};
    if (flags & 2U)
        FormatInterfaceString(node->text, 300, original_data::str_00607840, message);
    else
        FormatInterfaceString(node->text, 300, original_data::str_00607844, name, message);
    if (list.tail)
        list.tail->next = node;
    else
        list.head = node;
    list.tail = node;
    ++list.count;
}

void ChatMessage(unsigned long flags, const char* name, const char* message) {
    QueueChatMessage(flags, name, message);
}

void DrainChatMessages() {
    while (auto* node = take_message()) {
        if (node->flags & 2U) {
            append_wrapped_chat(node->text.data, 0, Transcript::Rule);
            brf_addcustomrule(node->text.data, 0);
        } else {
            const auto flags = node->flags;
            const int type = flags & 1U ? 1 : flags & 4U ? 2 : flags & 8U ? 3 : flags & 16U ? 4 : 0;
            append_wrapped_chat(node->text.data, type, Transcript::Message);
        }
        delete_message(node, nullptr, 1);
    }
}

void RefreshNetworkChatSettings() {
    if (IsLocalHost())
        return;
    const int console = LocalSlot();
    if (console < 0)
        return;

    auto* desktop = ::dk::mm_instant::active_menu.desktop;
    const auto select = [](void* control, int value) {
        if (auto* drop = static_cast<Layer*>(control))
            DropDownSetSelectionValue(drop, nullptr, value);
    };
    bool changed = chat_lobby.displayed_local_slot != console;
    if (changed) {
        // The first session packet locates our row; subsequent packets already
        // copy that row into the console slot in NET_handler_session_info.
        NET_SLOT_console_set_side(NET_SLOT_get_side(console));
        NET_SLOT_console_set_team(NET_SLOT_get_team(console));
    }
    const auto sync_value = [&](int& current, void* control, int value) {
        if (current == value)
            return false;
        current = value;
        select(control, value);
        changed = true;
        return true;
    };
    sync_value(chat_lobby.giving, chat_lobby.giving_menu, NET_SESSION_current_get_giving());
    changed |= RefreshGuestChatTogranAndHandicap();
    sync_value(chat_lobby.individual_play, chat_lobby.alliance_menu, !NET_SESSION_current_get_teams());
    sync_value(chat_lobby.fog, chat_lobby.fog_menu, (!NET_SESSION_current_get_fog() ? 1 : 0)
        | (!NET_SESSION_current_get_black() ? 2 : 0));
    sync_value(chat_lobby.three_rigs, chat_lobby.three_rigs_menu, NET_SESSION_current_get_threerigs());
    const int manual = !NET_SESSION_current_get_random();
    if (sync_value(g_manual_starts, chat_lobby.manual_starts_menu, manual))
        ChatPlacementInterface(manual);
    const int visibility = NET_SESSION_current_get_visible();
    sync_value(chat_lobby.resource_visibility, chat_lobby.resource_visibility_menu, visibility);
    const bool tech_changed = sync_value(chat_lobby.tech_level, chat_lobby.tech_menu, NET_SESSION_current_get_techlevel());
    sync_value(chat_lobby.capacity, chat_lobby.capacity_menu, NET_SESSION_current_get_maxplayers());
    auto* credit_text = ::dk::mm_instant::lobby_credit_text;
    const auto parse = &std::atoi;
    const int credits = NET_SESSION_current_get_credits();

    const char* scenario = NET_SESSION_current_get_scenario();
    const bool scenario_changed = std::strcmp(::dk::scenario_paths.name, scenario) != 0;
    if (scenario_changed) {
        // Stock probes the local file using the current lobby mode before
        // applying the received campaign rule at 00535637.
        RefreshNetworkScenarioPreview(scenario);
        if (!selected_scenario.available) {
            receive_minimap(desktop);
            if (::dk::g_chat_ended)
                return;
            DisplayNetworkScenarioPreview();
        }
        // 00535166: completing the scenario transition sets have-map without
        // using the preview availability as another retry gate.
        NET_SLOT_console_set_havemap(1);
        ChatResetBriefingRules();
        changed = true;
    }
    const unsigned mode = NET_SESSION_current_get_campaign() != 0;
    const bool mode_changed = ::dk::g_lobby_map_type != mode;
    if (mode_changed) {
        ::dk::g_lobby_map_type = mode;
        Tactics_SetScenarioDir(mode ? 3 : 2);
    }
    const int random = NET_SESSION_current_get_random_map();
    if (mode_changed || reinterpret_cast<int&>(::dk::g_lobby_random_map) != random) {
        reinterpret_cast<int&>(::dk::g_lobby_random_map) = random;
        DisplayNetworkScenarioPreview();
        changed = true;
    }
    if (tech_changed && !scenario_changed)
        ChatUpdateTechDescription();
    auto* const preview = static_cast<ChatMinimap*>(chat_lobby.preview);
    preview->markers = visibility;
    auto& show_minimap = preview->show_bitmap;
    const bool visible = NET_SESSION_current_get_minimap() && selected_scenario.available;
    if (show_minimap != visible) {
        show_minimap = visible;
        changed = true;
    }
    auto* const session_text = ::dk::mm_instant::lobby_session_name;
    const char* session_name = NET_SESSION_current_get_name();
    if (!session_text->data || std::strcmp(session_text->data, session_name) != 0) {
        FormatInterfaceString(*session_text, 50, original_data::str_006041B0, session_name);
        changed = true;
    }
    if (!credit_text->data || parse(credit_text->data) != credits) {
        FormatInterfaceString(*credit_text, 12, "%d", credits);
        changed = true;
    }
    const auto& header = selected_scenario;
    const bool available = header.available != 0;
    const auto tileset = header.tileset_crc;
    const bool has_tileset = !tileset || ChatHasTileset(tileset);
    ::dk::mm_instant::chat_lobby.initial_refresh = available && has_tileset;
    if (available && scenario_changed && (!tileset || !has_tileset)) {
        String notice{};
        FormatChatPlayString(tileset ? original_data::str_00603F54 : original_data::str_00603F90, &notice,
                             tileset ? original_data::str_00603F2C : original_data::str_00603F60);
        AppendChatNotice(notice.data, 0x500);
        DestroyString(&notice);
    }
    if (scenario_changed)
        NET_SLOT_send_update();
    if (changed) {
        RefreshGuestChatControls();
        DesktopRefreshInterface(desktop, nullptr, nullptr);
    }
}

void ChatKicked() {
    end_chat(original_data::str_00607870, original_data::str_0060784C);
}

void ChatDisconnected() {
    end_chat(original_data::str_006078A0, original_data::str_00607880);
}

void ChatHostChanged() {
    String notice{};
    FormatChatPlayString(original_data::str_006078D8, &notice, original_data::str_006078B8);
    AppendChatNotice(notice.data, 0x500);
    DestroyString(&notice);
}

int SendChatRule(const char* rule, int) {
    const int slot = rule_recipient_slot;
    NET_send_message2slot(slot, 2, rule);
    ::dk::g_trace_file = original_data::str_0060792C;
    ::dk::g_trace_line = 0x1CD9;
    tlog(8, original_data::str_0060795C, rule, slot);
    return 1;
}

void SendChatRules(int slot) {
    rule_recipient_slot = slot;
    brf_enumrules(SendChatRule);
}

String* ChatFileTransferStatusText(String* result, unsigned status) {
    constexpr const char* keys[]{
        original_data::str_006080E4, original_data::str_006080F4, original_data::str_00608104, original_data::str_00608118, original_data::str_0060812C, original_data::str_00608140
    };
    *result = {};
    FormatChatPlayString(keys[status < 5 ? status : 5], result, original_data::str_00608150);
    return result;
}

int RunChatTransferHost() {
    NET_TRANS_reset();
    int row = 0;
    for (int slot = 0; slot < 8; ++slot) {
        if (NET_SLOT_valid(slot))
            NET_TRANS_status_set_slot(row++, slot, slot == LocalSlot() ? 0 : NET_CRC_diff_slot(slot) ? 4 : 1);
    }
    while (row < 8)
        NET_TRANS_status_set_slot(row++, -1, 1);
    transfer_phase() = transfer_player() = 0;
    NET_send_trans_status(1);
    const int result = run_transfer_popup(ChatTransferHostPoll);
    if (::dk::g_chat_ended)
        return 0;
    if (result == 0x18)
        NET_send_trans_status(2);
    return result == 0x17;
}

void ChatTransferHostPoll(Mouse*) {
    NET_poll();
    if (::dk::g_chat_ended) {
        finish_transfer_popup(0x18);
        return;
    }
    auto& phase = transfer_phase();
    auto& row = transfer_player();
    if (NET_TRANS_take_abort() || (phase == 0 && NET_TRANS_take_receive_response())) {
        finish_transfer_popup(0x18);
        return;
    }
    switch (phase) {
    case 0:
        while (row < 8 && NET_TRANS_status_player(row) != 4)
            ++row;
        if (row == 8) {
            NET_send_trans_status(3);
            finish_transfer_popup(0x17);
        } else {
            phase = 1;
            NET_TRANS_reset_player_response(row);
            NET_TRANS_status_set_slot(row, NET_TRANS_status_player_slot(row), 2);
            NET_send_trans_status(0);
            return;
        }
        break;
    case 1:
        if (NET_TRANS_get_player_response(row) == 1) {
            const char* directory = ::dk::scenario_paths.directory;
            std::string files;
            if (!enumerate_transfer_files(directory, [&](const char* name) {
                files.append(name);
                files.push_back('\0');
            })) {
                Error_ReportAt(original_data::str_006083F4, 0x1FD0, 4, original_data::str_00608424);
            }
            files.push_back('\0');
            const int slot = NET_TRANS_status_player_slot(row);
            NET_TRANS_send(NET_SLOT_get_ID(slot), directory, files.c_str());
            NET_TRANS_status_set_slot(row, slot, 3);
            NET_send_trans_status(0);
            phase = 3;
        }
        break;
    case 3:
        if (NET_TRANS_get_player_response(row) == 4) {
            NET_TRANS_status_set_slot(row, NET_TRANS_status_player_slot(row), 1);
            NET_send_trans_status(0);
            phase = 0;
            ++row;
        }
        break;
    default:
        break;
    }
    RefreshChatTransferPopup();
}

void ChatTransferClientPoll(Mouse*) {
    NET_poll();
    if (::dk::g_chat_ended) {
        finish_transfer_popup(0x18);
        return;
    }
    for (int row = 0; row < 8; ++row) {
        const int slot = NET_TRANS_status_player_slot(row);
        if (slot != LocalSlot() || NET_TRANS_status_player(row) != 2)
            continue;
        const char* directory = ::dk::scenario_paths.directory;
        const auto destination = normalize_path(directory);
        std::error_code error;
        const bool exists = std::filesystem::exists(destination, error);
        const int result = exists ? ConfirmChatOverwrite() : 0x1B;
        if (result == 0x1C) {
            NET_TRANS_status_set_slot(row, slot, 5);
            NET_send_trans_player_resp(2);
        } else if (result == 0x1B) {
            if (exists) {
                enumerate_transfer_files(directory, [&](const char* name) {
                    remove_file_if_exists(destination / name);
                });
            } else {
                ensure_directory(destination);
            }
            NET_TRANS_set_recv_dir(directory);
            NET_TRANS_status_set_slot(row, slot, 3);
            NET_send_trans_player_resp(1);
        }
        break;
    }
    if (NET_TRANS_take_received())
        NET_send_trans_player_resp(4);
    if (NET_TRANS_take_completed())
        finish_transfer_popup(0x17);
    if (NET_TRANS_take_abort())
        finish_transfer_popup(0x18);
    RefreshChatTransferPopup();
}

void RunChatTransferClient() {
    const int result = run_transfer_popup(ChatTransferClientPoll);
    if (::dk::g_chat_ended)
        return;
    if (result == 0x18) {
        NET_send_trans_player_resp(3);
        remove_empty_directory(normalize_path(::dk::scenario_paths.directory));
        ::dk::g_chat_ended = 1;
        ChatStop();
        ChatPrevious();
    } else if (result == 0x17 && *NET_SESSION_current_get_scenario()) {
        RefreshNetworkScenarioPreview(NET_SESSION_current_get_scenario());
        ChatResetBriefingRules();
        RefreshNetworkChatSettings();
    }
}

void ChatMapDescription(String* description) {
    const auto& map = selected_scenario;
    if (map.available) {
        FormatChatPlayString(original_data::str_00606F8C, description, original_data::str_00606F78,
                             map.width, map.height, static_cast<int>(map.players));
    } else {
        FormatChatPlayString(original_data::str_00606FB4, description, original_data::str_00606FA0);
    }
}

int ChatTeamAvailable(int team) {
    int places = 0;
    for (const auto& place : selected_scenario.places) {
        if (static_cast<int>(place.group) - team == -1 && (place.x || place.y) && !place.occupied)
            ++places;
    }
    int occupied = 0;
    for (int slot = 0; slot < 8; ++slot) {
        if (!NET_SLOT_empty(slot) && NET_SLOT_get_team(slot) == team)
            ++occupied;
    }
    return occupied < places;
}

int ChatSlotTaken(int slot) {
    return !NET_SLOT_empty(slot);
}

int ChatSlotComputer(int slot) {
    auto* control = ::dk::mm_instant::lobby_chat_controls[static_cast<unsigned>(slot)];
    const int type = control->flags & 7;
    return type >= 2 && type <= 4;
}

int ChatSlotCreator(int slot) {
    return slot == LocalSlot() || ChatSlotComputer(slot);
}

NativeRect* ChatAssignRect(NativeRect* rect, void*, NativeRect* result, const NativeRect* source) {
    rect->coordinates = source->coordinates;
    *result = MakeNativeRect(rect->coordinates);
    return result;
}

String* ChatConstructEmptyString(String* value, void*) {
    *value = {};
    return value;
}

Bitmap* ChatConstructEmptyBitmap(Bitmap* bitmap, void*) {
    bitmap->rect = {BitmapVtable(), {}};
    bitmap->filename = {};
    bitmap->pixels = nullptr;
    bitmap->flags &= ~3U;
    bitmap->remap = ::dk::palette_remaps;
    bitmap->remap_offset = 0;
    return bitmap;
}

void* DeleteChatListNode(void* node, void*, unsigned flags) {
    if (flags & 1U)
        DeleteObject(node);
    return node;
}

void* DeleteChatMessageNode(void* node, void*, unsigned flags) {
    return delete_message(static_cast<MessageNode*>(node), nullptr, flags);
}

ScrollItem* ChatScrollListAt(void* list, void*, unsigned index) {
    auto* item = static_cast<ItemList*>(list)->first;
    while (item && index) {
        item = item->next;
        --index;
    }
    return item;
}

void AppendChatListNode(void* storage, void*, void* element) {
    if (!element)
        return;
    auto& list = *static_cast<ChatList*>(storage);
    auto* node = static_cast<ChatLink*>(element);
    if (list.tail) {
        node->previous = list.tail;
        list.tail->next = node;
    } else {
        list.head = node;
    }
    list.tail = node;
    ++list.count;
}

void UnlinkChatListNode(void* storage, void*, void* element) {
    auto& list = *static_cast<ChatList*>(storage);
    auto& node = *static_cast<ChatLink*>(element);
    if (node.previous)
        node.previous->next = node.next;
    else
        list.head = node.next;
    if (node.next)
        node.next->previous = node.previous;
    else
        list.tail = node.previous;
    node.next = node.previous = nullptr;
    --list.count;
}

void DestroyChatList(void* storage, void*) {
    auto& list = *static_cast<ChatList*>(storage);
    while (auto* node = list.head) {
        UnlinkChatListNode(storage, nullptr, node);
        using Delete = void* (*)(void*, void*, unsigned);
        reinterpret_cast<Delete>(node->vtable[0])(node, nullptr, 1);
    }
}

} // namespace dk::mm_instant
