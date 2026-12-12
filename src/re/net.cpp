#include "net.h"

#include <bit>
#include "dk_data.h"
#include <cstdio>
#include <cstdlib>
#include <ctime>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#endif
#include "activlink_list.h"
#include "debug.h"
#include "error.h"
#include "tlog.h"

#include "crc32.h"
#include "dk_globals.h"
#include "dk_imports.h"
#include "net_round.h"
#include "net_session.h"
#include "net_slot.h"
#include "net_trans.h"
#include "packman.h"
#include "tactics.h"

#include <array>
#include <cstring>
#include <iterator>

#include "commapi.h"

namespace dk {
namespace {

using anet::PlayerId;
constexpr PlayerId kNoPlayer = 0xFA01;
constexpr int kSlots = 8;
constexpr int kReliable = 1;
constexpr std::size_t kPacketCapacity = 0x108;
constexpr const char* kSource = original_data::str_0060FC48;

struct QueuedPacket {
    QueuedPacket* next;
    PlayerId destination;
    std::uint16_t padding;
    std::uint32_t size;
    std::uint8_t data[0x106];
};

using Checksums = std::array<std::uint32_t, 33>;
using DiscStatus = PlayerMediaStatus;
using Packet = std::array<std::uint8_t, kPacketCapacity>;

using CommParameters = commInitReq_t;

inline const char*& net_log_source() noexcept { return ::dk::g_trace_file; }
inline int& net_log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& net_error_source() noexcept { return ::dk::g_error_file; }
inline int& net_error_line() noexcept { return ::dk::g_error_line; }
inline auto& net_topology() noexcept { return ::dk::g_server_topology; }
auto& message_callback() noexcept { return net_chat_message_handler; }
NetPauseCallback pause_callback_storage{};
inline auto& pause_callback() noexcept { return pause_callback_storage; }
auto& transfer_complete_callback() noexcept { return net_transfer_complete_handler; }
auto& session_lost_callback() noexcept { return net_host_change_handler; }
auto& kick_callback() noexcept { return net_kick_handler; }
AL_LIST ignored_addresses_storage{};
inline auto& ignored_addresses() noexcept { return ignored_addresses_storage; }
QueuedPacket* queue_head_storage{};
inline auto& queue_head() noexcept { return queue_head_storage; }
QueuedPacket* queue_tail_storage{};
inline auto& queue_tail() noexcept { return queue_tail_storage; }
DWORD poll_thread_id_storage{};
[[maybe_unused]] inline auto& poll_thread_id() noexcept { return poll_thread_id_storage; }
HANDLE poll_stop_event_storage{};
[[maybe_unused]] inline auto& poll_stop_event() noexcept { return poll_stop_event_storage; }
HANDLE poll_thread_handle_storage{};
[[maybe_unused]] inline auto& poll_thread_handle() noexcept { return poll_thread_handle_storage; }
HANDLE network_thread_handle_storage{};
[[maybe_unused]] inline auto& network_thread_handle() noexcept { return network_thread_handle_storage; }
int single_player_flag_storage{};
inline auto& single_player_flag() noexcept { return single_player_flag_storage; }
int togran_changed_storage{};
inline auto& togran_changed() noexcept { return togran_changed_storage; }
int handicap_changed_storage{};
inline auto& handicap_changed() noexcept { return handicap_changed_storage; }
int port_count_storage{};
inline auto& port_count() noexcept { return port_count_storage; }
anet::Port ports_storage[32]{};
inline auto& ports() noexcept { return ports_storage; }
auto& outgoing() noexcept { return network_outgoing; }
auto& player_checksums() noexcept { return network_player_checksums; }
int crc_message_stage_storage[kSlots]{};
inline auto& crc_message_stage() noexcept { return crc_message_stage_storage; }
auto& crc_received() noexcept { return network_crc_received; }
auto& disc_received() noexcept { return player_media_receipts; }
auto& player_disc_status() noexcept { return player_media_status; }
inline std::int32_t& disc_value_04() noexcept { return ::dk::g_original_authorized; }
[[maybe_unused]] inline std::int32_t& disc_value_08() noexcept { return ::dk::g_expansion_authorized; }
inline auto& default_text_directory() noexcept { return ::dk::tactics_save_state.definition_root; }


template<class... Args>
void log(int level, int line, const char* format, Args... args) {
    net_log_source() = kSource;
    net_log_line() = line;
    ::dk::tlog(level, format, args...);
}

void require(bool condition, int line, const char* detail) {
    if (!condition) {
        ::dk::Debug_Assert(line, kSource, detail);
    }
}

int check_result(anet::Result result, const char* operation, int line) {
    return NET_check_result(result, operation, kSource, line);
}

void release_packet(QueuedPacket* packet) {
    void* allocation = packet;
    ::dk::Debug_ReleaseFree(&allocation);
}

const char* driver_name(int topology) {
    switch (topology) {
    case 0:
    case 4:
        return "WINETS2.DLL";
    case 1:
        return "WUDPLAN.DLL";
    default:
        return nullptr;
    }
}

std::uint32_t clock_ms() {
    return ::timeGetTime();
}

bool slot_valid(int slot) {
    return ::dk::NET_SLOT_valid(slot) != 0;
}

int console_slot() {
    return ::dk::NET_SLOT_console_get_slot();
}

PlayerId console_id() {
    return ::dk::NET_SESSION_console_get_ID();
}

PlayerId host_id() {
    return ::dk::NET_SESSION_current_get_host_ID();
}

int id_to_slot(PlayerId id) {
    return ::dk::NET_SLOT_id2slot(id);
}

PlayerId slot_to_id(int slot) {
    return ::dk::NET_SLOT_slot2id(slot);
}

template<class T>
T read(const void* source, std::size_t offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(source) + offset, sizeof(value));
    return value;
}

template<class T>
void write(Packet& packet, std::size_t offset, const T& value) {
    std::memcpy(packet.data() + offset, &value, sizeof(value));
}

Packet packet_with_tag(std::uint16_t tag) {
    Packet packet{};
    write(packet, 0, tag);
    return packet;
}

void flush_queue() {
    while (auto* packet = queue_head()) {
        log(0x8000, 0x235, original_data::str_0060FEC8);
        const auto result = anet::dpSend(net_anet_context(), console_id(), packet->destination,
                                         kReliable, packet->data, packet->size);
        if (result == 3) {
            log(2, 0x240, original_data::str_0060FEBC);
            return;
        }
        if (result == 5) {
            log(2, 0x247, original_data::str_0060FEA0);
            return;
        }
        if (!check_result(result, original_data::str_0060FE98, 0x24C)) return;
        queue_head() = packet->next;
        release_packet(packet);
        if (!queue_head()) queue_tail() = nullptr;
    }
}

} // namespace

// 0058FD90
int NET_check_result(int result, const char* operation, const char* source, int line) {
    if (result == 5) {
        net_error_source() = source;
        net_error_line() = line;
        ::dk::_error(4, original_data::str_006109B8, operation);
    }
    if (result) log(1, 0x9A7, original_data::str_006109A0, operation, result);
    return result == 0;
}

// 0058FE00
void NET_clear_queue() {
    log(0x8000, 0x9B4, original_data::str_006109C8);
    while (auto* packet = queue_head()) {
        queue_head() = packet->next;
        release_packet(packet);
        if (!queue_head()) queue_tail() = nullptr;
    }
}

int NET_init(int topology) {
    require(topology < 6, 0x112, original_data::str_0060FC74);
    log(0x8000, 0x114, original_data::str_0060FC3C);
    if (topology == 2 || topology == 3) {
        log(1, 0x1BA, "Unsupported network topology: %d", topology);
        if (net_multiplayer_active()) NET_done();
        return 0;
    }
    if (net_multiplayer_active()) {
        log(2, 0x119, original_data::str_0060FC28);
        return 1;
    }

    net_topology() = topology;
    net_multiplayer_active() = 1;
    net_anet_context() = nullptr;
    if (queue_head() || queue_tail()) {
        log(2, 0x125, original_data::str_0060FBF8);
        NET_clear_queue();
    }

    bool created = false;
    if (topology == 0) {
        // Server browsing must work even when the configured host is offline.
        // The lobby join resolves and selects the host when it needs one.
        const auto result = anet::dpCreate(&net_anet_context(), driver_name(topology), nullptr, nullptr);
        created = result == 0;
        if (!created) log(1, 0x130, "ActiveNet transport initialization failed (ANet result %d)", result);
    } else if (topology == 1 || topology == 4) {
        CommParameters parameters{};
        parameters.reqLen = sizeof(parameters);
        parameters.portnum = (topology == 1) ? 0x52A5 : 0x11D3;
        // Two peers on the same machine cannot both bind the stock port.
        char ephemeral[2]{};
        if (GetEnvironmentVariableA("DARKREIGN_ANET_EPHEMERAL_PORT", ephemeral, sizeof(ephemeral)) == 1 &&
            ephemeral[0] == '1') {
            parameters.portnum = 0;
        }
        const auto* driver = driver_name(topology);
        log(0x8000, 0x1A0, original_data::str_0060FB4C, static_cast<int>(parameters.portnum));
        log(0x8000, 0x1A1, original_data::str_0060FBB0, driver);
        created = check_result(anet::dpCreate(&net_anet_context(), driver, &parameters, nullptr),
                               original_data::str_0060FBEC, 0x1A5);
    } else if (topology == 5) {
        created = check_result(anet::dpCreate(&net_anet_context(), nullptr, nullptr, original_data::str_0060FB40),
                               original_data::str_0060FBEC, 0x1B1);
    } else {
        log(1, 0x1BA, original_data::str_0060FB24);
    }

    if (!created) {
        net_multiplayer_active() = 0;
        return 0;
    }

    ::dk::NET_SESSION_init();
    ::dk::NET_SLOT_init();
    message_callback() = nullptr;
    transfer_complete_callback() = nullptr;
    session_lost_callback() = nullptr;
    kick_callback() = nullptr;
    pause_callback() = nullptr;
    ::dk::LIST_create(&ignored_addresses());
    return 1;
}

int NET_done() {
    log(0x8000, 0x1DB, original_data::str_0060FD08);
    if (!net_multiplayer_active()) {
        log(2, 0x1DF, original_data::str_0060FCE4);
        return 0;
    }
    ::dk::NET_SESSION_done();
    ::dk::NET_ROUND_done();
    anet::dpDestroy(net_anet_context(), 0);
    net_anet_context() = nullptr;
    if (queue_head() || queue_tail()) {
        log(2, 0x1F0, original_data::str_0060FCB8);
        NET_clear_queue();
    }
    ::dk::LIST_destroy(&ignored_addresses());
    net_multiplayer_active() = 0;
    log(0x8000, 0x1FA, original_data::str_0060FC94);
    return 1;
}

void NET_poll_thread() {
#ifdef _WIN32
    log(0x1000, 0x2F4, original_data::str_0060FF3C);
    poll_stop_event() = ::CreateEventA(nullptr, FALSE, FALSE, nullptr);
    poll_thread_handle() = ::CreateThread(
        nullptr, 0, NET_poll_thread_func, nullptr, 0, &poll_thread_id());
#endif
}

void NET_poll_dethread() {
#ifdef _WIN32
    log(0x1000, 0x304, original_data::str_0060FF68);
    ::SetEvent(poll_stop_event());
    while (static_cast<volatile DWORD&>(poll_thread_id())) {
        ::Sleep(0);
    }
    if (NET_multiplay() && net_anet_context()) {
        check_result(anet::_daoot(net_anet_context()), original_data::str_0060FF54, 0x30D);
    }
#endif
}

unsigned long WINAPI NET_poll_thread_func(void*) {
#ifdef _WIN32
    check_result(anet::_daoot(net_anet_context()), original_data::str_0060FF54, 0x8EF);
    const auto wait = &::WaitForSingleObject;
    while (wait(poll_stop_event(), 100) == WAIT_TIMEOUT) NET_poll();
    log(0x1000, 0x8F8, original_data::str_006108E0);
    static_cast<volatile DWORD&>(poll_thread_id()) = 0;
#endif
    return 1;
}

void NET_enumerate_ports(int topology) {
    require(topology < 6, 0x31A, original_data::str_0060FC74);
    const auto* driver = driver_name(topology);
    if (!driver) {
        port_count() = 0;
        return;
    }
    const auto result = anet::dpEnumPorts(driver, ports(), 32, &port_count());
    if (check_result(result, original_data::str_0060FF94, 0x31D)) {
        log(0x8000, 0x31F, original_data::str_0060FF84, port_count());
        for (int i = 0; i < port_count(); ++i) log(0x8000, 0x322, original_data::str_0060FF74, i, NET_port_name(i));
    }
}

int NET_port_exists(int index) { return port_count() > index; }

const char* NET_port_name(int index) {
    require(NET_port_exists(index) != 0, 0x336, original_data::str_0060FFA0);
    return ports()[index].name;
}

std::uint32_t NET_port_id(int index) {
    require(NET_port_exists(index) != 0, 0x341, original_data::str_0060FFA0);
    return ports()[index].id;
}

int NET_thread_finished() {
#ifdef _WIN32
    return ::WaitForSingleObject(network_thread_handle(), 0)
        == WAIT_OBJECT_0;
#else
    return 1;
#endif
}

void NET_disable_multiplayer() {
    single_player_flag() = 1;
    net_multiplayer_active() = 0;
}

int NET_multiplay() {
    return net_multiplayer_active();
}

void NET_register_message(NetMessageCallback callback) {
    message_callback() = callback;
}

void NET_register_transfer_complete(NetEventCallback callback) { transfer_complete_callback() = callback; }
void NET_register_session_lost(NetEventCallback callback) { session_lost_callback() = callback; }
void NET_register_kick(NetEventCallback callback) { kick_callback() = callback; }

void NET_register_pause(NetPauseCallback callback) {
    pause_callback() = callback;
}

int NET_send_2id(PlayerId id, const void* packet, std::uint32_t size) {
    if (id == kNoPlayer) {
        log(2, 0x752, original_data::str_00610744);
        return 0;
    }
    // The original copies into a 255-byte shared send buffer.
    if (size > sizeof(outgoing())) {
        log(1, 0x768, original_data::str_0061070C, size, 0xEF);
        return 0;
    }
    std::memset(outgoing(), 0, sizeof(outgoing()));
    std::memcpy(outgoing(), packet, size);
    const auto result = anet::dpSend(net_anet_context(), console_id(), id, kReliable, outgoing(), size);
    if (result == 5) {
        log(2, 0x762, original_data::str_0060FEA0);
        return 0;
    }
    if (result == 4) log(1, 0x768, original_data::str_0061070C, size, 0xEF);
    if (result == 3) {
        log(2, 0x770, original_data::str_006106DC);
        auto* queued = static_cast<QueuedPacket*>(
            ::dk::Debug_ReleaseMalloc(sizeof(QueuedPacket)));
        queued->destination = id;
        queued->size = size;
        // Only the transmitted prefix is used when the queued packet is retried.
        std::memcpy(queued->data, packet, size);
        queued->next = nullptr;
        if (queue_tail()) queue_tail()->next = queued;
        queue_tail() = queued;
        if (!queue_head()) queue_head() = queued;
        return 1;
    }
    return check_result(result, original_data::str_0060FE98, 0x788);
}

int NET_send_2allslots(const void* packet, std::uint32_t size) {
    for (int slot = 0; slot < kSlots; ++slot) {
        const auto id = slot_to_id(slot);
        if (id != kNoPlayer && id != console_id() && !NET_send_2id(id, packet, size)) {
            log(2, 0x7A3, original_data::str_00610764, unsigned{id});
        }
    }
    return 1;
}

int NET_send_message2slot(int slot, std::uint32_t flags, const char* message) {
    log(0x8000, 0x3AE, original_data::str_0060FFB8, slot);
    const auto id = slot_to_id(slot);
    return id == kNoPlayer ? 0 : NET_send_message2id(id, flags, message);
}

int NET_send_message2id(PlayerId id, std::uint32_t flags, const char* message) {
    log(0x8000, 0x3C2, original_data::str_0060FFF0, unsigned{id});
    auto packet = packet_with_tag(0x4843);
    write(packet, 2, flags);
    const auto size = std::strlen(message) + 7;
    if (size > 0xF4) {
        log(1, 0x3CF, original_data::str_0060FFD4);
        return 0;
    }
    std::memcpy(packet.data() + 6, message, size - 6);
    // The pinned success branch tests an unwritten stack local after sending.
    // Use the send outcome rather than reproducing an indeterminate read.
    return NET_send_2id(id, packet.data(), static_cast<std::uint32_t>(size));
}

int NET_send_message2all(std::uint32_t flags, const char* message) {
    return NET_send_message2id(0, flags, message);
}

int NET_send_pause(int pause) {
    const auto* message = pause ? original_data::str_00610020 : original_data::str_00610018;
    log(0x8000, 0x3EC, original_data::str_0061000C, message);
    auto packet = packet_with_tag(0x4843);
    const std::uint32_t flags = static_cast<std::uint32_t>(pause) < 1 ? 0x40 : 0x20;
    write(packet, 2, flags);
    const auto size = std::strlen(message) + 7;
    if (size > 0xF4) {
        log(1, 0x3F9, original_data::str_0060FFD4);
        return 0;
    }
    std::memcpy(packet.data() + 6, message, size - 6);
    return NET_send_2allslots(packet.data(), static_cast<std::uint32_t>(size)) == 0;
}

namespace {

void* find_ignored_address(AL_LIST_ITERATOR& iterator, const void* address) {
    ::dk::LIST_iterate(&iterator, &ignored_addresses());
    const auto next = &::dk::LIST_next;
    for (auto* entry = ::dk::LIST_head(&iterator); entry; entry = next(&iterator)) {
        if (std::memcmp(entry, address, 4) == 0) return entry;
    }
    return nullptr;
}

const NET_SLOT_INFO* slot_info(int slot) {
    return ::dk::NET_SLOT_player_get_info(slot);
}

void copy_session_to_packet(Packet& packet, std::size_t offset) {
    const auto* session = ::dk::NET_SESSION_current_get();
    std::memcpy(packet.data() + offset, session, 0x1C);
    for (int slot = 0; slot < kSlots; ++slot) {
        write(packet, offset + 0x1C + sizeof(NET_SLOT_INFO) * slot, *slot_info(slot));
    }
}

void apply_session(const std::uint8_t* payload) {
    ::dk::NET_SESSION_current_set(reinterpret_cast<const NET_SESSION_RULES*>(payload));
    const auto set_info = &::dk::NET_SLOT_player_set_info;
    for (int slot = 0; slot < kSlots; ++slot) {
        set_info(slot, reinterpret_cast<const NET_SLOT_INFO*>(payload + 0x1C + sizeof(NET_SLOT_INFO) * slot));
    }
}

void copy_console_info(int slot) {
    ::dk::NET_SLOT_console_set_info(slot_info(slot));
}

void receive_round(PlayerId id, std::uint32_t number, const void* payload) {
    ::dk::NET_ROUND_recv(id, number, static_cast<const NET_ROUND_PAYLOAD*>(payload));
}

DiscStatus current_disc_status() {
    const bool cd_ok = ::dk::Tactics_CDOk() == 0;
    return {cd_ok, disc_value_04(), Tactics_ExpansionEditionSelected()};
}

int wait_for_responses(const int (&received)[kSlots]) {
    const auto start = clock_ms();
    while (clock_ms() - start < 30000U) {
        NET_poll();
        bool ready = true;
        for (int slot = 0; slot < kSlots; ++slot) {
            if (slot_valid(slot) && !received[slot]) ready = false;
        }
        if (ready) return 1;
    }
    return 0;
}

} // namespace

int NET_ignore_add(const void* address) {
    AL_LIST_ITERATOR iterator;
    if (find_ignored_address(iterator, address)) return 0;
    auto* entry = ::dk::Debug_ReleaseMalloc(4);
    std::memcpy(entry, address, 4);
    ::dk::LIST_append(&ignored_addresses(), entry);
    return 1;
}

int NET_ignore_del(const void* address) {
    AL_LIST_ITERATOR iterator;
    if (!find_ignored_address(iterator, address)) return 0;
    ::dk::LIST_delete(&iterator);
    return 1;
}

int NET_ignore_test(const void* address) {
    AL_LIST_ITERATOR iterator;
    return find_ignored_address(iterator, address) != nullptr;
}

void NET_kick() {
    if (const auto callback = kick_callback()) callback();
}

void NET_disconnect_session() {
    if (const auto callback = transfer_complete_callback()) callback();
}

int NET_send_playerinfo() {
    auto packet = packet_with_tag(0x5049);
    write(packet, 2, *::dk::NET_SLOT_console_get_info());
    log(0x8000, 0x69C, original_data::str_0061068C, unsigned{host_id()}, 0x12);
    return NET_send_2id(host_id(), packet.data(), 0x12);
}

void NET_send_session() {
    auto packet = packet_with_tag(0x5349);
    copy_session_to_packet(packet, 2);
    log(0x8000, 0x6B9, original_data::str_006106B8, 0x9E);
    NET_send_2allslots(packet.data(), 0x9E);
}

void NET_send_round() {
    auto packet = packet_with_tag(0x4F52);
    const auto* outgoing_round = ::dk::NET_ROUND_get_outgoing();
    write(packet, 6, *outgoing_round);
    const auto number = ::dk::NET_ROUND_get_number();
    const auto size = read<std::uint32_t>(packet.data(), 6) + 10;
    write(packet, 2, number);
    receive_round(console_id(), number, packet.data() + 6);
    NET_send_2allslots(packet.data(), size);
}

void NET_send_launch() {
    auto packet = packet_with_tag(0x414C);
    write(packet, 2, ::dk::NET_ROUND_interval());
    copy_session_to_packet(packet, 6);
    NET_send_2allslots(packet.data(), 0xA2);
}

void NET_send_ping(PlayerId id) {
    const auto packet = packet_with_tag(0x4950);
    NET_send_2id(id, packet.data(), 2);
}

void NET_send_trans_status(std::int32_t status) {
    auto packet = packet_with_tag(0x5354);
    write(packet, 2, status);
    const auto player_slot = &::dk::NET_TRANS_status_player_slot;
    const auto player_status = &::dk::NET_TRANS_status_player;
    for (int slot = 0; slot < kSlots; ++slot) {
        // 0058F0DF tests the address of NET_SLOT_valid, so every slot is emitted.
        const NET_TRANSFER_SLOT_STATUS entry{player_slot(slot), player_status(slot)};
        write(packet, 6 + sizeof(entry) * slot, entry);
    }
    write(packet, 0x46, ::dk::NET_TRANS_status_progress());
    write(packet, 0x4A, ::dk::NET_TRANS_status_total_progress());
    NET_send_2allslots(packet.data(), 0x4E);
}

void NET_send_trans_player_resp(std::int32_t response) {
    auto packet = packet_with_tag(0x5254);
    write(packet, 2, response);
    NET_send_2id(host_id(), packet.data(), 6);
}

void NET_handler_message(PlayerId id, const void* payload) {
    const auto* message = static_cast<const char*>(payload) + 4;
    log(0x8000, 0x7B7, original_data::str_006107A0, unsigned{id}, message);
    auto* player = ::dk::NET_SESSION_player_find_byID(id);
    if (!player) {
        log(2, 0x7BC, original_data::str_00610784);
        return;
    }
    AL_LIST_ITERATOR iterator;
    if (find_ignored_address(iterator, player->address)) return;
    const auto flags = read<std::uint32_t>(payload);
    const auto name = &::dk::NET_SESSION_player_name;
    if (flags & 0x60) {
        if (const auto callback = pause_callback()) callback(name(player), flags == 0x20);
    } else if (const auto callback = message_callback()) {
        callback(flags, name(player), message);
    }
}

void NET_handler_round(PlayerId id, const void* payload) {
    receive_round(id, read<std::uint32_t>(payload), static_cast<const std::uint8_t*>(payload) + 4);
}

void NET_handler_session_info(PlayerId, const void* payload) {
    apply_session(static_cast<const std::uint8_t*>(payload));
    if (const int slot = console_slot(); slot != -1) {
        copy_console_info(console_slot());
        return;
    }
    const auto slot_id = &::dk::NET_SLOT_get_ID;
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_id(slot) != kNoPlayer && slot_id(slot) == console_id() && console_slot() != slot) {
            log(0x8000, 0x806, original_data::str_006107B8, slot, unsigned{console_id()});
            ::dk::NET_SLOT_console_set_slot(slot);
            return;
        }
    }
}

// 0058F570 is the original tail entry for NET_SESSION_current_player_set.
void NET_handler_player_info(PlayerId id, const void* payload) {
    ::dk::NET_SESSION_current_player_set(id, static_cast<const NET_SLOT_INFO*>(payload));
}

void NET_handler_launch(PlayerId, const void* payload) {
    const auto* bytes = static_cast<const std::uint8_t*>(payload);
    const auto togran = ::dk::NET_SESSION_current_get_togran();
    if (togran != static_cast<int>((read<std::uint32_t>(bytes, 4) >> 2) & 1)) togran_changed() = 1;
    const auto handicap = &::dk::NET_SLOT_get_handicap;
    for (int slot = 0; slot < kSlots; ++slot) {
        if (handicap(slot) != (bytes[0x24 + sizeof(NET_SLOT_INFO) * slot] & 0x3F)) handicap_changed() = 1;
    }
    apply_session(bytes + 4);
    copy_console_info(console_slot());
    ::dk::NET_SESSION_client_launch();
    ::dk::NET_ROUND_set_interval(read<std::uint32_t>(payload));
}

void NET_handler_crc(PlayerId id, const void* payload) {
    const int slot = id_to_slot(id);
    if (slot == -1) {
        log(1, 0x857, original_data::str_006107E0);
        return;
    }
    player_checksums()[slot] = read<Checksums>(payload);
    crc_received()[slot] = 1;
}

void NET_handler_trans_status(PlayerId, const void* payload) {
    switch (read<std::uint32_t>(payload)) {
    case 0:
        log(0x1000, 0x86E, original_data::str_00610870);
        break;
    case 1:
        log(0x1000, 0x872, original_data::str_00610854);
        ::dk::NET_TRANS_status_set_required();
        break;
    case 2:
        log(0x1000, 0x877, original_data::str_0061083C);
        ::dk::NET_TRANS_status_set_abort();
        break;
    case 3:
        log(0x1000, 0x87C, original_data::str_00610820);
        ::dk::NET_TRANS_status_set_completed();
        break;
    default:
        log(0x1000, 0x881, original_data::str_00610808);
        break;
    }
    const auto set_slot = &::dk::NET_TRANS_status_set_slot;
    for (int slot = 0; slot < kSlots; ++slot) {
        const auto entry = read<NET_TRANSFER_SLOT_STATUS>(payload, 4 + sizeof(NET_TRANSFER_SLOT_STATUS) * slot);
        set_slot(slot, entry.slot_status, entry.player_status);
    }
}

void NET_handler_disc_req(PlayerId id) {
    auto packet = packet_with_tag(0x4144);
    write(packet, 2, current_disc_status());
    NET_send_2id(id, packet.data(), 0xE);
}

void NET_handler_disc_resp(PlayerId id, const void* payload) {
    const int slot = id_to_slot(id);
    if (slot == -1) {
        log(1, 0x8B0, original_data::str_00610888);
        return;
    }
    player_disc_status()[slot] = read<DiscStatus>(payload);
    disc_received()[slot] = 1;
}

void NET_handler_initial_round_req(PlayerId id) {
    auto packet = packet_with_tag(0x4149);
    write(packet, 2, ::dk::NET_ROUND_get_number());
    NET_send_2id(id, packet.data(), 6);
}

void NET_handler_initial_round_resp(PlayerId id, const void* payload) {
    const int slot = id_to_slot(id);
    if (slot == -1) {
        log(1, 0x8DE, original_data::str_006108B4);
        return;
    }
    ::dk::NET_ROUND_note_initial_round(slot, read<std::uint32_t>(payload));
}

void NET_request_initial_round() {
    const auto packet = packet_with_tag(0x5149);
    NET_send_2allslots(packet.data(), 2);
}

void NET_CD_request() {
    std::memset(disc_received(), 0, sizeof(disc_received()));
    const int slot = console_slot();
    disc_received()[slot] = 1;
    player_disc_status()[slot] = current_disc_status();
    const auto packet = packet_with_tag(0x5144);
    NET_send_2allslots(packet.data(), 2);
}

int NET_CD_wait() {
    return wait_for_responses(disc_received());
}

int NET_CD_slot_ok(int slot) {
    require(slot >= 0 && slot < kSlots, 0x601, original_data::str_00610668);
    return player_disc_status()[slot].changed;
}

int NET_CD_slot_value_04(int slot) {
    require(slot >= 0 && slot < kSlots, 0x60C, original_data::str_00610668);
    return player_disc_status()[slot].original;
}

int NET_CD_slot_value_08(int slot) {
    require(slot >= 0 && slot < kSlots, 0x617, original_data::str_00610668);
    return player_disc_status()[slot].expansion;
}

int NET_take_togran_changed() {
    if (!togran_changed()) return 0;
    togran_changed() = 0;
    return 1;
}

int NET_take_handicap_changed() {
    if (!handicap_changed()) return 0;
    handicap_changed() = 0;
    return 1;
}

void NET_poll() {
    if (!net_multiplayer_active()) {
        log(2, 0x212, original_data::str_0060FF08);
        return;
    }
    if (!net_anet_context()) {
        log(1, 0x219, original_data::str_0060FEE4);
        return;
    }
    Packet packet{};
    while (net_multiplayer_active()) {
        PlayerId from{};
        PlayerId to{};
        std::uint32_t size;
        anet::Result result;
        int attempt = 0;
        do {
            size = 0xFF;
            result = anet::dpReceive(net_anet_context(), &from, &to, 0, packet.data(), &size);
        } while (result == 2 && ++attempt < 7);
        if (result == 2) {
            flush_queue();
            return;
        }
        if (result == 0x10) {
            log(2, 0x263, original_data::str_0060FE78);
            if (const auto callback = session_lost_callback()) callback();
            return;
        }
        if (net_topology() == 0 && result != 0) {
            log(1, 0x26C, "ActiveNet receive failed (ANet result %d)", result);
            return;
        }
        if (!check_result(result, original_data::str_0060FE6C, 0x26C)) return;

        const auto tag = read<std::uint16_t>(packet.data());
        const auto* payload = packet.data() + 2;
        switch (tag) {
        case 0x3064: // ANet's local dpOpen result; the session callback handles it.
            if (size >= 6) {
                char message[80]{};
                std::snprintf(message, sizeof(message), "ANet dpOpen result: %lu",
                    static_cast<unsigned long>(read<std::uint32_t>(payload)));
                standalone_startup_stage(message);
            }
            break;
        case 0x3164:
            ::dk::NET_SESSION_player_add(
                reinterpret_cast<const NET_SESSION_PLAYER_PACKET*>(payload));
            break;
        case 0x3264:
            ::dk::NET_SESSION_player_del(
                reinterpret_cast<const NET_SESSION_PLAYER_PACKET*>(payload));
            break;
        case 0x3764:
            break;
        case 0x3864:
            log(0x8000, 0x291, original_data::str_0060FE5C);
            ::dk::NET_TRANS_recv_complete(
                from, reinterpret_cast<const AnetPlayerData*>(payload));
            break;
        case 0x3964:
            log(0x8000, 0x296, original_data::str_0060FE4C);
            NET_disconnect_session();
            break;
        case 0x4143:
            log(0x8000, 0x2C4, original_data::str_0060FDD0);
            NET_handler_crc(from, payload);
            break;
        case 0x4144:
            log(0x8000, 0x2D8, original_data::str_0060FD78);
            NET_handler_disc_resp(from, payload);
            break;
        case 0x4149:
            log(0x8000, 0x2E2, original_data::str_0060FD4C);
            NET_handler_initial_round_resp(from, payload);
            break;
        case 0x414C:
            log(0x8000, 0x2BA, original_data::str_0060FDF0);
            NET_handler_launch(from, payload);
            break;
        case 0x4843:
            log(0x8000, 0x2A2, original_data::str_0060FE38);
            NET_handler_message(from, payload);
            break;
        case 0x4950:
            log(0x8000, 0x2B6, original_data::str_0060FDFC, unsigned{from});
            break;
        case 0x4F52:
            NET_handler_round(from, payload);
            break;
        case 0x5049:
            log(0x8000, 0x2B1, original_data::str_0060FE10);
            NET_handler_player_info(from, payload);
            break;
        case 0x5143:
            log(0x8000, 0x2BF, original_data::str_0060FDE0);
            ::dk::NET_SESSION_current_set_check_crc();
            break;
        case 0x5144:
            log(0x8000, 0x2D3, original_data::str_0060FD8C);
            NET_handler_disc_req(from);
            break;
        case 0x5149:
            log(0x8000, 0x2DD, original_data::str_0060FD64);
            NET_handler_initial_round_req(from);
            break;
        case 0x5254:
            log(0x8000, 0x2CE, original_data::str_0060FDA0);
            ::dk::NET_TRANS_handle_player_response(from, read<std::int32_t>(payload));
            break;
        case 0x5349:
            log(0x8000, 0x2AC, original_data::str_0060FE24);
            NET_handler_session_info(from, payload);
            break;
        case 0x5354:
            log(0x8000, 0x2C9, original_data::str_0060FDB8);
            NET_handler_trans_status(from, payload);
            break;
        default:
            log(2, 0x2E7, original_data::str_0060FD14, unsigned{tag}, tag & 0xF, (tag >> 8) & 0xF, size);
            break;
        }
    }
}

void NET_CRC_request() {
    // The pinned function clears the first dword at 00712F98, which is
    // shared with the ignore-list header.
    ignored_addresses().count = 0;
    std::memset(crc_received(), 0, sizeof(crc_received()));
    const auto packet = packet_with_tag(0x5143);
    NET_send_2allslots(packet.data(), 2);
}

int NET_CRC_generate() {
    log(0x1000, 0x453, original_data::str_006104C4);
    Checksums checksums{};
    const auto format = &std::sprintf;
    const auto& state = tactics_save_state;
    const char* const files[]{
        state.animation_file, state.building_file, state.damage_file, state.general_file, state.overlays_file,
        state.overlay_effects_file, state.effects_file, state.units_file, state.weapons_file,
    };
    char path[0x100];
    for (const char* directory : {state.original_definitions, state.expansion_definitions}) {
        for (std::size_t i = 0; i < std::size(files); ++i) {
            format(path, original_data::str_006104BC, directory, files[i]);
            checksums[i] = CRC32_file(path);
        }
    }
    constexpr const char* baseline_patterns[]{
        original_data::str_006104B8, original_data::str_006104B0, original_data::str_006104A8,
    };
    for (std::size_t i = 0; i < std::size(baseline_patterns); ++i) {
        checksums[18 + i] = CRC32_dir(::dk::tactics_save_state.ai_directory, baseline_patterns[i]);
    }
    const auto* scenario = scenario_paths.directory;
    const auto access = &::_access;
    if (access(scenario, 0) == 0) {
        struct ScenarioChecksum { std::size_t field; const char* pattern; };
        constexpr ScenarioChecksum fields[]{
            {21, original_data::str_006104B8}, {22, original_data::str_006104B0}, {23, original_data::str_006104A8}, {24, original_data::str_006104A0},
            {25, original_data::str_00610498}, {26, original_data::str_00610490}, {25, original_data::str_00610498}, {27, original_data::str_00610488},
            {28, original_data::str_00610480}, {29, original_data::str_00610478}, {30, original_data::str_00610470},
        };
        for (const auto& field : fields) checksums[field.field] = CRC32_dir(scenario, field.pattern);
    }
    checksums[31] = PackMan_CRC_Class(&tactics_pack_classes[4]);
    const auto* build = original_data::str_00610460;
    checksums[32] = CRC32_buff(build, static_cast<std::uint32_t>(std::strlen(build)));
    if (::dk::NET_SESSION_console_ishost()) {
        crc_received()[console_slot()] = 1;
        player_checksums()[console_slot()] = checksums;
        return 1;
    }
    auto packet = packet_with_tag(0x4143);
    write(packet, 2, checksums);
    return NET_send_2id(host_id(), packet.data(), 0x86);
}

int NET_CRC_wait() {
    return wait_for_responses(crc_received());
}

void NET_CRC_dump(const std::uint32_t* checksum_data) {
    log(0x1000, 0x424, original_data::str_00610440, default_text_directory());
    log(0x1000, 0x425, original_data::str_00610424, ::dk::tactics_save_state.ai_directory);
    log(0x1000, 0x426, original_data::str_00610408, ::dk::scenario_paths.directory);
    constexpr std::uint8_t fields[]{
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
        22, 23, 24, 25, 26, 25, 27, 28, 29, 32,
    };
    for (std::size_t i = 0; i < std::size(fields); ++i) {
        const auto field = fields[i];
        const auto* format = original_data::net_checksum_formats[i == 31 ? 0 : 30 - field].data();
        log(0x1000, 0x428 + static_cast<int>(i), format, checksum_data[field],
            player_checksums()[console_slot()][field]);
    }
}

int NET_CRC_diff() {
    bool match = true;
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_valid(slot) && slot != console_slot()) {
            const auto& remote = player_checksums()[slot];
            if (remote == player_checksums()[console_slot()]) continue;
            match = false;
            log(0x1000, 0x4D3, original_data::str_006104E8, slot);
            NET_CRC_dump(remote.data());
        }
    }
    log(0x1000, 0x4D9, original_data::str_006104D4, static_cast<int>(match));
    return !match;
}

int NET_CRC_diff_default() {
    constexpr std::uint8_t fields[]{0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 12, 13, 14, 15, 16, 17, 18, 19, 20, 31, 32};
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_valid(slot) && slot != console_slot()) {
            for (const auto field : fields) {
                if (player_checksums()[slot][field] != player_checksums()[console_slot()][field]) return 1;
            }
        }
    }
    return 0;
}

int NET_CRC_diff_slot(int slot) {
    return slot_valid(slot) && slot != console_slot() && player_checksums()[slot] != player_checksums()[console_slot()];
}

const char* NET_CRC_message(int slot) {
    if (!slot_valid(slot)) return nullptr;
    const auto& local = player_checksums()[console_slot()];
    const auto& remote = player_checksums()[slot];
    if (local == remote) return nullptr;

    struct CrcMessage { std::uint8_t field; const char* message; };
    constexpr CrcMessage messages[]{
        {0, original_data::str_00610654}, {1, original_data::str_00610640}, {2, original_data::str_0061062C}, {3, original_data::str_00610618}, {4, original_data::str_00610604},
        {5, original_data::str_006105F0}, {6, original_data::str_006105DC}, {7, original_data::str_006105C8}, {8, original_data::str_006105B4}, {18, original_data::str_006105AC},
        {19, original_data::str_006105A0}, {20, original_data::str_00610594}, {21, original_data::str_00610584}, {22, original_data::str_00610574}, {23, original_data::str_00610564},
        {24, original_data::str_00610554}, {25, original_data::str_00610544}, {26, original_data::str_00610534}, {27, original_data::str_00610524}, {28, original_data::str_00610514},
        {29, original_data::str_00610504}, {32, original_data::str_006104FC},
    };
    auto& stage = crc_message_stage()[slot];
    for (int i = 0; i < static_cast<int>(std::size(messages)); ++i) {
        const auto& entry = messages[i];
        if (stage <= i && remote[entry.field] != local[entry.field]) {
            stage = i + 1;
            return entry.message;
        }
    }
    return nullptr;
}

// 0058F940
int NET_report_scores() {
    const auto start = &::dk::NET_SLOT_get_start;
    const auto name = &::dk::NET_SLOT_get_name;
    const auto id = &::dk::NET_SLOT_get_ID;
    const auto record = [start](int slot) -> const TEAM& { return teams()[start(slot)]; };
    int ranks[kSlots]{};
    for (int slot = 0; slot < kSlots; ++slot) {
        if (!slot_valid(slot)) continue;
        int rank = 1;
        for (int other = 0; other < kSlots; ++other) {
            if (!slot_valid(other) || other == slot) continue;
            // The score tiebreak at 0058F9BC and 0058F9DA reads the same slot twice.
            if (!record(slot).won && record(other).won) ++rank;
        }
        log(0x1000, 0x95E, original_data::str_0061098C, name(slot), rank);
        ranks[slot] = rank;
    }
    if (!check_result(anet::_dax7(net_anet_context(), 0), original_data::str_0061097C, 0x965)) return 0;
    const auto report = [&id](int slot, int property, std::int32_t value, int line) {
        const auto player = id(slot);
        return check_result(anet::_dax8(net_anet_context(), player, property, value), original_data::str_00610950, line);
    };
    for (int slot = 0; slot < kSlots; ++slot) {
        if (!slot_valid(slot)) continue;
        log(4, 0x96E, original_data::str_00610970, name(slot));
        const auto& team = record(slot);
        log(4, 0x970, original_data::str_00610960, team.resources_collected[0]);
        if (!report(slot, 0x1101, team.resources_collected[0], 0x972)) return 0;
        log(4, 0x977, original_data::str_00610940, ranks[slot]);
        if (!report(slot, 0x1103, ranks[slot], 0x979)) return 0;
        const auto kills = std::bit_cast<int>(team.unit_kills);
        log(4, 0x97E, original_data::str_00610930, kills);
        if (!report(slot, 0x1104, kills, 0x980)) return 0;
        log(4, 0x985, original_data::str_00610920, kills);
        if (!report(slot, 0x1105, std::bit_cast<int>(team.unit_losses), 0x987)) return 0;
        log(4, 0x98C, original_data::str_00610910, team.won);
        if (!report(slot, 0x1106, team.won, 0x98E)) return 0;
    }
    return check_result(anet::_dax9(net_anet_context()), original_data::str_006108FC, 0x997);
}

} // namespace dk
