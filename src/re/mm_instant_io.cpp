#include "mm_instant_io.h"

#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk::mm_instant {

std::FILE* OpenDesktopConfig(const char* path, const char* mode) {
#ifdef DARKREIGN_RUNTIME_DATA
    return posix::OpenAsset(path, mode);
#else
    return std::fopen(path, mode);
#endif
}
void CloseDesktopConfig(std::FILE* file) { std::fclose(file); }
char* ReadDesktopConfigLine(char* line, int count, std::FILE* file) {
    return std::fgets(line, count, file);
}
int FormatDesktopText(char* output, const char* format, std::va_list arguments) {
    return std::vsprintf(output, format, arguments);
}

std::intptr_t FindMapDirectory(const char* pattern, _finddata_t* entry) {
    return _findfirst(pattern, entry);
}
int NextMapDirectory(std::intptr_t search, _finddata_t* entry) { return _findnext(search, entry); }
void CloseMapDirectory(std::intptr_t search) { _findclose(search); }
void LowercaseMapDirectory(char* name) { _strlwr(name); }
void CopyScenarioName(char* output, const char* name, std::size_t count) {
    std::strncpy(output, name, count);
}

std::uint32_t ChatMediaTicks() { return timeGetTime(); }

} // namespace dk::mm_instant
