#include "utils.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif
#include "error.h"
#include "tlog.h"

#include "dk_platform.h"
#include "dk_structs.h"
#include "str.h"

#include <cstdarg>
#ifdef _WIN32
#include <intrin.h>
#endif

namespace dk {
namespace {

using Word = std::int32_t;
using Size = std::uint32_t;
using Stream = _iobuf;

struct NativeTm {
    Word sec, min, hour, day, month, year, weekday, yearday, dst;
};

struct NativeStreamPrefix {
    char* cursor;
    Word count;
    char* buffer;
    Word flags;
};



inline const char*& utils_error_file() noexcept { return ::dk::g_error_file; }
inline Word& utils_error_line() noexcept { return reinterpret_cast<Word&>(::dk::g_error_line); }
inline const char*& utils_log_file() noexcept { return ::dk::g_trace_file; }
inline Word& utils_log_line() noexcept { return reinterpret_cast<Word&>(::dk::g_trace_line); }



constexpr Word add(Word a, Word b) {
    return static_cast<Word>(static_cast<Size>(a) + static_cast<Size>(b));
}

constexpr Word sub(Word a, Word b) {
    return static_cast<Word>(static_cast<Size>(a) - static_cast<Size>(b));
}

template<class Char>
Char* at(Char* base, Size offset) {
    return reinterpret_cast<Char*>(reinterpret_cast<std::uintptr_t>(base) + offset);
}

Size length(const char* text) {
    Size count = 0;
    while (text[count] != '\0') {
        ++count;
    }
    return count;
}

Size copy_bytes(char* dst, const char* src, Size count) {
#ifdef _WIN32
    __movsd(reinterpret_cast<unsigned long*>(dst), reinterpret_cast<const unsigned long*>(src),
            count / 4U);
    const auto done = count & ~3U;
    __movsb(reinterpret_cast<unsigned char*>(dst + done),
            reinterpret_cast<const unsigned char*>(src + done), count & 3U);
#else
    Size offset = 0;
    for (; count - offset >= 4; offset += 4) {
        std::uint32_t word;
        std::memcpy(&word, src + offset, sizeof(word));
        std::memcpy(dst + offset, &word, sizeof(word));
    }
    for (; offset < count; ++offset) dst[offset] = src[offset];
#endif
    return count;
}

Size copy_string(char* dst, const char* src) {
    return copy_bytes(dst, src, length(src) + 1U);
}

void append(char* dst, const char* src) {
    const auto count = length(src) + 1U;
    copy_bytes(dst + length(dst), src, count);
}

Word print_datetime(Word timestamp, char* output) {
    const __time32_t value = timestamp;
    const auto* tm = ::_localtime32(&value);
    return std::sprintf(output, original_data::str_005D4554, tm->tm_mday, add(tm->tm_mon, 1),
                                     add(tm->tm_year, 1900), tm->tm_hour, tm->tm_min, tm->tm_sec);
}

const char* crt_error() {
    return std::strerror(errno);
}

bool native_space(const char* character) {
    return std::isspace(static_cast<unsigned char>(*character)) != 0;
}

bool eof_flag(Stream* stream) {
    return std::feof(stream) != 0;
}

const char* path_separator(const char* text) {
    const auto find = static_cast<const char*(*)(const char*, int)>(&std::strrchr);
    const auto* separator = find(text, '\\');
    return separator ? separator : find(text, ':');
}

Size scan_legacy_separator(const char* text) {
    // getfilename/getpath skip the last byte and do not test offset zero.
    for (auto i = length(text) - 2U; i != 0; --i) {
        if (*at(text, i) == '\\') {
            return i;
        }
    }
    return 0;
}

bool dot_entry(const char* name) {
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

void trim_after_slash(char* path) {
    const_cast<char*>(std::strrchr(path, '\\'))[1] = '\0';
}

void branch_log(const char* file, Word line, const char* message, const char* path) {
    utils_log_file() = file;
    utils_log_line() = line;
    ::dk::tlog(2, message, path);
}

} // namespace

Word convert_datetime_to_str(Word timestamp, char* output) {
    return print_datetime(timestamp, output);
}

Word convert_date_month(char* output, const char* input) {
    if (static_cast<Word>(length(input)) < 10) {
        *output = '\0';
        return -1;
    }
    char day[4], month[4], year[8], rest[64];
    strlcpy(day, input, 2);
    strlcpy(month, input + 3, 2);
    strlcpy(year, input + 6, 4);
    copy_string(rest, input + 10);
    const auto month_index = static_cast<Size>(std::atoi(month)) - 1U;
    if (month_index > 11U) {
        return -1;
    }
    copy_bytes(month, original_data::short_month_names[month_index].data(), sizeof(month));
    std::sprintf(output, original_data::str_005D45A4, day, month, year, rest);
    return 0;
}

void convert_long_to_binary_string(Size value, char* output) {
    for (Size mask = 0x80000000U; mask != 0; mask >>= 1) {
        *output++ = (value & mask) ? '1' : '0';
    }
    *output = '\0';
}

Word convert_str_to_datetime(const char* input, Word* timestamp) {
    std::tm tm{};
    tm.tm_isdst = -1;
    std::sscanf(input, original_data::str_005D45B0, &tm.tm_mday, &tm.tm_mon, &tm.tm_year,
                             &tm.tm_hour, &tm.tm_min, &tm.tm_sec);
    tm.tm_mon = sub(tm.tm_mon, 1);
    tm.tm_year = sub(tm.tm_year, 1900);
    *timestamp = ::_mktime32(&tm);
    return *timestamp;
}

char* create_fullname(const char* name, const char* base, const char* middle) {
    auto* output = static_cast<char*>(dk_malloc(0x100U));
    const auto print = &std::sprintf;
    if (*middle != '\0') {
        print(output, original_data::str_005D45D0, base, middle, name);
    } else {
        print(output, original_data::str_005D45F4, base, name);
    }
    return output;
}

Word datestr(Word day, Word month, Word year, char* output, Word include_weekday) {
    std::tm tm{};
    tm.tm_mday = day;
    tm.tm_mon = sub(month, 1);
    tm.tm_year = sub(year, 1900);
    tm.tm_isdst = -1;
    ::_mktime32(&tm);
    const char* suffix = original_data::str_005D4608;
    if (day != 11 && day != 12) {
        switch (day % 10) {
        case 1: suffix = original_data::str_005D4610; break;
        case 2: suffix = original_data::str_005D4618; break;
        case 3: suffix = day == 13 ? original_data::str_005D461C : original_data::str_005D4620; break;
        default: suffix = original_data::str_005D4624; break;
        }
    }
    char ordinal[3];
    copy_bytes(ordinal, suffix, sizeof(ordinal));
    const auto* month_text = original_data::month_names[month].data();
    const auto print = &std::sprintf;
    if (include_weekday) {
        const auto* weekday = original_data::weekday_names[tm.tm_wday].data();
        print(output, original_data::str_005D4628, weekday, day, ordinal, month_text, year);
    } else {
        print(output, original_data::str_005D4640, day, ordinal, month_text, year);
    }
    return 0;
}

void error_log(const char* format, ...) {
    char message[2048]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message) - 1, format, args); // Leave room for the newline.
    va_end(args);
    const auto now = ::_time32(nullptr);
    const auto* tm = ::_localtime32(&now);
    char timestamp[32];
    std::strftime(timestamp, 31U, original_data::str_005D4650, tm);
    const auto size = length(message);
    if (message[size == 0 ? 0 : size - 1U] != '\n') {
        copy_bytes(message + length(message), original_data::str_005D465C, 2U);
    }
    auto* stream = std::fopen(original_data::str_005D4664, original_data::str_005D4660);
    std::fprintf(stream, original_data::str_005D4670, timestamp, message);
    std::fclose(stream);
}

void util_fatal_error(const char* message, Word code) {
    utils_error_file() = original_data::str_005D4678;
    utils_error_line() = 0x1AB;
    ::dk::_error(4, original_data::str_005D469C, message, code);
}

char* fgets_rm_nl(char* output, Word size, Stream* stream) {
    auto* result = std::fgets(output, size, stream);
    if (result) {
        const auto used = length(output);
        if (used != 0 && output[used - 1U] == '\n') {
            output[used - 1U] = '\0';
        }
    }
    return result;
}

Word file_exists(const char* path) {
    return ::_access(path, 0) == 0;
}

char* find_on_path(const char* name) {
    const auto* path = std::getenv(original_data::str_005D46AC);
    if (!path) {
        return nullptr;
    }
    void* result = dk_malloc(0x100U);
    Size start = 0;
    for (Size i = 0; i < length(path); ++i) {
        if (path[i] == ';' || path[i] == '\0') {
            char part[256];
            copy_string(part, path + start);
            part[i - start] = '\0';
            std::sprintf(static_cast<char*>(result), original_data::str_005D46B4, part, name);
            if (::_access(static_cast<char*>(result), 0) == 0) {
                return static_cast<char*>(result);
            }
            start = i + 1U;
        }
    }
    dk_free(&result);
    return nullptr;
}

Word form_fullname(const char* name, const char* path, char* output, Size capacity) {
    const auto path_length = length(path);
    void* temporary = dk_malloc(path_length + length(name) + 8U);
    if (!temporary) {
        *output = '\0';
        return 0;
    }
    // Native skips formatting for an empty path and still copies this allocation.
    if (path_length != 0) {
        const auto last = path[path_length - 1U];
        std::sprintf(static_cast<char*>(temporary),
            last == '\\' || last == ':' ? original_data::str_005D46BC : original_data::str_005D46C4, path, name);
    }
    strmcpy(output, static_cast<const char*>(temporary), capacity);
    dk_free(&temporary);
    return 1;
}

Word fputs_add_nl(const char* text, Stream* stream) {
    const auto size = length(text);
    void* allocation = dk_malloc(size + 2U);
    auto* line = static_cast<char*>(allocation);
    copy_string(line, text);
    line[size] = '\n';
    line[size + 1U] = '\0';
    const auto result = std::fputs(line, stream);
    dk_free(&allocation);
    return result == -1 ? -1 : 0;
}

Word get_parm(Word argc, const char* const* argv, const char* name, char* output,
                         Size capacity) {
    const auto size = length(name);
    const auto compare = &::_strnicmp;
    for (Word i = 1; i < argc; ++i) {
        if (compare(argv[i], name, size) == 0) {
            strmcpy(output, argv[i] + size, capacity);
            return 1;
        }
    }
    return 0;
}

Word get_system_date_time(char* output) {
    __time32_t now;
    ::_time32(&now);
    return print_datetime(now, output);
}

Word get_system_time(char* output) {
    __time32_t now;
    ::_time32(&now);
    const auto* tm = ::_localtime32(&now);
    return std::sprintf(output, original_data::str_005D46CC, tm->tm_hour, tm->tm_min, tm->tm_sec);
}

Size getfilename(const char* path, char* output) {
    const auto separator = scan_legacy_separator(path);
    return copy_string(output, separator ? at(path, separator + 1U) : path);
}

void getpath(const char* filename, char* output) {
    copy_string(output, filename);
    const auto separator = scan_legacy_separator(output);
    *at(output, separator ? separator + 1U : 0U) = '\0';
}

Word ini_file_get_entry_int(const char* filename, const char* section, const char* key,
                                       Word* output) {
    char text[32];
    auto value = *output;
    const auto found = ini_file_get_entry_string(filename, section, key, text, sizeof(text));
    if (found) {
        value = std::strtol(text, nullptr, 0);
    }
    *output = value;
    return found != 0;
}

Word ini_file_get_entry_long(const char* filename, const char* section, const char* key,
                                        Word* output) {
    char text[32];
    if (!ini_file_get_entry_string(filename, section, key, text, sizeof(text))) {
        return 0;
    }
    *output = std::strtol(text, nullptr, 0);
    return 1;
}

Word ini_file_get_entry_string(const char* filename, const char* section, const char* key,
                                          char* output, Size capacity) {
    auto* stream = std::fopen(filename, original_data::str_005D46DC);
    if (!stream) {
        error_log(original_data::str_005D46E0, filename, crt_error());
        return 0;
    }
    Word end;
    if (!ini_file_get_section(stream, section, &end)) {
        return 0; // Native does not close the stream on this edge.
    }
    const auto key_length = length(key);
    char line[256];
    Word found = 0;
    while (std::fgets(line, sizeof(line), stream)) {
        if (::_strnicmp(line, key, key_length) == 0) {
            found = 1;
            auto* value = line + key_length;
            while (native_space(value) && *value != '\0') {
                ++value;
            }
            if (*value == '=') {
                ++value;
            }
            strmcpy(output, value, capacity);
            strtrim(output, output);
        }
        if (std::ftell(stream) >= end || found) {
            break;
        }
    }
    std::fclose(stream);
    return found;
}

Word ini_file_get_entry_ulong(const char* filename, const char* section, const char* key,
                                         Size* output) {
    char text[32];
    if (!ini_file_get_entry_string(filename, section, key, text, sizeof(text))) {
        return 0;
    }
    *output = std::strtoul(text, nullptr, 0);
    return 1;
}

Word ini_file_get_section(Stream* stream, const char* section, Word* end) {
    const auto size = length(section) + 2U;
    void* bracketed = dk_malloc(size + 1U);
    if (!bracketed) {
        return 0;
    }
    std::rewind(stream);
    std::sprintf(static_cast<char*>(bracketed), original_data::str_005D4704, section);
    const auto get = &std::fgets;
    char line[256];
    bool found = false;
    while (!eof_flag(stream) && get(line, sizeof(line), stream)) {
        if (::_strnicmp(line, static_cast<const char*>(bracketed), size) == 0) {
            found = true;
            break;
        }
    }
    dk_free(&bracketed);
    if (!found) {
        return 0;
    }

    const auto tell = &std::ftell;
    const auto start = tell(stream);
    while (!eof_flag(stream)) {
        if (get(line, sizeof(line), stream) &&
            std::strncmp(line, original_data::str_005D470C, 1U) == 0) {
            break;
        }
    }
    const auto finish = tell(stream);
    if (std::fseek(stream, start, 0) != 0) {
        error_log(original_data::str_005D4710, crt_error());
        return 0;
    }
    *end = finish;
    return 1;
}

void Utils_MakeFN(char* output, const char* root, const char* part1, const char* part2,
                             const char* part3, const char* suffix) {
    *output = '\0';
    if (root && *root) {
        copy_string(output, root);
    }
    const char* parts[]{part1, part2, part3};
    for (Size i = 0; i < 3; ++i) {
        if (parts[i] && *parts[i]) {
            if (*output) {
                const auto used = length(output);
                if (output[used - 1U] != '\\' && output[used - 1U] != ':') {
                    copy_bytes(output + used, original_data::path_separators[i].data(), 2U);
                }
            }
            append(output, parts[i]);
        }
    }
    if (suffix) {
        append(output, suffix);
    }
}

Size noext(char* filename) {
    Size i = 0;
    while (filename[i] != '\0') {
        if (filename[i] == '.' || filename[i] == ' ') {
            filename[i] = '\0';
            break;
        }
        ++i;
    }
    return i;
}

void pardir(char* path) {
    for (auto i = static_cast<Word>(length(path) - 2U); i >= 0; --i) {
        if (path[i] == '\\') {
            path[i + 1] = '\0';
            return;
        }
    }
}

void shell_sort_ulong(Size* values, Word count) {
    for (Word gap = count / 2; gap > 0; gap /= 2) {
        for (Word i = gap; i < count; ++i) {
            for (Word j = i - gap; j >= 0 && values[j + gap] < values[j]; j -= gap) {
                const auto previous = values[j];
                values[j] = values[j + gap];
                values[j + gap] = previous;
            }
        }
    }
}

void time_str(char* output) {
    __time32_t now;
    ::_time32(&now);
    copy_string(output, ::_ctime32(&now));
    *at(output, length(output) - 1U) = '\0';
}

Word timestr(Word hour, Word minute, char* output, Word oclock) {
    const Word status = (hour < 0 || hour > 23 || minute < 0 || minute > 59) ? -1 : 0;
    char minute_text[32], hour_text[32];
    const auto print = &std::sprintf;
    if (minute > 30) {
        hour = add(hour, 1);
        if (hour > 23) {
            hour = 0;
        }
        if (minute == 45) {
            copy_string(minute_text, original_data::str_005D473C);
        } else if (minute == 59) {
            copy_string(minute_text, original_data::str_005D474C);
        } else {
            print(minute_text, original_data::str_005D475C, sub(60, minute));
        }
    } else {
        switch (minute) {
        case 0: copy_string(minute_text, original_data::str_005D476C); break;
        case 1: copy_string(minute_text, original_data::str_005D4778); break;
        case 15: copy_string(minute_text, original_data::str_005D4784); break;
        case 30: copy_string(minute_text, original_data::str_005D4794); break;
        default: print(minute_text, original_data::str_005D47A0, minute); break;
        }
    }
    if (hour == 0) {
        copy_string(hour_text, original_data::str_005D47B4);
    } else if (hour == 12) {
        copy_string(hour_text, original_data::str_005D47C0);
    } else {
        print(hour_text, oclock ? original_data::str_005D47C8 : original_data::str_005D47D4, hour > 12 ? hour - 12 : hour);
    }
    print(output, original_data::str_005D47D8, minute_text, hour_text);
    return status;
}

Size wildcards(const char* text) {
    Size count = 1;
    strscan(text, '?', &count);
    const auto question = count;
    count = 1;
    strscan(text, '*', &count);
    return question | count;
}

Size Utils_GetPathFileName(char* output, const char* path) {
    const auto* separator = path_separator(path);
    return copy_string(output, separator ? separator + 1 : path);
}

char* Utils_StripOffFileNamePath(char* output, const char* path) {
    copy_string(output, path);
    auto* separator = const_cast<char*>(path_separator(output));
    *(separator ? separator : output) = '\0';
    return separator;
}

void Utils_ChangeExtension(char* path, const char* extension) {
    char directory[260], filename[260];
    copy_string(directory, path);
    auto* directory_separator = const_cast<char*>(path_separator(directory));
    *(directory_separator ? directory_separator : directory) = '\0';
    const auto* filename_separator = path_separator(path);
    copy_string(filename, filename_separator ? filename_separator + 1 : path);
    if (auto* dot = const_cast<char*>(std::strrchr(filename, '.'))) {
        *dot = '\0';
    }
    Utils_MakeFN(path, original_data::str_005D47E4, original_data::str_005D47E0, directory, filename, extension);
}

Word Utils_UnlinkBranch(const char* root) {
    char path[260];
    _finddata_t data;
    strmcpy(path, root, sizeof(path));
    strmcat(path, original_data::str_005D47E8, sizeof(path));
    const auto first = &::_findfirst;
    const auto next = &::_findnext;
    const auto close = &::_findclose;
    auto search = first(path, &data);
    if (search != -1) {
        do {
            if (!dot_entry(data.name) && data.attrib == 0x10U) {
                trim_after_slash(path);
                append(path, data.name);
                if (!Utils_UnlinkBranch(path)) {
                    return 0;
                }
            }
        } while (next(search, &data) == 0);
        close(search);
    }
    search = first(path, &data);
    if (search != -1) {
        do {
            if (!dot_entry(data.name) && data.attrib != 0x10U) {
                trim_after_slash(path);
                append(path, data.name);
                if (::_unlink(path) != 0) {
                    branch_log(original_data::str_005D4800, 0x575, original_data::str_005D4824, path);
                    return 0;
                }
            }
        } while (next(search, &data) == 0);
        close(search);
    }
    *const_cast<char*>(std::strrchr(path, '\\')) = '\0';
    if (::_rmdir(path) != 0) {
        branch_log(original_data::str_005D483C, 0x584, original_data::str_005D4860, path);
    }
    return 0; // The native success and failure paths both return zero.
}

Word Utils_CopyFile(const char* source, const char* destination) {
    constexpr Size chunk_size = 0x10000U;
    void* buffer = dk_malloc(chunk_size);
    if (!buffer) {
        return 0;
    }
    Word success = 0;
#ifdef _WIN32
    const auto open = &std::fopen;
#else
    const auto open = &posix::OpenAsset;
#endif
    const auto close = &std::fclose;
    if (auto* input = open(source, original_data::str_005D487C)) {
        if (auto* output = open(destination, original_data::str_005D4880)) {
            std::size_t total_read = 0, total_written = 0;
            const auto read = &std::fread;
            auto count = read(buffer, 1U, chunk_size, input);
            while (static_cast<Word>(count) > 0 && total_read == total_written) {
                total_read += count;
                total_written += std::fwrite(buffer, 1U, count, output);
                count = read(buffer, 1U, chunk_size, input);
            }
            success = total_read == total_written;
            close(output);
        }
        close(input);
    }
    dk_free(&buffer);
    return success;
}

Word Utils_CopyBranch(const char* source, const char* destination) {
    char from[260], to[260];
    _finddata_t data;
    const auto first = &::_findfirst;
    const auto next = &::_findnext;
    const auto close = &::_findclose;
    strmcpy(from, source, sizeof(from));
    strmcat(from, original_data::str_005D4884, sizeof(from));
    auto search = first(from, &data);
    if (search != -1) {
        do {
            if (!dot_entry(data.name) && data.attrib == 0x10U) {
                trim_after_slash(from);
                strmcat(from, data.name, sizeof(from));
                strmcpy(to, destination, sizeof(to));
                strmcat(to, original_data::str_005D4894, sizeof(to));
                strmcat(to, data.name, sizeof(to));
                if (::_mkdir(to) == -1 || !Utils_CopyBranch(from, to)) {
                    return 0;
                }
            }
        } while (next(search, &data) == 0);
        close(search);
    }
    strmcpy(from, source, sizeof(from));
    strmcat(from, original_data::str_005D4898, sizeof(from));
    search = first(from, &data);
    if (search != -1) {
        do {
            if (data.attrib != 0x10U) {
                trim_after_slash(from);
                strmcat(from, data.name, sizeof(from));
                strmcpy(to, destination, sizeof(to));
                strmcat(to, original_data::str_005D48A0, sizeof(to));
                strmcat(to, data.name, sizeof(to));
                if (!Utils_CopyFile(from, to)) {
                    return 0;
                }
            }
        } while (next(search, &data) == 0);
        close(search);
    }
    return 1;
}

Word Utils_ChangeName(const char* path, const char* source, const char* destination,
                                 const char* suffix) {
    char old_name[260], new_name[260];
    strmcpy(old_name, path, sizeof(old_name));
    strmcpy(new_name, path, sizeof(new_name));
    strmcat(old_name, original_data::str_005D48A4, sizeof(old_name));
    strmcat(new_name, original_data::str_005D48A8, sizeof(new_name));
    strmcat(old_name, source, sizeof(old_name));
    strmcat(new_name, destination, sizeof(new_name));
    strmcat(old_name, suffix, sizeof(old_name));
    strmcat(new_name, suffix, sizeof(new_name));
#ifdef _WIN32
    return std::rename(old_name, new_name);
#else
    const auto old_path = posix::ResolveAssetPath(old_name, true);
    const auto new_path = posix::ResolveAssetPath(new_name, true);
    if (old_path.empty() || new_path.empty()) return -1;
    return std::rename(old_path.c_str(), new_path.c_str());
#endif
}

} // namespace dk
