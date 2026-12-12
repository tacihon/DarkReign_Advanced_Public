#include <winsock2.h>

#include "activlink_list.h"
#include "bmp.h"
#include "crc32.h"
#include "cursor.h"
#include "debug.h"
#include "dk_globals.h"
#include "dk_imports.h"
#include "font.h"
#include "graph.h"
#include "mlstring.h"
#include "mm_anet.h"
#include "mm_asvr.h"
#include "mm_chat.h"
#include "mm_instant_button.h"
#include "mm_instant_chat_state.h"
#include "mm_instant_layers.h"
#include "mm_instant_desktop.h"
#include "mm_instant_dropdown.h"
#include "mm_instant_edit.h"
#include "mm_instant_entry.h"
#include "mm_instant_lan.h"
#include "mm_instant_main_page.h"
#include "mm_instant_poll.h"
#include "mm_instant_scrolltext.h"
#include "mm_instant_shared_pages.h"
#include "mm_mouse.h"
#include "net.h"
#include "net_round.h"
#include "net_server.h"
#include "net_session.h"
#include "net_slot.h"
#include "net_trans.h"
#include "tlog.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <source_location>

#include <windows.h>

#include "commapi.h"
#include "anet.h"

extern "C" std::uint32_t dp_crc32(unsigned char* buffer, int length);

namespace {

void check(bool condition, std::source_location source = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "%s:%u: network fixture failed\n", source.file_name(), source.line());
    std::exit(1);
}

void menu_wait_cursor_sentinel(const std::filesystem::path& scratch) {
    using namespace dk;
    using namespace dk::mm_instant;
    std::filesystem::create_directories(scratch);
    const auto path = scratch / "wait-cursor.crs";
    {
        std::ofstream output(path, std::ios::binary);
        const auto write_word = [&](std::uint32_t word) {
            output.write(reinterpret_cast<const char*>(&word), sizeof(word));
        };
        output.write("CRSR", 4);
        write_word(0x200);
        write_word(1);
        constexpr std::array<char, 1024> image{};
        output.write(image.data(), image.size());
        write_word(0x37);
        for (int i = 0; i < 0x37; ++i) {
            write_word(0);
            write_word(0);
            write_word(1);
            write_word(0);
        }
        check(static_cast<bool>(output));
    }
    check(Cursor_Load(path.string().c_str()) == 1);
    check(menu_cursor_worker == nullptr);
    MenuMouseStart();
    check(menu_cursor_worker && menu_cursor_worker->thread == nullptr && menu_cursor_worker->id == 0);
    auto* const sentinel = menu_cursor_worker;
    MenuMouseStart();
    check(menu_cursor_worker == sentinel);
    MenuMouseEnd();
    check(menu_cursor_worker == nullptr);
    Cursor_Done();
    check(std::filesystem::remove(path));
}

void activnet_game_join_preserves_server() {
    using namespace dk;
    check(NET_init(0));
    const auto sink = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    check(sink != INVALID_SOCKET);
    sockaddr_in loopback{};
    loopback.sin_family = AF_INET;
    loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(sink, reinterpret_cast<const sockaddr*>(&loopback), sizeof(loopback)) == 0);
    int address_size = sizeof(loopback);
    check(getsockname(sink, reinterpret_cast<sockaddr*>(&loopback), &address_size) == 0);
    char endpoint[32]{};
    std::snprintf(endpoint, sizeof(endpoint), "127.0.0.1:%u", static_cast<unsigned>(ntohs(loopback.sin_port)));
    auto* const context = net_anet_context();
    const auto saved_identity = network_identity;
    std::strcpy(network_identity.server_name, endpoint);
    constexpr dp_species_t session_type = 0x29D;
    check(anet::dpSetGameServerEx(context, endpoint, session_type) == dp_RES_OK);
    auto* const native_context = static_cast<dp_t*>(context);
    char selected[32]{};
    dp_species_t selected_type{};
    check(dpGetGameServerEx(native_context, selected, sizeof(selected), &selected_type) == dp_RES_OK);

    // A concrete room descriptor with new players disabled fails synchronously.
    dp_session_t room{};
    room.karma = 1;
    room.sessionType = session_type;
    room.maxPlayers = 8;
    check(anet::dpResolveHostname(context, endpoint, room.adrMaster) == dp_RES_OK);
    NET_SESSION_DESC descriptor{};
    static_assert(sizeof(room) == sizeof(descriptor));
    std::memcpy(&descriptor, &room, sizeof(descriptor));
    check(NET_SESSION_connect(&descriptor) == 0 && !NET_SESSION_connected());
    char after[32]{};
    dp_species_t after_type{};
    check(dpGetGameServerEx(native_context, after, sizeof(after), &after_type) == dp_RES_OK);
    check(std::strcmp(selected, after) == 0 && selected_type == after_type && after_type == session_type);
    // The getter can retain the server name after its handle has closed.
    check(anet::dpOpen(context, nullptr, nullptr, nullptr) == dp_RES_OK);
    check(anet::dpClose(context) == dp_RES_OK);
    check(closesocket(sink) == 0);
    check(NET_done());
    network_identity = saved_identity;
}

void anet_crc32_32bit() {
    unsigned char input[] = "123456789";
    // ANet shifts MSB-first with polynomial 0x04C11DB7 (CRC-32/BZIP2).
    check(dp_crc32(input, 9) == 0xFC891918U);
}

void activnet_failure(const std::filesystem::path& scratch) {
    using namespace dk;
    const auto directory = scratch / "activnet";
    check(std::filesystem::create_directories(directory));
    const auto previous_log = logging_options;
    logging_options.mask = 1;
    logging_options.to_file = 1;
    std::strcpy(logging_options.path, "tactics.log");
    tlog_init(directory.string().c_str());

    NET_SERVER_init();
    check(!NET_SERVER_cb_server_list("missing.example", 0, nullptr, nullptr, 0, nullptr));
    check(net_server_list().count == 0);
    AnetServerInfo server{};
    std::memset(server.hostname, 'x', sizeof(server.hostname));
    check(NET_SERVER_cb_server_list(server.hostname, 1, &server, nullptr, 0, nullptr));
    check(NET_SERVER_cb_server_list(server.hostname, 2, &server, nullptr, 0, nullptr));
    check(net_server_list().count == 1);
    NET_SERVER_enum(+[](NET_SERVER_INFO* entry) { check(std::strlen(entry->name) == 63); });
    NET_SERVER_done();
    check(!NET_SERVER_cb_server_list("stale.example", 0, &server, nullptr, 0, nullptr));
    check(!dk::mm_instant::MM_anetsvr_start());

    const auto saved_identity = network_identity;
    check(NET_init(0));
    check(anet::dpOpen(net_anet_context(), nullptr, nullptr, nullptr) == dp_RES_BAD);
    // Keep an ephemeral loopback port bound but unanswered. The fixture
    // exercises the real timeout without public DNS or a live server.
    const auto sink = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    check(sink != INVALID_SOCKET);
    sockaddr_in endpoint{};
    endpoint.sin_family = AF_INET;
    endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(sink, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == 0);
    int bytes = sizeof(endpoint);
    check(getsockname(sink, reinterpret_cast<sockaddr*>(&endpoint), &bytes) == 0);
    std::snprintf(network_identity.server_name, sizeof(network_identity.server_name),
                  "127.0.0.1:%u", static_cast<unsigned>(ntohs(endpoint.sin_port)));
    const auto started = GetTickCount64();
    check(!NET_SESSION_join_serverlobby());
    check(GetTickCount64() - started < 12000 && !NET_SESSION_connected() && net_anet_context());
    const auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(directory);
    std::ofstream("bootserv.txt") << "127.0.0.1 localhost\n";
    check(anet::dpEnumServersEx(net_anet_context(), 0, 0x29D, NET_SERVER_cb_server_list, nullptr) == dp_RES_OK);
    NET_poll();
    check(closesocket(sink) == 0);
    check(NET_done() && !net_anet_context());
    std::filesystem::current_path(cwd);
    network_identity = saved_identity;
    tlog_done();
    logging_options = previous_log;
    std::ifstream log(directory / "tactics.log");
    const std::string contents{std::istreambuf_iterator<char>(log), {}};
    check(contents.find("ANet session open timed out") != std::string::npos ||
          contents.find("ANet session open failed") != std::string::npos);
    log.close();
    std::filesystem::remove_all(directory);
}

void crash_logger(const char* executable, const std::filesystem::path& scratch) {
    const auto directory = std::filesystem::absolute(scratch / "crash");
    check(std::filesystem::create_directories(directory));
    const auto binary = std::filesystem::absolute(executable).wstring();
    auto args = L"\"" + binary + L"\" --test-unhandled-exception";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    check(CreateProcessW(binary.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, directory.c_str(), &startup, &process));
    CloseHandle(process.hThread);
    const auto finished = WaitForSingleObject(process.hProcess, 15000);
    if (finished != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1);
    DWORD status{};
    check(finished == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &status));
    CloseHandle(process.hProcess);
    check(status == EXCEPTION_ACCESS_VIOLATION);
    const auto contains = [&](const char* path, const char* text) {
        std::ifstream input(directory / path);
        const std::string contents{std::istreambuf_iterator<char>(input), {}};
        return contents.find(text) != std::string::npos;
    };
    check(contains("crash.log", "0xC0000005") && contains("crash.log", "+0x") &&
          contains("crash.log", "#00") && contains("tactics.log", "Unhandled exception"));
    std::filesystem::remove_all(directory);
}


void live_anet_transport(bool abrupt_close) {
    using namespace dk::anet;
    int sentinel{};
    void* context = &sentinel;
    check(dk::anet::dpCreate(&context, nullptr, nullptr, nullptr) == dp_RES_BAD && context == nullptr);
    check(dk::anet::dpDestroy(nullptr, 0) == dp_RES_BAD);
    check(dk::anet::dpSetGameServerEx(nullptr, "unused", 0) == dp_RES_BAD);
    check(dk::anet::dpSend(nullptr, 1, 2, 0, nullptr, 0) == dp_RES_BAD);
    PlayerId from = 1, to = 2;
    std::uint32_t size = 1;
    check(dk::anet::dpReceive(nullptr, &from, &to, 0, nullptr, &size) == dp_RES_BAD && !from && !to && !size);
    check(dk::anet::dpReceive(nullptr, nullptr, nullptr, 0, nullptr, nullptr) == dp_RES_BAD);
    int count = 1;
    check(dk::anet::dpEnumPorts(nullptr, nullptr, 0, &count) == dp_RES_BAD && !count);
    dk::NET_SESSION_DESC desc{};
    desc.players = 1;
    int length = sizeof(desc);
    check(dk::anet::dpGetSessionDesc(nullptr, &desc, &length) == dp_RES_BAD && !length && !desc.players);
    PlayerCaps caps{};
    caps.latency = 42;
    check(dk::anet::dpGetPlayerCaps(nullptr, 1, &caps, 1) == dp_RES_BAD && !caps.latency);
    char name[] = "player";
    check(dk::anet::dpGetPlayerName(nullptr, 1, name, sizeof(name)) == dp_RES_BAD && !*name);
    std::uint8_t address[sizeof(desc.master_address)]{1};
    check(dk::anet::dpResolveHostname(nullptr, "unused", address) == dp_RES_BAD && !address[0]);
    AnetAppParameters app{};
    app.latest = {1, 2};
    check(dk::anet::dpGetAppVersion(nullptr, &app) == dp_RES_BAD && !app.latest.major && !app.latest.minor);
    check(dk::anet::_daoot(nullptr) == dp_RES_BAD && dk::anet::_dax9(nullptr) == dp_RES_BAD &&
          dk::anet::_dax8(nullptr, 0, 0, 0) == dp_RES_BAD && dk::anet::_dax7(nullptr, 0) == dp_RES_BAD);
    check(dk::NET_init(2) == 0 && dk::NET_init(3) == 0 && !dk::NET_multiplay());
    dk::NET_enumerate_ports(2);
    check(dk::NET_port_exists(0) == 0);
    dk::NET_enumerate_ports(3);
    check(dk::NET_port_exists(0) == 0);
    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", "1"));
    constexpr std::array<std::uint8_t, 6> endpoint{0x7F, 0, 0, 1, 0x11, 0xD3};
    for (const int topology : {1, 4}) {
        check(dk::NET_init(topology) == 1 && dk::NET_multiplay() && dk::net_anet_context());
        check(dk::anet::dpResolveHostname(dk::net_anet_context(), "127.0.0.1:4563", address) == dp_RES_OK);
        check(std::memcmp(address, endpoint.data(), endpoint.size()) == 0);
        check(dk::NET_done() && !dk::NET_multiplay() && !dk::net_anet_context());
    }
    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", nullptr));
    check(dk::anet::dpEnumPorts("mixed/path/WuDpLaN.DlL", nullptr, 0, &count) == dp_RES_OK && !count);
    check(dk::anet::dpCreate(&context, "unknown.dll", nullptr, nullptr) != dp_RES_OK && !context);

    void* host{};
    void* client{};
    check(dk::anet::dpCreate(&host, "WINETS2.DLL", nullptr, nullptr) == dp_RES_OK && host);
    check(dk::anet::dpCreate(&client, "winets2", nullptr, nullptr) == dp_RES_OK && client);

    const auto session_callback = +[](const dk::NET_SESSION_DESC* session, long*, long, void* opened) {
        *static_cast<bool*>(opened) = session != nullptr;
        return 0;
    };
    const auto player_callback = +[](PlayerId id, const char*, long, void* result) {
        *static_cast<PlayerId*>(result) = id;
    };
    auto poll = [](void* peer, PlayerId& sender, PlayerId& receiver, auto& packet, std::uint32_t& bytes) {
        bytes = static_cast<std::uint32_t>(packet.size());
        return dk::anet::dpReceive(peer, &sender, &receiver, 0, packet.data(), &bytes);
    };
    auto pump_until = [&](auto done) {
        const auto start = GetTickCount64();
        while (!done() && GetTickCount64() - start < 8000) {
            std::array<std::uint8_t, 1024> packet{};
            for (auto* peer : {host, client}) {
                const auto result = poll(peer, from, to, packet, size);
                check(result == dp_RES_OK || result == dp_RES_EMPTY);
            }
            Sleep(1);
        }
        return done();
    };

    bool host_open{};
    dk::NET_SESSION_DESC hosted{};
    hosted.type = 0x029D;
    hosted.flags = dp_SESSION_FLAGS_CREATESESSION | dp_SESSION_FLAGS_ENABLE_NEWPLAYERS |
                   dp_SESSION_FLAGS_ENABLE_PLAYERVARS | dp_SESSION_FLAGS_MIGRATE_FORBIDDEN;
    hosted.max_players = 8;
    std::memcpy(hosted.name, "native loopback", sizeof("native loopback"));
    check(dk::anet::dpOpen(host, &hosted, session_callback, &host_open) == dp_RES_OK);
    check(pump_until([&] { return host_open; }));
    PlayerId host_id = dp_ID_NONE, client_id = dp_ID_NONE;
    check(dk::anet::dpCreatePlayer(host, player_callback, &host_id, "Host") == dp_RES_OK);
    check(pump_until([&] { return host_id != dp_ID_NONE; }));

    bool client_open{};
    dk::NET_SESSION_DESC joining{};
    length = sizeof(joining);
    check(dk::anet::dpGetSessionDesc(host, &joining, &length) == dp_RES_OK);
    check((joining.flags & dp_SESSION_FLAGS_MIGRATE_FORBIDDEN) != 0);
    joining.flags = static_cast<std::uint16_t>(joining.flags & ~dp_SESSION_FLAGS_CREATESESSION);
    const unsigned host_port = (static_cast<unsigned>(joining.prefix[5]) << 8) | joining.prefix[6];
    check(host_port != 0);
    char host_address[32]{};
    std::snprintf(host_address, sizeof(host_address), "127.0.0.1:%u", host_port);
    check(dk::anet::dpResolveHostname(client, host_address, joining.prefix + 1) == dp_RES_OK);
    check(dk::anet::dpOpen(client, &joining, session_callback, &client_open) == dp_RES_OK);
    check(pump_until([&] { return client_open; }));
    check(dk::anet::dpCreatePlayer(client, player_callback, &client_id, "Client") == dp_RES_OK);
    check(pump_until([&] {
        char player[32]{};
        return client_id != dp_ID_NONE &&
            dk::anet::dpGetPlayerName(host, client_id, player, sizeof(player)) == dp_RES_OK &&
            std::strcmp(player, "Client") == 0;
    }));

    auto exchange = [&](void* sender, PlayerId sender_id, void* receiver, PlayerId receiver_id, std::uint8_t marker) {
        const std::array<std::uint8_t, 5> payload{0x43, 0x48, 'D', 'R', marker};
        check(dk::anet::dpSend(sender, sender_id, receiver_id, dp_SEND_RELIABLE, payload.data(),
                               static_cast<std::uint32_t>(payload.size())) == dp_RES_OK);
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 8000) {
            std::array<std::uint8_t, 1024> packet{};
            const auto sent = poll(sender, from, to, packet, size);
            check(sent == dp_RES_OK || sent == dp_RES_EMPTY);
            const auto received = poll(receiver, from, to, packet, size);
            check(received == dp_RES_OK || received == dp_RES_EMPTY);
            if (received == dp_RES_OK && size == payload.size() &&
                std::memcmp(packet.data(), payload.data(), payload.size()) == 0) {
                check(from == sender_id && to == receiver_id);
                return true;
            }
            Sleep(1);
        }
        return false;
    };
    check(exchange(host, host_id, client, client_id, 1));
    check(exchange(client, client_id, host, host_id, 2));
    std::array<std::uint8_t, 4> variable{1, 0x80, 3, 5};
    constexpr int key = 17;
    check(dk::anet::dpSetPlayerData(host, host_id, key, variable.data(),
                                   static_cast<std::uint32_t>(variable.size()), 0) == dp_RES_OK);
    auto received_variable = [&] {
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 8000) {
            std::array<std::uint8_t, 1024> outgoing{};
            const auto sent = poll(host, from, to, outgoing, size);
            check(sent == dp_RES_OK || sent == dp_RES_EMPTY);
            std::array<std::uint8_t, 2 + sizeof(dk::AnetPlayerData)> incoming{};
            const auto result = poll(client, from, to, incoming, size);
            if (result == dp_RES_OK && size == incoming.size() && incoming[0] == 0x64 && incoming[1] == 0x38) {
                dk::AnetPlayerData data{};
                std::memcpy(&data, incoming.data() + 2, sizeof(data));
                return data.length == variable.size() && data.id == host_id && data.key == key &&
                    data.data && std::memcmp(data.data, variable.data(), variable.size()) == 0;
            }
            Sleep(1);
        }
        return false;
    };
    check(received_variable());

    constexpr int host_slot = 0, guest_slot = 3;
    std::array<dk::mm_instant::ChatSlot, 8> controls{};
    for (std::size_t i = 0; i < controls.size(); ++i)
        dk::mm_instant::lobby_chat_controls[i] = &controls[i];
    dk::NET_SLOT_init();
    dk::net_anet_context() = host;
    dk::net_console_is_host() = 1;
    dk::net_console_player_id() = host_id;
    dk::net_host_id = host_id;
    dk::NET_SLOT_console_set_slot(host_slot);
    dk::NET_SLOT_set_human(host_slot);
    dk::NET_SLOT_set_ID(host_slot, host_id);
    dk::NET_SLOT_set_human(guest_slot);
    dk::NET_SLOT_set_ID(guest_slot, client_id);
    dk::NET_SLOT_set_launch(guest_slot, 1);
    check(dk::NET_SLOT_get_team(guest_slot) == 0);

    controls[host_slot].flags = controls[guest_slot].flags = 1;
    controls[guest_slot].team = 2;
    controls[guest_slot].side = 2;
    dk::mm_instant::UpdateChatSlotTeam(nullptr, 0x16, nullptr);
    dk::mm_instant::UpdateChatSlotSide(nullptr, 0x16, nullptr);
    check(dk::NET_SLOT_get_team(guest_slot) == 2 && dk::NET_SLOT_get_side(guest_slot) == 1);
    check(!dk::NET_SLOT_get_launch(guest_slot));

    auto packet_tag = [](const auto& packet) {
        std::uint16_t tag{};
        std::memcpy(&tag, packet.data(), sizeof(tag));
        return tag;
    };
    auto wait_packet = [&](void* sender, void* receiver, std::uint16_t tag, auto accept) {
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 8000) {
            std::array<std::uint8_t, 1024> packet{};
            const auto sent = poll(sender, from, to, packet, size);
            check(sent == dp_RES_OK || sent == dp_RES_EMPTY);
            const auto result = poll(receiver, from, to, packet, size);
            check(result == dp_RES_OK || result == dp_RES_EMPTY);
            if (result == dp_RES_OK && size >= 2 && packet_tag(packet) == tag && accept(packet))
                return true;
            Sleep(1);
        }
        return false;
    };

    dk::net_anet_context() = client;
    dk::net_console_is_host() = 0;
    dk::net_console_player_id() = client_id;
    dk::NET_SLOT_reset_console();
    dk::NET_SLOT_console_set_ID(client_id);
    dk::NET_SLOT_console_set_slot(guest_slot);
    check(wait_packet(host, client, 0x5349, [&](const auto& packet) {
        check(size == 0x9E && from == host_id);
        dk::NET_handler_session_info(from, packet.data() + 2);
        return dk::NET_SLOT_get_side(guest_slot) == 1;
    }));
    check(dk::NET_SLOT_console_get_team() == 2);
    check((dk::NET_SLOT_console_get_info()->side_start_bits & 0x0F) == 1);
    dk::NET_SLOT_console_set_launch(1);
    check(dk::NET_SLOT_send_update());
    check(wait_packet(client, host, 0x5049, [&](const auto& packet) {
        check(size == 0x12 && from == client_id);
        dk::NET_SLOT_INFO update{};
        std::memcpy(&update, packet.data() + 2, sizeof(update));
        check((update.team_bits & 0x1F) == 2 && (update.side_start_bits & 0x0F) == 1);
        check((update.flags & 8) != 0);
        return true;
    }));
    dk::net_anet_context() = nullptr;
    std::ranges::fill(dk::mm_instant::lobby_chat_controls, nullptr);

    check(dk::anet::dpDestroyPlayer(host, client_id) == dp_RES_OK);
    check(wait_packet(host, client, dp_USER_DELPLAYER_PACKET_ID, [&](const auto& packet) {
        PlayerId removed{};
        check(size >= 2 + sizeof(removed));
        std::memcpy(&removed, packet.data() + 2, sizeof(removed));
        return removed == client_id;
    }));
    char removed_name[32]{};
    check(dk::anet::dpGetPlayerName(host, client_id, removed_name, sizeof(removed_name)) != dp_RES_OK);
    if (!abrupt_close) {
        check(dk::anet::dpDestroyPlayer(host, host_id) == dp_RES_OK);
        dk::NET_SESSION_PLAYER_PACKET host_departure{};
        check(wait_packet(host, client, dp_USER_DELPLAYER_PACKET_ID, [&](const auto& packet) {
            check(size >= 2 + sizeof(host_departure));
            std::memcpy(&host_departure, packet.data() + 2, sizeof(host_departure));
            return host_departure.id == host_id;
        }));

        dk::net_anet_context() = client;
        dk::NET_SESSION_init();
        dk::net_host_id = host_id;
        dk::net_console_player_id() = client_id;
        dk::net_console_is_host() = 0;
        check(dk::NET_SESSION_current_isgame());
        const auto add_player = [](int slot, const dk::NET_SESSION_PLAYER_PACKET& player) {
            dk::NET_SESSION_player_add(&player);
            dk::NET_SLOT_set_human(slot);
            dk::NET_SLOT_player_get_info(slot)->id = player.id;
        };
        check(dk::NET_SLOT_init());
        add_player(host_slot, host_departure);
        const dk::NET_SESSION_PLAYER_PACKET other{static_cast<PlayerId>(client_id + 1), {}, {}, "Other"};
        add_player(guest_slot, other);

        static int disconnects;
        disconnects = 0;
        dk::NET_register_transfer_complete(+[] {
            check(dk::NET_SESSION_player_find_byID(dk::net_host_id) == nullptr);
            check(dk::NET_SLOT_empty(host_slot));
            ++disconnects;
        });
        dk::NET_SESSION_player_del(&other);
        check(disconnects == 0 && dk::NET_SLOT_empty(guest_slot) && dk::NET_SLOT_valid(host_slot));

        dk::NET_ROUND_init();
        dk::NET_poll_dethread();
        check(dk::NET_ROUND_active());
        dk::NET_SESSION_player_del(&host_departure);
        check(disconnects == 0 && dk::NET_SLOT_empty(host_slot));
        dk::NET_ROUND_done();

        add_player(host_slot, host_departure);
        dk::NET_SESSION_player_del(&host_departure);
        check(disconnects == 1);
        dk::NET_register_transfer_complete(nullptr);
        dk::NET_SESSION_done();
        dk::net_anet_context() = nullptr;

        check(dk::anet::dpClose(host) == dp_RES_OK);
        check(wait_packet(host, client, dp_SESSIONLOST_PACKET_ID, [&](const auto&) { return true; }));
        check(dk::anet::dpDestroy(host, 0) == dp_RES_OK);
    } else {
        // Destroy the transport without dpClose; the guest must time out, not elect a new host.
        check(dk::anet::dpDestroy(host, 0) == dp_RES_OK);
        const auto start = GetTickCount64();
        bool lost = false;
        while (!lost && GetTickCount64() - start < (dp_PLAYER_TIMEOUT_SECS + 8) * 1000ULL) {
            std::array<std::uint8_t, 1024> packet{};
            const auto result = poll(client, from, to, packet, size);
            check(result == dp_RES_OK || result == dp_RES_EMPTY);
            lost = result == dp_RES_OK && size >= 2 && packet_tag(packet) == dp_SESSIONLOST_PACKET_ID;
            if (!lost) Sleep(5);
        }
        check(lost);
    }
    length = sizeof(joining);
    check(dk::anet::dpGetSessionDesc(client, &joining, &length) == dp_RES_CLOSED);
    check(dk::anet::dpDestroy(client, 0) == dp_RES_OK);
}

void lists() {
    dk::AL_LIST list{};
    dk::AL_LIST_ITERATOR cursor{};
    dk::LIST_create(&list);
    dk::LIST_iterate(&cursor, &list);
    check(dk::LIST_head(&cursor) == nullptr);
    std::array<void*, 3> payloads{dk::dk_malloc(1), dk::dk_malloc(1), dk::dk_malloc(1)};
    for (auto* payload : payloads) dk::LIST_append(&list, payload);
    check(list.count == 3);
    check(dk::LIST_head(&cursor) == payloads[0]);
    check(dk::LIST_next(&cursor) == payloads[1]);
    dk::LIST_delete(&cursor);
    check(list.count == 2 && list.head->next == list.tail && list.tail->previous == list.head);
    check(dk::LIST_next(&cursor) == payloads[2]);
    dk::LIST_unlink(&cursor);
    check(list.count == 1 && list.head == list.tail && list.tail->next == nullptr);
    dk::dk_free(&payloads[2]);
    dk::LIST_destroy(&list);
    check(list.count == 0 && list.head == nullptr && list.tail == nullptr);
}

void slots() {
    constexpr std::array<std::uint8_t, 16> empty{
        0, 0, 0x40, 8, 0, 2, 2, 2, 2, 2, 2, 2, 2, 0xFF, 0, 0,
    };
    check(dk::NET_SLOT_init() == 1);
    for (int i = 0; i < 8; ++i) {
        check(dk::NET_SLOT_empty(i) == 1);
        check(std::memcmp(dk::NET_SLOT_player_get_info(i), empty.data(), empty.size()) == 0);
    }
    auto console = empty;
    console[2] |= 1;
    check(std::memcmp(dk::NET_SLOT_console_get_info(), console.data(), console.size()) == 0);
    dk::net_console_is_host() = 1;
    auto* slot = dk::NET_SLOT_player_get_info(3);
    slot->flags = 0x80;
    slot->color_bits = 0xA0;
    slot->handicap_bits = 0xC0;
    slot->team_bits = 0xE0;
    dk::NET_SLOT_set_ID(3, 0x1234);
    dk::NET_SLOT_set_type(3, 1);
    dk::NET_SLOT_set_launch(3, 1);
    dk::NET_SLOT_set_clearance(3, 2);
    dk::NET_SLOT_set_havemap(3, 1);
    dk::NET_SLOT_set_side(3, -2);
    dk::NET_SLOT_set_start(3, -3);
    dk::NET_SLOT_set_team(3, 6);
    dk::NET_SLOT_set_color(3, 9);
    dk::NET_SLOT_set_handicap(3, 35);
    dk::NET_SLOT_set_relation(3, 7, 1);
    // Register-mask operations at 00590360..0059065F retain the high bits.
    constexpr std::array<std::uint8_t, 16> expected{
        0x34, 0x12, 0xE9, 0xA9, 0xE3, 2, 2, 2, 2, 2, 2, 2, 1, 0xDE, 0xE6, 0,
    };
    check(std::memcmp(slot, expected.data(), expected.size()) == 0);
    check(dk::NET_SLOT_get_side(3) == -2);
    check(dk::NET_SLOT_get_start(3) == -3);
    check(dk::NET_SLOT_get_team(3) == 6);
    check(dk::NET_SLOT_valid(3) == 1 && dk::NET_SLOT_id2slot(0x1234) == 3);
}

void rounds() {
    constexpr int slot = 3;
    constexpr std::uint16_t player = 0x1234;
    constexpr std::uint32_t round = 101;
    const auto receive = &dk::NET_ROUND_recv;
    const auto current_status = &dk::NET_ROUND_get_recv;
    const auto future_status = &dk::NET_ROUND_get_future;
    dk::net_round_number() = round;
    dk::NET_ROUND_PAYLOAD first{};
    dk::NET_ROUND_PAYLOAD second{};
    for (std::size_t i = 0; i < sizeof(first); ++i) {
        first.bytes[i] = static_cast<std::uint8_t>(i + 11);
        second.bytes[i] = static_cast<std::uint8_t>(i + 103);
    }
    receive(0x4321, round, &first);
    receive(player, round - 1, &first);
    receive(player, round + 2, &first);
    check(current_status(slot) == 0 && future_status(slot) == 0);
    receive(player, round + 1, &second);
    receive(player, round, &first);
    receive(player, round, &second);
    receive(player, round + 1, &first);
    check(current_status(slot) == 1 && future_status(slot) == 1);
    check(std::memcmp(&dk::net_round_incoming()[slot], &first, sizeof(first)) == 0);
    check(std::memcmp(&dk::net_round_future()[slot], &second, sizeof(second)) == 0);
}

void sessions() {
    dk::NET_SESSION_init();
    dk::NET_SESSION_console_set_name("Local player");
    dk::NET_SESSION_instant_action();
    check(dk::NET_SESSION_console_ishost() == 1 && dk::NET_SESSION_console_get_ID() == 0);
    check(dk::net_session_players().count == 1);
    const auto* local = dk::NET_SESSION_player_find_byID(0);
    check(local != nullptr && std::strcmp(local->name, "Local player") == 0);
    check(dk::NET_SLOT_console_get_slot() == 0 && dk::NET_SLOT_console_get_team() == 1);
    check(dk::NET_SESSION_current_get_credits() == 15000);
    dk::NET_SESSION_current_set_credits(12345);
    check(dk::NET_SESSION_current_get_credits() == 12345);
    dk::NET_SESSION_current_set_change();
    check(dk::NET_SESSION_current_change() == 1 && dk::NET_SESSION_current_change() == 0);
    check(dk::NET_SESSION_current_launched() == 0);
    dk::NET_SESSION_client_launch();
    check(dk::NET_SESSION_current_launched() == 1);
    dk::NET_SESSION_instant_action_done();
    check(dk::net_session_players().count == 0 && dk::NET_SESSION_player_find_byID(0) == nullptr);
    dk::NET_SESSION_done();
}

void directory_checksums(const std::filesystem::path& scratch) {

    const auto directory = scratch / "crc";
    std::filesystem::create_directories(directory / "ignored.aip");
    const auto write = [&directory](const char* file, const char* bytes, std::streamsize length) {
        std::ofstream stream(directory / file, std::ios::binary);
        stream.write(bytes, length);
        check(static_cast<bool>(stream));
    };
    write("Z.AIP", "last\n", 5);
    write("a.aip", "first\0", 6);
    write("other.fsm", "skip", 4);

    const auto path = directory.string();
    const auto crc = dk::CRC32_dir(path.c_str(), "*.aip");
    const auto continued = dk::CRC32_dir_cont(0x12345678U, path.c_str(), "*.aip");
    const auto unmatched = dk::CRC32_dir(path.c_str(), "*.h");
    std::filesystem::remove_all(directory);
    // Stock raw CRC over the matching files in lowercase filename order.
    check(crc == 0xEB3424F1U);
    check(continued == 0x00F84D68U);
    check(unmatched == 0);
}

void network_checksums(const std::filesystem::path& scratch) {
    using namespace dk;
    namespace fs = std::filesystem;
    using Checksums = std::array<std::uint32_t, 33>;
    constexpr int host_slot = 2, client_slot = 3;
    constexpr anet::PlayerId host = 0x1234, client = 0x4321;
    constexpr auto packet_size = 2 + sizeof(Checksums);
    static_assert(packet_size == 0x86);


    const auto fixture = scratch / "net-crc";
    const auto definitions = fixture / "base";
    const auto expansion = fixture / "expansion";
    const auto ai = fixture / "ai";
    const auto scenario = fixture / "scenario";
    const auto set_directory = [](char* destination, const fs::path& directory) {
        const auto path = directory.string();
        // The generator uses a 256-byte buffer for <directory>\<definition filename>.
        check(path.size() + sizeof("\\animate.txt") < 256);
        std::memcpy(destination, path.c_str(), path.size() + 1);
        check(fs::create_directories(directory));
    };
    auto& tactics = dk::tactics_save_state;
    set_directory(tactics.original_definitions, definitions);
    set_directory(tactics.expansion_definitions, expansion);
    set_directory(tactics.ai_directory, ai);
    set_directory(dk::scenario_paths.directory, scenario);
    // Keep the stock, empty pack class: the pinned pack CRC loop does not
    // advance a nonempty list.
    dk::tactics_pack_classes[4] = 0;

    const auto write = [](const fs::path& file, char section, char index) {
        const char bytes[]{section, index, '\0', '\r', '\n'};
        std::ofstream stream(file, std::ios::binary);
        stream.write(bytes, sizeof(bytes));
        check(static_cast<bool>(stream));
    };
    struct Definition {
        char* destination;
        const char* stock_name;
    };
    using namespace dk::original_data;
    const Definition files[]{
        {tactics.animation_file, str_005D6944}, {tactics.building_file, str_005D6950}, {tactics.damage_file, str_005D695C},
        {tactics.general_file, str_005D69A4}, {tactics.overlays_file, str_005D6974}, {tactics.overlay_effects_file, str_005D6980},
        {tactics.effects_file, str_005D6968}, {tactics.units_file, str_005D698C}, {tactics.weapons_file, str_005D6998},
    };
    char index = 1;
    for (const auto& file : files) {
        const auto* name = file.stock_name;
        check(*name != '\0' && std::strlen(name) <= 11);
        std::memcpy(file.destination, name, std::strlen(name) + 1);
        write(definitions / name, 'B', index);
        write(expansion / name, 'E', index++);
    }
    index = 1;
    for (const auto* name : {"default.h", "default.fsm", "default.aip"}) write(ai / name, 'A', index++);
    index = 1;
    for (const auto* name : {"map.h", "map.fsm", "map.aip", "map.end", "map.map",
                             "map.scn", "map.mm", "map.brf", "map.txt", "map.add"})
        write(scenario / name, 'S', index++);

    // Pinned 0058DE80 overwrites fields 0-8 with expansion definitions and
    // leaves 9-17 zero. Values use the pinned forward CRC (poly 04C11DB7):
    // files start at zero; the build string uses an all-ones seed and complement.
    constexpr Checksums expected{
        0x81A10816U, 0xE1D6BA78U, 0x3DBB20CFU, 0x2139DEA4U, 0xFD544413U,
        0x9D23F67DU, 0x414E6CCAU, 0xA4260AABU, 0x784B901CU,
        0, 0, 0, 0, 0, 0, 0, 0, 0,
        0xA1558B95U, 0xC12239FBU, 0x1D4FA34CU,
        0xB09D4A83U, 0xD0EAF8EDU, 0x0C87625AU, 0x10059C31U, 0xCC680686U,
        0xAC1FB4E8U, 0x70722E5FU, 0x951A483EU, 0x4977D289U, 0x290060E7U,
        0, 0xC783996CU,
    };
    check(NET_SLOT_init() == 1);
    net_console_is_host() = 1;
    NET_SLOT_console_set_slot(host_slot);
    NET_SLOT_set_type(host_slot, 1);
    NET_SLOT_set_ID(host_slot, host);
    NET_SLOT_set_type(client_slot, 1);
    NET_SLOT_set_ID(client_slot, client);
    auto& received = dk::network_crc_received;
    const auto& checksums = dk::network_player_checksums;
    received[host_slot] = received[client_slot] = 0;
    check(NET_CRC_generate() == 1 && received[host_slot] == 1 && received[client_slot] == 0);
    for (std::size_t field = 0; field < expected.size(); ++field) {
        if (checksums[host_slot][field] != expected[field]) {
            std::fprintf(stderr, "CRC field %zu: got %08X, expected %08X\n", field,
                         static_cast<unsigned>(checksums[host_slot][field]), static_cast<unsigned>(expected[field]));
            check(false);
        }
    }

    // The production serializer fills the send buffer even when no transport is available.
    auto& packet = dk::network_outgoing;
    const auto generate_client = [&] {
        std::memset(packet, 0xFF, sizeof(packet));
        net_console_is_host() = 0;
        net_console_player_id() = client;
        ::dk::net_host_id = host;
        NET_SLOT_console_set_slot(client_slot);
        check(NET_CRC_generate() == 0 && packet[0] == 0x43 && packet[1] == 0x41);
        check(packet[packet_size] == 0);
        net_console_is_host() = 1;
        net_console_player_id() = host;
        NET_SLOT_console_set_slot(host_slot);
        NET_handler_crc(client, packet + 2);
    };
    generate_client();
    for (std::size_t field = 0; field < expected.size(); ++field)
        for (std::size_t byte = 0; byte < 4; ++byte)
            check(packet[2 + 4 * field + byte] == static_cast<std::uint8_t>(expected[field] >> (8 * byte)));
    check(received[client_slot] == 1 && checksums[client_slot] == expected);
    check(NET_CRC_diff_slot(client_slot) == 0 && NET_CRC_diff_default() == 0);

    write(scenario / "map.scn", 'X', 6);
    generate_client();
    check(NET_CRC_diff_slot(client_slot) == 1 && NET_CRC_diff_default() == 0);
    write(ai / "default.aip", 'X', 3);
    generate_client();
    check(NET_CRC_diff_default() == 1);

    fs::remove_all(fixture);
}

void transfers(const std::filesystem::path& scratch) {
    const auto pack = &dk::NET_TRANS_pack;
    const auto unpack = &dk::NET_TRANS_unpack;
    const auto source = scratch / "source";
    const auto destination = scratch / "destination";
    std::filesystem::create_directories(source);
    std::filesystem::create_directories(destination);
    constexpr char file[] = "transfer.dat";
    constexpr char files[] = "transfer.dat\0";
    std::array<std::uint8_t, 1024> fixture{};
    for (std::size_t i = 0; i < fixture.size(); ++i) {
        fixture[i] = static_cast<std::uint8_t>((i * 13) % 97);
    }
    {
        std::ofstream stream(source / file, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(fixture.data()), static_cast<std::streamsize>(fixture.size()));
        check(static_cast<bool>(stream));
    }
    std::array<std::uint8_t, 2048> packet{};
    std::uint32_t length = 7;
    check(pack(source.string().c_str(), files, packet.data(), &length) == 0);
    length = static_cast<std::uint32_t>(packet.size());
    check(pack(source.string().c_str(), files, packet.data(), &length) == 1);
    struct Header {
        std::uint32_t count;
        std::uint32_t bytes;
        char name[0x104];
        std::uint32_t uncompressed;
        std::uint32_t compressed;
    };
    static_assert(sizeof(Header) == 8 + 0x10C);
    Header header{};
    std::memcpy(&header, packet.data(), sizeof(header));
    check(header.count == 1 && header.bytes + 8 == length);
    check(std::strcmp(header.name, file) == 0 && header.uncompressed == fixture.size());
    check(header.compressed > 2 && header.compressed + sizeof(header) == length);
    // Captured by executing only the pinned compress entry 00595E80 in x86
    // emulation with its allocator imports supplied by the fixture.
    constexpr char pinned_deflate[] =
        "789c63e095523771f48b661751d4b3f60865e493d63075f28fe11055d2b7f10c63"
        "e297d134730e88e5145336b0f50a671690d53277098ce3125731b4f38e601194d3"
        "b6700d8ae7965035b2f789641592d7b1740b4ee091543376f08d621356d0b5720f"
        "6118b560d482510b06ab05000bbbbfa6";
    constexpr char hex[] = "0123456789abcdef";
    check(header.compressed * 2 == sizeof(pinned_deflate) - 1);
    for (std::size_t i = 0; i < header.compressed; ++i) {
        const auto byte = packet[sizeof(header) + i];
        check(hex[byte >> 4] == pinned_deflate[i * 2] &&
              hex[byte & 0xF] == pinned_deflate[i * 2 + 1]);
    }
    check(unpack(destination.string().c_str(), packet.data()) == 1);
    std::array<std::uint8_t, fixture.size()> out{};
    {
        std::ifstream stream(destination / file, std::ios::binary);
        const auto size = static_cast<std::streamsize>(out.size());
        stream.read(reinterpret_cast<char*>(out.data()), size);
        check(stream.gcount() == size && stream.peek() == std::char_traits<char>::eof());
    }
    check(fixture == out);
    std::filesystem::remove(source / file);
    std::filesystem::remove(destination / file);
    std::filesystem::remove(source);
    std::filesystem::remove(destination);
}

void transfer_required_new_directory(const std::filesystem::path& scratch) {
    using namespace dk;
    namespace fs = std::filesystem;
    const auto fixture = scratch / "required-transfer";
    const auto source = fixture / "source";
    const auto destination = fixture / "new" / "destination";
    check(fs::create_directories(source));
    constexpr char filename[] = "map.dat";
    constexpr char file_list[] = "map.dat\0";
    constexpr char contents[] = "required map data";
    {
        std::ofstream file(source / filename, std::ios::binary);
        file.write(contents, sizeof(contents));
        check(static_cast<bool>(file));
    }

    NET_TRANS_reset();
    NET_TRANS_status_set_required();
    check(NET_TRANS_take_required() && !NET_TRANS_take_required());
    check(!fs::exists(destination));
    check(NET_TRANS_set_recv_dir(destination.string().c_str()));
    std::array<std::uint8_t, 1024> packet{};
    auto length = static_cast<std::uint32_t>(packet.size());
    check(NET_TRANS_pack(source.string().c_str(), file_list, packet.data(), &length));
    const auto old_role = net_console_is_host();
    net_console_is_host() = 0;
    const AnetPlayerData truncated{length - 1, 1, 0, packet.data()};
    check(!NET_TRANS_recv_complete(1, &truncated) && !NET_TRANS_take_received() && !fs::exists(destination));
    const AnetPlayerData received{length, 1, 0, packet.data()};
    check(NET_TRANS_recv_complete(1, &received) && NET_TRANS_take_received() && !NET_TRANS_take_received());
    net_console_is_host() = old_role;
    {
        std::ifstream file(destination / filename, std::ios::binary);
        std::array<char, sizeof(contents)> unpacked{};
        file.read(unpacked.data(), unpacked.size());
        check(file.gcount() == static_cast<std::streamsize>(unpacked.size()) &&
              file.peek() == std::char_traits<char>::eof());
        check(std::memcmp(unpacked.data(), contents, sizeof(contents)) == 0);
    }
    NET_TRANS_reset();
    fs::remove_all(fixture);
}

void lobby_icons(const std::filesystem::path& runtime) {
    using namespace dk;
    using namespace dk::mm_instant;
    using namespace dk::mm_instant::anet_page;


    const auto directory = (runtime / "dark/graphics/INTFACE/MULTMENU").string() + '\\';
    DesktopBitmapList cache{};
    cache.directory = directory.c_str();
    auto* list = reinterpret_cast<BitmapList*>(&cache);
    active_desktop_bitmaps = list;

    PlayerRow player_row{};
    GameRow game_row{};
    RoomRow room_row{};
    std::byte session[0x5F]{};
    auto* descriptor = reinterpret_cast<NET_SESSION_DESC*>(session);
    NET_PLAYER player{};
    ConstructAnetPlayer(&player_row, nullptr, nullptr, &player);
    ConstructAnetGame(&game_row, nullptr, nullptr, descriptor);
    ConstructAnetRoom(&room_row, nullptr, nullptr, descriptor);
    InitAnetPlayer(&player_row, nullptr);
    InitAnetGame(&game_row, nullptr);
    InitAnetRoom(&room_row, nullptr);

    const auto expect = [](Bitmap* bitmap, const char* filename, int width, int height, LayerRect source) {
        check(std::strcmp(bitmap->filename.data, filename) == 0);
        check(bitmap->pixels && bitmap->pixels->pixels);
        check(bitmap->pixels->width == width && bitmap->pixels->height == height);
        const auto& rect = bitmap->rect.coordinates;
        check(rect.x == source.x && rect.y == source.y && rect.width == source.width && rect.height == source.height);
        check(rect.x >= 0 && rect.y >= 0 && rect.width > 0 && rect.height > 0 &&
              rect.x + rect.width <= width && rect.y + rect.height <= height);
        DestroyBitmap(bitmap, nullptr);
    };
    expect(&player_row.icons[0], "crown.bmp", 16, 16, {0, 0, 16, 16});
    expect(&player_row.icons[1], "icignore.bmp", 14, 14, {0, 0, 14, 14});
    expect(&player_row.icons[2], "ping.bmp", 32, 16, {0, 0, 16, 16});
    expect(&player_row.icons[3], "ping.bmp", 32, 16, {17, 5, 5, 5});
    expect(&player_row.icons[4], "ping.bmp", 32, 16, {22, 5, 5, 5});
    expect(&player_row.icons[5], "ping.bmp", 32, 16, {27, 5, 5, 5});
    expect(&game_row.icons[0], "padlock.bmp", 16, 16, {0, 0, 16, 16});
    expect(&game_row.icons[1], "icinprog.bmp", 14, 14, {0, 0, 14, 14});
    expect(&game_row.icons[2], "icexp.bmp", 14, 14, {0, 0, 14, 14});
    expect(&game_row.icons[3], "icmiss.bmp", 14, 14, {0, 0, 14, 14});
    expect(&room_row.lock, "padlock.bmp", 16, 16, {0, 0, 16, 16});

    String filename{};
    ConstructString(&filename, nullptr, "icignore.bmp");
    constexpr LayerRect invalid[]{
        {0, 0, 16, 14}, {0, 0, 14, 16}, {(std::numeric_limits<int>::max)(), 0, 2, 14},
        {0, (std::numeric_limits<int>::max)(), 14, 2}, {0, 0, -1, 14}, {0, 0, 14, -1},
    };
    for (const auto source : invalid) {
        Bitmap bitmap{};
        const auto rect = MakeNativeRect(source);
        ConstructBitmap(&bitmap, nullptr, &filename, &rect, 0);
        InitializeBitmap(&bitmap, nullptr);
        check(bitmap.pixels == nullptr);
        DestroyBitmap(&bitmap, nullptr);
    }
    DestroyString(&filename);
    active_desktop_bitmaps = nullptr;
    DestroyBitmapList(list, nullptr);
}

void multiplayer_menu_covers_and_layout(const std::filesystem::path& runtime) {
    using namespace dk;
    using namespace dk::mm_instant;

    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", "1"));
    const auto saved_identity = network_identity;
    std::memcpy(network_identity.server_name, "127.0.0.1:4563", sizeof("127.0.0.1:4563"));
    for (const int topology : {0, 1, 4}) {
        check(NET_init(topology) == 1 && net_anet_context());
        check(NET_done() == 1 && !net_anet_context());
    }
    check(NET_init(2) == 0 && NET_init(3) == 0 && !net_anet_context());
    network_identity = saved_identity;
    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", nullptr));

    const auto assets = runtime / "dark/graphics/INTFACE/MULTMENU";
    const auto directory = assets.string() + '\\';
    const auto data_directory = (runtime / "dark").string();
    check(data_directory.size() < sizeof(tactics_save_state.data_directory));
    const auto saved_paths = tactics_save_state;
    std::memcpy(tactics_save_state.data_directory, data_directory.c_str(), data_directory.size() + 1);
    auto* saved_desktop = active_native_desktop;
    auto* saved_list = active_desktop_bitmaps;
    auto* saved_assets = desktop_assets;
    auto* saved_page = lobby_main_page;
    auto* saved_lan_page = lan_setup_page;
    const auto saved_fonts = std::to_array(active_menu.fonts);
    const int saved_latin = g_latin_fonts;

    Desktop desktop{};
    desktop.bitmaps.directory = directory.c_str();
    active_native_desktop = &desktop;
    active_desktop_bitmaps = reinterpret_cast<BitmapList*>(&desktop.bitmaps);
    desktop_assets = directory.c_str();
    std::memset(tactics_save_state.interface_directory, 0, sizeof(tactics_save_state.interface_directory));
    g_latin_fonts = 1;
    constexpr const char* font_files[]{
        "f16blue.pcx", "f14blue.pcx", "f14blueo.pcx", "f14blueg.pcx", "f12gold.pcx", "f12team.pcx",
        "f12bluen.pcx", "f12blueo.pcx", "f12blueg.pcx", "f12redn.pcx", "f12redo.pcx", "f12redg.pcx",
    };
    std::array<InterfaceFont, std::size(font_files)> fonts{};
    for (std::size_t i = 0; i < fonts.size(); ++i) {
        fonts[i] = {palette_remaps, 0, static_cast<int>(i)};
        check(Font_Open((assets / font_files[i]).string().c_str(), fonts[i].index));
        active_menu.fonts[i] = &fonts[i];
    }

    Layer root{};
    ConstructBackdrop(&root, "Multiplayer fixture");
    MainPageInit(&root);
    check(root.child && root.child == lobby_main_page);
    const auto* rendered = reinterpret_cast<const BitmapLayer*>(lobby_main_page)->bitmap.pixels;
    check(rendered && rendered->pixels && rendered->width == 640 && rendered->height == 480);
    check(LoadBitmapListEntry(active_desktop_bitmaps, nullptr, "MM_MAIN.BMP") == rendered);
    std::uint8_t* original{};
    int width{}, height{}, depth{};
    check(BMP_Read((assets / "MM_MAIN.BMP").string().c_str(), &original, nullptr,
                   &width, &height, &depth) == 0 && original && width == 640 && height == 480 && depth == 8);
    bool top_changed = false;
    bool bottom_changed = false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto offset = y * width + x;
            if (rendered->pixels[offset] == original[offset]) continue;
            check(x >= 204 && x <= 435 && ((y >= 58 && y <= 123) || (y >= 338 && y <= 377)));
            if (x >= 210 && x <= 427 && y >= 86 && y <= 115) top_changed = true;
            if (x >= 210 && x <= 428 && y >= 342 && y <= 371) bottom_changed = true;
        }
    }
    check(top_changed && bottom_changed);

    TILE_BITMAP fallback{original, 0, width, height};
    const auto missing = (runtime / "nonexistent-shell-root").string();
    check(missing.size() < sizeof(tactics_save_state.data_directory));
    std::memcpy(tactics_save_state.data_directory, missing.c_str(), missing.size() + 1);
    check(!ApplyMultiplayerMainMenuCovers(&fallback));
    void* original_allocation = original;
    dk_free(&original_allocation);

    const auto child = [](const Layer* parent, const char* name) {
        for (auto* layer = parent->child; layer; layer = layer->next)
            if (std::strcmp(layer->name.data, name) == 0) return layer;
        check(false);
        return static_cast<Layer*>(nullptr);
    };
    const auto rect_is = [](const LayerRect& actual, LayerRect expected) {
        return actual.x == expected.x && actual.y == expected.y &&
            actual.width == expected.width && actual.height == expected.height;
    };
    const auto* name_label = reinterpret_cast<const StaticLabel*>(child(lobby_main_page, "MainPlayerNameStatic"));
    check(rect_is(name_label->base.rect.coordinates, {226, 118, 188, 16}));
    check(std::strcmp(name_label->text.data, "Player Name:") == 0 && name_label->font == &fonts[1]);
    const auto* name_edit = reinterpret_cast<const Edit*>(child(lobby_main_page, "MainPlayerName"));
    check(rect_is(name_edit->rect.coordinates, {226, 137, 188, 24}));
    check(name_edit->font == &fonts[4] && name_edit->capacity == 15 && name_edit->inset.x == 5 && name_edit->inset.y == 6);
    check(rect_is(child(lobby_main_page, "MainVersionExpansion")->rect.coordinates, {500, 460, 140, 20}));
    check(rect_is(child(lobby_main_page, "MainTitle")->rect.coordinates, {160, 0, 320, 20}));

    const auto button = [&](const char* name, const char* title, LayerEvent callback, int y) {
        const auto* control = reinterpret_cast<const TIButton*>(child(lobby_main_page, name));
        const LayerRect rect{226, y, 188, 30};
        check(rect_is(control->rect.coordinates, rect) && control->event == callback);
        check(std::strcmp(control->title.data, title) == 0);
        for (const auto* font : {control->normal_font, control->focus_font, control->active_font})
            check(Font_Width(title, font->index) > 0 && Font_Width(title, font->index) <= rect.width);
        for (const auto& bitmap : control->bitmaps)
            check(std::strcmp(bitmap.filename.data, "MM_MAIN.BMP") == 0 && rect_is(bitmap.rect.coordinates, rect));
    };
    button("MainActiveNet", "INTERNET", MainPageActiveNet, 186);
    button("MainLanDiscovery", "LOCAL NETWORK DISCOVERY", MainPageLanDiscovery, 238);
    button("MainInternet", "MANUAL IP", MainPageInternet, 290);
    const auto* footer = reinterpret_cast<const TIButton*>(child(lobby_main_page, "Main"));
    check(rect_is(footer->rect.coordinates, {266, 410, 110, 32}) &&
          footer->event == MainPageReturn && std::strcmp(footer->title.data, "MAIN MENU") == 0);
    unsigned controls = 0;
    for (auto* layer = lobby_main_page->child; layer; layer = layer->next)
        ++controls;
    check(controls == 8);
    auto* localization = MLString_Open((runtime / "dark/local/MLSTRING.CFG").string().c_str(), 0, 0);
    check(localization);
    check(std::strcmp(MLString_KeyLookupPtrDef("IpxTitleStaticTitle", 0, ""),
                      "Local Area Network (IPX)") == 0);
    InitLanPage(&root);
    const auto& browser_bitmap = reinterpret_cast<const BitmapLayer*>(lan_setup_page)->bitmap;
    check(std::strcmp(browser_bitmap.filename.data, "MM_LAN.BMP") == 0);
    const auto* browser_title = reinterpret_cast<const StaticLabel*>(child(lan_setup_page, "LanDiscoveryTitle"));
    check(std::strcmp(browser_title->text.data, "Local Network Discovery") == 0);
    check(rect_is(browser_title->base.rect.coordinates, {160, 0, 320, 20}));
    MLString_Close(localization);

    static_assert(offsetof(LanSessionRow, owner) == offsetof(ScrollItem, owner));
    static_assert(offsetof(LanSessionRow, font) >= sizeof(ScrollItem));
    auto* games = child(lan_setup_page, original_data::str_0060BAF8);
    NET_SESSION_DESC session{};
    LanSessionRow row{};
    ConstructLanRow(&row, nullptr, &fonts[4], &session);
    auto* item = reinterpret_cast<ScrollItem*>(&row);
    ScrollBoxAddItem(games, nullptr, item);
    auto& rows = reinterpret_cast<ScrollBox*>(games)->items;
    check(rows.first == item);
    check(row.owner == games && row.font == &fonts[4]);
    ScrollBoxUnlinkItem(games, nullptr, item);

    static unsigned refreshes;
    std::array<std::uintptr_t, 0x94 / 4 + 1> desktop_methods{};
    desktop_methods[0x78 / 4] = reinterpret_cast<std::uintptr_t>(
        +[](void*, void*, const NativeRect*) { ++refreshes; });
    desktop.table = desktop_methods.data();
    auto* saved_menu_desktop = active_menu.desktop;
    active_menu.desktop = &desktop;
    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", "1"));
    check(LanStart() && desktop.poll == LanPoll);
    const auto poll = [&](unsigned expected_refreshes, int expected_rows) {
        refreshes = 0;
        games->flags &= ~0x200U;
        LanPoll(nullptr);
        check(rows.count == expected_rows);
        check(refreshes == expected_refreshes);
        check(bool(games->flags & 0x200U) == (expected_refreshes != 0));
    };
    const auto discover = [&] {
        check(NET_SESSION_cb_session_list(&session, nullptr, 0, nullptr));
    };
    poll(0, 0);
    session.id = 1;
    discover();
    session.id = 2;
    discover();
    poll(1, 2);
    poll(0, 2);
    session.user_flags = 1;
    discover();
    poll(1, 2);
    session.user_flags = 5; // Add-on bit does not affect the displayed status.
    discover();
    poll(0, 2);
    LIST_destroy(&net_discovered_sessions());
    poll(1, 0); // Remove both adjacent stale rows.
    poll(0, 0);
    check(LanFinish() && !desktop.poll);
    check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", nullptr));

    std::memcpy(tactics_save_state.data_directory, data_directory.c_str(), data_directory.size() + 1);
    localization = MLString_Open((runtime / "dark/local/MLSTRING.CFG").string().c_str(), 0, 0);
    check(localization);
    const auto saved_chat = chat_lobby;
    const auto saved_background = lobby_background_asset;
    const auto saved_action = g_instant_action;
    auto* saved_backdrop = active_menu.backdrop;
    active_menu.backdrop = &root;
    String message{}, credits{}, game_name{};
    lobby_chat_input = &message;
    lobby_credit_text = &credits;
    lobby_session_name = &game_name;
    desktop_methods[0x90 / 4] = reinterpret_cast<std::uintptr_t>(DesktopSetTacticsKeyHandler);
    desktop_methods[0x94 / 4] = reinterpret_cast<std::uintptr_t>(DesktopGetTacticsKeyHandler);
    desktop_methods[0x74 / 4] = reinterpret_cast<std::uintptr_t>(
        +[](Desktop*, void*, Layer*) {});
    desktop_methods[0x48 / 4] = reinterpret_cast<std::uintptr_t>(
        +[](Desktop*, void*, Layer*) {});
    desktop_methods[0x3C / 4] = reinterpret_cast<std::uintptr_t>(
        +[](Desktop*, void*, Layer* popup, int) {
            for (auto* layer = popup->child; layer; layer = layer->next) {
                if (std::strcmp(layer->name.data, "Visiting Player has not selected a team") == 0) {
                    check(std::strcmp(reinterpret_cast<StaticLabel*>(layer)->text.data, layer->name.data) == 0);
                    return 0;
                }
            }
            check(false);
            return 0;
        });
    desktop_methods[0x44 / 4] = reinterpret_cast<std::uintptr_t>(
        +[](Desktop* d, void*, Layer* popup, int) { check(DesktopFreeTreeNode(d, nullptr, popup)); });

    for (const int solo : {0, 1}) {
        g_instant_action = solo;
        lobby_background_asset = solo ? original_data::str_0060261C : original_data::str_00602628;
        auto* page = ConstructBitmapLayer(AllocateObject(sizeof(BitmapLayer)), "Lobby fixture",
            lobby_background_asset, {0, 0, 640, 480}, {0, 0, 0, 0});
        DesktopAddLayer(&desktop, nullptr, page, &root);
        PopulateChatPageControls(page);
        const auto* title = reinterpret_cast<const StaticLabel*>(
            child(page, solo ? "ChatStaticTitleIA" : "ChatStaticTitle"));
        check(std::strcmp(title->text.data, solo ? "Instant Action Setup" : "Multi-Player Setup") == 0);
        const auto check_chat_button = [&](const char* name, const char* text, LayerEvent event,
                                           LayerRect bounds, const char* art = "BUTTON.BMP") {
            auto* control = reinterpret_cast<TIButton*>(child(page, name));
            LoadTIButtonLanguage(control, nullptr);
            check(std::strcmp(control->title.data, text) == 0);
            check(control->event == event && rect_is(control->rect.coordinates, bounds));
            constexpr int sprite_x[]{0, 110, 220, 220};
            for (std::size_t i = 0; i < std::size(sprite_x); ++i) {
                const auto& bitmap = control->bitmaps[i];
                check(std::strcmp(bitmap.filename.data, art) == 0 &&
                      rect_is(bitmap.rect.coordinates, {sprite_x[i], 0, 110, 32}));
            }
            return control;
        };
        auto* main_button = check_chat_button("ChatMain", "Main Menu", CancelInstantAction,
                                              {solo ? 27 : 140, 414, 110, 32});
        check_chat_button(original_data::str_00602B90, "LAUNCH", PlayInstantAction,
                          {266, 410, 110, 32}, "LAUNCH.BMP");
        if (!solo) {
            auto* back_button = check_chat_button("ChatBack", "Previous Menu", ChatBack, {27, 414, 110, 32});
            check_chat_button("ChatKick", "Kick Player", ChatKickSelected, {506, 414, 110, 32});
            constexpr int guest = 3;
            NET_SESSION_init();
            NET_SLOT_init();
            net_console_is_host() = 0;
            NET_SLOT_console_set_slot(guest);
            auto* player = static_cast<NET_PLAYER*>(dk_malloc(sizeof(NET_PLAYER)));
            *player = {};
            player->id = 42;
            std::memcpy(player->name, "Visiting Player", sizeof("Visiting Player"));
            LIST_append(&net_session_players(), player);
            NET_SLOT_set_human(guest);
            // This UI fixture has no ANet context. Skip ping until identity is assigned.
            NET_SLOT_player_get_info(guest)->id = 0xFA01;
            auto* control = lobby_chat_controls[guest];
            control->team = 4;
            DropDownSetSelectedIndex(control->team_menu, nullptr, 4);
            RefreshLocalChatSlots();
            const auto* team = reinterpret_cast<const DropDown*>(control->team_menu);
            check(NET_SLOT_get_team(guest) == 0 && control->team == 0);
            check(team->selected && reinterpret_cast<const ScrollDropText*>(team->selected)->selection == 0);
            check(std::strcmp(reinterpret_cast<const ScrollDropText*>(team->selected)->text.text.data, "No Team") == 0);
            NET_SLOT_player_get_info(guest)->id = player->id;
            ReportChatPlayMissingTeam(guest);
            NET_SESSION_done();
            const auto saved_video_state = g_video_state;
            const auto saved_ended = g_chat_ended;
            const auto saved_resume = g_resume_network_session;
            const auto root_flags = root.flags;
            root.flags &= ~0x2000U; // Exercise visibility without drawing into a live backbuffer.
            g_resume_network_session = 0;
            chat_lobby.page = page;
            check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", "1"));
            const auto enter_chat = [&] {
                check(NET_init(1) && net_anet_context());
                g_chat_ended = 0;
                g_video_state = 7;
                desktop.result = 9;
                desktop.flags |= 1U;
                desktop.poll = ChatLifecyclePoll;
                lan_setup_page->flags &= ~0x2000U;
                page->flags |= 0x2000U;
                chat_lobby.return_page = lan_setup_page;
            };
            enter_chat();
            back_button->event(nullptr, 0x12, nullptr);
            check(g_chat_ended && !(page->flags & 0x2000U) && (lan_setup_page->flags & 0x2000U));
            check(g_video_state == 7 && desktop.result == 9 && (desktop.flags & 1U));
            check(!chat_lobby.return_page && desktop.poll == LanPoll && net_anet_context());
            check(LanFinish());

            enter_chat();
            main_button->event(nullptr, 0x12, nullptr);
            check(g_chat_ended && !(page->flags & 0x2000U) && !(lan_setup_page->flags & 0x2000U));
            check(g_video_state == 0 && desktop.result == 0 && !(desktop.flags & 1U));
            check(!desktop.poll && !net_anet_context());
            check(SetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", nullptr));
            root.flags = root_flags;
            g_resume_network_session = saved_resume;
            g_chat_ended = saved_ended;
            g_video_state = saved_video_state;
        } else {
            for (auto* layer = page->child; layer; layer = layer->next)
                check(std::strcmp(layer->name.data, "ChatBack") != 0);
        }
        check(DesktopFreeTreeNode(&desktop, nullptr, page));
        for (auto*& slot : lobby_chat_controls) {
            dk::mm_instant::DeleteObject(slot);
            slot = nullptr;
        }
    }
    // Exercise the real popup/page transition on an endpoint that cannot be
    // dialed. The transport fixture above covers the unanswered UDP timeout.
    const auto saved_transport_pages = transport_pages;
    auto* const saved_internet_text = internet_message_text;
    const auto active_net_identity = network_identity;
    String internet_text{};
    internet_message_text = &internet_text;
    CompleteActivNetPageInit(&root);
    InitActivNetServerPage(&root);
    static int connection_errors;
    connection_errors = 0;
    desktop_methods[0x3C / 4] = reinterpret_cast<std::uintptr_t>(
        +[](Desktop*, void*, Layer*, int) { ++connection_errors; return 0; });
    std::strcpy(network_identity.server_name, "127.0.0.1:0");
    check(anet_page::MM_anet_start(0) == 2 && connection_errors == 1 &&
          !NET_SESSION_connected() && net_anet_context());
    auto* label = transport_pages.server_label;
    transport_pages.server_label = nullptr;
    check(MM_anetsvr_start() && desktop.poll == MM_anetsvr_poll);
    transport_pages.server_label = label;
    check(MM_anetsvr_start() && std::strcmp(label->text.data, network_identity.server_name) == 0);
    {
        // A 32-bit servers.dat has a 4-byte elsize, causing 64-bit dptab_table_thaw to read
        // a bogus keylen unless bounds-checked. Ensure server scan rejects it cleanly.
        const auto saved_cwd = std::filesystem::current_path();
        const auto legacy_dir = std::filesystem::temp_directory_path() / "darkreign_legacy_servers_dat";
        std::filesystem::remove_all(legacy_dir);
        std::filesystem::create_directories(legacy_dir);
        {
            std::ofstream legacy_cache(legacy_dir / "servers.dat", std::ios::binary);
            const std::uint32_t sig = 0xDE1U;
            const std::uint32_t elsize32 = 100U;
            const std::uint32_t keylen32 = 1U;
            const std::uint8_t key0 = 10U;
            const std::uint32_t vars_used = 20U;
            const std::array<std::uint8_t, 128> pad{};
            legacy_cache.write(reinterpret_cast<const char*>(&sig), sizeof(sig));
            legacy_cache.write(reinterpret_cast<const char*>(&elsize32), sizeof(elsize32));
            legacy_cache.write(reinterpret_cast<const char*>(&keylen32), sizeof(keylen32));
            legacy_cache.write(reinterpret_cast<const char*>(&key0), sizeof(key0));
            legacy_cache.write(reinterpret_cast<const char*>(&vars_used), sizeof(vars_used));
            legacy_cache.write(reinterpret_cast<const char*>(pad.data()), static_cast<std::streamsize>(pad.size()));
        }
        std::filesystem::current_path(legacy_dir);
        net_server_last_search() -= 5000U;
        MM_anetsvr_poll(nullptr);
        std::filesystem::current_path(saved_cwd);
        std::filesystem::remove_all(legacy_dir);
    }
    check(MM_anetsvr_finish() && anet_page::MM_anet_finish());
    check(!desktop.poll && !net_anet_context());
    check(DesktopFreeTreeNode(&desktop, nullptr, transport_pages.server_page));
    check(DesktopFreeTreeNode(&desktop, nullptr, transport_pages.online_page));
    DestroyString(&internet_text);
    transport_pages = saved_transport_pages;
    internet_message_text = saved_internet_text;
    network_identity = active_net_identity;
    chat_lobby = saved_chat;
    g_instant_action = saved_action;
    lobby_background_asset = saved_background;
    DestroyString(lobby_chat_input);
    DestroyString(lobby_credit_text);
    DestroyString(lobby_session_name);
    lobby_chat_input = lobby_credit_text = lobby_session_name = nullptr;
    lobby_transcript = nullptr;
    MLString_Close(localization);
    active_menu.backdrop = saved_backdrop;
    active_menu.desktop = saved_menu_desktop;

    while (root.child) check(DesktopFreeTreeNode(&desktop, nullptr, root.child));
    DestroyILayer(&root, nullptr);
    DestroyBitmapList(active_desktop_bitmaps, nullptr);
    for (const auto& font : fonts) Font_Close(font.index);
    std::ranges::copy(saved_fonts, active_menu.fonts);
    g_latin_fonts = saved_latin;
    lobby_main_page = saved_page;
    lan_setup_page = saved_lan_page;
    active_native_desktop = saved_desktop;
    active_desktop_bitmaps = saved_list;
    desktop_assets = saved_assets;
    tactics_save_state = saved_paths;
}

} // namespace

namespace dk {

void standalone_startup_stage(const char* stage) {
    std::fprintf(stderr, "%s\n", stage);
}

} // namespace dk

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--test-unhandled-exception") == 0) {
        SetErrorMode(SEM_NOGPFAULTERRORBOX);
        dk::logging_options.mask = 1;
        dk::logging_options.to_file = 1;
        std::strcpy(dk::logging_options.path, "tactics.log");
        dk::tlog_init(".");
        dk::tlog(1, "Starting crash fixture");
        dk::Debug_InstallUnhandledCrashLogger(dk::tlog_append_crash_summary);
        dk::Debug_ExceptionHandler(+[](int, char**) -> int {
            RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
            return 0;
        }, 0, nullptr);
        return 2;
    }
    if (argc != 3) {
        std::fputs("Usage: re-net-tests <scratch-directory> <runtime>\n", stderr);
        return 1;
    }
    const std::filesystem::path scratch(argv[1]);
    check(!std::filesystem::exists(scratch));
    live_anet_transport(false);
    live_anet_transport(true);
    lists();
    slots();
    rounds();
    sessions();
    directory_checksums(scratch);
    transfers(scratch);
    transfer_required_new_directory(scratch);
    network_checksums(scratch);
    activnet_failure(scratch);
    activnet_game_join_preserves_server();
    anet_crc32_32bit();
    menu_wait_cursor_sentinel(scratch);
    crash_logger(argv[0], scratch);
    std::filesystem::remove(scratch);
    lobby_icons(std::filesystem::absolute(argv[2]));
    multiplayer_menu_covers_and_layout(std::filesystem::absolute(argv[2]));
    std::puts("PASS native multiplayer, ActivLink, shipped lobby icons and menu layout fixtures");
    return 0;
}
