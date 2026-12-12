#include "pack.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cstdio>
#include <cstring>
#include "error.h"
#include "str.h"
#include "tlog.h"

#include "dk_platform.h"

#include <bit>

namespace dk {
namespace {

struct PackNode {
    PackNode* next;
    std::int32_t handle;
    char path[0x104];
    PackStream* stream;
    std::int32_t count;
    // The allocation continues with count on-disk PackEntry records.
};

struct PackHeader {
    std::uint32_t magic;
    std::uint32_t directory;
    std::uint32_t count;
};

static_assert(sizeof(PackHeader) == 0x0C);
static_assert(offsetof(PackHeader, magic) == 0);
static_assert(offsetof(PackHeader, directory) == 4);
static_assert(offsetof(PackHeader, count) == 8);
static_assert(sizeof(PackEntry) == 0x24);
static_assert(offsetof(PackEntry, name) == 0);
static_assert(offsetof(PackEntry, offset) == 0x1C);
static_assert(offsetof(PackEntry, size) == 0x20);

PackNode* pack_head_storage{};
inline auto& pack_head() noexcept { return pack_head_storage; }
std::int32_t next_handle_storage{};
inline auto& next_handle() noexcept { return next_handle_storage; }
std::int32_t initialized_storage{};
inline auto& initialized() noexcept { return initialized_storage; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline std::int32_t& log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline std::int32_t& error_line() noexcept { return ::dk::g_error_line; }
#ifdef DARKREIGN_RUNTIME_DATA
inline const auto& pack_magic() noexcept { return original_data::pack_magic_initial; }
#else
const std::uint32_t pack_magic_storage = original_data::pack_magic_initial;
inline auto& pack_magic() noexcept { return pack_magic_storage; }
#endif

using Close = int (*)(PackStream*);



void log_message(const char* file, std::int32_t line, const char* format, const char* path) {
    log_file() = file;
    log_line() = line;
    ::dk::tlog(2, format, path);
}

template<class... Args>
[[noreturn]] void report_error(const char* file, std::int32_t line, const char* format, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(4, format, args...);
}

void copy_name(char* dest, const char* src, std::uint32_t count) {
    ::dk::strmcpy(dest, src, count);
}

PackNode* lookup(std::int32_t handle) {
    for (auto* pack = pack_head(); pack; pack = pack->next) {
        if (pack->handle == handle) return pack;
    }
    return nullptr;
}

PackNode* unlink(std::int32_t handle) {
    auto** link = &pack_head();
    while (auto* pack = *link) {
        if (pack->handle == handle) {
            *link = pack->next;
            return pack;
        }
        link = &pack->next;
    }
    return nullptr;
}

void close_pack(PackNode* pack, Close close) {
    close(pack->stream);
    void* allocation = pack;
    dk_free(&allocation);
}

void close_all_packs() {
    const auto close = &std::fclose;
    do {
        log_message(original_data::str_005CF5BC, 0x3F, original_data::str_005CF5E0, pack_head()->path);
        if (auto* pack = unlink(pack_head()->handle)) close_pack(pack, close);
    } while (pack_head());
}

PackEntry* entry_at(PackNode* pack, std::int32_t index) {
    return reinterpret_cast<PackEntry*>(reinterpret_cast<std::uintptr_t>(pack) +
        sizeof(PackNode) + static_cast<std::uint32_t>(index) * sizeof(PackEntry));
}

PackEntry* find_name(PackNode* pack, const char* name) {
    for (std::int32_t i = 0; i < pack->count; ++i) {
        auto* entry = entry_at(pack, i);
        if (::_stricmp(entry->name, name) == 0) return entry;
    }
    return nullptr;
}

void publish_match(PackNode* pack, const PackEntry* entry, PackFileMatch* result) {
    copy_name(result->name, entry->name, sizeof(result->name));
    auto* stream = pack->stream;
    result->stream = stream;
    const auto offset = entry->offset;
    result->offset = offset;
    result->size = entry->size;
    std::fseek(stream, offset, 0);
}

} // namespace

#ifdef DARKREIGN_RUNTIME_DATA
std::uint32_t original_data::RuntimePackMagic() noexcept { return pack_magic(); }
#endif

std::int32_t Pack_Init() {
    if (initialized() && pack_head()) close_all_packs();
    pack_head() = nullptr;
    next_handle() = 0;
    initialized() = 1;
    return 0;
}

std::int32_t Pack_Done() {
    if (pack_head()) close_all_packs();
    initialized() = 0;
    return 0;
}

std::int32_t Pack_Open(const char* path) {
    auto* stream = reinterpret_cast<PackStream*>(::dk::FOPEN(path, original_data::str_005CF608));
    if (!stream) return -1;

    // The original does not check the last two reads. Unread bytes start at zero.
    PackHeader header{};
    if (std::fread(&header.magic, 1, 4, stream) != 4) {
        log_message(original_data::str_005CF60C, 0x57, original_data::str_005CF630, path);
        std::fclose(stream);
        return -1;
    }
    if (header.magic != pack_magic()) {
        log_message(original_data::str_005CF65C, 0x60, original_data::str_005CF680, path);
        std::fclose(stream);
        return -1;
    }

    std::fread(&header.directory, 1, 4, stream);
    std::fread(&header.count, 1, 4, stream);
    const auto count = header.count;
    auto* pack = static_cast<PackNode*>(dk_malloc(sizeof(PackNode) + count * sizeof(PackEntry)));
    pack->next = pack_head();
    pack->handle = next_handle();
    next_handle() = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(next_handle()) + 1U);
    copy_name(pack->path, path, sizeof(pack->path));
    pack->stream = stream;
    pack->count = std::bit_cast<std::int32_t>(count);
    std::fseek(stream, std::bit_cast<std::int32_t>(header.directory), 0);
    if (std::fread(entry_at(pack, 0), sizeof(PackEntry), count, stream) != count) {
        report_error(original_data::str_005CF6A4, 0x77, original_data::str_005CF6C8, path);
    }
    pack_head() = pack;
    return pack->handle;
}

void Pack_Close(std::int32_t handle) {
    if (auto* pack = unlink(handle)) close_pack(pack, &std::fclose);
}

std::int32_t Pack_Find(const char* name, PackFileMatch* result) {
    for (auto* pack = pack_head(); pack; pack = pack->next) {
        if (auto* entry = find_name(pack, name)) {
            publish_match(pack, entry, result);
            return 1;
        }
    }
    return 0;
}

std::int32_t Pack_FindInPackfile(std::int32_t handle, const char* name, PackFileMatch* result) {
    auto* pack = lookup(handle);
    if (!pack) {
        report_error(original_data::str_005CF714, 0xED, original_data::str_005CF738, handle);
    }
    auto* entry = find_name(pack, name);
    if (!entry) return 0;
    publish_match(pack, entry, result);
    return 1;
}

const char* Pack_GetFileName(std::int32_t handle) {
    if (auto* pack = lookup(handle)) return pack->path;
    report_error(original_data::str_005CF760, 0x100, original_data::str_005CF784, handle);
}

PackEntry* Pack_FindEntry(std::int32_t handle, std::int32_t offset, std::uint32_t size) {
    for (auto* pack = pack_head(); pack; pack = pack->next) {
        if (pack->handle != handle) continue;
        const auto count = pack->count;
        for (std::int32_t i = 0; i < count; ++i) {
            auto* entry = entry_at(pack, i);
            if (entry->offset == offset && entry->size == size) return entry;
        }
        report_error(original_data::str_005CF7B0, 0x117, original_data::str_005CF7D4, handle, offset, std::bit_cast<std::int32_t>(size));
    }
    report_error(original_data::str_005CF7F8, 0x11C, original_data::str_005CF81C, handle);
}

} // namespace dk
