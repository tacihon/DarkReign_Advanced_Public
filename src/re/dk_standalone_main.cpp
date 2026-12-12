#include "audio_backend.h"
#include "dk_platform.h"
#ifdef DARKREIGN_RUNTIME_DATA
#include "dk_data.h"
#endif
#include "me.h"
#include "mm_instant_poll.h"
#include "sdl_video_options.h"
#include "tactics.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h> // SDL_SetMainReady, SDL_RegisterApp (SDL_MAIN_HANDLED)

#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#include "debug.h"
#include "tlog.h"

namespace dk {

void standalone_startup_stage(const char* stage) {
    if (!GetEnvironmentVariableA("DARKREIGN_NATIVE_TRACE_STARTUP", nullptr, 0)) return;
    std::FILE* log{};
    if (fopen_s(&log, "native-startup.log", "a") == 0) {
        std::fprintf(log, "%s\n", stage);
        std::fclose(log);
    }
}

} // namespace dk

namespace {

LONG CALLBACK record_startup_fault(EXCEPTION_POINTERS* exception) {
    const auto code = exception->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    std::FILE* log{};
    if (fopen_s(&log, "native-startup.log", "a") == 0) {
        std::fprintf(log, "fault %08lX instruction=%p executable base=%p\n", code,
                     exception->ExceptionRecord->ExceptionAddress,
                     static_cast<void*>(GetModuleHandleW(nullptr)));
        std::fclose(log);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show) {
    dk::Debug_InstallUnhandledCrashLogger(dk::tlog_append_crash_summary);
    SDL_SetMainReady();
    dk::audio::set_asset_root(std::filesystem::current_path());
    std::string legacy_command(command);
    dk::sdl_video::Config video_config{};
    const auto video_options = dk::sdl_video::ConsumeOptions(legacy_command, video_config);
    if (video_options == dk::sdl_video::OptionsResult::RetiredSoftwareRenderer) {
        constexpr auto error = "Remove --software-renderer; desktop OpenGL 4.5 or later is required";
        dk::standalone_startup_stage(error);
        MessageBoxA(nullptr, error, "Dark Reign", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (video_options == dk::sdl_video::OptionsResult::Configured) {
        dk::sdl_video::SetConfig(video_config);
        dk::standalone_startup_stage("SDL3 display options configured");
    }
    const auto observer = AddVectoredExceptionHandler(1, record_startup_fault);
    dk::me::InitializeEditorSingleton();
    dk::mm_instant::InitializeChatWaitEvents();
    const auto result = dk::Tactics_WinMain(instance, previous, legacy_command.data(), show);
    dk::mm_instant::DestroyChatWaitEvents();
    SDL_Quit();
    if (observer) RemoveVectoredExceptionHandler(observer);
    return result;
}
#else
#include <cstdlib>

namespace dk {

void standalone_startup_stage(const char* stage) {
    if (!std::getenv("DARKREIGN_NATIVE_TRACE_STARTUP")) return;
    if (auto* log = std::fopen("native-startup.log", "a")) {
        std::fprintf(log, "%s\n", stage);
        std::fclose(log);
    }
}

} // namespace dk

int main(int argc, char** argv) {
    if (!dk::posix::InstallCrashHandler()) {
        std::fputs("Could not install the fatal signal handler.\n", stderr);
        return 1;
    }
    dk::posix::ConfigureRoots("gamedata", "conf", "save");
    if (!dk::posix::SeedUserConfig()) {
        std::fputs("Could not initialize conf/ and save/ from gamedata/.\n", stderr);
        return 1;
    }
    std::string error;
    const auto input = dk::posix::ResolveAssetPath("gamedata/dkreign.exe", false);
    if (!dk::original_data::LoadFromExecutable(input.c_str(), error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    dk::original_data::RefreshGraphRuntimeData();
    dk::original_data::RefreshShellRuntimeData();
    SDL_SetMainReady();
    dk::audio::set_asset_root(std::filesystem::current_path() / "gamedata");
    std::string legacy_command;
    for (int i = 1; i < argc; ++i) {
        if (i > 1) legacy_command += ' ';
        legacy_command += argv[i];
    }
    dk::sdl_video::Config video_config{};
#ifdef DARKREIGN_PORTMASTER
    video_config.fullscreen = true;
#endif
    if (dk::sdl_video::ConsumeOptions(legacy_command, video_config) ==
        dk::sdl_video::OptionsResult::RetiredSoftwareRenderer) {
#ifdef DARKREIGN_PORTMASTER
        std::fputs("Remove --software-renderer; PortMaster requires OpenGL ES 2.0.\n", stderr);
#else
        std::fputs("Remove --software-renderer; desktop OpenGL 4.5 or later is required.\n", stderr);
#endif
        SDL_Quit();
        return 1;
    }
    dk::sdl_video::SetConfig(video_config);
    dk::me::InitializeEditorSingleton();
    dk::mm_instant::InitializeChatWaitEvents();
    const auto result = dk::Tactics_WinMain(nullptr, nullptr, legacy_command.data(), 0);
    dk::mm_instant::DestroyChatWaitEvents();
    SDL_Quit();
    return result;
}
#endif
