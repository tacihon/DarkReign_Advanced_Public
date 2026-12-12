#include "tlog.h"
#include "dk_globals.h"

#include "dk_platform.h"
#include "utils.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "dk_platform_posix.h"
#include <mutex>
#include <unistd.h>
#endif
#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#include <mmsystem.h>
#endif

namespace dk {


namespace {

inline auto& log_mask() noexcept { return ::dk::logging_options.mask; }
inline auto& log_mono() noexcept { return ::dk::logging_options.to_mono; }
std::uint8_t log_ready_storage{};
inline auto& log_ready() noexcept { return log_ready_storage; }
inline auto& log_started_ms() noexcept { return ::dk::g_log_started_ms; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }
inline auto& log_path() noexcept { return ::dk::logging_options.path; }
inline auto& log_options() noexcept { return ::dk::logging_options.options; }
#ifdef _WIN32
CRITICAL_SECTION log_lock_storage{};
#else
std::recursive_mutex log_lock_storage;
void EnterCriticalSection(std::recursive_mutex* lock) { lock->lock(); }
void LeaveCriticalSection(std::recursive_mutex* lock) { lock->unlock(); }
#endif
inline auto& log_lock() noexcept { return log_lock_storage; }
inline auto& log_to_file() noexcept { return ::dk::logging_options.to_file; }
inline auto& mono_columns() noexcept { return ::dk::logging_options.mono_columns; }

inline auto& log_clear() noexcept { return ::dk::logging_options.clear; }
inline int& mono_active() noexcept { return ::dk::g_mono_screen_active; }
std::uint32_t profile_count_storage[100]{};
inline auto& profile_count() noexcept { return profile_count_storage; }
std::uint32_t profile_max_storage[100]{};
inline auto& profile_max() noexcept { return profile_max_storage; }
std::uint32_t profile_min_storage[100]{};
inline auto& profile_min() noexcept { return profile_min_storage; }
std::uint32_t profile_total_storage[100]{};
inline auto& profile_total() noexcept { return profile_total_storage; }
std::uint32_t profile_peak_storage[100]{};
inline auto& profile_peak() noexcept { return profile_peak_storage; }
std::uint32_t profile_smoothed_storage[100]{};
inline auto& profile_smoothed() noexcept { return profile_smoothed_storage; }
constexpr const char* categories[] = {
    "!ERROR", "?WARN", "+DIAG", ".AFI", ".AJP", ".BCA", ".CBC", ".CRA",
    ".GDM", ".ILD", ".JHP", ".MBJ", "\x02MDV", "-MONO", "#MEM", "$NET",
};
const char* category_name(unsigned index) { return categories[index]; }

std::uint32_t clock_ms() {
    return timeGetTime();
}

const char* basename(const char* path) {
    const auto* slash = std::strrchr(path, '\\');
    if (!slash) slash = std::strrchr(path, ':');
    return slash ? slash + 1 : path;
}

void field(char*& dest, std::size_t& remaining, const char* format, int argument) {
    if (remaining < 2) return;
    const auto wrote = std::snprintf(dest, remaining, format, argument);
    if (wrote < 0) return;
    const auto actual = std::strlen(dest);
    dest += actual;
    remaining -= actual;
}

void label(char*& dest, std::size_t& remaining, const char* format, const char* value) {
    if (remaining < 2) return;
    std::snprintf(dest, remaining, format, value);
    const auto actual = std::strlen(dest);
    dest += actual;
    remaining -= actual;
}

} // namespace

TlogFile* FOPEN(const char* filename, const char* mode) {
#ifdef DARKREIGN_RUNTIME_DATA
    return posix::OpenAsset(filename, mode);
#else
    using Open = TlogFile* (*)(const char*, const char*);
    return std::fopen(filename, mode);
#endif
}

void tlog(std::uint32_t mask, const char* format, ...) {
    if (!log_ready()) return;
    if (!(log_mask() & mask)) {
        log_file() = nullptr;
        return;
    }
    EnterCriticalSection(&log_lock());
    char message[2048]{};
    auto* out = message;
    auto space = sizeof(message) - 1;
    const char* category = nullptr;
    for (unsigned i = 0; i < 16; ++i) {
        if (mask & (1U << i)) {
            category = category_name(i);
            break;
        }
    }
    if (log_options() & 1) {
        field(out, space, "%c ", category ? *category : '-');
    }
    if (log_options() & 2) label(out, space, "%-5s ", category ? category + 1 : "");

    unsigned padding = 8;
    char module[9]{};
    if (*format == '[') {
        const auto* end = std::strchr(format + 1, ']');
        if (!end) {
            padding = 0;
        } else if (const auto* percent = std::strchr(format + 1, '%'); !percent || percent > end) {
            const auto* dot = std::strchr(format + 1, '.');
            const auto* stop = dot && dot < end ? dot : end;
            const auto count = static_cast<std::size_t>(stop - (format + 1));
            std::memcpy(module, format + 1, count < 8 ? count : 8);
            format = end + 1;
            padding = 0;
            if (log_options() & 4) label(out, space, "%-8s", module);
        }
    }
    if ((log_options() & 4) && padding == 8 && log_file()) {
        const auto* filename = basename(log_file());
        const auto* dot = std::strchr(filename, '.');
        const auto length = dot ? static_cast<std::size_t>(dot - filename) : std::strlen(filename);
        std::memcpy(module, filename, length < 8 ? length : 8);
        label(out, space, "%-8s", module);
        padding = 0;
    }
    if (!(log_options() & 4)) padding = 0;
    if (log_options() & 8) {
        if (log_file()) field(out, space, "%4d", log_line());
        else label(out, space, "%s", "    ");
    }
    while (*format == ' ') ++format;
    if (padding) label(out, space, "%s", "        ");
    field(out, space, "%c", log_options() & 0x20 ? 0xB3 : '|');
    if (log_options() & 0x10)
        field(out, space, (log_options() & 0x20) ? "%8d\xB3" : "%8d|", static_cast<int>(clock_ms() - log_started_ms()));
    std::va_list args;
    va_start(args, format);
    if (space > 1) std::vsnprintf(out, space, format, args);
    va_end(args);
    const auto length = std::strlen(message);
    if (!length || message[length - 1] != '\n') {
        message[length] = '\n';
        message[length + 1] = '\0';
    }
    if (log_mono()) {
        char mono[sizeof(message)]{};
        const auto columns = mono_columns();
        if (columns && columns < std::strlen(message)) {
            std::memcpy(mono, message, columns);
            mono[columns] = '\n';
            OutputDebugStringA(mono);
        } else {
            OutputDebugStringA(message);
        }
    }
    if (log_to_file() && !(mask & 0x2000U)) {
        auto* file = std::fopen(log_path(), "a+");
        if (!file) {
            LeaveCriticalSection(&log_lock());
            return;
        }
        std::setvbuf(file, nullptr, _IONBF, 0);
        std::fprintf(file, "%s", message);
        std::fclose(file);
    }
    log_file() = nullptr;
    LeaveCriticalSection(&log_lock());
}

int OPEN(const char* filename, int flags, ...) {
#ifdef DARKREIGN_RUNTIME_DATA
    constexpr int win_create = 0x0100;
    constexpr int win_truncate = 0x0200;
    constexpr int win_append = 0x0008;
    const auto path = posix::ResolveAssetPath(filename, (flags & 3) != 0);
    if (path.empty()) return -1;
    const int native_flags = (flags & 3) | ((flags & win_create) ? O_CREAT : 0) |
        ((flags & win_truncate) ? O_TRUNC : 0) | ((flags & win_append) ? O_APPEND : 0);
    return open(path.c_str(), native_flags | O_CLOEXEC, 0644);
#else
    if (!(flags & _O_CREAT)) return _open(filename, flags);
    std::va_list args;
    va_start(args, flags);
    const int mode = va_arg(args, int);
    va_end(args);
    return _open(filename, flags, mode);
#endif
}

std::uint32_t tlog_type_on(std::uint32_t mask) {
    return log_mask() & mask;
}

int tlog_mono_on() {
    return log_mono();
}

void tlog_resettime() {
    log_started_ms() = clock_ms();
}

int tlog_initialised() {
    return log_ready();
}

#ifdef _WIN32
void tlog_append_crash_summary(const char* summary) {
    // Normal records are unbuffered and close their stream after each write.
    // Avoid the logger lock and CRT streams when the crashing thread may own them.
    if (!log_ready() || !log_to_file() || !log_path()[0]) return;
    const auto file = CreateFileA(log_path(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(file, summary, static_cast<DWORD>(std::strlen(summary)), &written, nullptr);
    FlushFileBuffers(file);
    CloseHandle(file);
}
#endif

void tlog_init(const char* directory) {
    if (log_ready()) return;
    char path[MAX_PATH]{};
#ifdef DARKREIGN_RUNTIME_DATA
    std::snprintf(path, sizeof(path), "%s/%s", directory, log_path());
#else
    Utils_MakeFN(path, directory, "", "", log_path(), "");
#endif
    std::memcpy(log_path(), path, sizeof(path));
    if (log_clear()) {
#ifdef DARKREIGN_RUNTIME_DATA
        unlink(log_path());
#else
        _unlink(log_path());
#endif
    }
    if (log_mono()) mono_active() = 1;
    log_file() = nullptr;
    log_line() = 0;
    log_started_ms() = clock_ms();
#ifdef _WIN32
    InitializeCriticalSection(&log_lock());
#endif
    log_ready() = 1;
}

void tlog_done() {
    if (!log_ready()) return;
#ifdef _WIN32
    DeleteCriticalSection(&log_lock());
#endif
    log_ready() = 0;
}

void DiagnosticMonoClear() {
    std::fill_n(profile_total(), 100, 0U);
    std::fill_n(profile_count(), 100, 0U);
    std::fill_n(profile_min(), 100, ~0U);
    std::fill_n(profile_max(), 100, 0U);
    std::fill_n(profile_peak(), 100, 0U);
    // The native clear leaves the smoothed values at 0x006188B8 intact.
}

void DiagnosticMonoDisplay(int slot, const char* label, ...) {
    if (!mono_active()) return;
    std::va_list args;
    va_start(args, label);
    const auto ticks = va_arg(args, std::uint32_t);
    va_end(args);

    auto& total = profile_total()[slot];
    auto& count = profile_count()[slot];
    auto& minimum = profile_min()[slot];
    auto& maximum = profile_max()[slot];
    auto& peak = profile_peak()[slot];
    auto& smoothed = profile_smoothed()[slot];
    total += ticks;
    ++count;
    minimum = (std::min)(minimum, ticks);
    maximum = (std::max)(maximum, ticks);
    const auto average = total / count;
    smoothed = (244U * smoothed + 12U * ticks) >> 8;
    if (2U * average + 1U < ticks) peak = ticks;

    const auto signed_word = [](std::uint32_t word) { return std::bit_cast<std::int32_t>(word); };
    char row[128]{};
    std::snprintf(row, sizeof(row), "%-12s %7d %10d\xE4 %7d\xE6 %7d\xF7 %7d\x19 %7d\x18 %7d\x1E",
                  label, signed_word(ticks), signed_word(total), signed_word(average), signed_word(smoothed),
                  signed_word(minimum), signed_word(maximum), signed_word(peak));
    DiagnosticMonoPrint(0, slot, row);
}

void DiagnosticMonoPrint(int column, int row, const char* text) {
    // The original writes to monochrome video memory at 0xB0000, which is not
    // available to a protected-mode Win32 process. Preserve the row in the diagnostic sink.
    char location[48]{};
    std::snprintf(location, sizeof(location), "[mono %d,%d] ", column, row);
    OutputDebugStringA(location);
    OutputDebugStringA(text);
    OutputDebugStringA("\n");
}

} // namespace dk
