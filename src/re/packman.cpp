#include "packman.h"
#include "dk_globals.h"
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <cstdio>
#include <cstring>
#include "debug.h"
#include "str.h"
#include "tlog.h"
#include "utils.h"

#include "crc32.h"
#include "dk_platform.h"

#include <bit>

namespace dk {

struct PackManFile {
    std::uint32_t flags;
    PackStream* stream;
    std::int32_t handle;
    std::uint32_t position;
    std::int32_t offset;
    std::uint32_t size;
    std::int32_t clipped;
};


namespace {

using Int = std::int32_t;
using Word = std::uint32_t;

struct PackLink {
    Int handle;
    Int class_id;
    PackLink* next;
};

struct PackClass {
    char name[0x20];
    Int registered;
    PackLink* head;
};


constexpr Int kClassCount = 0x14;
constexpr Word kPathSize = 0x104;
constexpr Word kPacked = 1;
constexpr Word kLoose = 2;

PackClass classes_storage[kClassCount]{};
inline auto& classes() noexcept { return classes_storage; }
PackFileMatch pak_match_storage{};
inline auto& pak_match() noexcept { return pak_match_storage; }
Int initialized_storage{};
inline auto& initialized() noexcept { return initialized_storage; }
Int pak_is_packed_storage{};
inline auto& pak_is_packed() noexcept { return pak_is_packed_storage; }
inline auto& definition_text_dir() noexcept { return ::dk::tactics_save_state.definition_root; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline Int& log_line() noexcept { return ::dk::g_trace_line; }




template<class... Args>
void log(Int level, const char* file, Int line, const char* format, Args... args) {
    log_file() = file;
    log_line() = line;
    ::dk::tlog(level, format, args...);
}

void make_name(char* output, const char* root, const char* name,
               const char* part1, const char* part2, const char* part3) {
    ::dk::Utils_MakeFN(output, root, part1, part2,
                                  name, part3);
}

char* copy_name(char* output, const char* name, Word capacity) {
    return ::dk::strmcpy(output, name, capacity);
}

// Native inline strlen (including use of the terminator during basename scans).
template<class Char>
Char* end_of(Char* text) {
    while (*text) ++text;
    return text;
}

template<class Char>
Char* last_backslash(Char* text) {
    auto* p = end_of(text);
    while (p != text && *p != '\\') --p;
    return p;
}

const char* basename(const char* path) {
    auto* separator = last_backslash(path);
    return *separator == '\\' ? separator + 1 : separator;
}

const char* log_path(const char* path) {
    const auto* game_dir = tactics_save_state.data_directory;
    const auto size = static_cast<Word>(end_of(game_dir) - game_dir);
    // The native log drops the matching prefix AND one following byte.
    if (::_strnicmp(game_dir, path, size) == 0) {
        return path + (end_of(game_dir) - game_dir) + 1;
    }
    return path;
}

bool valid_class(Int id) {
    return id >= 0 && id < kClassCount;
}

Int find_class(const char* name) {
    for (Int i = 0; i < kClassCount; ++i) {
        // Intentionally also compares unregistered slots.
        if (::_stricmp(name, classes()[i].name) == 0) return i;
    }
    log(2, original_data::str_005EB5C0, 0x1A7, original_data::str_005EB5E4, name);
    return -1;
}

void release(void* allocation) {
    dk_free(&allocation);
}

void close_links(PackLink* link) {
    while (link) {
        auto* next = link->next;
        Pack_Close(link->handle);
        release(link);
        link = next;
    }
}

PackLink* find_in_class(Int id, const char* name, PackFileMatch& match) {
    for (auto* link = classes()[id].head; link; link = link->next) {
        if (Pack_FindInPackfile(link->handle, name, &match)) return link;
    }
    return nullptr;
}

} // namespace

std::int32_t PackMan_Init() {
    Pack_Init();
    for (auto& entry : classes()) {
        entry.registered = 0;
        entry.name[0] = '\0';
        entry.head = nullptr;
    }
    initialized() = 1;
    return 1;
}

std::int32_t PackMan_Done() {
    for (auto& entry : classes()) {
        if (!entry.registered) continue;
        close_links(entry.head);
        entry.registered = 0;
    }
    initialized() = 0;
    return Pack_Done();
}

std::int32_t PackMan_RegisterClass(const char* name, Int* class_id) {
    for (Int i = 0; i < kClassCount; ++i) {
        auto& entry = classes()[i];
        if (entry.registered) continue;
        entry.registered = 1;
        entry.head = nullptr;
        copy_name(entry.name, name, sizeof(entry.name));
        *class_id = i;
        log(8, original_data::str_005EB360, 0x91, original_data::str_005EB384, name);
        return 1;
    }
    log(1, original_data::str_005EB39C, 0x95, original_data::str_005EB3C0, name);
    return 0;
}

std::int32_t PackMan_AddConfig(const char* root, const char* config) {
    char filename[kPathSize];
    char sections[0x400];
    char packs[0x1000];
    make_name(filename, root, config, original_data::str_005EB3E0, original_data::str_005EB3DC, original_data::str_005EB3D8);
    if (std::bit_cast<Int>(::GetPrivateProfileStringA(
            nullptr, nullptr, original_data::str_005EB3E4, sections, sizeof(sections), filename)) > 0) {
        auto* section = sections;
        do {
            if (::_stricmp(section, original_data::str_005EB3E8) == 0) {
                PackMan_ParseSetupSection(root, config);
            } else if (std::bit_cast<Int>(::GetPrivateProfileStringA(
                    section, original_data::str_005EB3F4, original_data::str_005EB3F0,
                    packs, sizeof(packs), filename)) > 0) {
                for (auto* pack = std::strtok(packs, original_data::str_005EB3FC);
                     pack; pack = std::strtok(nullptr, original_data::str_005EB400)) {
                    const auto index = find_class(section);
                    if (index >= 0) PackMan_AddPackFile(root, pack, &index);
                }
            }
            section = end_of(section) + 1;
        } while (*section);
    }
    return 1;
}

std::int32_t PackMan_AddPackFile(const char* root, const char* name, const Int* class_id) {
    if (!valid_class(*class_id)) {
        log(1, original_data::str_005EB404, 0xE7, original_data::str_005EB428, *class_id);
        return 0;
    }
    if (!classes()[*class_id].registered) {
        log(1, original_data::str_005EB444, 0xEC, original_data::str_005EB468, *class_id);
        return 0;
    }
    char path[kPathSize];
    PackMan_MakeFullPath(root, name, path, sizeof(path));
    auto& entry = classes()[*class_id];
    const auto handle = Pack_Open(path);
    if (handle != -1) {
        auto* link = static_cast<PackLink*>(dk_malloc(sizeof(PackLink)));
        link->handle = handle;
        link->class_id = *class_id;
        link->next = entry.head;
        log_file() = original_data::str_005EB48C;
        log_line() = 0x105;
        entry.head = link;
        ::dk::tlog(4, original_data::str_005EB4B0, entry.name, log_path(path));
        return 1;
    }
    log_file() = original_data::str_005EB4C4;
    log_line() = 0x109;
    ::dk::tlog(8, original_data::str_005EB4E8, log_path(path));
    return 0;
}

std::int32_t PackMan_ClearClassPacks(const Int* class_id) {
    if (!valid_class(*class_id)) {
        log(1, original_data::str_005EB4F8, 0x113, original_data::str_005EB51C, *class_id);
        return 0;
    }
    if (!classes()[*class_id].registered) {
        log(1, original_data::str_005EB538, 0x118, original_data::str_005EB55C, *class_id);
        return 0;
    }
    close_links(classes()[*class_id].head);
    classes()[*class_id].head = nullptr;
    return 1;
}

std::int32_t PackMan_ParseSetupSection(const char* root, const char* config) {
    char path[kPathSize];
    char list[0x1000];
    make_name(path, root, config, original_data::str_005EB588, original_data::str_005EB584, original_data::str_005EB580);
    if (std::bit_cast<Int>(::GetPrivateProfileStringA(
            original_data::str_005EB598, original_data::str_005EB590, original_data::str_005EB58C,
            list, sizeof(list), path)) > 0) {
        for (auto* name = std::strtok(list, original_data::str_005EB5A0);
             name; name = std::strtok(nullptr, original_data::str_005EB5A4)) {
            PackMan_MakeFullPath(root, name, path, sizeof(path));
            auto* separator = last_backslash(path);
            if (*separator == '\\') {
                *separator = '\0';
                PackMan_AddConfig(path, separator + 1);
            } else {
                PackMan_AddConfig(root, separator);
            }
            // The executable shares CRT strtok state across recursive loads.
        }
    }
    return 1;
}

char* PackMan_MakeFullPath(const char* root, const char* name, char* output, Word capacity) {
    if (*name == '$') {
        const auto compare = &::_strnicmp;
        const char* prefix = nullptr;
        Word skip = 0;
        Word copy_capacity = kPathSize;
        if (compare(name, original_data::str_005B22E8, 5) == 0) {
            prefix = tactics_save_state.data_directory;
            skip = 5;
            copy_capacity = capacity;
        } else if (compare(name, original_data::str_005B2300, 5) == 0) {
            prefix = tactics_save_state.installation_directory;
            skip = 5;
        } else if (compare(name, original_data::str_005B22F0, 7) == 0) {
            prefix = definition_text_dir();
            skip = 7;
        } else if (compare(name, original_data::str_005B22F8, 4) == 0) {
            prefix = tactics_save_state.ai_directory;
            skip = 4;
        }
        if (skip) {
            std::strncpy(output, prefix, copy_capacity);
            return std::strncat(output, name + skip, capacity);
        }
        char path[kPathSize];
        make_name(path, root, name, original_data::str_005EB5B0, original_data::str_005EB5AC, original_data::str_005EB5A8);
        return copy_name(output, path, capacity);
    }
    char path[kPathSize];
    make_name(path, root, name, original_data::str_005EB5BC, original_data::str_005EB5B8, original_data::str_005EB5B4);
    return copy_name(output, path, capacity);
}

std::int32_t PackMan_AddPackFileByClassname(const char* root, const char* name, const char* class_name) {
    const auto index = find_class(class_name);
    if (index < 0) return 0;
    return PackMan_AddPackFile(root, name, &index);
}

PackManFile* PackMan_OpenFile(const char* path, const Int* class_id) {
    if (!class_id) return nullptr;
    if (!valid_class(*class_id)) {
        log(1, original_data::str_005EB604, 0x1C6, original_data::str_005EB628, *class_id);
        return nullptr;
    }
    if (!classes()[*class_id].registered) {
        log(1, original_data::str_005EB644, 0x1CB, original_data::str_005EB668, *class_id);
        return nullptr;
    }
    const auto* name = basename(path);
    PackFileMatch match;
    if (auto* link = find_in_class(*class_id, name, match)) {
        auto* result = static_cast<PackManFile*>(dk_malloc(sizeof(PackManFile)));
        result->flags = kPacked;
        result->stream = match.stream;
        result->handle = link->handle;
        result->position = 0;
        result->offset = match.offset;
        result->size = match.size;
        result->clipped = 0;
        return result;
    }
#ifdef DARKREIGN_RUNTIME_DATA
    auto* stream = posix::OpenAsset(path, original_data::str_005EB68C);
#else
    auto* stream = std::fopen(path, original_data::str_005EB68C);
#endif
    if (!stream) {
        log(8, original_data::str_005EB690, 0x1FE, original_data::str_005EB6B4, path);
        return nullptr;
    }
    auto* result = static_cast<PackManFile*>(dk_malloc(sizeof(PackManFile)));
    result->flags = kLoose;
    result->stream = stream;
    return result;
}

void PackMan_CloseFile(PackManFile* file) {
    if (file->flags & kPacked) {
        release(file);
    } else if (file->flags & kLoose) {
        std::fclose(file->stream);
        release(file);
    }
}

std::uint32_t PackMan_ReadFile(void* dest, Word count, PackManFile* file) {
    const auto flags = file->flags;
    if (flags & kPacked) {
        const auto offset = std::bit_cast<Int>(static_cast<Word>(file->offset) + file->position);
        if (std::ftell(file->stream) != offset) {
            std::fseek(file->stream, offset, 0);
        }
        const Word remain = file->size - file->position;
        if (count > remain) {
            file->clipped = 1;
            count = remain;
        }
        const auto read = static_cast<Word>(std::fread(dest, 1, count, file->stream));
        file->position += read;
        return read;
    }
    if (flags & kLoose) return static_cast<Word>(std::fread(dest, 1, count, file->stream));
    return flags;
}

std::uint32_t PackMan_FileLen(const PackManFile* file) {
    const auto flags = file->flags;
    if (flags & kPacked) return file->size;
    if (flags & kLoose) {
        const auto tell = &std::ftell;
        const auto position = tell(file->stream);
        std::fseek(file->stream, 0, 2);
        const auto length = tell(file->stream);
        std::fseek(file->stream, position, 0);
        return static_cast<Word>(length);
    }
    return flags;
}

const char* PackMan_GetPackFileName(const PackManFile* file) {
    if (file) return file->flags & kPacked ? Pack_GetFileName(file->handle) : "";
    log(1, original_data::str_005EB6C8, 0x254, original_data::str_005EB6EC);
    return nullptr;
}

std::int32_t PackMan_FastFindInClass(const char* path, const Int* class_id, PackManFastFile* result) {
    if (!valid_class(*class_id)) {
        log(1, original_data::str_005EB700, 0x264, original_data::str_005EB724, *class_id);
        return 0;
    }
    if (!classes()[*class_id].registered) {
        log(1, original_data::str_005EB740, 0x269, original_data::str_005EB764, *class_id);
        return 0;
    }
    const auto* name = basename(path);
    PackFileMatch match;
    auto* link = find_in_class(*class_id, name, match);
    if (!link) return 0;
    result->handle = link->handle;
    result->stream = match.stream;
    result->offset = match.offset;
    result->size = match.size;
    return 1;
}

std::int32_t PackMan_FastRead(void* dest, const PackManFastFile* file) {
    if (!file) return 0;
    std::fseek(file->stream, file->offset, 0);
    const auto read = std::fread(dest, 1, file->size, file->stream);
    return read == file->size;
}

const char* PackMan_FastGetFileName(const PackManFastFile* file) {
    const auto* entry = Pack_FindEntry(file->handle, file->offset, file->size);
    return entry ? entry->name : nullptr;
}

std::int32_t PackMan_GetTerrainDir(const char* root, const char* config, const char* terrain,
                                              char* output, Word capacity) {
    char path[kPathSize];
    char keys[0x1000];
    char value[0x400];
    make_name(path, root, config, original_data::str_005EB790, original_data::str_005EB78C, original_data::str_005EB788);
    if (std::bit_cast<Int>(::GetPrivateProfileStringA(
            original_data::str_005EB798, nullptr, original_data::str_005EB794, keys, sizeof(keys), path)) <= 0) {
        return 0;
    }
    auto* key = keys;
    do {
        if (::_stricmp(terrain, key) == 0 &&
            std::bit_cast<Int>(::GetPrivateProfileStringA(
                original_data::str_005EB7A8, key, original_data::str_005EB7A4, value, sizeof(value), path)) > 0) {
            PackMan_MakeFullPath(original_data::str_005EB7B4, value, output, capacity);
            // Native reads the byte before the terminator even for an empty path.
            auto* last = reinterpret_cast<char*>(reinterpret_cast<std::uintptr_t>(end_of(output)) - 1U);
            if (*last == '\\') {
                last = reinterpret_cast<char*>(reinterpret_cast<std::uintptr_t>(end_of(output)) - 1U);
                *last = '\0';
            }
            return 1;
        }
        key = end_of(key) + 1;
    } while (*key);
    return 0;
}

std::uint32_t PackMan_CRC_Class(const Int* class_id) {
    if (!class_id) {
        ::dk::Debug_Assert(0x2D5, original_data::str_005EB7C0, original_data::str_005EB7B8);
    }
    Word crc = 0;
    auto* link = classes()[*class_id].head;
    // The native back-edge tests the same node; it never advances the list.
    while (link) {
        if (const auto* name = Pack_GetFileName(link->handle)) crc = CRC32_file_cont(crc, name);
    }
    return crc;
}

std::int32_t PackMan_AddPrivatePack(const char* path, Int* handle) {
    *handle = Pack_Open(path);
    return *handle != -1;
}

std::int32_t PackMan_ClosePrivatePack(Int handle) {
    Pack_Close(handle);
    return 1;
}

std::uint32_t PackMan_ReadPrivateData(void* dest, Word count, const char* name, Int handle) {
    PackFileMatch match;
    if (!Pack_FindInPackfile(handle, name, &match)) return 0;
    if (count > match.size) count = match.size;
    return static_cast<Word>(std::fread(dest, 1, count, match.stream));
}

PackStream* pak_open(const char* path, const char* mode) {
    if (Pack_Find(basename(path), &pak_match())) {
        pak_is_packed() = 1;
        return pak_match().stream;
    }
#ifdef DARKREIGN_RUNTIME_DATA
    return posix::OpenAsset(path, mode);
#else
    return std::fopen(path, mode);
#endif
}

std::int32_t pak_close(PackStream* stream) {
    if (pak_is_packed()) {
        const auto fileno = &::_fileno;
        const auto active = fileno(pak_match().stream);
        const auto requested = fileno(stream);
        if (active == requested) {
            pak_is_packed() = 0;
            return requested;
        }
    }
    return std::fclose(stream);
}

} // namespace dk
