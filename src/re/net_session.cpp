#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#endif

#include "net_session.h"
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#endif
#include "activlink_list.h"
#include "crc32.h"
#include "cursor.h"
#include "debug.h"
#include "graph.h"
#include "mm_mouse.h"
#include "net_round.h"
#include "net_slot.h"
#include "tlog.h"

#include "dk_globals.h"
#include "dk_imports.h"
#include "igievnt.h"
#include "net.h"
#include "tactics.h"
#include "video.h"

#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <system_error>
#include <thread>

#include "commapi.h"
#include "anet.h"

namespace dk {

namespace {

constexpr std::uint16_t no_player = 0xFA01;
constexpr std::uint16_t session_type = 0x29D;
constexpr std::uint16_t server_flags = 0x18;
constexpr int session_desc_size = sizeof(NET_SESSION_DESC);

std::uint32_t discovery_short_tick_storage{};
inline auto& discovery_short_tick() noexcept { return discovery_short_tick_storage; }
inline auto& settings_changed() noexcept { return ::dk::g_session_changed; }
NET_SESSION_STATE& current_session() noexcept { return net_current_session; }
int crc_check_pending_storage{};
inline auto& crc_check_pending() noexcept { return crc_check_pending_storage; }
std::uint32_t discovery_started_storage{};
inline auto& discovery_started() noexcept { return discovery_started_storage; }
auto& console_name() noexcept { return net_console_name; }
std::uint32_t discovery_tick_storage{};
inline auto& discovery_tick() noexcept { return discovery_tick_storage; }
std::uint16_t thaw_console_id_storage{};
inline auto& thaw_console_id() noexcept { return thaw_console_id_storage; }
std::uint16_t thaw_lowest_id_storage{};
inline auto& thaw_lowest_id() noexcept { return thaw_lowest_id_storage; }
char current_name_storage[32]{};
inline auto& current_name() noexcept { return current_name_storage; }
AL_LIST pending_sessions_storage{};
inline auto& pending_sessions() noexcept { return pending_sessions_storage; }
inline auto& players_locked() noexcept { return ::dk::g_slot_update_lockout; }
AL_LIST discovered_players_storage{};
inline auto& discovered_players() noexcept { return discovered_players_storage; }
int session_connected_storage{};
inline auto& session_connected() noexcept { return session_connected_storage; }
inline auto& host_id() noexcept { return ::dk::net_host_id; }
inline auto& session_launched() noexcept { return ::dk::g_session_launch_pending; }
NetSessionSearchComplete search_complete_callback_storage{};
inline auto& search_complete_callback() noexcept { return search_complete_callback_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& discovery_result() noexcept {
    static int value = original_data::net_discovery_result_initial;
    return value;
}
inline auto& player_search_result() noexcept {
    static int value = original_data::net_player_search_result_initial;
    return value;
}
#else
int discovery_result_storage = original_data::net_discovery_result_initial;
inline auto& discovery_result() noexcept { return discovery_result_storage; }
int player_search_result_storage = original_data::net_player_search_result_initial;
inline auto& player_search_result() noexcept { return player_search_result_storage; }
#endif
std::uint32_t ping_tick_storage{};
inline auto& ping_tick() noexcept { return ping_tick_storage; }
inline int& instant_action() noexcept { return ::dk::g_instant_action; }
[[maybe_unused]] inline int& add_on_clearance() noexcept { return ::dk::g_expansion_capability; }
[[maybe_unused]] inline int& clearance_mode() noexcept { return ::dk::g_expansion_authorized; }
bool internet_transport() noexcept { return ::dk::g_server_topology == 0; }
inline const char*& log_source() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }


template<class... Args>
void log(int line, int level, const char* message, Args... args) {
    log_source() = original_data::str_00610B6C;
    log_line() = line;
    ::dk::tlog(
        level, message, args...);
}

void native_assert(bool condition, int line, const char* expression) {
    if (!condition) {
        ::dk::Debug_Assert(
            line, original_data::str_00610B6C, expression);
    }
}

void assert_host(int line) {
    native_assert(NET_SESSION_console_ishost() != 0, line, original_data::str_00610A9C);
}

int get_descriptor(NET_SESSION_DESC& descriptor) {
    int size = session_desc_size;
    return anet::dpGetSessionDesc(net_anet_context(), &descriptor, &size);
}

bool read_descriptor(NET_SESSION_DESC& descriptor, int line) {
    const int result = get_descriptor(descriptor);
    if (result != 0)
        log(line, 1, original_data::str_00610CE8, result);
    return result == 0;
}

bool write_descriptor(NET_SESSION_DESC& descriptor, int line) {
    const int result = anet::dpSetSessionDesc(net_anet_context(), &descriptor, session_desc_size);
    if (result != 0)
        log(line, 1, original_data::str_00610CC4, result);
    return result == 0;
}

std::uint32_t time_now() {
    return ::timeGetTime();
}

constexpr std::uint32_t internet_connect_timeout = 8000;
constexpr std::uint32_t manual_ip_connect_timeout = 10000U;

bool pump_connection_window() {
    // Do not poll the desktop here; that would reenter
    // lobby callbacks while the synchronous join still owns the ANet context.
    if (Video_HasSDLWindow() && !Tactics_ProcessWinMessages()) return false;
    if (::dk::mm_instant::menu_cursor_worker != nullptr) {
        static std::uint32_t last_update{};
        const auto now = time_now();
        if (now - last_update >= 16U) {
            last_update = now;
            Cursor_UpdateFrame();
            Graph_PageUpdate();
        }
    }
    return true;
}

bool configure_internet_server(void* context) {
    const auto& configured = network_identity.server_name;
    const auto* end = static_cast<const char*>(std::memchr(configured, '\0', sizeof(configured)));
    if (!end || end == configured) {
        log(__LINE__, 1, "ActiveNet connection failed: missing or unterminated server name");
        return false;
    }

    std::string host(configured, end);
    std::string port;
    if (const auto separator = host.find(':'); separator != std::string::npos) {
        port = host.substr(separator + 1);
        host.resize(separator);
        unsigned value{};
        const auto result = std::from_chars(port.data(), port.data() + port.size(), value);
        if (host.empty() || result.ec != std::errc{} || result.ptr != port.data() + port.size() ||
            value == 0 || value > 65535) {
            log(__LINE__, 1, "ActiveNet connection failed: invalid endpoint '%s'", configured);
            return false;
        }
    }

    struct Lookup {
        std::atomic<bool> done{};
        int error{};
        char address[INET_ADDRSTRLEN]{};
    };
    // ANet resolves names synchronously. Resolve IPv4 separately and pass
    // ANet only a numeric endpoint. A timed-out lookup owns no game state.
    static std::weak_ptr<Lookup> outstanding;
    if (const auto pending = outstanding.lock(); pending && !pending->done.load(std::memory_order_acquire)) {
        log(__LINE__, 1, "ActiveNet connection failed: previous DNS lookup is still running");
        return false;
    }
    auto lookup = std::make_shared<Lookup>();
    outstanding = lookup;
    try {
        std::thread([lookup, host] {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            addrinfo* addresses{};
            lookup->error = getaddrinfo(host.c_str(), nullptr, &hints, &addresses);
            if (addresses) {
                if (addresses->ai_addr && addresses->ai_addrlen >= sizeof(sockaddr_in)) {
                    const auto* address = reinterpret_cast<const sockaddr_in*>(addresses->ai_addr);
                    inet_ntop(AF_INET, &address->sin_addr, lookup->address, sizeof(lookup->address));
                }
                freeaddrinfo(addresses);
            }
            lookup->done.store(true, std::memory_order_release);
        }).detach();
    } catch (const std::system_error& error) {
        log(__LINE__, 1, "ActiveNet connection failed: could not start DNS lookup (%s)", error.what());
        return false;
    }
    const auto started = time_now();
    while (!lookup->done.load(std::memory_order_acquire)) {
        if (time_now() - started >= internet_connect_timeout || !pump_connection_window()) {
            log(__LINE__, 1, "ActiveNet DNS lookup for '%s' timed out or was cancelled", configured);
            return false;
        }
        ::Sleep(10);
    }
    if (lookup->error || !lookup->address[0] || std::strcmp(lookup->address, "255.255.255.255") == 0) {
        log(__LINE__, 1, "ActiveNet could not resolve '%s' to a usable IPv4 address (DNS result %d)",
            configured, lookup->error);
        return false;
    }
    const auto endpoint = std::string(lookup->address) + (port.empty() ? "" : ":" + port);
    const auto result = anet::dpSetGameServerEx(context, endpoint.c_str(), session_type);
    if (result != dp_RES_OK) {
        log(__LINE__, 1, "ActiveNet could not select '%s' (ANet result %d)", configured, result);
        return false;
    }
    return true;
}

bool wait_for_connection(void* context, const int& state, std::uint32_t timeout, const char* stage) {
    const auto started = time_now();
    while (!state && net_anet_context() == context && NET_multiplay()) {
        if (!pump_connection_window()) {
            log(__LINE__, 1, "%s cancelled because the window closed", stage);
            return false;
        }
        if (time_now() - started >= timeout) {
            log(__LINE__, 1, "%s timed out after %u ms", stage, timeout);
            return false;
        }
        ::dk::NET_poll();
        if (!state) ::Sleep(10);
    }
    if (state == 1 && net_anet_context() == context) return true;
    log(__LINE__, 1, "%s failed: session rejected, lost or transport closed", stage);
    return false;
}

// Join and thaw use the return register of this tail-call dispatcher.

void recreate(AL_LIST& list) {
    ::dk::LIST_destroy(&list);
    ::dk::LIST_create(&list);
}

template<class Record>
Record* head(AL_LIST_ITERATOR& iterator, AL_LIST& list) {
    ::dk::LIST_iterate(&iterator, &list);
    return static_cast<Record*>(::dk::LIST_head(&iterator));
}

template<class Record>
Record* next(AL_LIST_ITERATOR& iterator) {
    return static_cast<Record*>(::dk::LIST_next(&iterator));
}

template<class Record>
void enumerate(AL_LIST& list, void (* visitor)(Record*)) {
    AL_LIST_ITERATOR iterator;
    for (auto* record = head<Record>(iterator, list); record; record = next<Record>(iterator))
        visitor(record);
}

template<class Record>
Record* allocate_record() {
    return static_cast<Record*>(::dk::Debug_ReleaseMalloc(sizeof(Record)));
}

void reset_current() {
    std::memcpy(&current_session(), original_data::net_initial_rules.data(), sizeof(NET_SESSION_STATE));
}

std::uint8_t clearance() {
    return Tactics_ExpansionInstalled() ? (Tactics_ExpansionEditionSelected() ? 2 : 1) : 0;
}

void setup_host_slot() {
    ::dk::NET_SLOT_init();
    ::dk::NET_SLOT_console_set_slot(0);
    ::dk::NET_SLOT_set_human(0);
    ::dk::NET_SLOT_set_ID(0, net_console_player_id());
    ::dk::NET_SLOT_set_clearance(0, clearance());
    ::dk::NET_SLOT_reset_console();
    ::dk::NET_SLOT_console_set_ID(net_console_player_id());
    ::dk::NET_SLOT_console_set_clearance(clearance());
}

int setup_client_slot(int no_slot_line, int assigned_line) {
    if (::dk::NET_SLOT_valid(0) && ::dk::NET_SLOT_console_get_slot() == -1) {
        const int index = ::dk::NET_SLOT_id2slot(net_console_player_id());
        if (index == -1) {
            log(no_slot_line, 2, original_data::str_00610BF0);
        } else {
            log(assigned_line, 0x8000, original_data::str_00610BCC, index);
            ::dk::NET_SLOT_console_set_slot(index);
        }
    }
    ::dk::NET_SLOT_reset_console();
    ::dk::NET_SLOT_console_set_ID(net_console_player_id());
    ::dk::NET_SLOT_console_set_clearance(clearance());
    return ::dk::NET_SLOT_send_update();
}

std::uint32_t password_crc(const char* password) {
    return ::dk::CRC32_buff(
        password, static_cast<std::uint32_t>(std::strlen(password)));
}

int close_session() {
    return anet::dpClose(net_anet_context());
}

int enum_players(NET_SESSION_DESC* descriptor, anet::PlayerCallback callback, void* context,
    unsigned timeout) {
    return anet::dpEnumPlayers(net_anet_context(), descriptor, callback, context, timeout);
}

void reset_discovery(std::uint32_t& tick, unsigned timeout, int error_line) {
    if (time_now() - tick < timeout)
        return;
    tick = time_now();
    discovery_result() = 0;
    discovery_started() = time_now();
    ::dk::LIST_destroy(&net_discovered_sessions());
    net_discovered_sessions() = pending_sessions();
    ::dk::LIST_create(&pending_sessions());
    NET_SESSION_DESC query{};
    query.type = session_type;
    discovery_result() = 0;
    const int result = anet::dpEnumSessions(
        net_anet_context(), &query, nullptr, timeout, NET_SESSION_cb_session_list,
        &discovery_result());
    if (result != 0)
        log(error_line, 1, original_data::str_00610E44, result);
}

bool consume(int& flag) {
    if (!flag)
        return false;
    flag = 0;
    return true;
}

void clear_slot_launch_flags() {
    for (int slot = 0; slot < 8; ++slot)
        ::dk::NET_SLOT_set_launch(slot, 0);
}

} // namespace

void NET_SESSION_init() {
    log(0x93, 0x8000, original_data::str_00610B58);
    ::dk::LIST_create(&net_session_players());
    ::dk::LIST_create(&net_discovered_sessions());
    ::dk::LIST_create(&pending_sessions());
    session_connected() = 0;
    players_locked() = 0;
    search_complete_callback() = nullptr;
}

void NET_SESSION_done() {
    log(0xA8, 0x8000, original_data::str_00610BA0);
    ::dk::LIST_destroy(&net_session_players());
    ::dk::LIST_destroy(&discovered_players());
    ::dk::LIST_destroy(&net_discovered_sessions());
    ::dk::LIST_destroy(&pending_sessions());
    session_connected() = 0;
    players_locked() = 0;
    search_complete_callback() = nullptr;
}

int NET_SESSION_create(const char* name, int game, int server, const char* password) {
    log(0xC3, 0x8000, original_data::str_00610BB4, name);
    NET_SESSION_DESC descriptor;
    std::memset(descriptor.prefix, 0, sizeof descriptor.prefix);
    std::strncpy(descriptor.name, name, sizeof descriptor.name);
    descriptor.password_crc = password_crc(password);
    descriptor.type = session_type;
    descriptor.max_players = 8;
    descriptor.flags = static_cast<std::uint16_t>(0x41 | (server ? 0x18 : 0) |
        (game ? dp_SESSION_FLAGS_MIGRATE_FORBIDDEN : dp_SESSION_FLAGS_ISLOBBY));
    descriptor.user_flags = 0;
    recreate(net_session_players());
    host_id() = 0;
    net_console_is_host() = 1;
    session_launched() = 0;
    reset_current();
    const int result = NET_SESSION_connect(&descriptor);
    if (result && game) {
        setup_host_slot();
        return net_console_slot_info().flags;
    }
    return result;
}

int NET_SESSION_join(NET_SESSION_DESC* descriptor, const char* password) {
    log(0xFF, 0x8000, original_data::str_00610C44);
    if (descriptor->password_crc && descriptor->password_crc != password_crc(password)) {
        log(0x108, 0x8000, original_data::str_00610C30);
        return 0;
    }
    recreate(net_session_players());
    host_id() = 0;
    net_console_is_host() = 0;
    session_launched() = 0;
    reset_current();
    net_console_player_id() = no_player;
    ::dk::NET_SLOT_console_set_slot(-1);
    if (!(descriptor->flags & server_flags)) {
        ::dk::NET_SLOT_init();
        reset_current();
    }
    const int result = NET_SESSION_connect(descriptor);
    if (result && !(descriptor->flags & server_flags))
        return setup_client_slot(0x13D, 0x141);
    return result;
}

int NET_SESSION_join_serverlobby() {
    log(0x155, 0x8000, original_data::str_00610C58);
    ::dk::LIST_destroy(&net_session_players());
    ::dk::LIST_destroy(&discovered_players());
    ::dk::LIST_destroy(&net_discovered_sessions());
    return NET_SESSION_connect(nullptr);
}

int NET_SESSION_leave() {
    log(0x168, 0x8000, original_data::str_00610CB0);
    if (!session_connected()) {
        log(0x183, 2, original_data::str_00610C78);
        return 1;
    }
    session_connected() = 0;
    NET_clear_queue();
    if (close_session() == anet::unavailable) return 1;
    const auto started = time_now();
    while (time_now() - started < 2000U) {
        ::dk::NET_poll();
        if (anet::dpReadyToFreeze(net_anet_context()) == 0) {
            log(0x17B, 0x8000, original_data::str_00610C98);
            break;
        }
    }
    return 1;
}

int NET_SESSION_launch() {
    NET_SESSION_client_launch();
    NET_SESSION_DESC descriptor;
    if (!read_descriptor(descriptor, 0x19A))
        return 0;
    descriptor.user_flags = descriptor.user_flags | 1U;
    if (!write_descriptor(descriptor, 0x1A4))
        return 0;
    ::dk::NET_send_launch();
    // NET_send_launch ends in NET_send_2allslots, which returns 1 after the broadcast.
    return 1;
}

void NET_SESSION_client_launch() {
    session_launched() = 1;
    settings_changed() = 0;
}

void NET_SESSION_kick(std::uint16_t id) {
    const int result = anet::dpDestroyPlayer(net_anet_context(), id);
    if (result != 0)
        log(0x1C1, 1, original_data::str_00610D0C, result);
}

void NET_SESSION_resolve_name(const char* name, void* address) {
    native_assert(name != nullptr, 0x1DD, original_data::str_00610D68);
    native_assert(address != nullptr, 0x1DE, original_data::str_00610D60);
    char host_and_port[0x104];
    std::sprintf(host_and_port, original_data::str_00610D58, name, 0x11D3);
    const int result = anet::dpResolveHostname(net_anet_context(), host_and_port, address);
    if (result == 0) {
        const auto* bytes = static_cast<const unsigned char*>(address);
        char message[80]{};
        std::snprintf(message, sizeof(message), "ANet resolved %02X %02X %02X %02X %02X %02X",
            unsigned{bytes[0]}, unsigned{bytes[1]}, unsigned{bytes[2]}, unsigned{bytes[3]},
            unsigned{bytes[4]}, unsigned{bytes[5]});
        standalone_startup_stage(message);
    }
    if (result != 0)
        log(0x1E5, 1, original_data::str_00610D30, result);
}

void NET_SESSION_instant_action() {
    host_id() = 0;
    session_launched() = 0;
    net_console_is_host() = 1;
    players_locked() = 0;
    reset_current();
    ::dk::NET_SLOT_init();
    ::dk::NET_SLOT_console_set_slot(0);
    ::dk::NET_SLOT_set_human(0);
    ::dk::NET_SLOT_set_ID(0, 0);
    ::dk::NET_SLOT_set_team(0, 1);
    ::dk::NET_SLOT_reset_console();
    ::dk::NET_SLOT_console_set_ID(0);
    ::dk::NET_SLOT_console_set_team(1);
    net_console_player_id() = 0;
    auto* player = allocate_record<NET_PLAYER>();
    player->id = net_console_player_id();
    std::strncpy(player->name, console_name(), sizeof player->name);
    ::dk::LIST_append(&net_session_players(), player);
}

void NET_SESSION_instant_action_done() {
    ::dk::LIST_destroy(&net_session_players());
}

int NET_SESSION_thaw() {
    if (!::dk::NET_init(5))
        return 0;
    if (_unlink(original_data::str_0060FB40) != 0)
        log(0x23B, 2, original_data::str_00610E28);
    recreate(net_session_players());
    NET_SESSION_DESC descriptor;
    const int read_result = get_descriptor(descriptor);
    if (read_result != 0) {
        log(0x249, 1, original_data::str_00610E04, read_result);
        return 0;
    }
    thaw_lowest_id() = no_player;
    thaw_console_id() = no_player;
    const int enum_result = enum_players(nullptr, NET_SESSION_cb_thaw, nullptr, 0x6D6);
    if (enum_result != 0) {
        log(0x256, 1, original_data::str_00610DE0, enum_result);
        ::dk::NET_done();
        return 0;
    }
    if (thaw_console_id() == no_player) {
        log(0x25D, 1, original_data::str_00610DC8);
        ::dk::NET_done();
        return 0;
    }
    char name[0x100];
    const int name_result = anet::dpGetPlayerName(net_anet_context(), thaw_console_id(), name, sizeof name);
    if (name_result != 0) {
        log(0x265, 1, original_data::str_00610DA4);
        ::dk::NET_done();
        return 0;
    }
    log(0x26A, 0x8000, original_data::str_00610D8C, descriptor.name);
    net_console_player_id() = thaw_console_id();
    std::strcpy(console_name(), name);
    if (net_console_player_id() == host_id()) {
        log(0x273, 0x8000, original_data::str_00610D70);
        net_console_is_host() = 1;
        session_launched() = 0;
        reset_current();
        current_session().descriptor = descriptor;
        setup_host_slot();
        return ::dk::NET_SLOT_send_update();
    }
    net_console_is_host() = 0;
    session_launched() = 0;
    reset_current();
    current_session().descriptor = descriptor;
    ::dk::NET_SLOT_console_set_slot(-1);
    ::dk::NET_SLOT_init();
    return setup_client_slot(0x2A8, 0x2AC);
}

void NET_SESSION_reset() {
    reset_discovery(discovery_tick(), 5000, 0x2DE);
}

void NET_SESSION_short_reset() {
    reset_discovery(discovery_short_tick(), 2000, 0x304);
}

int NET_SESSION_search() {
    if (discovery_result())
        return 1;
    if (time_now() - discovery_started() > 6000U)
        NET_SESSION_reset();
    return 0;
}

void NET_SESSION_enum(NetSessionVisitor visitor) {
    enumerate(net_discovered_sessions(), visitor);
}

void NET_SESSION_player_reset(NET_SESSION_DESC* descriptor, unsigned timeout) {
    recreate(discovered_players());
    player_search_result() = 0;
    log(0x349, 0x1000, original_data::str_00610E68, descriptor->name);
    const int result = enum_players(descriptor, NET_SESSION_cb_player_list,
        &player_search_result(), timeout);
    if (result != 0) {
        log(0x34F, 1, original_data::str_00610DE0, result);
        player_search_result() = 2;
    }
}

int NET_SESSION_player_search() {
    return static_cast<unsigned>(player_search_result()) >= 1;
}

void NET_SESSION_player_search_enum(NetSessionPlayerVisitor visitor) {
    enumerate(discovered_players(), visitor);
}

void NET_SESSION_player_search_set_callback(NetSessionSearchComplete callback) {
    search_complete_callback() = callback;
}

void NET_SESSION_player_enum(NetSessionPlayerVisitor visitor) {
    enumerate(net_session_players(), visitor);
}

void NET_SESSION_player_add(const NET_SESSION_PLAYER_PACKET* packet) {
    if (players_locked()) {
        log(0x39E, 2, original_data::str_00610F74, packet->id);
        NET_SESSION_kick(packet->id);
        return;
    }
    if (NET_SESSION_player_find_byID(packet->id)) {
        log(0x3FA, 2, original_data::str_00610E84);
        return;
    }
    auto* player = allocate_record<NET_PLAYER>();
    player->id = packet->id;
    player->state = 0;
    std::strncpy(player->name, packet->name, sizeof player->name);
    std::memcpy(player->address, packet->address, sizeof player->address);
    const auto& address = player->address;
    log(0x3C0, 0x8000, original_data::str_00610F34, player->id, player->name,
        address[0], address[1], address[2], address[3], address[4], address[5]);
    ::dk::LIST_append(&net_session_players(), player);
    if (host_id() == 0) {
        log(0x3D0, 0x8000, original_data::str_00610EF0, player->id);
        host_id() = player->id;
    } else if (player->id < host_id()) {
        log(0x3CA, 0x8000, original_data::str_00610F14, host_id(), player->id);
        host_id() = player->id;
    }
    const int in_game = NET_SESSION_current_isgame();
    if (!(NET_SESSION_console_ishost() & in_game) || ::dk::NET_SLOT_id2slot(player->id) != -1)
        return;
    for (int slot = 0; slot < 8; ++slot) {
        if (::dk::NET_SLOT_empty(slot)) {
            log(0x3E2, 0x8000, original_data::str_00610ED4, slot, player->id);
            ::dk::NET_SLOT_set_human(slot);
            ::dk::NET_SLOT_set_ID(slot, player->id);
            ::dk::NET_send_session();
            return;
        }
    }
    log(0x3F0, 1, original_data::str_00610EAC);
    NET_SESSION_kick(packet->id);
}

void NET_SESSION_player_del(const NET_SESSION_PLAYER_PACKET* packet) {
    const bool kicked = NET_SESSION_console_get_ID() == packet->id;
    const bool game = NET_SESSION_current_isgame() != 0;
    const bool lost_lobby_host = game && packet->id == host_id() &&
        !::dk::NET_ROUND_active() && !NET_SESSION_console_ishost();
    AL_LIST_ITERATOR iterator;
    for (auto* player = head<NET_PLAYER>(iterator, net_session_players()); player;
         player = next<NET_PLAYER>(iterator)) {
        if (player->id == packet->id) {
            const auto& address = player->address;
            log(0x41D, 0x8000, original_data::str_00610FE4, player->id, player->name,
                address[0], address[1], address[2], address[3], address[4], address[5]);
            ::dk::LIST_delete(&iterator);
            break;
        }
    }
    if (game) {
        const int slot = ::dk::NET_SLOT_id2slot(packet->id);
        if (slot == -1) {
            log(0x42B, 1, original_data::str_00610FB4, packet->id);
        } else {
            if (::dk::NET_ROUND_active() && NET_SESSION_console_ishost()) {
                ::dk::NET_ROUND_handle_disconnect();
                const IGI_NETWORK_EVENT event{2, {}};
                ::dk::IGI_TriggerNetworkEvent(&event);
            }
            ::dk::NET_SLOT_set_empty(slot);
            log(0x43B, 0x8000, original_data::str_00610F9C, slot);
        }
    }
    settings_changed() = 1;
    if (lost_lobby_host) {
        ::dk::NET_disconnect_session();
    } else if (kicked) {
        log(0x40A, 0x8000, original_data::str_00611028);
        // The callback can close this session and start discovery on the previous page.
        ::dk::NET_kick();
    }
}

void NET_SESSION_player_pingpong() {
    if (time_now() - ping_tick() < 5000U)
        return;
    ping_tick() = time_now();
    AL_LIST_ITERATOR iterator;
    for (auto* player = head<NET_PLAYER>(iterator, net_session_players()); player;
         player = next<NET_PLAYER>(iterator)) {
        if (static_cast<std::int32_t>(player->state) < 10 &&
            player->id != NET_SESSION_console_get_ID()) {
            ::dk::NET_send_ping(player->id);
            ++player->state;
        }
    }
}

int NET_SESSION_connected() {
    return session_connected();
}

void NET_SESSION_send_update() {
    native_assert(net_console_is_host() != 0, 0x474, original_data::str_00611050);
    clear_slot_launch_flags();
    ::dk::NET_send_session();
}

int NET_SESSION_console_ishost() {
    return net_console_is_host();
}

std::uint16_t NET_SESSION_console_get_ID() {
    return net_console_player_id();
}

void NET_SESSION_console_set_name(const char* name) {
    std::strncpy(console_name(), name, sizeof console_name());
}

char* NET_SESSION_console_get_name() {
    return console_name();
}

std::uint16_t NET_SESSION_player_ID(const NET_PLAYER* player) {
    native_assert(player != nullptr, 0x4AA, original_data::str_0061106C);
    return player->id;
}

int NET_SESSION_player_ping(const NET_PLAYER* player) {
    native_assert(player != nullptr, 0x4B7, original_data::str_0061106C);
    anet::PlayerCaps caps;
    const int result = anet::dpGetPlayerCaps(net_anet_context(), player->id, &caps, 1);
    if (result == 0)
        return caps.latency;
    log(0x4BD, 1, original_data::str_00611074, result);
    return 0;
}

char* NET_SESSION_player_name(NET_PLAYER* player) {
    native_assert(player != nullptr, 0x4CA, original_data::str_0061106C);
    return player->name;
}

std::uint8_t* NET_SESSION_player_address(NET_PLAYER* player) {
    native_assert(player != nullptr, 0x4D4, original_data::str_0061106C);
    return player->address;
}

NET_PLAYER* NET_SESSION_player_find_byname(const char* name) {
    const auto* upper = original_data::str_006110B4;
    const auto* lower = original_data::str_00611098;
    const auto fold = [upper, lower](char* text) {
        for (; *text; ++text) {
            if (const char* match = std::strchr(upper, *text))
                *text = lower[match - upper];
        }
    };
    char target[0x100];
    std::strcpy(target, name);
    fold(target);
    AL_LIST_ITERATOR iterator;
    for (auto* player = head<NET_PLAYER>(iterator, net_session_players()); player;
         player = next<NET_PLAYER>(iterator)) {
        char candidate[0x100];
        std::strcpy(candidate, player->name);
        fold(candidate);
        if (!std::strcmp(candidate, target))
            return player;
    }
    return nullptr;
}

NET_PLAYER* NET_SESSION_player_find_byID(std::uint16_t id) {
    AL_LIST_ITERATOR iterator;
    for (auto* player = head<NET_PLAYER>(iterator, net_session_players()); player;
         player = next<NET_PLAYER>(iterator)) {
        if (player->id == id)
            return player;
    }
    return nullptr;
}

char* NET_SESSION_session_name(NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x535, original_data::str_006110D0);
    return descriptor->name;
}

int NET_SESSION_session_players(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x549, original_data::str_006110D0);
    return descriptor->players;
}

int NET_SESSION_session_islocked(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x55D, original_data::str_006110D0);
    return descriptor->password_crc != 0;
}

int NET_SESSION_session_isgame(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x570, original_data::str_006110D0);
    return !(descriptor->flags & server_flags);
}

int NET_SESSION_session_inprogress(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x584, original_data::str_006110D0);
    return descriptor->user_flags & 1;
}

int NET_SESSION_session_isaddon(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x58E, original_data::str_006110D0);
    return descriptor->user_flags & 4;
}

int NET_SESSION_session_ismission(const NET_SESSION_DESC* descriptor) {
    native_assert(descriptor != nullptr, 0x598, original_data::str_006110D0);
    return descriptor->user_flags & 2;
}

int NET_SESSION_current_isserver() {
    NET_SESSION_DESC scratch;
    if (!instant_action() && !read_descriptor(scratch, 0x5B0))
        return 0;
    return (current_session().descriptor.flags & server_flags) == server_flags;
}

int NET_SESSION_current_isgame() {
    NET_SESSION_DESC scratch;
    if (!instant_action() && !read_descriptor(scratch, 0x5E6))
        return 0;
    return !(current_session().descriptor.flags & server_flags);
}

int NET_SESSION_current_isconsole(std::uint16_t id) {
    return net_console_player_id() == id;
}

int NET_SESSION_current_ishost(std::uint16_t id) {
    return host_id() == id;
}

NET_SESSION_STATE* NET_SESSION_current_get() {
    return &current_session();
}

void NET_SESSION_current_set(const NET_SESSION_RULES* rules) {
    current_session().rules = *rules;
}

int NET_SESSION_current_player_set(std::uint16_t id, const NET_SLOT_INFO* info) {
    assert_host(0x61D);
    if (players_locked()) {
        log(0x622, 2, original_data::str_00611248);
        return 0;
    }
    const int slot = ::dk::NET_SLOT_id2slot(id);
    if (slot == -1) {
        log(0x62C, 1, original_data::str_00611220, id);
        return 0;
    }
    if (::dk::NET_SLOT_get_ID(slot) != info->id)
        log(0x63B, 1, original_data::str_006111F0, slot, ::dk::NET_SLOT_get_ID(slot), info->id);
    if (::dk::NET_SLOT_get_type(slot) != (info->flags & 7))
        log(0x642, 1, original_data::str_006111BC, slot, ::dk::NET_SLOT_get_type(slot), info->flags & 7);

    const auto launch = static_cast<std::uint8_t>((info->flags >> 3) & 1);
    if (::dk::NET_SLOT_get_launch(slot) != launch) {
        log(0x648, 0x8000, original_data::str_0061119C, slot, launch);
        ::dk::NET_SLOT_set_launch(slot, launch);
    }

    bool changed = false;
    const auto update = [slot, &changed](auto get, auto set, auto value, int line,
                            const char* message, int logged_value) {
        if (get(slot) != value) {
            log(line, 0x8000, message, slot, logged_value);
            set(slot, value);
            changed = true;
        }
    };
    const auto signed_field = [](unsigned value, unsigned sign) {
        return static_cast<std::int8_t>(static_cast<int>(value ^ sign) - static_cast<int>(sign));
    };
    const auto clearance_value = static_cast<std::uint8_t>((info->flags >> 4) & 3);
    const auto have_map = static_cast<std::uint8_t>((info->flags >> 6) & 1);
    const auto side = signed_field(info->side_start_bits & 0xF, 8);
    const auto start = signed_field(info->side_start_bits >> 4, 8);
    const auto team = signed_field(info->team_bits & 0x1F, 16);
    const auto color = static_cast<std::uint8_t>(info->color_bits & 0xF);
    const auto handicap = static_cast<std::uint8_t>(info->handicap_bits & 0x3F);
    update(&::dk::NET_SLOT_get_clearance, &::dk::NET_SLOT_set_clearance, clearance_value,
        0x651, original_data::str_00611180, clearance_value);
    update(&::dk::NET_SLOT_get_havemap, &::dk::NET_SLOT_set_havemap, have_map, 0x65B, original_data::str_00611164, have_map);
    update(&::dk::NET_SLOT_get_side, &::dk::NET_SLOT_set_side, side, 0x665, original_data::str_0061114C, side);
    update(&::dk::NET_SLOT_get_start, &::dk::NET_SLOT_set_start, start, 0x66F, original_data::str_0061119C, launch);
    update(&::dk::NET_SLOT_get_team, &::dk::NET_SLOT_set_team, team, 0x679, original_data::str_00611134, team);
    update(&::dk::NET_SLOT_get_color, &::dk::NET_SLOT_set_color, color, 0x683, original_data::str_0061111C, color);
    update(&::dk::NET_SLOT_get_handicap, &::dk::NET_SLOT_set_handicap, handicap, 0x68D, original_data::str_00611100, handicap);
    for (int other = 0; other < 8; ++other) {
        if (::dk::NET_SLOT_get_relation(slot, other) != info->relations[other]) {
            log(0x699, 0x8000, original_data::str_006110D8, slot, other, info->relations[other]);
            ::dk::NET_SLOT_set_relation(slot, other, info->relations[other]);
            changed = true;
        }
    }
    if (changed)
        clear_slot_launch_flags();
    ::dk::NET_send_session();
    return 1;
}

int NET_SESSION_current_launched() {
    return session_launched();
}

int NET_SESSION_current_isaddon() {
    if (instant_action())
        return current_session().descriptor.flags & 4;
    NET_SESSION_DESC descriptor;
    return read_descriptor(descriptor, 0x6CB) ? descriptor.flags & 4 : 0;
}

int NET_SESSION_current_check_crc() {
    return consume(crc_check_pending());
}

int NET_SESSION_current_change() {
    return consume(settings_changed());
}

void NET_SESSION_current_set_check_crc() {
    crc_check_pending() = 1;
}

void NET_SESSION_current_set_change() {
    settings_changed() = 1;
}

void NET_SESSION_current_set_name(const char* name) {
    if (instant_action()) {
        auto& field = current_session().descriptor.name;
        std::strncpy(field, name, sizeof field);
        return;
    }
    assert_host(0x727);
    NET_SESSION_DESC descriptor;
    if (read_descriptor(descriptor, 0x72E)) {
        std::strncpy(descriptor.name, name, sizeof descriptor.name);
        write_descriptor(descriptor, 0x737);
    }
}

void NET_SESSION_current_set_maxplayers(int players) {
    assert_host(0x746);
    NET_SESSION_DESC descriptor;
    if (read_descriptor(descriptor, 0x74D)) {
        descriptor.max_players = static_cast<std::int16_t>(players);
        write_descriptor(descriptor, 0x756);
    }
}

namespace {

void set_session_flag(int enabled, std::uint16_t bit, int host_line, int read_line, int write_line) {
    if (instant_action()) {
        auto& flags = current_session().descriptor.flags;
        flags = static_cast<std::uint16_t>(enabled ? flags | bit : flags & ~bit);
        return;
    }
    assert_host(host_line);
    NET_SESSION_DESC descriptor;
    if (read_descriptor(descriptor, read_line)) {
        auto& flags = descriptor.user_flags;
        flags = enabled ? flags | bit : flags & ~static_cast<std::uint32_t>(bit);
        write_descriptor(descriptor, write_line);
    }
}

void set_rule(int value, unsigned mask, unsigned shift, int line) {
    assert_host(line);
    auto& options = current_session().rules.options;
    options = (options & ~mask) | ((static_cast<unsigned>(value) << shift) & mask);
}

int get_rule(unsigned mask, unsigned shift) {
    return (current_session().rules.options & mask) >> shift;
}

} // namespace

void NET_SESSION_current_set_addon(int enabled) {
    set_session_flag(enabled, 4, 0x771, 0x778, 0x788);
}

void NET_SESSION_current_set_mission(int enabled) {
    set_session_flag(enabled, 2, 0x7A4, 0x7A9, 0x7B9);
}

void NET_SESSION_current_set_giving(int value) {
    set_rule(value, 0x1, 0, 0x7C4);
}

void NET_SESSION_current_set_togran(int value) {
    set_rule(value, 0x4, 2, 0x7DA);
}

void NET_SESSION_current_set_handicaps(int value) {
    set_rule(value, 0x8, 3, 0x7E5);
}

void NET_SESSION_current_set_teams(int value) {
    set_rule(value, 0x10, 4, 0x7F0);
}

void NET_SESSION_current_set_fog(int value) {
    set_rule(value, 0x20, 5, 0x7FB);
}

void NET_SESSION_current_set_black(int value) {
    set_rule(value, 0x40, 6, 0x806);
}

void NET_SESSION_current_set_threerigs(int value) {
    set_rule(value, 0x80, 7, 0x811);
}

void NET_SESSION_current_set_random(int value) {
    set_rule(value, 0x100, 8, 0x81C);
}

void NET_SESSION_current_set_visible(int value) {
    set_rule(value, 0x600, 9, 0x827);
}

void NET_SESSION_current_set_minimap(int value) {
    set_rule(value, 0x800, 11, 0x832);
}

void NET_SESSION_current_set_campaign(int value) {
    set_rule(value, 0x1000, 12, 0x83D);
    NET_SESSION_current_set_mission(value);
}

void NET_SESSION_current_set_random_map(int value) {
    set_rule(value, 0x2000, 13, 0x849);
}

void NET_SESSION_current_set_scenario(const char* name) {
    assert_host(0x854);
    std::strncpy(current_session().rules.scenario, name, 13);
}

void NET_SESSION_current_set_credits(int value) {
    assert_host(0x85F);
    current_session().rules.credits = value;
}

void NET_SESSION_current_set_techlevel(int value) {
    assert_host(0x86A);
    current_session().rules.tech_level = value;
}

int NET_SESSION_current_get_ID() {
    NET_SESSION_DESC descriptor;
    return read_descriptor(descriptor, 0x87D) ? descriptor.id : 0;
}

char* NET_SESSION_current_get_name() {
    if (instant_action())
        return current_session().descriptor.name;
    NET_SESSION_DESC descriptor;
    if (!read_descriptor(descriptor, 0x898))
        return const_cast<char*>(original_data::str_0061077C);
    std::strcpy(current_name(), descriptor.name);
    return current_name();
}

int NET_SESSION_current_get_players() {
    NET_SESSION_DESC descriptor;
    return read_descriptor(descriptor, 0x8AF) ? descriptor.players : 1;
}

std::uint16_t NET_SESSION_current_get_host_ID() {
    return host_id();
}

int NET_SESSION_current_get_maxplayers() {
    NET_SESSION_DESC descriptor;
    return read_descriptor(descriptor, 0x8CD) ? descriptor.max_players : 8;
}

int NET_SESSION_current_get_giving() {
    return get_rule(0x1, 0);
}

int NET_SESSION_current_get_togran() {
    return get_rule(0x4, 2);
}

int NET_SESSION_current_get_handicaps() {
    return get_rule(0x8, 3);
}

int NET_SESSION_current_get_teams() {
    return get_rule(0x10, 4);
}

int NET_SESSION_current_get_fog() {
    return get_rule(0x20, 5);
}

int NET_SESSION_current_get_black() {
    return get_rule(0x40, 6);
}

int NET_SESSION_current_get_threerigs() {
    return get_rule(0x80, 7);
}

int NET_SESSION_current_get_random() {
    return get_rule(0x100, 8);
}

int NET_SESSION_current_get_visible() {
    return get_rule(0x600, 9);
}

int NET_SESSION_current_get_minimap() {
    return get_rule(0x800, 11);
}

int NET_SESSION_current_get_campaign() {
    return get_rule(0x1000, 12);
}

int NET_SESSION_current_get_random_map() {
    return get_rule(0x2000, 13);
}

char* NET_SESSION_current_get_scenario() {
    return current_session().rules.scenario;
}

int NET_SESSION_current_get_credits() {
    return current_session().rules.credits;
}

int NET_SESSION_current_get_techlevel() {
    return current_session().rules.tech_level;
}

void NET_SESSION_lock_players() {
    players_locked() = 1;
}

void NET_SESSION_unlock_players() {
    players_locked() = 0;
}

int NET_SESSION_connect(NET_SESSION_DESC* descriptor) {
    log(0x998, 0x8000, original_data::str_006112D0);
    session_connected() = 0;
    NET_clear_queue();
    auto* const context = net_anet_context();
    const bool internet = internet_transport();
    const bool lobby_connect = internet && descriptor == nullptr;
    const auto log_failure = [descriptor] {
        if (descriptor) {
            const auto* address = descriptor->prefix + 1;
            log(__LINE__, 1, "Network connection failed: topology %d, target %02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                ::dk::g_server_topology, static_cast<unsigned>(address[0]), static_cast<unsigned>(address[1]),
                static_cast<unsigned>(address[2]), static_cast<unsigned>(address[3]),
                static_cast<unsigned>(address[4]), static_cast<unsigned>(address[5]),
                static_cast<unsigned>(address[6]), static_cast<unsigned>(address[7]),
                static_cast<unsigned>(address[8]), static_cast<unsigned>(address[9]));
        } else {
            log(__LINE__, 1, "Network connection failed: topology %d", ::dk::g_server_topology);
        }
        return 0;
    };
    if (!context || !NET_multiplay() || (!descriptor && !internet)) {
        log(__LINE__, 1, "Network connection failed: no suitable transport for this session");
        return log_failure();
    }
    if (lobby_connect) {
        if (!configure_internet_server(context)) return log_failure();
        if (!pump_connection_window()) {
            log(__LINE__, 1, "ActiveNet connection cancelled because the window closed");
            anet::dpSetGameServerEx(context, nullptr, 0);
            return log_failure();
        }
    }

    const std::uint32_t open_timeout = lobby_connect ? internet_connect_timeout :
        (::dk::g_server_topology == 4 ? manual_ip_connect_timeout : 40000U);
    int state = 0;
    const int result = anet::dpOpen(context, descriptor, NET_SESSION_cb_session_join, &state);
    if (result == dp_RES_OK) {
        if (wait_for_connection(context, state, open_timeout, "ANet session open")) {
            log(0x9C9, 0x8000, original_data::str_00611274);
            session_connected() = 1;
            if (NET_SESSION_player_create()) return 1;
        } else if (net_anet_context() == context) {
            // dpClose delivers and clears any pending callbacks before state leaves scope.
            close_session();
        }
    } else {
        log(__LINE__, 1, "ANet dpOpen failed (ANet result %d)", result);
    }
    if (lobby_connect && net_anet_context() == context)
        anet::dpSetGameServerEx(context, nullptr, 0);
    return log_failure();
}

int NET_SESSION_player_create() {
    int state = 0;
    log(0x9DF, 0x8000, original_data::str_00611338);
    auto* const context = net_anet_context();
    const int result = anet::dpCreatePlayer(context, NET_SESSION_cb_player_create, &state, console_name());
    if (result != 0) {
        log(0x9E4, 1, original_data::str_0061131C, result);
    } else if (wait_for_connection(context, state, internet_transport() ? internet_connect_timeout : 20000U,
                                   "ANet player creation")) {
        log(0x9FA, 0x8000, original_data::str_006112E8);
        return 1;
    }
    session_connected() = 0;
    if (context && net_anet_context() == context) close_session();
    return 0;
}

void CALLBACK NET_SESSION_cb_player_create(std::uint16_t id, const char*, long, void* context) {
    const bool ok = id != no_player;
    log(0xA05, 0x8000, original_data::str_0061135C, ok ? original_data::str_00611378 : original_data::str_00611370);
    if (ok) {
        net_console_player_id() = id;
        log(0xA0B, 0x8000, original_data::str_00611348, id);
    }
    *static_cast<int*>(context) = ok ? 1 : 2;
}

void CALLBACK NET_SESSION_cb_player_list(std::uint16_t id, const char* name, long, void* context) {
    const bool ok = id != no_player;
    log(0xA1A, 0x8000, original_data::str_0061137C, ok ? original_data::str_00611378 : original_data::str_00611370);
    if (ok) {
        auto* player = allocate_record<NET_PLAYER>();
        player->id = id;
        std::strcpy(player->name, name);
        ::dk::LIST_append(&discovered_players(), player);
    } else {
        *static_cast<int*>(context) = 2;
        if (const auto callback = search_complete_callback())
            callback();
    }
}

int CALLBACK NET_SESSION_cb_session_join(const NET_SESSION_DESC* descriptor, long*, long, void* context) {
    log(0xA4D, 0x8000, original_data::str_00611390,
        descriptor ? original_data::str_00611378 : original_data::str_00611370);
    if (descriptor)
        current_session().descriptor = *descriptor;
    *static_cast<int*>(context) = descriptor ? 1 : 2;
    return 1;
}

int CALLBACK NET_SESSION_cb_session_list(const NET_SESSION_DESC* descriptor, long*, long, void* context) {
    if (!descriptor) {
        *static_cast<int*>(context) = 1;
        return 1;
    }
    auto* pending = allocate_record<NET_SESSION_DESC>();
    *pending = *descriptor;
    ::dk::LIST_append(&pending_sessions(), pending);
    bool found = false;
    AL_LIST_ITERATOR iterator;
    for (auto* session = head<NET_SESSION_DESC>(iterator, net_discovered_sessions()); session;
         session = next<NET_SESSION_DESC>(iterator)) {
        if (session->id == descriptor->id) {
            *session = *descriptor;
            found = true;
        }
    }
    if (!found) {
        auto* session = allocate_record<NET_SESSION_DESC>();
        *session = *descriptor;
        ::dk::LIST_append(&net_discovered_sessions(), session);
    }
    return 1;
}

void CALLBACK NET_SESSION_cb_thaw(std::uint16_t id, const char* name, long flags, void*) {
    if (id == no_player)
        return;
    auto* player = allocate_record<NET_PLAYER>();
    player->id = id;
    player->state = 0;
    std::strncpy(player->name, name, sizeof player->name);
    log(0xA9D, 0x8000, original_data::str_006113A4, player->id, player->name);
    ::dk::LIST_append(&net_session_players(), player);
    if (thaw_lowest_id() == no_player || id < thaw_lowest_id()) {
        host_id() = id;
        thaw_lowest_id() = id;
    }
    if (flags & 1)
        thaw_console_id() = id;
}

} // namespace dk
