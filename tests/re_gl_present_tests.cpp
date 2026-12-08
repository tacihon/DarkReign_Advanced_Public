#include "dk_platform.h"
#include "sdl_video_options.h"
#include "video.h"
#include "video_gl.h"

#pragma warning(push, 3)
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>
#pragma warning(pop)

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using dk::video_gl::FitViewport;
using dk::video_gl::Presenter;

#define REQUIRE(condition) do { \
    if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return false; } \
} while (false)

struct Window {
    SDL_Window* handle;
    ~Window() { if (handle) SDL_DestroyWindow(handle); }
};

struct Context : Presenter {
    ~Context() { Close(); }
};

bool Pixel(int x, int top_y, int drawable_height, unsigned rgb, int tolerance = 0) {
    std::array<GLubyte, 4> actual{};
    glReadBuffer(GL_BACK);
    glReadPixels(x, drawable_height - 1 - top_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    const auto code = glGetError();
    if (code == GL_NO_ERROR &&
        std::abs(actual[0] - static_cast<int>((rgb >> 16) & 255)) <= tolerance &&
        std::abs(actual[1] - static_cast<int>((rgb >> 8) & 255)) <= tolerance &&
        std::abs(actual[2] - static_cast<int>(rgb & 255)) <= tolerance) return true;
    std::fprintf(stderr, "Pixel (%d,%d): expected %06X ± %d, got %02X%02X%02X (GL error 0x%04X)\n",
                 x, top_y, rgb, tolerance, static_cast<unsigned>(actual[0]), static_cast<unsigned>(actual[1]),
                 static_cast<unsigned>(actual[2]), static_cast<unsigned>(code));
    return false;
}

bool Readback(bool& core_available) {
    std::string info, error;
    const Window window{Presenter::CreateGlWindow("Dark Reign GL readback", 116, 101, SDL_WINDOW_HIDDEN, error)};
    Context context;
    if (!window.handle || !context.Open(window.handle, info, error)) {
        std::fprintf(stderr, "BLOCKED: desktop OpenGL 2.1+ window/context required: %s\n", error.c_str());
        return false;
    }
    std::puts(info.c_str());
    using GetWglExtensions = const char* (WINAPI*)(HDC);
    const auto get_extensions = reinterpret_cast<GetWglExtensions>(SDL_GL_GetProcAddress("wglGetExtensionsStringARB"));
    const auto* extensions = get_extensions ? get_extensions(wglGetCurrentDC()) : nullptr;
    core_available = extensions && std::strstr(extensions, "WGL_ARB_create_context_profile") &&
                     SDL_GL_GetProcAddress("wglCreateContextAttribsARB");
    const auto original_context = SDL_GL_GetCurrentContext();
    int w{}, h{};
    SDL_GetWindowSizeInPixels(window.handle, &w, &h);

    constexpr std::uint32_t corners[]{0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFF00};
    auto viewport = FitViewport(2, 2, w, h);
    REQUIRE(viewport.w >= 8 && viewport.h >= 8 && viewport.x > 0);
    REQUIRE(context.AllocateFrame(2, 2, false, error));
    REQUIRE(context.Draw(corners, viewport, h));
    REQUIRE(Pixel(viewport.x, viewport.y, h, 0xFF0000));
    REQUIRE(Pixel(viewport.x + viewport.w - 1, viewport.y, h, 0x00FF00));
    REQUIRE(Pixel(viewport.x, viewport.y + viewport.h - 1, h, 0x0000FF));
    REQUIRE(Pixel(viewport.x + viewport.w - 1, viewport.y + viewport.h - 1, h, 0xFFFF00));
    REQUIRE(Pixel(viewport.x + viewport.w / 4, viewport.y + viewport.h / 4, h, 0xFF0000));
    REQUIRE(Pixel(viewport.x - 1, h / 2, h, 0));
    REQUIRE(Pixel(viewport.x + viewport.w, h / 2, h, 0));
    REQUIRE(context.Swap(&error));

    context.ReleaseFrame();
    REQUIRE(!context.HasFrame() && SDL_GL_GetCurrentContext() == original_context);
    REQUIRE(!context.AllocateFrame(0, 1, true, error));
    REQUIRE(!context.HasFrame() && error.find("GL_MAX_TEXTURE_SIZE") != std::string::npos);
    constexpr std::uint32_t transition[]{0xFF0000FF, 0xFFFF0000};
    REQUIRE(context.AllocateFrame(2, 1, true, error));
    viewport = FitViewport(2, 1, w, h);
    REQUIRE(viewport.y > 0);
    REQUIRE(context.Draw(transition, viewport, h));
    const int middle = viewport.w / 2;
    const auto red = static_cast<unsigned>(std::lround(255 * (2.0 * (middle + 0.5) / viewport.w - 0.5)));
    REQUIRE(Pixel(viewport.x + middle, h / 2, h, (red << 16) | (255 - red), 1));
    REQUIRE(Pixel(viewport.x, h / 2, h, 0x0000FF));
    REQUIRE(Pixel(viewport.x + viewport.w - 1, h / 2, h, 0xFF0000));
    REQUIRE(Pixel(w / 2, viewport.y - 1, h, 0));
    REQUIRE(Pixel(w / 2, viewport.y + viewport.h, h, 0));
    REQUIRE(context.Swap(&error));
    context.Close();
    context.Close();
    REQUIRE(!SDL_GL_GetCurrentContext());
    return true;
}

bool Refusal(bool core_available) {
    std::string info, error;
    const Window window{core_available ?
        Presenter::CreateGlWindow("Dark Reign GL refusal", 64, 64, SDL_WINDOW_HIDDEN, error) :
        SDL_CreateWindow("Dark Reign GL refusal", 64, 64, SDL_WINDOW_HIDDEN)};
    REQUIRE(window.handle);
    if (core_available) {
        REQUIRE(SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3));
        REQUIRE(SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3));
        REQUIRE(SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE));
    }
    Context context;
    const bool opened = context.Open(window.handle, info, error);
    REQUIRE(!opened && !context.HasFrame() && !SDL_GL_GetCurrentContext());
    REQUIRE(info.empty());
    // A 2.1-only driver can refuse the core context at creation. If a core
    // context is created, the fixed-function capability probe must reject it.
    REQUIRE(error.find("compatibility/double-buffered RGB8 setup failed") != std::string::npos ||
            error.starts_with("SDL_GL_CreateContext: "));
    std::printf("Refusal: %s\n", error.c_str());
    return true;
}

bool UploadStartsWith(std::uint32_t argb) {
    GLint texture{}, w{}, h{};
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    if (!texture) return false;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    if (w != 640 || h != 480) return false;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(w) * h);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
    return glGetError() == GL_NO_ERROR && pixels.front() == argb;
}

void WriteRgb565(void* pixels, int, int, void*) {
    *static_cast<std::uint16_t*>(pixels) = 0x07E0;
}

bool VideoLifecycle() {
    const struct Teardown {
        ~Teardown() { dk::Video_DestroyWindow(); }
    } teardown;
    const auto hwnd = dk::Video_CreateWindow(nullptr, nullptr, "Dark Reign video lifecycle", SW_SHOWNORMAL);
    REQUIRE(hwnd && dk::Video_HasSDLWindow() && IsWindow(hwnd));
    const auto context = SDL_GL_GetCurrentContext();
    REQUIRE(context);
    auto* const window = SDL_GL_GetCurrentWindow();
    REQUIRE(window);
    REQUIRE(dk::Video_Init(hwnd, 640, 480, 8, 1) && dk::Video_OffScreenPitch() == 640);
    std::array<PALETTEENTRY, 256> palette{};
    palette[1].peRed = 255;
    palette[2].peBlue = 255;
    dk::Video_SetPalette(palette.data(), 0, 256);
    REQUIRE(UploadStartsWith(0xFF000000));
    REQUIRE(dk::Video_LockOffScreen() == 0 && dk::Video_OffScreenPtr());
    dk::Video_OffScreenPtr()[0] = 1;
    int worker_result = E_FAIL;
    std::thread worker([&] {
        if (SDL_GL_GetCurrentContext()) return;
        worker_result = dk::Video_UnlockOffScreen() | dk::Video_BlitOffScreen() | dk::Video_FlipPages();
        if (SDL_GL_GetCurrentContext()) worker_result = E_FAIL;
    });
    worker.join();
    REQUIRE(worker_result == 0);
    REQUIRE(UploadStartsWith(0xFF000000));
    dk::Video_ServicePendingPresent();
    REQUIRE(SDL_GL_GetCurrentContext() == context && UploadStartsWith(0xFFFF0000));

    SDL_MinimizeWindow(window);
    REQUIRE(dk::Video_PumpEvents(false, nullptr));
    REQUIRE(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
    REQUIRE(dk::Video_LockOffScreen() == 0);
    dk::Video_OffScreenPtr()[0] = 2;
    REQUIRE(dk::Video_UnlockOffScreen() == 0 && dk::Video_BlitOffScreen() == 0 && dk::Video_FlipPages() == 0);
    REQUIRE(UploadStartsWith(0xFFFF0000));
    SDL_RestoreWindow(window);
    SDL_SetWindowSize(window, 960, 540);
    REQUIRE(dk::Video_PumpEvents(false, nullptr));
    REQUIRE(UploadStartsWith(0xFF0000FF));
    int w{}, h{};
    SDL_GetWindowSizeInPixels(window, &w, &h);
    const auto aspect = FitViewport(640, 480, w, h);
    std::array<GLint, 4> viewport{};
    glGetIntegerv(GL_VIEWPORT, viewport.data());
    REQUIRE(aspect.x > 0 && viewport[0] == aspect.x && viewport[1] == h - aspect.y - aspect.h &&
            viewport[2] == aspect.w && viewport[3] == aspect.h);
    palette[2] = {255, 255, 0, 0};
    dk::Video_SetPalette(palette.data(), 2, 1);
    REQUIRE(UploadStartsWith(0xFFFFFF00));

    dk::Video_Close(hwnd);
    dk::Video_Close(hwnd);
    REQUIRE(!dk::Video_OffScreenPtr() && dk::Video_LockOffScreen() != 0);
    dk::Video_Change_BitDepth(16);
    REQUIRE(dk::Video_Ok() && dk::Video_OffScreenPitch() == 1280);
    dk::Video_Direct(WriteRgb565, nullptr);
    REQUIRE(UploadStartsWith(0xFF00FF00));
    dk::Video_Change_BitDepth(8);
    REQUIRE(dk::Video_Ok() && dk::Video_OffScreenPitch() == 640);
    REQUIRE(SDL_GL_GetCurrentContext() == context && IsWindow(hwnd));
    REQUIRE(!dk::Video_Init(hwnd, 640, 480, 24, 1) && !dk::Video_OffScreenPtr());
    REQUIRE(dk::Video_LockOffScreen() != 0 && SDL_GL_GetCurrentContext() == context);

    // Defer the first frame, then remove the current context to make the
    // real upload fail on restore. A movie's subsequent depth reset must
    // not erase the failure that the application uses for its exit status.
    SDL_MinimizeWindow(window);
    REQUIRE(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
    REQUIRE(dk::Video_Init(hwnd, 640, 480, 16, 1));
    REQUIRE(!dk::Video_StartupPresentFailed());
    REQUIRE(SDL_GL_MakeCurrent(window, nullptr));
    SDL_RestoreWindow(window);
    dk::Video_ServicePendingPresent();
    REQUIRE(dk::Video_StartupPresentFailed());
    REQUIRE(SDL_GL_MakeCurrent(window, context));
    dk::Video_Change_BitDepth(8);
    REQUIRE(dk::Video_Ok() && dk::Video_StartupPresentFailed());

    dk::Video_DestroyWindow();
    REQUIRE(!dk::Video_HasSDLWindow() && !IsWindow(hwnd) && !SDL_GL_GetCurrentContext());
    REQUIRE(!dk::Video_OffScreenPtr() && !dk::Video_StartupPresentFailed());
    return true;
}

bool CheckWindowMode(const dk::sdl_video::Config& config) {
    const struct Teardown {
        ~Teardown() {
            dk::Video_DestroyWindow();
            dk::sdl_video::SetConfig({});
        }
    } teardown;
    dk::sdl_video::SetConfig(config);
    const auto hwnd = dk::Video_CreateWindow(nullptr, nullptr, "Dark Reign window mode", SW_SHOWNORMAL);
    auto* const window = SDL_GL_GetCurrentWindow();
    REQUIRE(hwnd && window);

    const auto check_windowed = [&] {
        constexpr SDL_WindowFlags mode_flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS | SDL_WINDOW_RESIZABLE;
        const SDL_WindowFlags expected = config.borderless ? SDL_WINDOW_BORDERLESS : SDL_WINDOW_RESIZABLE;
        REQUIRE((SDL_GetWindowFlags(window) & mode_flags) == expected);
        const auto frame_style = GetWindowLongPtrW(hwnd, GWL_STYLE) & (WS_CAPTION | WS_THICKFRAME);
        REQUIRE(frame_style == (config.borderless ? 0 : (WS_CAPTION | WS_THICKFRAME)));
        int w{}, h{};
        SDL_GetWindowSize(window, &w, &h);
        REQUIRE(w == 640 * config.scale && h == 480 * config.scale);
        return true;
    };
    const auto alt_enter = [&] {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(window);
        event.key.key = SDLK_RETURN;
        event.key.mod = SDL_KMOD_LALT;
        event.key.down = true;
        REQUIRE(SDL_PushEvent(&event));
        REQUIRE(dk::Video_PumpEvents(false, nullptr));
        return true;
    };

    if (!config.fullscreen) {
        REQUIRE(check_windowed());
        REQUIRE(alt_enter());
    }
    REQUIRE((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) == SDL_WINDOW_FULLSCREEN);
    REQUIRE(alt_enter());
    REQUIRE(check_windowed());
    return true;
}

} // namespace

namespace dk {
void standalone_startup_stage(const char*) {}
}

int main() {
    SDL_SetMainReady();
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "BLOCKED: SDL video initialization: %s\n", SDL_GetError());
        return 1;
    }
    bool core_available = false;
    const bool presenter_passed = Readback(core_available) && Refusal(core_available);
    SDL_Quit();
    return presenter_passed && VideoLifecycle() && CheckWindowMode({}) &&
           CheckWindowMode({.fullscreen = true}) &&
           CheckWindowMode({.borderless = true, .scale = 2}) ? 0 : 1;
}
