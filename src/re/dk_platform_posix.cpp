#include "dk_platform_posix.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fnmatch.h>
#include <fstream>
#include <memory>
#include <mutex>
#include <signal.h>
#include <sys/stat.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <unordered_map>

namespace {

namespace fs = std::filesystem;

std::mutex roots_mutex;
fs::path game_root, conf_root, save_root;
std::unordered_map<fs::path, std::vector<std::string>> directory_cache;

std::string LowerAscii(std::string text) {
    for (char& ch : text) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return text;
}

#ifndef DARKREIGN_PORTMASTER
bool IsScenarioSubpath(const fs::path& relative) {
    auto part = relative.begin();
    const auto end = relative.end();
    if (part == end || LowerAscii(part->string()) != "dark") return false;
    if (++part == end || LowerAscii(part->string()) != "scenario") return false;
    return ++part != end && !part->empty() && *part != ".";
}
#endif

bool Exists(const fs::path& path) {
    std::error_code error;
    return fs::exists(path, error);
}

fs::path ResolveComponents(fs::path directory, const fs::path& relative) {
    for (const auto& component : relative) {
        if (component.empty()) continue;
        auto candidate = directory / component;
        std::error_code error;
        const auto status = fs::status(candidate, error);
        if (status.type() == fs::file_type::not_found &&
            (!error || error == std::errc::no_such_file_or_directory)) {
            auto [entry, inserted] = directory_cache.try_emplace(directory);
            if (inserted) {
                for (fs::directory_iterator it(directory, error), end; !error && it != end;
                     it.increment(error)) {
                    entry->second.push_back(it->path().filename().string());
                }
                std::sort(entry->second.begin(), entry->second.end());
            }
            const auto lower = LowerAscii(component.string());
            const auto& names = entry->second;
            const auto match = std::find_if(names.begin(), names.end(), [&lower](const auto& name) {
                return LowerAscii(name) == lower;
            });
            if (match != names.end()) candidate = directory / *match;
        }
        directory = std::move(candidate);
    }
    return directory;
}

char* Append(char* out, const char* text) noexcept {
    while (*text) *out++ = *text++;
    return out;
}

char* AppendUnsigned(char* out, std::uintptr_t value, unsigned base) noexcept {
    constexpr char digits[] = "0123456789abcdef";
    char reversed[sizeof(value) * 8];
    unsigned count = 0;
    do {
        reversed[count++] = digits[value % base];
        value /= base;
    } while (value);
    while (count) *out++ = reversed[--count];
    return out;
}

char* AppendSigned(char* out, int value) noexcept {
    if (value < 0) *out++ = '-';
    const auto magnitude = value < 0 ? 0u - static_cast<unsigned>(value) : static_cast<unsigned>(value);
    return AppendUnsigned(out, magnitude, 10);
}

void WriteCrashLog(int fd, const char* text, std::size_t size) noexcept {
    while (size) {
        const auto count = write(fd, text, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        text += count;
        size -= static_cast<std::size_t>(count);
    }
}

void FatalSignal(int signal, siginfo_t* info, void*) noexcept {
    const int saved_errno = errno;
    const auto code = info ? info->si_code : 0;
    const auto address = info && code > 0 && signal != SIGABRT
        ? reinterpret_cast<std::uintptr_t>(info->si_addr) : 0;
    char text[128];
    auto* out = AppendSigned(Append(text, "Fatal signal "), signal);
    out = AppendSigned(Append(out, " si_code="), code);
    out = AppendUnsigned(Append(out, " si_addr=0x"), address, 16);
    *out++ = '\n';
    const auto size = static_cast<std::size_t>(out - text);
    WriteCrashLog(STDERR_FILENO, text, size);
    const int fd = open("exception.log", O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
    if (fd >= 0) {
        WriteCrashLog(fd, text, size);
        close(fd);
    }

    // SA_RESETHAND restored the default disposition before entering this handler.
    // The mask keeps the re-raised signal pending until the handler returns.
    if (raise(signal) != 0) _exit(128 + signal);
    errno = saved_errno;
}

struct Search {
    fs::path directory;
    std::vector<std::string> names;
    std::size_t index = 0;
};

struct AutoResetEvent {
    std::mutex mutex;
    std::condition_variable wake;
    bool signaled = false;
};

std::string Trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

bool IsIniSection(const std::string& line) {
    return line.size() >= 2 && line.front() == '[' && line.back() == ']';
}

bool Matches(const std::string& value, const char* pattern) {
    return strcasecmp(value.c_str(), pattern) == 0;
}

} // namespace

std::uint32_t dk_ticks_ms() noexcept {
    timespec time{};
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return 0;
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(time.tv_sec) * 1000 +
                                      time.tv_nsec / 1000000);
}

void dk_sleep_ms(std::uint32_t milliseconds) noexcept {
    timespec remaining{static_cast<time_t>(milliseconds / 1000),
                       static_cast<long>(milliseconds % 1000) * 1000000};
    while (nanosleep(&remaining, &remaining) != 0 && errno == EINTR) {}
}

[[noreturn]] void dk_integer_divide_fault() noexcept {
    raise(SIGFPE);
    std::abort();
}

std::vector<std::string> dk_find_files(const char* dir, const char* pattern) {
    const auto directory = dk::posix::ResolveAssetPath(dir, false);
    if (directory.empty()) return {};
    auto folded_pattern = LowerAscii(pattern);
    if (folded_pattern == "*.*") folded_pattern = "*";
    std::vector<std::string> files;
    std::error_code error;
    for (fs::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error)) {
        const auto name = it->path().filename().string();
        if (fnmatch(folded_pattern.c_str(), LowerAscii(name).c_str(), 0) == 0) files.push_back(name);
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::intptr_t _findfirst(const char* pattern, _finddata_t* data) {
    std::string normalized(pattern);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const fs::path wildcard(normalized);
    const auto parent = wildcard.has_parent_path() ? wildcard.parent_path() : fs::path(".");
    auto search = std::make_unique<Search>();
    search->directory = dk::posix::ResolveAssetPath(parent.c_str(), false);
    search->names = dk_find_files(parent.c_str(), wildcard.filename().c_str());
    const auto handle = reinterpret_cast<std::intptr_t>(search.get());
    if (_findnext(handle, data) != 0) return -1;
    search.release();
    return handle;
}

int _findnext(std::intptr_t handle, _finddata_t* data) {
    auto& search = *reinterpret_cast<Search*>(handle);
    while (search.index < search.names.size()) {
        const auto& name = search.names[search.index++];
        if (name.size() >= sizeof(data->name)) continue;
        std::error_code error;
        data->attrib = fs::is_directory(search.directory / name, error) ? _A_SUBDIR : 0;
        std::memcpy(data->name, name.c_str(), name.size() + 1);
        return 0;
    }
    return -1;
}

int _findclose(std::intptr_t handle) {
    delete reinterpret_cast<Search*>(handle);
    return 0;
}

int _access(const char* path, int mode) {
    const auto name = dk::posix::ResolveAssetPath(path, (mode & W_OK) != 0);
    return access(name.c_str(), mode);
}

int _unlink(const char* path) {
    const auto name = dk::posix::ResolveAssetPath(path, true);
    return unlink(name.c_str());
}

int _mkdir(const char* path) {
    const auto name = dk::posix::ResolveAssetPath(path, true);
    return mkdir(name.c_str(), 0755);
}

int _rmdir(const char* path) {
    const auto name = dk::posix::ResolveAssetPath(path, true);
    return rmdir(name.c_str());
}

int _read(int fd, void* data, unsigned size) { return static_cast<int>(read(fd, data, size)); }
int _write(int fd, const void* data, unsigned size) { return static_cast<int>(write(fd, data, size)); }
int _close(int fd) { return close(fd); }
int _fileno(std::FILE* file) { return fileno(file); }
int _dup(int fd) { return dup(fd); }
std::FILE* _fdopen(int fd, const char* mode) { return fdopen(fd, mode); }
int* _errno() noexcept { return &errno; }

char* _strlwr(char* value) {
    for (auto* p = value; *p; ++p) *p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
    return value;
}

char* _strupr(char* value) {
    for (auto* p = value; *p; ++p) *p = static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
    return value;
}

int _strlwr_s(char* value, std::size_t capacity) {
    if (!std::memchr(value, '\0', capacity)) return EINVAL;
    _strlwr(value);
    return 0;
}

int _isctype(int value, int mask) {
    if (value < 0 || value > 255) return 0;
    const int flags = (std::isupper(value) ? 0x001 : 0) |
                      (std::islower(value) ? 0x002 : 0) |
                      (std::isdigit(value) ? 0x004 : 0) |
                      (std::isspace(value) ? 0x008 : 0) |
                      (std::ispunct(value) ? 0x010 : 0) |
                      (std::iscntrl(value) ? 0x020 : 0) |
                      (std::isblank(value) ? 0x040 : 0) |
                      (std::isxdigit(value) ? 0x080 : 0) |
                      (std::isalpha(value) ? 0x100 : 0);
    return flags & mask;
}

char* _itoa(int value, char* output, int base) {
    auto* end = base == 10 ? AppendSigned(output, value) :
        AppendUnsigned(output, static_cast<unsigned>(value), static_cast<unsigned>(base));
    *end = '\0';
    return output;
}

char* strtok_s(char* text, const char* delimiters, char** state) {
    return strtok_r(text, delimiters, state);
}

int strcpy_s(char* dest, std::size_t size, const char* source) {
    if (!size) return EINVAL;
    const auto length = std::strlen(source);
    if (length >= size) {
        dest[0] = '\0';
        return ERANGE;
    }
    std::memcpy(dest, source, length + 1);
    return 0;
}

__time32_t _time32(__time32_t* output) {
    const auto value = static_cast<__time32_t>(std::time(nullptr));
    if (output) *output = value;
    return value;
}

__time32_t _mktime32(std::tm* value) { return static_cast<__time32_t>(std::mktime(value)); }

std::tm* _localtime32(const __time32_t* value) {
    static thread_local std::tm result;
    const auto stamp = static_cast<std::time_t>(*value);
    return localtime_r(&stamp, &result);
}

const char* _ctime32(const __time32_t* value) {
    static thread_local char result[26];
    const auto stamp = static_cast<std::time_t>(*value);
    return ctime_r(&stamp, result);
}

int fopen_s(std::FILE** file, const char* path, const char* mode) {
    *file = mode[0] == 'r' ? dk::posix::OpenAsset(path, mode) : std::fopen(path, mode);
    return *file ? 0 : errno;
}

void OutputDebugStringA(const char* message) { std::fputs(message, stderr); }

DWORD GetEnvironmentVariableA(const char* name, char* output, DWORD size) {
    const auto* value = std::getenv(name);
    if (!value) return 0;
    const auto length = static_cast<DWORD>(std::strlen(value));
    if (length >= size) return length + 1;
    std::memcpy(output, value, length + 1);
    return length;
}

DWORD GetLastError() noexcept { return static_cast<DWORD>(errno); }

int MessageBoxA(HWND, const char* message, const char* title, UINT) {
    std::fprintf(stderr, "%s: %s\n", title, message);
    return 1;
}

DWORD GetFileAttributesA(const char* path) {
    struct stat status{};
    const auto name = dk::posix::ResolveAssetPath(path, false);
    if (stat(name.c_str(), &status) != 0) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(status.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

BOOL QueryPerformanceCounter(LARGE_INTEGER* result) {
    timespec time{};
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return FALSE;
    result->LowPart = static_cast<DWORD>(static_cast<std::uint64_t>(time.tv_sec) * 1000000000U + time.tv_nsec);
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER* result) {
    result->LowPart = 1000000000U;
    return TRUE;
}

HANDLE dk_create_auto_reset_event() { return new AutoResetEvent; }

void dk_close_event(HANDLE event) { delete static_cast<AutoResetEvent*>(event); }

DWORD WaitForSingleObject(HANDLE event, DWORD milliseconds) {
    auto& state = *static_cast<AutoResetEvent*>(event);
    std::unique_lock lock(state.mutex);
    const auto signaled = [&state] { return state.signaled; };
    if (milliseconds == INFINITE) {
        state.wake.wait(lock, signaled);
    } else if (!state.wake.wait_for(lock, std::chrono::milliseconds(milliseconds), signaled)) {
        return WAIT_TIMEOUT;
    }
    state.signaled = false;
    return WAIT_OBJECT_0;
}

BOOL SetEvent(HANDLE event) {
    auto& state = *static_cast<AutoResetEvent*>(event);
    const std::lock_guard lock(state.mutex);
    state.signaled = true;
    state.wake.notify_one();
    return TRUE;
}

HANDLE dk_create_thread(DWORD (*start)(void*), void* argument) {
    return new std::thread(start, argument);
}

void dk_join_thread(HANDLE thread) {
    const std::unique_ptr<std::thread> worker(static_cast<std::thread*>(thread));
    if (worker) worker->join();
}

DWORD GetPrivateProfileStringA(const char* section, const char* key, const char* fallback,
                               char* output, DWORD size, const char* filename) {
    if (!size) return 0;
    std::ifstream input(dk::posix::ResolveAssetPath(filename, false));
    std::string line, value = fallback ? fallback : "";
    bool in_section = false;
    DWORD used = 0;
    output[0] = '\0';
    const auto append_name = [&](const std::string& name) {
        const auto count = std::min<std::size_t>(name.size(), size - used - 2);
        std::memcpy(output + used, name.data(), count);
        used += static_cast<DWORD>(count);
        output[used++] = '\0';
        output[used] = '\0';
        return used >= size - 1;
    };
    while (std::getline(input, line)) {
        line = Trim(std::move(line));
        if (IsIniSection(line)) {
            const auto name = line.substr(1, line.size() - 2);
            if (!section) {
                if (size > 1 && append_name(name)) return size - 2;
            } else {
                in_section = Matches(name, section);
            }
        } else if (in_section && !line.empty() && line[0] != ';') {
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto name = Trim(line.substr(0, eq));
            if (!key && size > 1) {
                if (append_name(name)) return size - 2;
            } else if (key && Matches(name, key)) {
                value = Trim(line.substr(eq + 1));
                if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') &&
                    value.front() == value.back()) value = value.substr(1, value.size() - 2);
                break;
            }
        }
    }
    if (!section || !key) {
        if (!used && size > 1) output[1] = '\0';
        return used;
    }
    used = static_cast<DWORD>(std::min<std::size_t>(value.size(), size - 1));
    std::memcpy(output, value.data(), used);
    output[used] = '\0';
    return used;
}

UINT GetPrivateProfileIntA(const char* section, const char* key, int fallback, const char* filename) {
    char value[64];
    if (!GetPrivateProfileStringA(section, key, "", value, sizeof(value), filename)) return fallback;
    return static_cast<UINT>(std::strtol(value, nullptr, 0));
}

BOOL WritePrivateProfileStringA(const char* section, const char* key, const char* value,
                                const char* filename) {
    const auto path = dk::posix::ResolveAssetPath(filename, true);
    if (path.empty()) return FALSE;
    std::vector<std::string> lines;
    bool found_section = false, in_section = false, handled_key = false;
    const auto add_pending = [&] {
        if (key && value && !handled_key) lines.push_back(std::string(key) + "=" + value);
        handled_key = true;
    };
    {
        std::ifstream input(path);
        for (std::string line; std::getline(input, line);) {
            const auto trimmed = Trim(line);
            if (IsIniSection(trimmed)) {
                if (in_section) add_pending();
                in_section = Matches(trimmed.substr(1, trimmed.size() - 2), section);
                if (in_section) {
                    found_section = true;
                    if (!key) continue;
                }
            } else if (in_section) {
                if (!key) continue;
                const auto eq = trimmed.find('=');
                if (eq != std::string::npos && Matches(Trim(trimmed.substr(0, eq)), key)) {
                    add_pending();
                    continue;
                }
            }
            lines.push_back(std::move(line));
        }
    }
    if (!found_section && key && value) lines.push_back(std::string("[") + section + ']');
    if (in_section || !found_section) add_pending();
    std::ofstream output(path);
    for (const auto& line : lines) output << line << '\n';
    output.close();
    return output.good() ? TRUE : FALSE;
}

namespace dk::posix {

void ConfigureRoots(const char* gamedata_dir, const char* conf_dir, const char* save_dir) {
    const std::lock_guard lock(roots_mutex);
    game_root = gamedata_dir;
    conf_root = conf_dir;
    save_root = save_dir;
    directory_cache.clear();
}

std::string ResolveAssetPath(const char* rel_path, bool for_write) {
    if (!rel_path || !*rel_path) return {};
    std::string normalized(rel_path);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    while (normalized.starts_with("./")) normalized.erase(0, 2);
    fs::path relative(normalized);
    if (relative.is_absolute()) relative = relative.lexically_relative(fs::current_path());
    if (relative.empty() ||
        std::find(relative.begin(), relative.end(), fs::path("..")) != relative.end()) return {};

    const std::lock_guard lock(roots_mutex);
    const auto extension = LowerAscii(relative.extension().string());
    if (!save_root.empty() && relative == save_root.filename()) return save_root.string();
    if (!conf_root.empty() && relative == conf_root.filename()) return conf_root.string();
    if ((extension == ".sav" || extension == ".prg") && !save_root.empty() &&
        *relative.begin() == save_root.filename()) {
        relative = relative.lexically_relative(save_root.filename());
    }
    if (for_write) {
        directory_cache.clear();
        const auto* root = extension == ".cfg" ? &conf_root :
            (extension == ".sav" || extension == ".prg" ? &save_root : nullptr);
        if (root) {
            if (root->empty()) return {};
            const auto result = ResolveComponents(*root, relative).string();
            directory_cache.clear();
            return result;
        }
#ifndef DARKREIGN_PORTMASTER
        if (!game_root.empty()) {
            if (LowerAscii(relative.begin()->string()) == LowerAscii(game_root.filename().string())) {
                relative = relative.lexically_relative(*relative.begin());
            }
            if (IsScenarioSubpath(relative)) {
                const auto resolved = ResolveComponents(game_root, relative);
                directory_cache.clear();
                // Do not follow links from the writable subtree into read-only assets.
                auto path = game_root;
                for (const auto& part : resolved.lexically_relative(game_root)) {
                    path /= part;
                    std::error_code error;
                    if (fs::is_symlink(fs::symlink_status(path, error)) ||
                        (error && error != std::errc::no_such_file_or_directory)) return {};
                }
                return resolved.string();
            }
        }
#endif
        return {};
    }
    if (extension == ".sav" || extension == ".prg") {
        return ResolveComponents(save_root.empty() ? fs::path(".") : save_root, relative).string();
    }
    if (extension == ".cfg" && !conf_root.empty()) {
        const auto config = ResolveComponents(conf_root, relative);
        if (Exists(config)) return config.string();
    }
    if (relative.begin() != relative.end() && !game_root.empty() &&
        *relative.begin() == game_root.filename()) {
        relative = relative.lexically_relative(game_root.filename());
    }
    return ResolveComponents(game_root.empty() ? fs::path(".") : game_root, relative).string();
}

std::FILE* OpenAsset(const char* path, const char* mode) {
    const auto resolved = ResolveAssetPath(path, mode[0] != 'r' || std::strchr(mode, '+'));
    if (!resolved.empty()) return std::fopen(resolved.c_str(), mode);
    errno = EACCES;
    return nullptr;
}

bool SeedUserConfig() {
    const std::lock_guard lock(roots_mutex);
    std::error_code error;
    fs::create_directories(conf_root, error);
    if (error) return false;
    fs::create_directories(save_root, error);
    if (error) return false;

    directory_cache.clear();
    for (const auto* name : {"TACTICS.CFG", "LAYOUT.CFG"}) {
        const auto destination = ResolveComponents(conf_root, name);
        if (Exists(destination)) continue;
        fs::copy_file(ResolveComponents(game_root, name), destination, fs::copy_options::skip_existing, error);
        if (error) return false;
    }
    directory_cache.clear();
    return true;
}

bool InstallCrashHandler() noexcept {
    struct sigaction action{};
    action.sa_sigaction = FatalSignal;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND;
    if (sigfillset(&action.sa_mask) != 0) return false;
    for (const int signal : {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE}) {
        if (sigaction(signal, &action, nullptr) != 0) return false;
    }
    return true;
}

} // namespace dk::posix
