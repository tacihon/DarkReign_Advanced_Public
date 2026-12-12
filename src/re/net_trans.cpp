#include "net_trans.h"
#include "net.h"
#include "net_session.h"

#include "debug.h"
#include "dk_globals.h"
#include "dk_imports.h"
#include "net_slot.h"
#include "net_zlib.h"
#include "tlog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <string_view>

namespace dk {
namespace {

auto& receive_complete() noexcept { return transfer_state.receive_complete; }
auto& transfer_phase() noexcept { return transfer_state.phase; }
auto& transfer_abort() noexcept { return transfer_state.transfer_abort; }
auto& player_responses() noexcept { return transfer_state.player_responses; }
auto& transfer_required() noexcept { return transfer_state.transfer_required; }
auto& transfer_completed() noexcept { return transfer_state.transfer_completed; }
auto& receive_directory() noexcept { return transfer_state.receive_directory; }
auto& receive_response() noexcept { return transfer_state.receive_response; }
auto& abort_response() noexcept { return transfer_state.abort_response; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }

struct PackHeader {
    std::uint32_t file_count;
    std::uint32_t payload_size;
};
struct PackedFile {
    char filename[0x104];
    std::uint32_t size;
    std::uint32_t compressed_size;
};
static_assert(sizeof(PackHeader) == 8);
static_assert(sizeof(PackedFile) == 0x10C);

// File headers follow each compressed stream directly and may be unaligned.
std::uint32_t read_word(const std::uint8_t* bytes) {
    std::uint32_t value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

void write_word(std::uint8_t* bytes, std::uint32_t value) {
    std::memcpy(bytes, &value, sizeof(value));
}


constexpr const char* source_file = original_data::str_006117A4;

template<class... Args>
void log(int line, std::uint32_t mask, const char* format, Args... args) {
    log_file() = source_file;
    log_line() = line;
    ::dk::tlog(mask, format, args...);
}

void assertion(int line, const char* expression) {
    ::dk::Debug_Assert(line, source_file, expression);
}

void check_slot(int slot, int line) {
    if (slot < 0 || slot >= 8) assertion(line, original_data::str_00610668);
}

std::filesystem::path normalize_path(std::string path) {
#ifndef _WIN32
    std::replace(path.begin(), path.end(), '\\', '/');
#endif
    return std::filesystem::path(path);
}

bool valid_archive_filename(std::string_view name) {
    // Both senders enumerate immediate files, never subdirectories.
    if (name.empty() || name.find_first_of("/\\:") != std::string_view::npos ||
        name.back() == '.' || name.back() == ' ') return false;
#ifdef _WIN32
    if (name.find_first_of("<>\"|?*") != std::string_view::npos ||
        std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32; })) return false;
    std::string stem(name.substr(0, name.find('.')));
    stem.erase(stem.find_last_not_of(' ') + 1);
    for (auto& ch : stem) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
        stem == "CONIN$" || stem == "CONOUT$") return false;
    if (stem.starts_with("COM") || stem.starts_with("LPT")) {
        const auto suffix = std::string_view(stem).substr(3);
        if (suffix == "\xB9" || suffix == "\xB2" || suffix == "\xB3" ||
            (suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9')) return false;
    }
#endif
    return true;
}

int unpack_archive(const char* directory, const void* data, std::size_t length);

bool take_flag(int& flag) {
    if (!flag) return false;
    flag = 0;
    return true;
}

} // namespace

void NET_TRANS_reset() {
    for (auto& response : player_responses()) response = 0;
    for (auto& status : net_transfer_slot_statuses()) status = {-1, 1};

    receive_complete() = 0;
    transfer_completed() = 0;
    transfer_required() = 0;
    transfer_abort() = 0;
    abort_response() = 0;
    receive_response() = 0;
    transfer_phase() = 0;
    net_transfer_progress() = 0;
    net_transfer_total_progress() = 0;
}

int NET_TRANS_take_required() {
    return take_flag(transfer_required());
}

int NET_TRANS_take_completed() {
    return take_flag(transfer_completed());
}

int NET_TRANS_take_received() {
    return take_flag(receive_complete());
}

int NET_TRANS_take_abort() {
    return take_flag(transfer_abort()) || take_flag(abort_response());
}

int NET_TRANS_take_receive_response() {
    return take_flag(receive_response());
}

int NET_TRANS_status_player(int slot) {
    check_slot(slot, 185);
    return net_transfer_slot_statuses()[slot].player_status;
}

int NET_TRANS_status_player_slot(int slot) {
    check_slot(slot, 196);
    return net_transfer_slot_statuses()[slot].slot_status;
}

int NET_TRANS_status_progress() {
    return net_transfer_progress();
}

int NET_TRANS_status_total_progress() {
    return net_transfer_total_progress();
}

void NET_TRANS_status_set_slot(int slot, int slot_status, int player_status) {
    check_slot(slot, 225);
    net_transfer_slot_statuses()[slot] = {slot_status, player_status};
}

void NET_TRANS_status_set_required() {
    log(237, 0x1000, original_data::str_006117D4);
    transfer_required() = 1;
}

void NET_TRANS_status_set_completed() {
    log(247, 0x1000, original_data::str_006117EC);
    transfer_completed() = 1;
}

void NET_TRANS_status_set_abort() {
    log(257, 0x1000, original_data::str_00611804);
    transfer_abort() = 1;
}

void NET_TRANS_handle_player_response(std::uint16_t player, int response) {
    const int slot = ::dk::NET_SLOT_id2slot(player);
    if (!::dk::NET_SLOT_valid(slot)) {
        log(292, 1, original_data::str_006118A0);
        return;
    }

    int transfer_slot = 0;
    while (transfer_slot < 8 && NET_TRANS_status_player_slot(transfer_slot) != slot) {
        ++transfer_slot;
    }
    if (transfer_slot == 8) {
        log(309, 2, original_data::str_0061187C);
        return;
    }

    switch (response) {
    case 0:
        log(316, 1, original_data::str_00611860);
        break;
    case 1:
        log(320, 0x1000, original_data::str_00611854);
        player_responses()[transfer_slot] = response;
        break;
    case 2:
        log(325, 0x1000, original_data::str_0061184C);
        player_responses()[transfer_slot] = response;
        break;
    case 3:
        if (NET_TRANS_status_player(transfer_slot) == 3) {
            log(338, 0x1000, original_data::str_00611828);
            abort_response() = 1;
        } else {
            log(343, 0x1000, original_data::str_00611818);
            receive_response() = 1;
        }
        break;
    case 4:
        log(330, 0x1000, original_data::str_00611838);
        player_responses()[transfer_slot] = response;
        break;
    }
}

void NET_TRANS_reset_player_response(int transfer_slot) {
    player_responses()[transfer_slot] = 0;
}

int NET_TRANS_get_player_response(int transfer_slot) {
    return player_responses()[transfer_slot];
}

int NET_TRANS_send(std::uint16_t player, const char* directory, const char* files) {
    const auto get_id = &::dk::NET_SESSION_console_get_ID;
    log(392, 0x8000, original_data::str_0061196C);
    log(393, 0x8000, original_data::str_00611964, player);
    log(394, 0x8000, original_data::str_00611958, directory);
    std::uint8_t data[1000000];
    std::uint32_t size = sizeof(data);
    if (!NET_TRANS_pack(directory, files, data, &size)) {
        log(400, 1, original_data::str_00611940);
        return 0;
    }

    log(406, 0x1000, original_data::str_0061191C, get_id(), size);
    const auto check_result = &::dk::NET_check_result;
    const auto id = get_id();
    const int set_result = anet::dpSetPlayerData(net_anet_context(), id, 0, data, size, 1);
    if (!check_result(set_result, original_data::str_0061190C, source_file, 408)) return 0;
    log(413, 0x1000, original_data::str_006118E0, get_id(), 0, player);
    const auto sender = get_id();
    const int send_result = anet::dpSendPlayerData(net_anet_context(), sender, 0, player);
    return check_result(send_result, original_data::str_006118CC, source_file, 415) != 0;
}

int NET_TRANS_set_recv_dir(const char* directory) {
    if (!directory) assertion(438, original_data::str_00611980);
    receive_complete() = 0;
    if (!directory || std::strlen(directory) >= sizeof receive_directory()) return 0;
    std::strcpy(receive_directory(), directory);
    return 1;
}

int NET_TRANS_recv_complete(std::uint16_t sender, const AnetPlayerData* data) {
    log(452, 0x8000, original_data::str_006119A8, sender);
    log(453, 0x8000, original_data::str_00611990, data->length, data->id, data->key);
    if (::dk::NET_SESSION_console_ishost()) {
        log(457, 0x8000, original_data::str_00611984);
        return 1;
    }
    return unpack_archive(receive_directory(), data->data, data->length);
}

int NET_TRANS_pack(const char* directory, const char* files, void* data, std::uint32_t* size) {
    if (!directory) assertion(474, original_data::str_00611980);
    if (!files) assertion(475, original_data::str_00611A90);
    if (!data) assertion(476, original_data::str_00611A88);
    if (!size) assertion(477, original_data::str_00611A7C);
    if (*size < sizeof(PackHeader)) {
        log(486, 1, original_data::str_00611A60);
        return 0;
    }

    auto* header = static_cast<std::uint8_t*>(data);
    auto* cursor = header + sizeof(PackHeader);
    *size -= sizeof(PackHeader);
    write_word(header + offsetof(PackHeader, file_count), 0);
    write_word(header + offsetof(PackHeader, payload_size), 0);
    while (*files) {
        if (*size < sizeof(PackedFile)) {
            log(511, 1, original_data::str_00611A60);
            return 0;
        }
        auto* entry = cursor;
        cursor += sizeof(PackedFile);
        *size -= sizeof(PackedFile);
        auto* payload_size = header + offsetof(PackHeader, payload_size);
        write_word(payload_size, read_word(payload_size) + sizeof(PackedFile));

        // The filename terminator is copied, but the fixed-width wire field
        // retains the existing bytes after it.
        const std::size_t name_size = std::strlen(files) + 1;
        if (name_size > sizeof(PackedFile::filename)) return 0;
        std::memcpy(entry, files, name_size);
        files += name_size;
        const auto* filename = reinterpret_cast<const char*>(entry);
        const auto path = (normalize_path(directory) / normalize_path(filename)).string();
        log(540, 0x8000, original_data::str_00611A4C, path.c_str());
        std::error_code error;
        const auto file_size = std::filesystem::file_size(path, error);
        if (error || file_size > UINT32_MAX) {
            log(546, 1, original_data::str_00611A38);
            return 0;
        }
        const auto length = static_cast<std::uint32_t>(file_size);
        std::unique_ptr<std::uint8_t[]> contents(new (std::nothrow) std::uint8_t[length ? length : 1]);
        if (!contents) return 0;
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) {
            log(546, 1, original_data::str_00611A38);
            return 0;
        }
        const auto bytes_read = std::fread(contents.get(), 1, length, file);
        std::fclose(file);
        if (bytes_read != length) {
            log(555, 1, original_data::str_00611A24);
            return 0;
        }
        std::uint32_t compressed = *size;
        if (zlib_compress(cursor, &compressed, contents.get(), length) != 0) {
            log(564, 1, original_data::str_00611A08);
            return 0;
        }
        write_word(entry + offsetof(PackedFile, size), length);
        write_word(entry + offsetof(PackedFile, compressed_size), compressed);
        log(572, 0x8000, original_data::str_006119E8, filename, length, compressed);
        cursor += compressed;
        if (compressed > *size) {
            log(582, 1, original_data::str_00611A60);
            return 0;
        }
        *size -= compressed;
        auto* count = header + offsetof(PackHeader, file_count);
        write_word(count, read_word(count) + 1);
        write_word(payload_size, read_word(payload_size) + compressed);
    }
    const auto count = read_word(header + offsetof(PackHeader, file_count));
    const auto length = read_word(header + offsetof(PackHeader, payload_size));
    log(595, 0x8000, original_data::str_006119CC, count, length);
    *size = length + sizeof(PackHeader);
    return 1;
}

namespace {

int unpack_archive(const char* directory, const void* data, std::size_t length) {
    if (!directory || !*directory || !data || length < sizeof(PackHeader)) return 0;
    const auto* header = static_cast<const std::uint8_t*>(data);
    const auto count = read_word(header + offsetof(PackHeader, file_count));
    const auto payload_size = read_word(header + offsetof(PackHeader, payload_size));
    log(617, 0x8000, original_data::str_00611B04, count, payload_size);
    if (payload_size != length - sizeof(PackHeader) || count > payload_size / sizeof(PackedFile)) return 0;

    const auto base = normalize_path(directory);
    std::error_code error;
    auto* cursor = header + sizeof(PackHeader);
    std::size_t remaining = payload_size;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (remaining < sizeof(PackedFile)) return 0;
        const auto* entry = cursor;
        const auto* filename = reinterpret_cast<const char*>(entry);
        const auto* end = static_cast<const char*>(std::memchr(filename, '\0', sizeof(PackedFile::filename)));
        if (!end || !valid_archive_filename({filename, static_cast<std::size_t>(end - filename)})) return 0;
        cursor += sizeof(PackedFile);
        remaining -= sizeof(PackedFile);
        const auto compressed = read_word(entry + offsetof(PackedFile, compressed_size));
        const auto size = read_word(entry + offsetof(PackedFile, size));
        log(626, 0x8000, original_data::str_00611AE4, filename, compressed, size);
        // A DEFLATE length/distance pair uses at least two bits to produce at
        // most 258 bytes. Reject impossible allocations before inflating.
        if (!compressed || compressed > remaining || size > std::uint64_t{compressed} * 1032) return 0;
        auto inflated = size ? size : 1U;
        std::unique_ptr<std::uint8_t[]> contents(new (std::nothrow) std::uint8_t[inflated]);
        if (!contents || zlib_uncompress(contents.get(), &inflated, cursor, compressed) != 0 ||
            inflated != size) {
            log(654, 1, original_data::str_00611AAC);
            return 0;
        }
        if (index == 0) {
            std::filesystem::create_directories(base, error);
            if (error) return 0;
        }
        const auto output = base / filename;
        const auto status = std::filesystem::symlink_status(output, error);
        if (status.type() != std::filesystem::file_type::not_found &&
            (error || !std::filesystem::is_regular_file(status) ||
             std::filesystem::hard_link_count(output, error) != 1 || error)) return 0;
        const auto path = output.string();
        std::FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) {
            log(644, 1, original_data::str_00611AC8, path.c_str());
            return 0;
        }
        const auto written = std::fwrite(contents.get(), 1, size, file);
        const int close_result = std::fclose(file);
        if (written != size || close_result != 0) {
            log(660, 1, original_data::str_00611A98);
            return 0;
        }
        cursor += compressed;
        remaining -= compressed;
    }
    if (remaining) return 0;
    receive_complete() = 1;
    return 1;
}

} // namespace

int NET_TRANS_unpack(const char* directory, void* data) {
    // This entry point is used with a locally packed buffer. Network input
    // uses unpack_archive directly with ANet's independently known length.
    if (!data) return 0;
    const auto payload_size = read_word(static_cast<const std::uint8_t*>(data) + offsetof(PackHeader, payload_size));
    const std::size_t length = sizeof(PackHeader) + payload_size;
    if (length < payload_size) return 0;
    return unpack_archive(directory, data, length);
}

} // namespace dk
