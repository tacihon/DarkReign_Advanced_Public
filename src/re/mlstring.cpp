#include "mlstring.h"
#include "dk_globals.h"
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <mmsystem.h>
#endif
#include "debug.h"
#include "tlog.h"

#include "adv_settings.h"
#include "crc32.h"
#include "packman.h"
#include "str.h"

#include <cstring>

namespace dk {
namespace {

MLSTRING_TABLE* tables_storage{};
inline auto& tables() noexcept { return tables_storage; }
inline auto& pack_class_cell() noexcept { return ::dk::localization_pack_class; }
inline std::int32_t& single_byte_text() noexcept { return ::dk::g_latin_fonts; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline std::uint32_t& log_line() noexcept { return reinterpret_cast<std::uint32_t&>(::dk::g_trace_line); }

using Compare = decltype(&MLString_CompareKeys);


template<class... Args>
void log(const char* file, std::uint32_t line, std::uint32_t level, const char* format, Args... args) {
    log_file() = file;
    log_line() = line;
    ::dk::tlog(level, format, args...);
}

void destroy(MLSTRING_TABLE* table) {
    if (table->text_storage) {
        dk_free(&table->text_storage);
    }
    if (table->keys) {
        dk_free(&table->keys);
    }
    void* allocation = table;
    dk_free(&allocation);
}

char* load_text(const char* filename, bool packed, std::uint32_t& size) {
    if (packed) {
        PackManFastFile match;
        if (!PackMan_FastFindInClass(filename, pack_class_cell(), &match)) {
            return nullptr;
        }
        size = match.size;
        void* buffer = dk_malloc(size + 1);
        if (!buffer) {
            log(original_data::str_005D49F0, 129, 1, original_data::str_005D4A18);
        } else if (!PackMan_FastRead(buffer, &match)) {
            dk_free(&buffer);
            log(original_data::str_005D49A4, 121, 1, original_data::str_005D49CC, filename);
        } else {
            static_cast<char*>(buffer)[size] = '\0';
        }
        return static_cast<char*>(buffer);
    }

#ifdef DARKREIGN_RUNTIME_DATA
    const auto stream = posix::OpenAsset(filename, original_data::str_005D48F8);
#else
    const auto stream = std::fopen(filename, original_data::str_005D48F8);
#endif
    if (!stream) {
        return nullptr;
    }
    std::fseek(stream, 0, 2);
    size = static_cast<std::uint32_t>(std::ftell(stream));
    std::fseek(stream, 0, 0);
    void* buffer = dk_malloc(size + 1);
    if (!buffer) {
        log(original_data::str_005D4948, 94, 1, original_data::str_005D4970);
    } else if (std::fread(buffer, size, 1, stream) != 1) {
        dk_free(&buffer);
        log(original_data::str_005D48FC, 86, 1, original_data::str_005D4924, filename);
    } else {
        static_cast<char*>(buffer)[size] = '\0';
    }
    std::fclose(stream);
    return static_cast<char*>(buffer);
}

bool end_of_line(char byte) {
    return byte == '\0' || byte == '\r' || byte == '\n';
}

bool horizontal_space(char byte) {
    return byte == ' ' || byte == '\t';
}

bool digit(char byte) {
    return byte >= '0' && byte <= '9';
}

void read_definition(MLSTRING_KEY& key, char*& cursor, char*& output, std::uint32_t line) {
    while (!end_of_line(*cursor) && *cursor != '"') {
        ++cursor;
    }
    if (end_of_line(*cursor)) {
        log(original_data::str_005D4AE4, 214, 1, original_data::str_005D4B0C, line);
        return;
    }
    auto* start = ++cursor;
    auto* decoded = start;
    bool valid = true;
    while (!end_of_line(*cursor) && *cursor != '"') {
        if (!valid) {
            break;
        }
        const auto byte = static_cast<unsigned char>(*cursor);
        if (!single_byte_text() && byte > 0x7F && (byte < 0xA0 || byte > 0xDF)) {
            *decoded++ = *cursor++;
        } else if (*cursor == '\\') {
            if (!digit(cursor[1])) {
                ++cursor;
            } else if (digit(cursor[2]) && digit(cursor[3])) {
                const auto value = 100 * (cursor[1] - '0') + 10 * (cursor[2] - '0') + (cursor[3] - '0');
                cursor += 3;
                *cursor = static_cast<char>(static_cast<unsigned char>(value));
            } else {
                valid = false;
            }
        }
        *decoded++ = *cursor++;
    }
    if (!valid) {
        log(original_data::str_005D4B3C, 272, 1, original_data::str_005D4B64, line);
    } else if (end_of_line(*cursor)) {
        log(original_data::str_005D4B94, 276, 1, original_data::str_005D4BBC, line);
    } else {
        const auto size = static_cast<std::size_t>(decoded - start);
        std::memmove(output, start, size);
        key.text = output;
        output += size;
        *output++ = '\0';
    }
}

const MLSTRING_KEY* find_key(const char* text, std::uint32_t& crc) {
    crc = CRC32_buff_cont(0, text, static_cast<std::uint32_t>(std::strlen(text)));
    const MLSTRING_KEY key{0, crc, nullptr};
    auto* table = tables();
    if (!table) {
        return nullptr;
    }
    const auto bsearch = &std::bsearch;
    const MLSTRING_KEY* result = nullptr;
    do {
        result = static_cast<const MLSTRING_KEY*>(
            bsearch(&key, table->keys, static_cast<std::size_t>(table->count), sizeof(key), MLString_CompareKeys));
        table = table->next;
    } while (table && !result);
    return result;
}

} // namespace

void MLString_SetPackClass(const std::int32_t* pack_class) {
    if (!pack_class) {
        ::dk::Debug_Assert(35, original_data::str_005D48D0, original_data::str_005D48C8);
    }
    pack_class_cell() = pack_class;
}

void MLString_Init() {
    tables() = nullptr;
}

void MLString_Shutdown() {
    while (auto* table = tables()) {
        tables() = table->next;
        destroy(table);
    }
}

MLSTRING_TABLE* MLString_Open(const char* filename, std::int32_t packed, std::int32_t keep) {
    ::timeGetTime();
    std::uint32_t size = 0;
    auto* text = load_text(filename, packed != 0, size);
    if (!text) {
        return nullptr;
    }

    auto* table = static_cast<MLSTRING_TABLE*>(dk_malloc(sizeof(MLSTRING_TABLE)));
    table->next = tables();
    tables() = table;
    table->keep_on_close_addons = keep;
    table->count = 0;
    table->text_storage = nullptr;
    table->keys = nullptr;

    std::uint32_t count = 0;
    for (auto* hit = static_cast<char*>(std::memchr(text, '#', size)); hit;) {
        ++count;
        ++hit;
        hit = static_cast<char*>(std::memchr(hit, '#', size - static_cast<std::uint32_t>(hit - text)));
    }
    if (count != 0) {
        table->keys = dk_malloc(count * sizeof(MLSTRING_KEY));
        table->count = static_cast<std::int32_t>(count);
        const auto compact_size = MLString_ReadKeys(table, text, size);
        table->text_storage = dk_malloc(compact_size);
        if (compact_size != 0) {
            std::memcpy(table->text_storage, text, compact_size);
        }

        const auto delta = reinterpret_cast<std::uintptr_t>(table->text_storage) - reinterpret_cast<std::uintptr_t>(text);
        auto* keys = static_cast<MLSTRING_KEY*>(table->keys);
        for (std::int32_t i = 0; i < table->count; ++i) {
            // Native rebases every pointer, including the diagnostic Error pointer.
            keys[i].text = reinterpret_cast<const char*>(reinterpret_cast<std::uintptr_t>(keys[i].text) + delta);
        }
        std::qsort(
            keys, static_cast<std::size_t>(table->count), sizeof(MLSTRING_KEY), MLString_CompareKeys);
        for (std::int32_t i = 1; i < table->count; ++i) {
            if (keys[i - 1].crc == keys[i].crc) {
                log(original_data::str_005D4C24, 367, 1, original_data::str_005D4C4C, keys[i - 1].line, keys[i].line);
            }
        }
    }
    void* allocation = text;
    dk_free(&allocation);
    return table;
}

std::uint32_t MLString_ReadKeys(MLSTRING_TABLE* table, char* text, std::uint32_t) {
    auto* keys = static_cast<MLSTRING_KEY*>(table->keys);
    auto* cursor = text;
    auto* output = text;
    std::uint32_t line = 1;
    std::int32_t count = 0;
    while (*cursor && count < table->count) {
        if (*cursor == '#') {
            ++cursor;
            while (!end_of_line(*cursor) && !horizontal_space(*cursor)) {
                ++cursor;
            }
            while (horizontal_space(*cursor)) {
                ++cursor;
            }
            if (end_of_line(*cursor)) {
                log(original_data::str_005D4A4C, 189, 1, original_data::str_005D4A74, line);
            } else {
                const auto* key = cursor;
                while (!end_of_line(*cursor) && !horizontal_space(*cursor)) {
                    ++cursor;
                }
                if (end_of_line(*cursor) || cursor == key) {
                    log(original_data::str_005D4A98, 200, 1, original_data::str_005D4AC0, line);
                } else {
                    const auto crc = CRC32_buff_cont(0, key, static_cast<std::uint32_t>(cursor - key));
                    keys[count].crc = crc;
                    keys[count].text = original_data::str_005D48C0;
                    keys[count].line = line;
                    read_definition(keys[count], cursor, output, line);
                    ++count;
                }
            }
        }
        while (!end_of_line(*cursor)) {
            ++cursor;
        }
        if (*cursor == '\r') {
            ++cursor;
        }
        if (*cursor == '\n') {
            ++cursor;
        }
        ++line;
    }
    table->count = count;
    return static_cast<std::uint32_t>(output - text);
}

std::int32_t MLString_CompareKeys(const void* left, const void* right) {
    const auto lhs = static_cast<const MLSTRING_KEY*>(left)->crc;
    const auto rhs = static_cast<const MLSTRING_KEY*>(right)->crc;
    return (lhs > rhs) - (lhs < rhs);
}

void MLString_Close(MLSTRING_TABLE* table) {
    MLSTRING_TABLE* previous = nullptr;
    for (auto* current = tables(); current && current != table; current = current->next) {
        previous = current;
    }
    if (previous) {
        previous->next = table->next;
    } else {
        tables() = table->next;
    }
    destroy(table);
}

void MLString_CloseAddons() {
    auto* table = tables();
    if (!table) {
        return;
    }
    tables() = nullptr;
    while (table) {
        auto* next = table->next;
        table->next = nullptr;
        if (table->keep_on_close_addons) {
            table->next = tables();
            tables() = table;
        } else {
            destroy(table);
        }
        table = next;
    }

    table = tables();
    tables() = nullptr;
    while (table) {
        auto* next = table->next;
        table->next = tables();
        tables() = table;
        table = next;
    }
}

namespace {
// Advanced: strings replaced in every language. "Quit to Win95" (shell options /
// pre-mission menu) reads "Exit to Windows".
const char* advanced_override(const char* key) {
    if (!key) return nullptr;
    const auto same = [](const char* a, const char* b) {
        for (; *a && *b; ++a, ++b) {
            const char x = (*a >= 'a' && *a <= 'z') ? static_cast<char>(*a - 32) : *a;
            const char y = (*b >= 'a' && *b <= 'z') ? static_cast<char>(*b - 32) : *b;
            if (x != y) return false;
        }
        return *a == *b;
    };
    if (!same(key, "SS_QUIT_TO_WIN95")) return nullptr;
    static const std::string language = adv::GetString("Game", "Language", "en");
    if (language == "ko") return "\x8E""\xF5""\x84""\xEF""\x8E""\xDA""\x88""\xC6"" \x83""\xA7""\x81""\x82""\x82""\xA2";
    if (language == "de") return "Zu Windows beenden";
    if (language == "fr") return "Quitter vers Windows";
    if (language == "es") return "Salir a Windows";
    if (language == "it") return "Esci a Windows";
    if (language == "pt") return "Sair para o Windows";
    return "Exit to Windows";
}
} // namespace

std::int32_t MLString_KeyLookup(const char* key, char* output, std::uint32_t capacity, std::int32_t log_missing) {
    if (const auto* text = advanced_override(key)) {
        strmcpy(output, text, capacity);
        return 1;
    }
    std::uint32_t crc;
    const auto* match = find_key(key, crc);
    strmcpy(output, match ? match->text : original_data::str_005D48B4, capacity);
    if (!match && log_missing) {
        log(original_data::str_005D4C7C, 543, 2, original_data::str_005D4CA4, crc, key);
    }
    return match != nullptr;
}

const char* MLString_KeyLookupPtr(const char* key, std::int32_t log_missing) {
    if (const auto* text = advanced_override(key)) return text;
    std::uint32_t crc;
    if (const auto* match = find_key(key, crc)) {
        return match->text;
    }
    if (log_missing) {
        log(original_data::str_005D4CC0, 569, 2, original_data::str_005D4CE8, crc, key);
    }
    return original_data::str_005D48B4;
}

const char* MLString_KeyLookupPtrDef(const char* key, std::int32_t log_missing, const char* fallback) {
    if (const auto* text = advanced_override(key)) return text;
    std::uint32_t crc;
    if (const auto* match = find_key(key, crc)) {
        return match->text;
    }
    if (log_missing) {
        log(original_data::str_005D4D04, 594, 2, original_data::str_005D4D2C, crc, key, fallback);
    }
    return fallback;
}

} // namespace dk
