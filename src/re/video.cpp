#include "video.h"
#include "adv_controls.h"
#ifdef DARKREIGN_PORTMASTER
#include "handheld_input.h"
#include "handheld_options.h"
#include "key.h"
#include "video_touch.h"

#include <optional>
#endif
#include "dk_globals.h"
#include "dk_data.h"
#include "error.h"

#include "mouse.h"
#include "sdl_input.h"
#include "sdl_video_options.h"
#include "video_gl.h"
#include "adv_settings.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "dk_platform_posix.h"
#endif

#pragma warning(push, 3)
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h> // SDL_SetMainReady, SDL_RegisterApp (SDL_MAIN_HANDLED)
#pragma warning(pop)

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

namespace dk {
namespace {

// The pinned PE extractor scans this file for literal VAs. Keep the original
// video string inventory stable even though SDL3 no longer uses these strings.
// 0x005C7BB0 0x005C7BDC 0x005C7C00 0x005C7C04 0x005C7C24 0x005C7C50 0x005C7C64
// 0x005C7C84 0x005C7C9C 0x005C7CC0 0x005C7CC8 0x005C7CEC 0x005C7CF4 0x005C7D18 0x005C7D3C
// 0x005C7D44 0x005C7D68 0x005C7D90 0x005C7DA4 0x005C7DC8 0x005C7DF0 0x005C7E0C 0x005C7E30
// 0x005C7E38 0x005C7E5C 0x005C7E80 0x005C7E88 0x005C7EA0 0x005C7EC4 0x005C7ECC 0x005C7EE8
// 0x005C7F0C 0x005C7F14 0x005C7F30 0x005C7F54 0x005C7F5C 0x005C7F70 0x005C7F94 0x005C7F9C
// 0x005C7FB4 0x005C7FD8 0x005C7FE0 0x005C8004 0x005C800C 0x005C8030 0x005C8054 0x005C8080
// 0x005C80A4 0x005C80CC 0x005C80F8 0x005C8120 0x005C813C 0x005C8158 0x005C816C 0x005C8184
// 0x005C81A8 0x005C81B0 0x005C81D4 0x005C81DC 0x005C8200 0x005C822C 0x005C8250 0x005C8254
// 0x005C8278 0x005C82BC 0x005C82E0 0x005C834C 0x005C8370 0x005C83C0 0x005C83E4 0x005C8428
// 0x005C844C 0x005C8498 0x005C84BC 0x005C84FC 0x005C8520 0x005C8564 0x005C8588 0x005C85C8
// 0x005C85EC 0x005C8628 0x005C864C 0x005C86A4 0x005C86C8 0x005C8720 0x005C8744 0x005C8788
// 0x005C87AC 0x005C87E8 0x005C880C 0x005C8830 0x005C8854 0x005C8898 0x005C88BC 0x005C88EC
// 0x005C88FC

int video_error_storage{};
inline auto& video_error() noexcept { return video_error_storage; }
int width_storage{};
inline auto& width() noexcept { return width_storage; }
int height_storage{};
inline auto& height() noexcept { return height_storage; }
int pitch_storage{};
inline auto& pitch() noexcept { return pitch_storage; }
std::uint8_t* pixels_storage{};
inline auto& pixels() noexcept { return pixels_storage; }
int full_screen_storage{};
inline auto& full_screen() noexcept { return full_screen_storage; }
inline auto& brightness() noexcept { return ::dk::tactics_run_options.brightness; }
RECT window_rect_storage{};
inline auto& window_rect() noexcept { return window_rect_storage; }
HWND video_window_storage{};
inline auto& video_window() noexcept { return video_window_storage; }
inline auto& application_window() noexcept { return ::dk::g_game_window; }
int offscreen_locked_storage{};
inline auto& offscreen_locked() noexcept { return offscreen_locked_storage; }
int initialized_storage{};
inline auto& initialized() noexcept { return initialized_storage; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }

constexpr int kUnsupportedModeError = static_cast<int>(0x88760140U);
constexpr int kSmackerPixelFormatRgb565 = 0x235;
constexpr Uint64 kUnsyncedFrameIntervalMs = 16;

struct SdlState {
    std::mutex mutex;
    SDL_Window* window = nullptr;
    video_gl::Presenter presenter;
    HWND hwnd = nullptr;
#ifdef _WIN32
    WNDPROC window_proc = nullptr;
    bool title_drag_active = false;
    POINT title_drag_offset{};
    POINT title_drag_origin{};
    HMONITOR move_monitor = nullptr;
    bool move_pending = false;
#endif
    RECT cursor_viewport{};
    video_gl::Viewport viewport{};
    int drawable_width = 0;
    int drawable_height = 0;
    int client_width = 0;
    int client_height = 0;
    std::atomic<bool> uncaptured_cursor{false};
    std::atomic<std::uint32_t> main_thread_id{0};
    std::atomic<bool> has_window{false};
    bool sdl_video_initialized = false;
    bool app_registered = false;
    bool borderless_fullscreen = false;
    std::atomic<bool> mouse_released{false};
    Uint8 recapture_button = 0;
    int offscreen_depth = 8;
    int frame_width = 0;
    int frame_height = 0;
    int frame_pitch = 0;
    bool dynamic_gameplay_mode = false;
#ifdef DARKREIGN_PORTMASTER
    void (*controller_event)(const SDL_Event&) = nullptr;
#endif
    VideoLiveResizeCallback live_resize_callback = nullptr;
    bool in_live_resize = false;
    bool gameplay_resize_pending = false;
    int pending_gameplay_width = 0;
    int pending_gameplay_height = 0;
    bool present_dirty = false;
    bool first_frame_presented = false;
    bool startup_present_failed = false;
    std::string startup_present_error;
    Uint64 last_present_ticks = 0;

    std::vector<std::uint8_t> offscreen_buffer;
    std::vector<std::uint8_t> back_buffer;
    std::vector<std::uint8_t> primary_buffer;
    std::vector<std::uint32_t> rgba_buffer;
    std::array<std::uint32_t, 256> palette_argb{};
#ifndef DARKREIGN_PORTMASTER
    std::vector<video_gl::OverlayCommand> overlays;
    bool fog_active = false;
    int fog_grid_w = 0, fog_grid_h = 0;
    float fog_origin_x = 0.0f, fog_origin_y = 0.0f;
    int fog_clip_x = 0, fog_clip_y = 0, fog_clip_w = 0, fog_clip_h = 0;
    std::vector<std::uint8_t> fog_corners;
    std::vector<std::uint8_t> pre_fog_buffer;
    std::vector<std::uint32_t> fog_ui_mask;
    int fog_mask_w = 0, fog_mask_h = 0;
    bool backdrop_active = false;
    int backdrop_w = 0, backdrop_h = 0;
    std::vector<std::uint32_t> backdrop_rgba;
    video_gl::SubpixelScroll subpixel_scroll{};
#endif
};

SdlState g_sdl;

#ifdef DARKREIGN_PORTMASTER
SDL_Gamepad* controller{};
SDL_JoystickID controller_id = 0;
bool controller_subsystem{};
HandheldFocusCallbacks pad_focus;
CameraIntent camera_intent{};
Uint64 previous_controller_ticks{};
VideoTouch touch;
bool stick_owns_pointer{};

void MoveHandheldPointer(PadPoint point) {
    if (Video_FullScreen()) {
        int x{}, y{};
        unsigned buttons{};
        Mouse_Current(&x, &y, &buttons);
        Mouse_HandleMotion(point.x - x, point.y - y);
    } else {
        Mouse_SetPosition(point.x, point.y);
    }
}

void PushOskKey(SDL_Keycode key) {
    if (!g_sdl.window) return;
    SDL_Event event{};
    event.key.type = SDL_EVENT_KEY_DOWN;
    event.key.timestamp = SDL_GetTicksNS();
    event.key.windowID = SDL_GetWindowID(g_sdl.window);
    event.key.down = true;
    event.key.key = key;
    event.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
    SDL_PushEvent(&event);
    event.key.type = SDL_EVENT_KEY_UP;
    event.key.down = false;
    SDL_PushEvent(&event);
}

HandheldInput handheld({
    [](PadPoint point) {
        stick_owns_pointer = true;
        if (pad_focus.pointer) pad_focus.pointer();
        MoveHandheldPointer(point);
    },
    [](bool left, bool down, PadPoint) {
        if (left && touch.active()) return;
        if (down && pad_focus.pointer) pad_focus.pointer();
        int x{}, y{};
        unsigned buttons{};
        Mouse_Current(&x, &y, &buttons);
        Mouse_HandleButton(left, down, static_cast<Uint32>(SDL_GetTicks()), x, y);
    },
    [](PadAction action) {
        if (Input_TextFocused()) {
            switch (action) {
            case PadAction::up: PushOskKey(SDLK_UP); break;
            case PadAction::down: PushOskKey(SDLK_DOWN); break;
            case PadAction::left: PushOskKey(SDLK_LEFT); break;
            case PadAction::right: PushOskKey(SDLK_RIGHT); break;
            case PadAction::activate: PushOskKey(SDLK_RETURN); break;
            case PadAction::back: PushOskKey(SDLK_ESCAPE); break;
            case PadAction::next_panel: PushOskKey(SDLK_TAB); break;
            case PadAction::previous_panel: PushOskKey(SDLK_LSHIFT); break;
            default: break;
            }
            return;
        }
        if (pad_focus.action) pad_focus.action(action);
        else if (action == PadAction::activate || action == PadAction::back) {
            const auto scan = static_cast<std::uint8_t>(action == PadAction::activate ? 0x1C : 0x01);
            Key_HandleScan(scan, true);
            Key_HandleScan(scan, false);
        }
    },
    [] { return Input_TextFocused() || (pad_focus.repeat && pad_focus.repeat()); },
    [] {
        touch.reset();
        stick_owns_pointer = false;
        Mouse_ResetButtons();
    },
    Input_TextFocused,
    [] { PushOskKey(SDLK_F12); },
    [] { return pad_focus.focus_highlighted_text && pad_focus.focus_highlighted_text(); },
    // Movie and splash loops accept Enter. Without a scene handler, don't
    // carry a held skip button into the next scene as a mouse gesture.
    [] { return !pad_focus.action || (pad_focus.has_focus && pad_focus.has_focus()); },
    [] { return pad_focus.secondary_is_back(); },
});
HandheldController controller_mapping(handheld);

void OpenController(SDL_JoystickID id) {
    if (controller || !SDL_IsGamepad(id)) return;
    controller = SDL_OpenGamepad(id);
    if (controller) controller_id = SDL_GetGamepadID(controller);
}

void OpenFirstController() {
    int count{};
    if (auto* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count && !controller; ++i) OpenController(ids[i]);
        SDL_free(ids);
    }
}

void CloseController() {
    if (controller) SDL_CloseGamepad(controller);
    controller = nullptr;
    controller_id = 0;
    controller_mapping.reset();
    camera_intent = {};
}

void HandleController(const SDL_Event& event) {
    if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
        OpenController(event.gdevice.which);
    } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED && event.gdevice.which == controller_id) {
        CloseController();
        OpenFirstController();
    } else if (event.type == SDL_EVENT_GAMEPAD_REMAPPED && event.gdevice.which == controller_id) {
        controller_mapping.reset();
    } else if (controller && event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == controller_id) {
        const auto axis = [](SDL_GamepadAxis which) { return SDL_GetGamepadAxis(controller, which); };
        switch (event.gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: case SDL_GAMEPAD_AXIS_LEFTY:
            handheld.axis(false, axis(SDL_GAMEPAD_AXIS_LEFTX), axis(SDL_GAMEPAD_AXIS_LEFTY)); break;
        case SDL_GAMEPAD_AXIS_RIGHTX: case SDL_GAMEPAD_AXIS_RIGHTY:
            handheld.axis(true, axis(SDL_GAMEPAD_AXIS_RIGHTX), axis(SDL_GAMEPAD_AXIS_RIGHTY)); break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
            // SDL reports both analog triggers and buttons mapped as triggers as axis events.
            controller_mapping.trigger(event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER, event.gaxis.value,
                                       HandheldOptionEnabled(HandheldOption::swap_shoulders));
            break;
        default: break;
        }
    } else if (controller && (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
               event.gbutton.which == controller_id) {
        // SDL3 names face buttons by position: SOUTH/EAST/WEST/NORTH were A/B/X/Y.
        constexpr SDL_GamepadButton buttons[]{
            SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_DPAD_UP,
            SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
            SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
            SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START,
            SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
        };
        static_assert(std::size(buttons) == static_cast<unsigned>(PadButton::count));
        for (unsigned i = 0; i < std::size(buttons); ++i) {
            if (event.gbutton.button == buttons[i]) {
                controller_mapping.button(static_cast<PadButton>(i), event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN,
                                          HandheldOptionEnabled(HandheldOption::swap_shoulders),
                                          HandheldOptionEnabled(HandheldOption::swap_face_buttons));
                break;
            }
        }
    }
}

void AdvanceController() {
    const auto now = SDL_GetTicks();
    const double seconds = previous_controller_ticks ? (now - previous_controller_ticks) / 1000.0 : 0.0;
    previous_controller_ticks = now;
    if (!controller || touch.active()) return;
    handheld.set_bounds(std::max(640, width()), std::max(480, height()));
    int x{}, y{};
    unsigned buttons{};
    Mouse_Current(&x, &y, &buttons);
    handheld.synchronize_position({x, y});
    camera_intent = handheld.advance(seconds, true);
}
#endif

struct LiveResizeGuard {
    LiveResizeGuard() { g_sdl.in_live_resize = true; }
    ~LiveResizeGuard() { g_sdl.in_live_resize = was_active; }

    const bool was_active = g_sdl.in_live_resize;
};

std::uint32_t current_video_thread() noexcept {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return static_cast<std::uint32_t>(SDL_GetCurrentThreadID());
#endif
}

#ifndef _WIN32
int MulDiv(int value, int numerator, int denominator) {
    if (!denominator) return -1;
    const auto product = static_cast<std::int64_t>(value) * numerator;
    const auto divisor = static_cast<std::int64_t>(denominator);
    const auto half = (divisor < 0 ? -divisor : divisor) / 2;
    const auto result = (product + (product < 0 ? -half : half)) / divisor;
    if (result < std::numeric_limits<int>::min() || result > std::numeric_limits<int>::max()) return -1;
    return static_cast<int>(result);
}
#endif

bool cursor_position(POINT* point) {
#ifdef _WIN32
    return GetCursorPos(point) != FALSE;
#else
    float x{}, y{};
    SDL_GetMouseState(&x, &y);
    point->x = static_cast<int>(x);
    point->y = static_cast<int>(y);
    return g_sdl.window != nullptr;
#endif
}

bool to_client(POINT* point) {
#ifdef _WIN32
    return ScreenToClient(g_sdl.hwnd, point) != FALSE;
#else
    (void)point; // SDL's pointer is already window-local.
    return g_sdl.window != nullptr;
#endif
}

bool to_desktop(POINT* point) {
#ifdef _WIN32
    return ClientToScreen(g_sdl.hwnd, point) != FALSE;
#else
    (void)point; // Keep cursor positions window-local for SDL_WarpMouseInWindow.
    return g_sdl.window != nullptr;
#endif
}

bool client_rect(RECT* client) {
#ifdef _WIN32
    return GetClientRect(g_sdl.hwnd, client) != FALSE;
#else
    if (!g_sdl.window) return false;
    *client = {};
    SDL_GetWindowSize(g_sdl.window, &client->right, &client->bottom);
    return true;
#endif
}

void warp_cursor(int x, int y) {
#ifdef _WIN32
    SetCursorPos(x, y);
#else
    SDL_WarpMouseInWindow(g_sdl.window, static_cast<float>(x), static_cast<float>(y));
#endif
}

bool is_main_thread() noexcept {
    const auto owner = g_sdl.main_thread_id.load(std::memory_order_acquire);
    return owner != 0 && owner == current_video_thread();
}

bool pointer_inside_client() {
    POINT point{};
    RECT client{};
#ifdef _WIN32
    return GetCursorPos(&point) && ScreenToClient(g_sdl.hwnd, &point) &&
           GetClientRect(g_sdl.hwnd, &client) && PtInRect(&client, point);
#else
    return cursor_position(&point) && to_client(&point) && client_rect(&client) &&
           point.x >= client.left && point.x < client.right &&
           point.y >= client.top && point.y < client.bottom;
#endif
}

std::pair<int, int> gameplay_frame_size_for_drawable(int drawable_w, int drawable_h) noexcept {
    const auto& config = sdl_video::GetConfig();
    // Advanced: like 0.7.1, the battle screen is rendered at a fixed height
    // ([Display] GameHeight, default 720: 1280x720 on a 16:9 screen) and scaled
    // up to the window, so the interface keeps its size on big screens.
    // --scale=N on the command line keeps dd7's divisor instead.
    if (!config.scale_given && drawable_w > 0 && drawable_h > 0) {
        static const int game_height = adv::GetInt("Display", "GameHeight", 720, 480, 4320);
        if (drawable_h > game_height) {
            const int width = static_cast<int>(static_cast<long long>(drawable_w) * game_height / drawable_h);
            return {(std::max)(640, width), game_height};
        }
        return {(std::max)(640, drawable_w), (std::max)(480, drawable_h)};
    }
    const int scale = std::clamp(config.scale, 1, 4);
    return {
        (std::max)(640, drawable_w / scale),
        (std::max)(480, drawable_h / scale),
    };
}

bool update_window_rect_locked() {
    if (!g_sdl.window || (SDL_GetWindowFlags(g_sdl.window) & SDL_WINDOW_MINIMIZED)) return false;

    int drawable_w{}, drawable_h{};
    SDL_GetWindowSizeInPixels(g_sdl.window, &drawable_w, &drawable_h);
    RECT client{};
    if (drawable_w <= 0 || drawable_h <= 0 || !client_rect(&client) ||
        client.right <= 0 || client.bottom <= 0) return false;

    const int frame_w = g_sdl.frame_width > 0 ? g_sdl.frame_width : 640;
    const int frame_h = g_sdl.frame_height > 0 ? g_sdl.frame_height : 480;
#ifdef DARKREIGN_PORTMASTER
    const auto viewport = g_sdl.dynamic_gameplay_mode
        ? video_gl::Viewport{0, 0, drawable_w, drawable_h}
        : video_gl::FitViewport(frame_w, frame_h, drawable_w, drawable_h);
#else
    const auto viewport = video_gl::FitViewport(frame_w, frame_h, drawable_w, drawable_h);
#endif
    if (!viewport.w || !viewport.h) return false;
    if (g_sdl.drawable_width != drawable_w || g_sdl.drawable_height != drawable_h) {
        if (g_sdl.presenter.HasFrame()) g_sdl.present_dirty = true;
    }
    g_sdl.drawable_width = drawable_w;
    g_sdl.drawable_height = drawable_h;
    g_sdl.client_width = client.right;
    g_sdl.client_height = client.bottom;
    g_sdl.viewport = viewport;

    if (sdl_video::GetConfig().no_mouse_capture) {
        // The uncaptured desktop cursor is projected onto the game frame.
        const auto map = [&](int x, int y) {
            return video_gl::LogicalToClient(viewport, x, y, frame_w, frame_h,
                                             drawable_w, drawable_h, client.right, client.bottom);
        };
        const auto start = map(0, 0);
        const auto end = map(frame_w, frame_h);
        POINT first{start.x, start.y}, last{end.x, end.y};
        if (to_desktop(&first) && to_desktop(&last)) {
            g_sdl.cursor_viewport = {first.x, first.y, last.x, last.y};
        }
    } else if (full_screen()) {
        window_rect() = {0, 0, frame_w, frame_h};
    } else {
        POINT first{0, 0}, last{client.right, client.bottom};
        if (to_desktop(&first) && to_desktop(&last)) {
            window_rect() = {first.x, first.y, last.x, last.y};
        }
    }
    return true;
}

#ifdef DARKREIGN_PORTMASTER
void HandleTouch(const SDL_TouchFingerEvent& event) {
    if (Video_MouseReleased()) return;
    int frame_w{}, frame_h{};
    touch.handle(event, [] { return !Input_TextFocused() && Video_WindowHasFocus(); },
        [&](float x, float y) -> std::optional<PadPoint> {
            std::lock_guard<std::mutex> lock(g_sdl.mutex);
            if (!update_window_rect_locked()) return std::nullopt;
            frame_w = g_sdl.frame_width;
            frame_h = g_sdl.frame_height;
            const auto point = video_gl::TouchToLogical(g_sdl.viewport, x, y, frame_w, frame_h,
                                                        g_sdl.drawable_width, g_sdl.drawable_height);
            if (!point) return std::nullopt;
            return PadPoint{point->x, point->y};
        },
        [&](PadPoint point, bool down) {
            if (down) {
                camera_intent = {};
                Handheld_PointerTakeover();
            }
            handheld.set_bounds(frame_w, frame_h);
            handheld.synchronize_position(point);
            MoveHandheldPointer(point);
        },
        [](bool down, Uint32 timestamp, PadPoint point) {
            Mouse_HandleButton(true, down, timestamp, point.x, point.y);
        });
}
#endif

// Both callers hold g_sdl.mutex.
void recapture_mouse() {
    g_sdl.recapture_button = 0;
    if (!Video_MouseReleased()) return;

    // Sample the desktop pointer before relative mode can move it.
    POINT point{};
    const bool have_position = g_sdl.presenter.HasFrame() && update_window_rect_locked() &&
                               cursor_position(&point) && to_client(&point);
    if (have_position) {
        const auto& viewport = g_sdl.viewport;
        const int dx = MulDiv(point.x, g_sdl.drawable_width, g_sdl.client_width) - viewport.x;
        const int dy = MulDiv(point.y, g_sdl.drawable_height, g_sdl.client_height) -
                       (g_sdl.drawable_height - viewport.y - viewport.h);
        point.x = std::clamp(MulDiv(dx, g_sdl.frame_width, viewport.w), 0, g_sdl.frame_width - 1);
        point.y = std::clamp(MulDiv(dy, g_sdl.frame_height, viewport.h), 0, g_sdl.frame_height - 1);
    }

    g_sdl.mouse_released.store(false, std::memory_order_relaxed);
    SDL_HideCursor();
    if (Video_WindowHasFocus()) Mouse_Acquire();
    if (have_position) Mouse_SetPosition(point.x, point.y);
    standalone_startup_stage("SDL3 mouse recaptured");
}

BOOL WINAPI get_uncaptured_cursor_position(POINT* point) {
    if (!cursor_position(point)) return FALSE;
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    const auto& viewport = g_sdl.cursor_viewport;
    if (g_sdl.frame_width > 0 && g_sdl.frame_height > 0 &&
        viewport.right > viewport.left && viewport.bottom > viewport.top) {
        point->x = MulDiv(point->x - viewport.left, g_sdl.frame_width, viewport.right - viewport.left);
        point->y = MulDiv(point->y - viewport.top, g_sdl.frame_height, viewport.bottom - viewport.top);
    }
    return TRUE;
}

bool uses_gpu_palette_locked() noexcept {
#ifndef DARKREIGN_PORTMASTER
    return g_sdl.offscreen_depth == 8 && g_sdl.frame_pitch == g_sdl.frame_width;
#else
    return false;
#endif
}

// Print Screen: the frame as the game drew it (before scaling), as a 24-bit BMP
// in Screenshots\DarkReign_YYYYMMDD_HHMMSS.bmp. F11 and F12 are the game's
// brightness keys, so they stay free.
bool save_screenshot_locked() {
    const int w = g_sdl.frame_width, h = g_sdl.frame_height;
    const bool gpu_palette = uses_gpu_palette_locked();
    if (w <= 0 || h <= 0) return false;
    if (gpu_palette) {
        if (g_sdl.primary_buffer.size() < static_cast<std::size_t>(w) * h) return false;
    } else if (g_sdl.rgba_buffer.size() < static_cast<std::size_t>(w) * h) {
        return false;
    }
    std::error_code ec;
    const auto folder = std::filesystem::current_path(ec) / "Screenshots";
    std::filesystem::create_directories(folder, ec);
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[64];
    std::strftime(name, sizeof(name), "DarkReign_%Y%m%d_%H%M%S", &local);
    auto path = folder / (std::string(name) + ".bmp");
    for (int n = 2; std::filesystem::exists(path, ec) && n < 100; ++n)
        path = folder / (std::string(name) + "_" + std::to_string(n) + ".bmp");

    const std::uint32_t row = (static_cast<std::uint32_t>(w) * 3 + 3) & ~3u;
    const std::uint32_t image = row * static_cast<std::uint32_t>(h);
    std::vector<std::uint8_t> file(54 + image, 0);
    const auto put16 = [&](std::size_t at, std::uint32_t v) {
        file[at] = static_cast<std::uint8_t>(v & 0xFF);
        file[at + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    };
    const auto put32 = [&](std::size_t at, std::uint32_t v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    file[0] = 'B';
    file[1] = 'M';
    put32(2, static_cast<std::uint32_t>(file.size()));
    put32(10, 54);
    put32(14, 40);
    put32(18, static_cast<std::uint32_t>(w));
    put32(22, static_cast<std::uint32_t>(h));
    put16(26, 1);
    put16(28, 24);
    put32(34, image);
    for (int y = 0; y < h; ++y) {
        // BMP rows run bottom-up.
        auto* dst = file.data() + 54 + static_cast<std::size_t>(y) * row;
        if (gpu_palette) {
            const auto* src = g_sdl.primary_buffer.data() + static_cast<std::size_t>(h - 1 - y) * g_sdl.frame_pitch;
            for (int x = 0; x < w; ++x) {
                const std::uint32_t argb = g_sdl.palette_argb[src[x]];
                dst[x * 3] = static_cast<std::uint8_t>(argb & 0xFF);
                dst[x * 3 + 1] = static_cast<std::uint8_t>((argb >> 8) & 0xFF);
                dst[x * 3 + 2] = static_cast<std::uint8_t>((argb >> 16) & 0xFF);
            }
        } else {
            const auto* src = g_sdl.rgba_buffer.data() + static_cast<std::size_t>(h - 1 - y) * w;
            for (int x = 0; x < w; ++x) {
                dst[x * 3] = static_cast<std::uint8_t>(src[x] & 0xFF);
                dst[x * 3 + 1] = static_cast<std::uint8_t>((src[x] >> 8) & 0xFF);
                dst[x * 3 + 2] = static_cast<std::uint8_t>((src[x] >> 16) & 0xFF);
            }
        }
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    return static_cast<bool>(out);
}

// [Window] in dkreign_Advanced.ini: the last windowed size and position (in
// window coordinates), Maximized and Fullscreen. Command-line window flags win.
struct SavedWindow {
    int x = 0, y = 0, w = 0, h = 0;
    bool has_position = false;
    bool has_size = false;
    bool maximized = false;
    bool fullscreen = false;
};

SavedWindow saved_window() {
    SavedWindow saved;
    saved.w = adv::GetInt("Window", "Width", 0, 640, 16384);
    saved.h = adv::GetInt("Window", "Height", 0, 480, 16384);
    saved.has_size = saved.w > 0 && saved.h > 0;
    constexpr int kNoPosition = 1 << 20; // ("far" is a macro in <windows.h>)
    saved.x = adv::GetInt("Window", "X", kNoPosition, -kNoPosition + 1, kNoPosition - 1);
    saved.y = adv::GetInt("Window", "Y", kNoPosition, -kNoPosition + 1, kNoPosition - 1);
    saved.has_position = saved.x != kNoPosition && saved.y != kNoPosition;
    saved.maximized = adv::GetInt("Window", "Maximized", 0) != 0;
    saved.fullscreen = adv::GetInt("Window", "Fullscreen", 0) != 0;
    return saved;
}

// Records the current window state; written to the file at most every 2 s.
void remember_window_locked(bool force_write = false) {
    if (!g_sdl.window) return;
    const auto flags = SDL_GetWindowFlags(g_sdl.window);
    adv::SetInt("Window", "Fullscreen", g_sdl.borderless_fullscreen ? 1 : 0);
    if (!(flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED))) {
        const bool maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
        adv::SetInt("Window", "Maximized", maximized ? 1 : 0);
        if (!maximized) {
            int x{}, y{}, w{}, h{};
            if (SDL_GetWindowPosition(g_sdl.window, &x, &y)) {
                adv::SetInt("Window", "X", x);
                adv::SetInt("Window", "Y", y);
            }
            if (SDL_GetWindowSize(g_sdl.window, &w, &h) && w >= 640 && h >= 480) {
                adv::SetInt("Window", "Width", w);
                adv::SetInt("Window", "Height", h);
            }
        }
    }
    static Uint64 last_write = 0;
    const auto now = SDL_GetTicks();
    if (force_write || now - last_write >= 2000) {
        last_write = now;
        adv::Save();
    }
}

#ifndef DARKREIGN_PORTMASTER
// [Display] in dkreign_Advanced.ini: Filter 0 pixels, 1 smooth, 2 Catmull-Rom,
// 3 Lanczos-2, 4 xBR (default); Contrast, Saturation, Brightness, Gamma in
// percent (100 = unchanged). --nearest, --linear and --filter=N override Filter.
video_gl::PresentOptions present_options() {
    video_gl::PresentOptions options;
    const int command_filter = sdl_video::GetConfig().filter;
    const int filter = command_filter >= 0 ? command_filter : adv::GetInt("Display", "Filter", 4, 0, 4);
    options.filter = static_cast<video_gl::Filter>(filter);
    options.contrast = static_cast<float>(adv::GetInt("Display", "Contrast", 100, 50, 200)) / 100.0f;
    options.saturation = static_cast<float>(adv::GetInt("Display", "Saturation", 100, 0, 200)) / 100.0f;
    options.brightness = static_cast<float>(adv::GetInt("Display", "Brightness", 100, 50, 200)) / 100.0f;
    options.gamma = static_cast<float>(adv::GetInt("Display", "Gamma", 100, 50, 200)) / 100.0f;
    options.sharpen = static_cast<float>(adv::GetInt("Display", "Sharpen", 35, 0, 100)) / 100.0f;
    options.bloom = static_cast<float>(adv::GetInt("Display", "Bloom", 45, 0, 100)) / 100.0f;
    return options;
}
#endif

bool present_locked(bool pace_flip, std::string* error = nullptr) {
    const bool gpu_palette = uses_gpu_palette_locked();
    if (!g_sdl.presenter.HasFrame() || (gpu_palette ? g_sdl.primary_buffer.empty() : g_sdl.rgba_buffer.empty()))
        return false;
    if (!g_sdl.startup_present_error.empty()) return false;
    g_sdl.present_dirty = true;
    // Cursor workers only publish CPU pixels. A minimized window keeps the
    // pending frame and the last valid cursor transform until it is restored.
    if (!is_main_thread() || !update_window_rect_locked()) return true;
    if (pace_flip && g_sdl.presenter.SwapInterval() == 0) {
        const Uint64 now = SDL_GetTicks();
        if (g_sdl.last_present_ticks != 0 && now - g_sdl.last_present_ticks < kUnsyncedFrameIntervalMs) {
            SDL_Delay(static_cast<Uint32>(kUnsyncedFrameIntervalMs - (now - g_sdl.last_present_ticks)));
        }
    }
    auto* detail = error;
    if (!detail && !g_sdl.first_frame_presented) detail = &g_sdl.startup_present_error;
#ifndef DARKREIGN_PORTMASTER
    g_sdl.presenter.SetOverlays(g_sdl.overlays);
    g_sdl.presenter.SetSubpixelScroll(g_sdl.subpixel_scroll);
    if (gpu_palette && g_sdl.backdrop_active && !g_sdl.backdrop_rgba.empty()) {
        g_sdl.presenter.SetShellBackdrop(g_sdl.backdrop_rgba.data(), g_sdl.backdrop_w, g_sdl.backdrop_h);
    } else {
        g_sdl.presenter.ClearShellBackdrop();
    }
    if (gpu_palette && g_sdl.fog_active && !g_sdl.fog_corners.empty() && !g_sdl.fog_ui_mask.empty()) {
        video_gl::FogLayer fog{};
        fog.active = true;
        fog.grid_w = g_sdl.fog_grid_w;
        fog.grid_h = g_sdl.fog_grid_h;
        fog.origin_x = g_sdl.fog_origin_x;
        fog.origin_y = g_sdl.fog_origin_y;
        fog.clip_x = g_sdl.fog_clip_x;
        fog.clip_y = g_sdl.fog_clip_y;
        fog.clip_w = g_sdl.fog_clip_w;
        fog.clip_h = g_sdl.fog_clip_h;
        fog.corners = g_sdl.fog_corners.data();
        fog.ui_mask = g_sdl.fog_ui_mask.data();
        fog.mask_w = g_sdl.fog_mask_w;
        fog.mask_h = g_sdl.fog_mask_h;
        g_sdl.presenter.SetFogLayer(fog);
    } else {
        g_sdl.presenter.ClearFogLayer();
    }
    const bool drawn = gpu_palette
        ? g_sdl.presenter.DrawIndexed(g_sdl.primary_buffer.data(), g_sdl.palette_argb.data(),
                                      g_sdl.viewport, g_sdl.drawable_height, detail)
        : g_sdl.presenter.Draw(g_sdl.rgba_buffer.data(), g_sdl.viewport, g_sdl.drawable_height, detail);
#else
    const bool drawn = g_sdl.presenter.Draw(g_sdl.rgba_buffer.data(), g_sdl.viewport, g_sdl.drawable_height, detail);
#endif
    if (!drawn || !g_sdl.presenter.Swap(detail)) {
        if (detail == &g_sdl.startup_present_error) g_sdl.startup_present_failed = true;
        return false;
    }
    g_sdl.first_frame_presented = true;
    g_sdl.present_dirty = false;
    g_sdl.last_present_ticks = SDL_GetTicks();
    return true;
}

#ifdef _WIN32
void finish_title_drag(HWND window) {
    g_sdl.title_drag_active = false;
    g_sdl.move_monitor = nullptr;
    if (GetCapture() == window) ReleaseCapture();
    if (g_sdl.move_pending) {
        g_sdl.move_pending = false;
        // SDL reads the actual rectangle; the flags avoid a duplicate WM_MOVE.
        WINDOWPOS position{window, nullptr, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE};
        CallWindowProcW(g_sdl.window_proc, window, WM_WINDOWPOSCHANGED, 0,
                        reinterpret_cast<LPARAM>(&position));
        standalone_startup_stage("SDL3 title-bar move synchronized");
    }
}

void move_title_bar_window(HWND window, LONG x, LONG y) {
    SetWindowPos(window, nullptr, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

LRESULT CALLBACK video_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_SIZE: {
        const LRESULT result = CallWindowProcW(g_sdl.window_proc, window, message, wparam, lparam);
        if (wparam != SIZE_MINIMIZED && g_sdl.dynamic_gameplay_mode &&
            g_sdl.live_resize_callback && !g_sdl.in_live_resize) {
            int dw{}, dh{};
            SDL_GetWindowSizeInPixels(g_sdl.window, &dw, &dh);
            const auto [target_w, target_h] = gameplay_frame_size_for_drawable(dw, dh);
            if (target_w != g_sdl.frame_width || target_h != g_sdl.frame_height) {
                const LiveResizeGuard guard;
                g_sdl.live_resize_callback(target_w, target_h);
                std::lock_guard<std::mutex> lock(g_sdl.mutex);
                if (target_w == g_sdl.frame_width && target_h == g_sdl.frame_height)
                    g_sdl.gameplay_resize_pending = false;
            }
        }
        return result;
    }
    case WM_NCLBUTTONDOWN:
        if (wparam == HTCAPTION && Video_MouseReleased() && !IsZoomed(window)) {
            POINT cursor{};
            RECT bounds{};
            if (!GetCursorPos(&cursor) || !GetWindowRect(window, &bounds)) break;
            SetCapture(window);
            if (GetCapture() != window) break;

            // The default title-bar handler enters a throttled Win32 move
            // loop. Process pointer messages directly while the game is paused.
            g_sdl.title_drag_offset = {cursor.x - bounds.left, cursor.y - bounds.top};
            g_sdl.title_drag_origin = {bounds.left, bounds.top};
            g_sdl.move_monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
            g_sdl.title_drag_active = true;
            MSG msg{};
            BOOL status = 1;
            while (g_sdl.title_drag_active && (status = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (g_sdl.title_drag_active) finish_title_drag(window);
            if (status == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if (g_sdl.title_drag_active) {
            POINT cursor{};
            if (GetCursorPos(&cursor)) {
                move_title_bar_window(window, cursor.x - g_sdl.title_drag_offset.x,
                                      cursor.y - g_sdl.title_drag_offset.y);
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_sdl.title_drag_active) {
            finish_title_drag(window);
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (g_sdl.title_drag_active && wparam == VK_ESCAPE) {
            move_title_bar_window(window, g_sdl.title_drag_origin.x, g_sdl.title_drag_origin.y);
            finish_title_drag(window);
            return 0;
        }
        break;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
    case WM_CLOSE:
        if (g_sdl.title_drag_active) finish_title_drag(window);
        break;
    case WM_WINDOWPOSCHANGED:
        if (g_sdl.title_drag_active) {
            const auto& position = *reinterpret_cast<const WINDOWPOS*>(lparam);
            constexpr UINT not_move_only = SWP_NOMOVE | SWP_SHOWWINDOW | SWP_HIDEWINDOW | SWP_FRAMECHANGED;
            if ((position.flags & (SWP_NOSIZE | SWP_NOZORDER)) == (SWP_NOSIZE | SWP_NOZORDER) &&
                !(position.flags & not_move_only) &&
                MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) == g_sdl.move_monitor) {
                // The compositor can move the existing frame. SDL otherwise
                // runs clip/display bookkeeping and invalidates it per sample.
                g_sdl.move_pending = true;
                return DefWindowProcW(window, message, wparam, lparam);
            }
            g_sdl.move_pending = false; // SDL reads the current geometry below.
            g_sdl.move_monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        }
        break;
    }
    return CallWindowProcW(g_sdl.window_proc, window, message, wparam, lparam);
}
#endif

void convert_primary_to_rgba_locked() {
    if (g_sdl.rgba_buffer.empty() || g_sdl.primary_buffer.empty()) return;
    if (g_sdl.offscreen_depth == 8) {
        Video_ConvertIndexedToArgb(g_sdl.rgba_buffer.data(), g_sdl.primary_buffer.data(),
                                   g_sdl.frame_width, g_sdl.frame_height, g_sdl.frame_pitch,
                                   g_sdl.palette_argb.data());
    } else if (g_sdl.offscreen_depth == 16) {
        for (int y = 0; y < g_sdl.frame_height; ++y) {
            const auto* src_row = reinterpret_cast<const std::uint16_t*>(
                g_sdl.primary_buffer.data() + static_cast<std::size_t>(y) * g_sdl.frame_pitch);
            auto* dst_row = g_sdl.rgba_buffer.data() + static_cast<std::size_t>(y) * g_sdl.frame_width;
            for (int x = 0; x < g_sdl.frame_width; ++x) {
                const std::uint32_t p = src_row[x];
                const std::uint32_t r5 = (p >> 11) & 0x1FU;
                const std::uint32_t g6 = (p >> 5) & 0x3FU;
                const std::uint32_t b5 = p & 0x1FU;
                const std::uint32_t r8 = (r5 << 3) | (r5 >> 2);
                const std::uint32_t g8 = (g6 << 2) | (g6 >> 4);
                const std::uint32_t b8 = (b5 << 3) | (b5 >> 2);
                dst_row[x] = 0xFF000000U | (r8 << 16) | (g8 << 8) | b8;
            }
        }
    }
}

void rebuild_palette_lut_locked(int first, int count) {
    const int level = brightness() > 0 ? static_cast<int>(brightness()) : 5;
    const int begin = std::clamp(first, 0, 256);
    const int end = std::clamp(first + count, begin, 256);
    for (int i = begin; i < end; ++i) {
        const auto& c = saved_video_palette[i];
        g_sdl.palette_argb[i] = Video_PackPaletteEntry(c.red, c.green, c.blue, level);
    }
}

void present_palette_locked() {
    // A palette change also recolors the frame that is already on screen.
    if (initialized() && g_sdl.offscreen_depth == 8 && !g_sdl.primary_buffer.empty()) {
        if (!uses_gpu_palette_locked()) convert_primary_to_rgba_locked();
        present_locked(false);
    }
}

void report_video_failure(HWND window, const std::string& detail) {
#ifdef _WIN32
    const auto message = "Desktop OpenGL 4.5 or later is required. Video startup failed during " + detail;
    standalone_startup_stage(message.c_str());
    MessageBoxA(window, message.c_str(), "Dark Reign - Video Error", MB_OK | MB_ICONERROR);
#else
    (void)window;
    standalone_startup_stage(detail.c_str());
    std::fprintf(stderr, "Dark Reign - Video Error: %s\n", detail.c_str());
#endif
}

void release_frame_locked() {
    g_sdl.presenter.ReleaseFrame();
#ifndef DARKREIGN_PORTMASTER
    g_sdl.overlays.clear();
    g_sdl.fog_active = false;
    g_sdl.subpixel_scroll = {};
    g_sdl.fog_corners.clear();
    g_sdl.pre_fog_buffer.clear();
    g_sdl.fog_ui_mask.clear();
    g_sdl.fog_mask_w = g_sdl.fog_mask_h = 0;
#endif
    g_sdl.offscreen_buffer.clear();
    g_sdl.back_buffer.clear();
    g_sdl.primary_buffer.clear();
    g_sdl.rgba_buffer.clear();
    g_sdl.frame_width = g_sdl.frame_height = g_sdl.frame_pitch = 0;
    g_sdl.dynamic_gameplay_mode = false;
    g_sdl.live_resize_callback = nullptr;
    g_sdl.gameplay_resize_pending = false;
    g_sdl.present_dirty = false;
    g_sdl.last_present_ticks = 0;
    g_sdl.first_frame_presented = false;
    g_sdl.startup_present_error.clear();
    initialized() = 0;
    offscreen_locked() = 0;
    video_window() = nullptr;
    pixels() = nullptr;
    width() = height() = pitch() = 0;
}

void destroy_window_locked() {
#ifdef DARKREIGN_PORTMASTER
    CloseController();
    if (controller_subsystem) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        controller_subsystem = false;
        previous_controller_ticks = 0;
    }
#endif
    g_sdl.has_window.store(false, std::memory_order_release);
    g_sdl.presenter.Close();
    release_frame_locked();
    g_sdl.startup_present_failed = false;
    g_sdl.uncaptured_cursor.store(false, std::memory_order_release);
    if (g_sdl.window) {
        remember_window_locked(true);
#ifdef _WIN32
        if (g_sdl.window_proc) {
            SetWindowLongPtrW(g_sdl.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_sdl.window_proc));
            g_sdl.window_proc = nullptr;
        }
#endif
        SDL_DestroyWindow(g_sdl.window);
        g_sdl.window = nullptr;
    }
    g_sdl.hwnd = nullptr;
    g_sdl.mouse_released.store(false, std::memory_order_relaxed);
    g_sdl.recapture_button = 0;
    g_sdl.cursor_viewport = {};
    g_sdl.viewport = {};
    g_sdl.drawable_width = g_sdl.drawable_height = g_sdl.client_width = g_sdl.client_height = 0;
    if (g_sdl.sdl_video_initialized) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        g_sdl.sdl_video_initialized = false;
    }
#ifdef _WIN32
    if (g_sdl.app_registered) {
        SDL_UnregisterApp();
        g_sdl.app_registered = false;
    }
#endif
    g_sdl.main_thread_id.store(0, std::memory_order_release);
}

} // namespace

// --- Pure testable pixel/palette helpers ---

std::uint32_t Video_PackPaletteEntry(std::uint8_t r, std::uint8_t g, std::uint8_t b, int brightness_level) noexcept {
    const auto scale = [brightness_level](std::uint8_t component) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::clamp(static_cast<int>(component) * brightness_level / 5, 0, 255));
    };
    return 0xFF000000U | (scale(r) << 16) | (scale(g) << 8) | scale(b);
}

void Video_ConvertIndexedToArgb(std::uint32_t* dst, const std::uint8_t* src,
                                int w, int h, int src_pitch,
                                const std::uint32_t* palette_argb) noexcept {
    for (int y = 0; y < h; ++y) {
        const auto* in = src + static_cast<std::size_t>(y) * src_pitch;
        auto* out = dst + static_cast<std::size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            out[x] = palette_argb[in[x]];
        }
    }
}

void Video_ScaleRgb565RectToArgb(std::uint32_t* dst_argb, std::uint16_t* dst_rgb565,
                                 const std::uint8_t* src_bytes, int src_pitch,
                                 int dst_left, int dst_top, int dst_right, int dst_bottom,
                                 int src_left, int src_top, int src_right, int src_bottom,
                                 int frame_width, int frame_height) noexcept {
    const int dl = std::clamp(dst_left, 0, frame_width);
    const int dt = std::clamp(dst_top, 0, frame_height);
    const int dr = std::clamp(dst_right, dl, frame_width);
    const int db = std::clamp(dst_bottom, dt, frame_height);
    const int dw = dr - dl;
    const int dh = db - dt;
    const int sw = src_right - src_left;
    const int sh = src_bottom - src_top;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    for (int dy = 0; dy < dh; ++dy) {
        const int sy = std::clamp(src_top + (dy * sh) / dh, 0, frame_height - 1);
        const auto* src_row = reinterpret_cast<const std::uint16_t*>(
            src_bytes + static_cast<std::size_t>(sy) * src_pitch);
        auto* argb_row = dst_argb + static_cast<std::size_t>(dt + dy) * frame_width + dl;
        auto* raw_row = dst_rgb565 ? (dst_rgb565 + static_cast<std::size_t>(dt + dy) * frame_width + dl) : nullptr;
        for (int dx = 0; dx < dw; ++dx) {
            const int sx = std::clamp(src_left + (dx * sw) / dw, 0, frame_width - 1);
            const std::uint16_t p = src_row[sx];
            if (raw_row) raw_row[dx] = p;
            const std::uint32_t r5 = (p >> 11) & 0x1FU;
            const std::uint32_t g6 = (p >> 5) & 0x3FU;
            const std::uint32_t b5 = p & 0x1FU;
            const std::uint32_t r8 = (r5 << 3) | (r5 >> 2);
            const std::uint32_t g8 = (g6 << 2) | (g6 >> 4);
            const std::uint32_t b8 = (b5 << 3) | (b5 >> 2);
            argb_row[dx] = 0xFF000000U | (r8 << 16) | (g8 << 8) | b8;
        }
    }
}

void Video_ScaleIndexedRectToArgb(std::uint32_t* dst_argb, std::uint8_t* dst_indexed,
                                  const std::uint8_t* src_bytes, int src_pitch,
                                  int dst_left, int dst_top, int dst_right, int dst_bottom,
                                  int src_left, int src_top, int src_right, int src_bottom,
                                  int frame_width, int frame_height,
                                  const std::uint32_t* palette_argb) noexcept {
    const int dl = std::clamp(dst_left, 0, frame_width);
    const int dt = std::clamp(dst_top, 0, frame_height);
    const int dr = std::clamp(dst_right, dl, frame_width);
    const int db = std::clamp(dst_bottom, dt, frame_height);
    const int dw = dr - dl;
    const int dh = db - dt;
    const int sw = src_right - src_left;
    const int sh = src_bottom - src_top;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    for (int dy = 0; dy < dh; ++dy) {
        const int sy = std::clamp(src_top + (dy * sh) / dh, 0, frame_height - 1);
        const auto* src_row = src_bytes + static_cast<std::size_t>(sy) * src_pitch;
        auto* argb_row = dst_argb + static_cast<std::size_t>(dt + dy) * frame_width + dl;
        auto* raw_row = dst_indexed ? (dst_indexed + static_cast<std::size_t>(dt + dy) * frame_width + dl) : nullptr;
        for (int dx = 0; dx < dw; ++dx) {
            const int sx = std::clamp(src_left + (dx * sw) / dw, 0, frame_width - 1);
            const std::uint8_t idx = src_row[sx];
            if (raw_row) raw_row[dx] = idx;
            argb_row[dx] = palette_argb[idx];
        }
    }
}

// --- SDL3 Window & Event Lifecycle ---

HWND__* Video_CreateWindow(HINSTANCE__* instance, const char* class_name, const char* title, int show) {
    std::unique_lock<std::mutex> lock(g_sdl.mutex);
    if (Video_MainThreadId() != 0 && !is_main_thread()) return nullptr;
    g_sdl.main_thread_id.store(current_video_thread(), std::memory_order_release);

    if (g_sdl.window) return g_sdl.hwnd;

    const auto fail = [&](const std::string& detail) -> HWND {
        destroy_window_locked();
        lock.unlock();
        report_video_failure(nullptr, detail);
        return nullptr;
    };
    SDL_SetMainReady();
#ifdef _WIN32
    if (class_name && *class_name && !g_sdl.app_registered) {
        if (SDL_RegisterApp(class_name, CS_VREDRAW | CS_HREDRAW, instance)) {
            g_sdl.app_registered = true;
        }
    }
#else
    (void)instance;
    (void)class_name;
    (void)show;
#endif
    if (!g_sdl.sdl_video_initialized) {
#ifdef DARKREIGN_PORTMASTER
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
#endif
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            return fail(std::string("SDL_InitSubSystem(SDL_INIT_VIDEO): ") + SDL_GetError());
        }
        g_sdl.sdl_video_initialized = true;
    }

    auto cfg = sdl_video::GetConfig();
    const int scale = std::clamp(cfg.scale, 1, 4);
    const auto saved = saved_window();
    if (!cfg.mode_given && saved.fullscreen) {
        cfg.fullscreen = true;
        cfg.borderless = false;
    }
    int window_w = 640 * scale, window_h = 480 * scale;
    if (!cfg.scale_given && saved.has_size) {
        window_w = saved.w;
        window_h = saved.h;
    }
    if (cfg.no_mouse_capture) SDL_SetHintWithPriority(SDL_HINT_MOUSE_AUTO_CAPTURE, "0", SDL_HINT_OVERRIDE);
    SDL_WindowFlags flags = 0;
    if (cfg.borderless && !cfg.fullscreen) {
        flags |= SDL_WINDOW_BORDERLESS;
    } else {
        flags |= SDL_WINDOW_RESIZABLE;
        // SDL3 fullscreen without an exclusive mode is the desktop (borderless) kind.
        if (cfg.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    }

    std::string info, error;
    g_sdl.window = video_gl::Presenter::CreateGlWindow(
        (title && *title) ? title : "Dark Reign", window_w, window_h, flags, error);
    if (!g_sdl.window || !g_sdl.presenter.Open(g_sdl.window, info, error)) return fail(error);
    standalone_startup_stage(info.c_str());
#ifndef DARKREIGN_PORTMASTER
    g_sdl.presenter.SetOptions(present_options());
#endif
#ifdef DARKREIGN_PORTMASTER
    SDL_StopTextInput(g_sdl.window);
    if (SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        controller_subsystem = true;
        OpenFirstController();
    } else {
        std::fprintf(stderr, "SDL game controller: %s\n", SDL_GetError());
    }
#endif

    g_sdl.borderless_fullscreen = cfg.fullscreen;
    SDL_SetWindowMinimumSize(g_sdl.window, 640, 480);
    if (!cfg.borderless && !cfg.scale_given && saved.has_position) {
        // Only where the title bar is still on a display.
        const SDL_Rect title_bar{saved.x + 8, saved.y + 8, std::max(1, window_w - 16), 24};
        if (SDL_GetDisplayForRect(&title_bar) != 0)
            SDL_SetWindowPosition(g_sdl.window, saved.x, saved.y);
    }
    if (!cfg.fullscreen && !cfg.borderless && !cfg.scale_given && saved.maximized)
        SDL_MaximizeWindow(g_sdl.window);

#ifdef _WIN32
    g_sdl.hwnd = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(g_sdl.window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!g_sdl.hwnd) {
        return fail(std::string("SDL_PROP_WINDOW_WIN32_HWND_POINTER: ") + SDL_GetError());
    }

    g_sdl.window_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        g_sdl.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&video_window_proc)));
    if (!g_sdl.window_proc) {
        return fail("SetWindowLongPtrW: Win32 error " + std::to_string(GetLastError()));
    }
    SDL_HideCursor();
    g_sdl.uncaptured_cursor.store(cfg.no_mouse_capture, std::memory_order_release);
    if (instance && g_sdl.hwnd) {
        if (HICON icon = LoadIconA(instance, original_data::str_005C63D8)) {
            SendMessageA(g_sdl.hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            SendMessageA(g_sdl.hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        }
        if (show == SW_SHOWMINIMIZED || show == SW_MINIMIZE) {
            SDL_MinimizeWindow(g_sdl.window);
        }
    }
#else
    g_sdl.hwnd = reinterpret_cast<HWND>(g_sdl.window);
    SDL_HideCursor();
    g_sdl.uncaptured_cursor.store(cfg.no_mouse_capture, std::memory_order_release);
#endif
    update_window_rect_locked();
    g_sdl.has_window.store(true, std::memory_order_release);
    return g_sdl.hwnd;
}

void Video_DestroyWindow() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!is_main_thread()) return;
    destroy_window_locked();
}

bool Video_HasSDLWindow() noexcept {
    return g_sdl.has_window.load(std::memory_order_acquire);
}

std::uint32_t Video_MainThreadId() noexcept {
    return g_sdl.main_thread_id.load(std::memory_order_acquire);
}

bool Video_WindowHasFocus() noexcept {
    if (!is_main_thread() || !g_sdl.window) return false;
    return (SDL_GetWindowFlags(g_sdl.window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

bool Video_MouseReleased() noexcept {
    return g_sdl.mouse_released.load(std::memory_order_relaxed);
}

void set_palette_locked(const PALETTEENTRY* entries, int first, int count) {
    if (entries && count > 0) {
        const int begin = std::clamp(first, 0, 256);
        const int end = std::clamp(first + count, begin, 256);
        for (int i = begin; i < end; ++i) {
            const auto& entry = entries[i];
            saved_video_palette[i] = {entry.peRed, entry.peGreen, entry.peBlue, entry.peFlags};
        }
        rebuild_palette_lut_locked(begin, end - begin);
    } else {
        rebuild_palette_lut_locked(0, 256);
    }
}

int flip_pages_locked() {
    if (g_sdl.back_buffer.empty() || g_sdl.primary_buffer.size() != g_sdl.back_buffer.size()) {
        video_error() = E_FAIL;
        return E_FAIL;
    }
    std::memcpy(g_sdl.primary_buffer.data(), g_sdl.back_buffer.data(), g_sdl.back_buffer.size());
#ifndef DARKREIGN_PORTMASTER
    if (uses_gpu_palette_locked() && g_sdl.fog_active &&
        g_sdl.pre_fog_buffer.size() == g_sdl.primary_buffer.size() &&
        g_sdl.frame_width > 0 && g_sdl.frame_height > 0) {
        const int w = g_sdl.frame_width;
        const int h = g_sdl.frame_height;
        const int mask_w = (w + 31) / 32;
        g_sdl.fog_mask_w = mask_w;
        g_sdl.fog_mask_h = h;
        g_sdl.fog_ui_mask.resize(static_cast<std::size_t>(mask_w) * static_cast<std::size_t>(h));
        const auto* cur = g_sdl.primary_buffer.data();
        const auto* pre = g_sdl.pre_fog_buffer.data();
        auto* out = g_sdl.fog_ui_mask.data();
        for (int y = 0; y < h; ++y) {
            const auto* cur_row = cur + static_cast<std::size_t>(y) * w;
            const auto* pre_row = pre + static_cast<std::size_t>(y) * w;
            auto* out_row = out + static_cast<std::size_t>(y) * mask_w;
            for (int bx = 0; bx < mask_w; ++bx) {
                const int x0 = bx * 32;
                const int count = (std::min)(32, w - x0);
                std::uint32_t bits = 0;
                for (int b = 0; b < count; ++b) {
                    if (cur_row[x0 + b] != pre_row[x0 + b]) bits |= (1u << b);
                }
                out_row[bx] = bits;
            }
        }
    }
#endif
    if (!uses_gpu_palette_locked()) convert_primary_to_rgba_locked();
    present_locked(true);
    video_error() = 0;
    return 0;
}

void Video_SetRelativeMouse(bool enabled) {
    if (is_main_thread() && g_sdl.window && SDL_GetWindowRelativeMouseMode(g_sdl.window) != enabled)
        SDL_SetWindowRelativeMouseMode(g_sdl.window, enabled);
}

bool Video_GetMouseCursor(POINT* point) {
    if (g_sdl.uncaptured_cursor.load(std::memory_order_acquire)) return get_uncaptured_cursor_position(point) != FALSE;
    return cursor_position(point);
}

void Video_SetMouseCursor(int x, int y) {
    if (!g_sdl.uncaptured_cursor.load(std::memory_order_acquire)) warp_cursor(x, y);
}

bool Video_ReleaseMouse() {
    if (!is_main_thread() || !g_sdl.window || g_sdl.borderless_fullscreen ||
        sdl_video::GetConfig().no_mouse_capture || !full_screen() || Video_MouseReleased()) return false;

    // Read the logical cursor before handing the pointer back to the desktop.
    POINT desktop_cursor{};
    bool move_pointer = false;
    int x{}, y{};
    unsigned buttons{};
    Mouse_Current(&x, &y, &buttons);
    {
        std::lock_guard<std::mutex> lock(g_sdl.mutex);
        if (g_sdl.presenter.HasFrame() && update_window_rect_locked()) {
            const auto client = video_gl::LogicalToClient(
                g_sdl.viewport, std::clamp(x, 0, g_sdl.frame_width - 1),
                std::clamp(y, 0, g_sdl.frame_height - 1), g_sdl.frame_width, g_sdl.frame_height,
                g_sdl.drawable_width, g_sdl.drawable_height, g_sdl.client_width, g_sdl.client_height);
            desktop_cursor = {client.x, client.y};
            move_pointer = to_desktop(&desktop_cursor);
        }
    }

    g_sdl.mouse_released.store(true, std::memory_order_relaxed);
    g_sdl.recapture_button = 0;
#ifdef DARKREIGN_PORTMASTER
    touch.reset();
#endif
    Mouse_Unacquire();
    Mouse_ResetButtons();
    SDL_SetWindowMouseGrab(g_sdl.window, false);
    SDL_CaptureMouse(false);
    if (move_pointer) warp_cursor(desktop_cursor.x, desktop_cursor.y);
    SDL_ShowCursor();
    standalone_startup_stage("SDL3 mouse released");
    return true;
}

void Video_ToggleFullscreen() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.window || !is_main_thread()) return;
    // SDL can send WM_SIZE synchronously while the video mutex is held.
    const LiveResizeGuard guard;
    g_sdl.borderless_fullscreen = !g_sdl.borderless_fullscreen;
    if (!SDL_SetWindowFullscreen(g_sdl.window, g_sdl.borderless_fullscreen)) {
        g_sdl.borderless_fullscreen = !g_sdl.borderless_fullscreen;
        return;
    }
    if (g_sdl.borderless_fullscreen) {
        recapture_mouse();
    } else if (sdl_video::GetConfig().borderless) {
        SDL_SetWindowBordered(g_sdl.window, false);
    }
    remember_window_locked(true);
    present_locked(false);
}

void Video_ServicePendingPresent() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
#ifdef DARKREIGN_PORTMASTER
    if (Input_TextFocused() && is_main_thread() &&
        SDL_GetTicks() - g_sdl.last_present_ticks >= 16) {
        present_locked(false);
        return;
    }
#endif
    if (g_sdl.present_dirty && is_main_thread()) {
        present_locked(false);
    }
}

void* Video_NativeWindow() {
    if (!g_sdl.window) return nullptr;
#ifdef _WIN32
    return SDL_GetPointerProperty(SDL_GetWindowProperties(g_sdl.window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
    return nullptr;
#endif
}

bool Video_PumpEvents(bool wait_for_focus, void (*on_focus_change)(bool focused)) {
    if (!is_main_thread() || !g_sdl.window) return true;

    bool quit_requested = false;
    bool need_present = false;
    bool geometry_changed = false;
    bool toggle_fullscreen = false;
    bool window_state_changed = false;
    const auto window_id = SDL_GetWindowID(g_sdl.window);
    const auto route_button = [&](const SDL_Event& event) {
        int x = static_cast<int>(event.button.x);
        int y = static_cast<int>(event.button.y);
        if (sdl_video::GetConfig().no_mouse_capture) {
            std::lock_guard<std::mutex> lock(g_sdl.mutex);
            if (!update_window_rect_locked()) return;
            const auto& viewport = g_sdl.viewport;
            const int dx = MulDiv(x, g_sdl.drawable_width, g_sdl.client_width) - viewport.x;
            // SDL window coordinates and the game frame both start at the top.
            const int dy = MulDiv(y, g_sdl.drawable_height, g_sdl.client_height) -
                           (g_sdl.drawable_height - viewport.y - viewport.h);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                (dx < 0 || dy < 0 || dx >= viewport.w || dy >= viewport.h)) return;
            x = MulDiv(dx, g_sdl.frame_width, viewport.w);
            y = MulDiv(dy, g_sdl.frame_height, viewport.h);
        }
        Input_HandleSdlEvent(event, x, y);
    };

    const auto handle_event = [&](const SDL_Event& event) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
            quit_requested = true;
            break;
        // SDL3 delivers each window event as its own top-level event type.
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (event.window.windowID == window_id) quit_requested = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_RESTORED:
            if (event.window.windowID != window_id) break;
            if (on_focus_change) on_focus_change(true);
            need_present = true;
            geometry_changed = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_MINIMIZED:
            if (event.window.windowID != window_id) break;
            g_sdl.recapture_button = 0;
#ifdef DARKREIGN_PORTMASTER
            controller_mapping.reset();
            camera_intent = {};
#endif
            if (on_focus_change) on_focus_change(false);
            break;
        case SDL_EVENT_WINDOW_MOVED:
            if (event.window.windowID == window_id) geometry_changed = window_state_changed = true;
            break;
        case SDL_EVENT_WINDOW_MAXIMIZED:
            if (event.window.windowID == window_id) window_state_changed = true;
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
            if (event.window.windowID != window_id) break;
            geometry_changed = window_state_changed = true;
            need_present = true;
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
            if (event.window.windowID == window_id) need_present = true;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (event.key.windowID != window_id) break;
            // Advanced (StarCraft scheme): the middle button scrolls, so Ctrl+Tab
            // hands a captured pointer back to the desktop.
            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.key == SDLK_TAB &&
                (event.key.mod & SDL_KMOD_CTRL) && adv::StarCraftControls()) {
                Video_ReleaseMouse();
                break;
            }
            // Windows often reports Print Screen only on release.
            if (event.type == SDL_EVENT_KEY_UP && event.key.scancode == SDL_SCANCODE_PRINTSCREEN) {
                std::lock_guard<std::mutex> lock(g_sdl.mutex);
                save_screenshot_locked();
                break;
            }
            if (!event.key.repeat &&
                event.type == SDL_EVENT_KEY_DOWN &&
                (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) &&
                (event.key.mod & SDL_KMOD_ALT) != 0) {
                toggle_fullscreen = true;
            }
            Input_HandleSdlEvent(event);
            break;
#ifdef DARKREIGN_PORTMASTER
        case SDL_EVENT_TEXT_INPUT:
            if (event.text.windowID == window_id) Input_HandleSdlEvent(event);
            break;
#endif
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.windowID == window_id && event.motion.which != SDL_TOUCH_MOUSEID &&
                !Video_MouseReleased()) Input_HandleSdlEvent(event);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (event.wheel.windowID == window_id && event.wheel.which != SDL_TOUCH_MOUSEID &&
                !Video_MouseReleased()) Input_HandleSdlEvent(event);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event.button.windowID != window_id || event.button.which == SDL_TOUCH_MOUSEID) break;
#ifdef DARKREIGN_PORTMASTER
            if (touch.active() && event.button.button == SDL_BUTTON_LEFT) break;
#endif
            if (Video_MouseReleased()) {
                if (pointer_inside_client()) g_sdl.recapture_button = event.button.button;
            } else if (event.button.button == SDL_BUTTON_MIDDLE && pointer_inside_client() &&
                       !adv::StarCraftControls()) {
                Video_ReleaseMouse();
            } else {
                route_button(event);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.which == SDL_TOUCH_MOUSEID) break;
#ifdef DARKREIGN_PORTMASTER
            if (touch.active() && event.button.button == SDL_BUTTON_LEFT) break;
#endif
            if (Video_MouseReleased()) {
                if (g_sdl.recapture_button == event.button.button) {
                    g_sdl.recapture_button = 0;
                    // This click only restores capture; it does not reach the game.
                    if (event.button.windowID == window_id && pointer_inside_client()) {
                        std::lock_guard<std::mutex> lock(g_sdl.mutex);
                        recapture_mouse();
                    }
                }
            } else if (event.button.windowID == window_id) {
                route_button(event);
            }
            break;
#ifdef DARKREIGN_PORTMASTER
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
            // Linux evdev can deliver touch without an associated window.
            if (event.tfinger.touchID != SDL_MOUSE_TOUCHID &&
                (event.tfinger.windowID == 0 || event.tfinger.windowID == window_id)) HandleTouch(event.tfinger);
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_GAMEPAD_REMOVED:
        case SDL_EVENT_GAMEPAD_REMAPPED:
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            handheld.set_bounds(std::max(640, width()), std::max(480, height()));
            HandleController(event);
            if (g_sdl.controller_event) g_sdl.controller_event(event);
            break;
#endif
        default:
            break;
        }
    };

    SDL_Event event{};
    if (wait_for_focus) {
        if (SDL_WaitEventTimeout(&event, 16)) {
            handle_event(event);
            while (SDL_PollEvent(&event)) handle_event(event);
        }
    } else {
        while (SDL_PollEvent(&event)) handle_event(event);
    }

#ifdef DARKREIGN_PORTMASTER
    if (!quit_requested) AdvanceController();
#endif
    if (toggle_fullscreen && !quit_requested) {
        Video_ToggleFullscreen();
        geometry_changed = true;
    }
    if (window_state_changed && !quit_requested) {
        std::lock_guard<std::mutex> lock(g_sdl.mutex);
        remember_window_locked();
    }
    if (!quit_requested && (need_present || geometry_changed)) {
        std::lock_guard<std::mutex> lock(g_sdl.mutex);
        if (geometry_changed) {
            update_window_rect_locked();
            if (g_sdl.dynamic_gameplay_mode) {
                int dw{}, dh{};
                SDL_GetWindowSizeInPixels(g_sdl.window, &dw, &dh);
                const auto [target_w, target_h] = gameplay_frame_size_for_drawable(dw, dh);
                g_sdl.pending_gameplay_width = target_w;
                g_sdl.pending_gameplay_height = target_h;
                g_sdl.gameplay_resize_pending = target_w != g_sdl.frame_width ||
                                                target_h != g_sdl.frame_height;
            }
        }
        if (need_present || g_sdl.present_dirty) present_locked(false);
    } else if (!quit_requested) {
        Video_ServicePendingPresent();
    }
    if (!quit_requested) {
        std::unique_lock<std::mutex> lock(g_sdl.mutex);
        if (!g_sdl.startup_present_error.empty()) {
            const auto error = g_sdl.startup_present_error;
            const HWND owner = g_sdl.hwnd;
            lock.unlock();
            report_video_failure(owner, error);
            return false;
        }
    }
    return !quit_requested;
}

#ifdef DARKREIGN_PORTMASTER
void Video_SetControllerEventCallback(void (*callback)(const SDL_Event&)) {
    g_sdl.controller_event = callback;
}
HandheldFocusCallbacks Handheld_GetFocusCallbacks() { return pad_focus; }
void Handheld_SetFocusCallbacks(HandheldFocusCallbacks callbacks) { pad_focus = callbacks; }

void Handheld_SetFocusCallbacks(void (*action)(PadAction), bool (*repeat)(), void (*pointer)(),
                                bool (*focus_highlighted_text)(), bool (*has_focus)()) {
    Handheld_SetFocusCallbacks({action, repeat, pointer, focus_highlighted_text, has_focus});
}
void Handheld_PointerTakeover() {
    stick_owns_pointer = false;
    if (pad_focus.pointer) pad_focus.pointer();
}
bool Handheld_ControllerActive() { return controller != nullptr; }
bool Handheld_StickOwnsPointer() { return stick_owns_pointer; }
CameraIntent Handheld_CameraIntent(bool enabled) { return enabled ? camera_intent : CameraIntent{}; }
#endif

void Video_SetDynamicGameplayMode(bool enabled) {
    if (!is_main_thread()) return;
#ifdef DARKREIGN_PORTMASTER
    enabled = enabled && !HandheldOptionEnabled(HandheldOption::fixed_resolution);
#endif

    int dw{}, dh{};
    {
        std::lock_guard<std::mutex> lock(g_sdl.mutex);
        g_sdl.dynamic_gameplay_mode = enabled;
        g_sdl.gameplay_resize_pending = false;
        if (!g_sdl.window || !initialized()) return;
        if (enabled) SDL_GetWindowSizeInPixels(g_sdl.window, &dw, &dh);
    }

    const auto [w, h] = gameplay_frame_size_for_drawable(dw, dh);
    if (!Video_ResizeFrame(w, h)) {
        Error_ReportAt(__FILE__, __LINE__, 4, "Could not resize the gameplay framebuffer to %dx%d.", w, h);
    }
}

bool Video_DynamicGameplayMode() noexcept {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    return g_sdl.dynamic_gameplay_mode;
}

void Video_SetLiveResizeCallback(VideoLiveResizeCallback callback) {
    if (is_main_thread()) g_sdl.live_resize_callback = callback;
}

bool Video_PollGameplayResize(int* out_width, int* out_height) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.gameplay_resize_pending) return false;
    g_sdl.gameplay_resize_pending = false;
    if (out_width) *out_width = g_sdl.pending_gameplay_width;
    if (out_height) *out_height = g_sdl.pending_gameplay_height;
    return true;
}

bool Video_ResizeFrame(int w, int h) {
    if (!is_main_thread()) return false;
    std::unique_lock<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.window || !initialized()) return false;
    w = (std::max)(640, w);
    h = (std::max)(480, h);
    if (w == g_sdl.frame_width && h == g_sdl.frame_height) return true;

    const int bytes_per_pixel = g_sdl.offscreen_depth / 8;
    if (w > (std::numeric_limits<int>::max)() / bytes_per_pixel) return false;
    const int new_pitch = w * bytes_per_pixel;
    const auto rows = static_cast<std::size_t>(h);
    if (rows > g_sdl.rgba_buffer.max_size() / w ||
        rows > g_sdl.offscreen_buffer.max_size() / new_pitch) return false;

    // Prepare the CPU buffers before replacing the current frame texture.
    std::vector<std::uint8_t> offscreen, back, primary;
    std::vector<std::uint32_t> rgba;
    try {
        const auto surface_bytes = static_cast<std::size_t>(new_pitch) * rows;
        offscreen.resize(surface_bytes);
        back.resize(surface_bytes);
        primary.resize(surface_bytes);
        const auto clear_color = g_sdl.offscreen_depth == 8 ? g_sdl.palette_argb[0] : 0xFF000000U;
        rgba.assign(static_cast<std::size_t>(w) * rows, clear_color);
    } catch (const std::bad_alloc&) {
        return false;
    }

    std::string error;
    const bool linear = sdl_video::GetConfig().linear_filter;
    if (!g_sdl.presenter.AllocateFrame(w, h, linear, error)) {
        // AllocateFrame releases the old texture even if allocation fails.
        if (!g_sdl.presenter.AllocateFrame(g_sdl.frame_width, g_sdl.frame_height, linear, error)) {
            lock.unlock();
            Error_ReportAt(__FILE__, __LINE__, 4, "Could not restore the frame texture: %s", error.c_str());
        }
        present_locked(false);
        return false;
    }

    g_sdl.offscreen_buffer.swap(offscreen);
    g_sdl.back_buffer.swap(back);
    g_sdl.primary_buffer.swap(primary);
    g_sdl.rgba_buffer.swap(rgba);
    width() = g_sdl.frame_width = w;
    height() = g_sdl.frame_height = h;
    pitch() = g_sdl.frame_pitch = new_pitch;
    pixels() = g_sdl.offscreen_buffer.data();

    // During live resize the callback presents the redraw, not the empty buffer.
    if (g_sdl.in_live_resize) update_window_rect_locked();
    else present_locked(false);
    return true;
}

// --- Engine Video API ---

int Video_Init(HWND window, int w, int h, int depth, int mode) {
    if (Video_MainThreadId() != 0 && !is_main_thread()) return 0;
    video_error() = Video_Initialize(window, w, h, depth, mode);
    return video_error() == 0;
}

bool Video_StartupPresentFailed() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    return g_sdl.startup_present_failed;
}


int Video_Initialize(HWND window, int w, int h, int depth, int mode) {
    if (Video_MainThreadId() != 0 && !is_main_thread()) return E_FAIL;
    Video_Uninitialize(window);
    if (depth != 8 && depth != 16) return kUnsupportedModeError;
    if (w <= 0 || h <= 0 || w > (std::numeric_limits<int>::max)() / (depth / 8)) return E_INVALIDARG;

    // Ensure an SDL window exists even if Video_Initialize is invoked directly.
#ifdef _WIN32
    if (!Video_HasSDLWindow() &&
        !Video_CreateWindow(GetModuleHandleA(nullptr), nullptr, nullptr, SW_SHOWNORMAL)) return E_FAIL;
#else
    if (!Video_HasSDLWindow() &&
        !Video_CreateWindow(nullptr, nullptr, nullptr, 0)) return E_FAIL;
#endif

    std::unique_lock<std::mutex> lock(g_sdl.mutex);
    if (!is_main_thread() || !g_sdl.window) return E_FAIL;

    std::string error;
    const auto fail = [&](int code) {
        const HWND owner = g_sdl.hwnd;
        release_frame_locked();
        lock.unlock();
        report_video_failure(owner, error);
        return code;
    };
    if (!g_sdl.presenter.AllocateFrame(w, h, sdl_video::GetConfig().linear_filter, error)) {
        return fail(E_FAIL);
    }

    video_window() = window ? window : g_sdl.hwnd;
    full_screen() = mode;
    g_sdl.offscreen_depth = mode ? depth : 8;
    g_sdl.frame_width = w;
    g_sdl.frame_height = h;
    g_sdl.frame_pitch = w * (g_sdl.offscreen_depth / 8);

    width() = g_sdl.frame_width;
    height() = g_sdl.frame_height;
    pitch() = g_sdl.frame_pitch;

    const auto rows = static_cast<std::size_t>(h);
    if (rows > g_sdl.rgba_buffer.max_size() / w ||
        rows > g_sdl.offscreen_buffer.max_size() / g_sdl.frame_pitch) {
        error = "CPU framebuffer size validation";
        return fail(E_OUTOFMEMORY);
    }
    try {
        const auto surface_bytes = static_cast<std::size_t>(g_sdl.frame_pitch) * rows;
        g_sdl.offscreen_buffer.assign(surface_bytes, 0);
        g_sdl.back_buffer.assign(surface_bytes, 0);
        g_sdl.primary_buffer.assign(surface_bytes, 0);
        g_sdl.rgba_buffer.assign(static_cast<std::size_t>(w) * rows, 0xFF000000U);
    } catch (const std::bad_alloc&) {
        error = "CPU framebuffer allocation: out of memory";
        return fail(E_OUTOFMEMORY);
    }

    rebuild_palette_lut_locked(0, 256);
    if (!present_locked(false, &error)) return fail(E_FAIL);
    pixels() = g_sdl.offscreen_buffer.data();
    initialized() = 1;
    return 0;
}

void Video_Uninitialize(HWND) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!is_main_thread()) return;
    release_frame_locked();
    // Keep g_sdl.window alive: Video_Change_BitDepth calls Video_Close + Video_Init.
}

void Video_Close(HWND window) {
    Video_Uninitialize(window);
}

int Video_LockOffScreen() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (offscreen_locked()) return 0;
    if (g_sdl.offscreen_buffer.empty()) {
        video_error() = E_FAIL;
        return E_FAIL;
    }
    pixels() = g_sdl.offscreen_buffer.data();
    pitch() = g_sdl.frame_pitch;
    width() = g_sdl.frame_width;
    height() = g_sdl.frame_height;
    offscreen_locked() = 1;
    video_error() = 0;
    return 0;
}

int Video_UnlockOffScreen() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!offscreen_locked()) return 0;
    offscreen_locked() = 0;
    video_error() = 0;
    return 0;
}

int Video_BlitOffScreen() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (g_sdl.offscreen_buffer.empty() || g_sdl.back_buffer.size() != g_sdl.offscreen_buffer.size()) {
        video_error() = E_FAIL;
        return E_FAIL;
    }
    std::memcpy(g_sdl.back_buffer.data(), g_sdl.offscreen_buffer.data(), g_sdl.offscreen_buffer.size());
    video_error() = 0;
    return 0;
}

int Video_FlipPages() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    return flip_pages_locked();
}

int Video_FlipMovieFrame(const PALETTEENTRY* colors) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
#ifndef DARKREIGN_PORTMASTER
    g_sdl.overlays.clear();
    g_sdl.fog_active = false;
    g_sdl.subpixel_scroll = {};
#endif
    // Apply the palette to the new frame without presenting the old frame again.
    set_palette_locked(colors, 0, 256);
    return flip_pages_locked();
}

void Video_ClearOverlays() {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.overlays.clear();
#endif
}

void Video_AddOverlayRing(float cx, float cy, float radius, float thickness,
                          float r, float g, float b, float a,
                          int clip_x, int clip_y, int clip_w, int clip_h) {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.overlays.push_back({video_gl::OverlayCommand::Kind::Ring,
                              cx, cy, radius, thickness, r, g, b, a,
                              0.0f, 0.0f, 0.0f, 0.0f,
                              clip_x, clip_y, clip_w, clip_h});
#else
    (void)cx; (void)cy; (void)radius; (void)thickness;
    (void)r; (void)g; (void)b; (void)a;
    (void)clip_x; (void)clip_y; (void)clip_w; (void)clip_h;
#endif
}

void Video_AddOverlayBox(float x, float y, float w, float h,
                         float stroke_r, float stroke_g, float stroke_b, float stroke_a,
                         float fill_r, float fill_g, float fill_b, float fill_a,
                         int clip_x, int clip_y, int clip_w, int clip_h) {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.overlays.push_back({video_gl::OverlayCommand::Kind::Box,
                              x, y, w, h, stroke_r, stroke_g, stroke_b, stroke_a,
                              fill_r, fill_g, fill_b, fill_a,
                              clip_x, clip_y, clip_w, clip_h});
#else
    (void)x; (void)y; (void)w; (void)h;
    (void)stroke_r; (void)stroke_g; (void)stroke_b; (void)stroke_a;
    (void)fill_r; (void)fill_g; (void)fill_b; (void)fill_a;
    (void)clip_x; (void)clip_y; (void)clip_w; (void)clip_h;
#endif
}

void Video_AddOverlayLine(float x0, float y0, float x1, float y1, float thickness,
                          float r, float g, float b, float a,
                          int clip_x, int clip_y, int clip_w, int clip_h) {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.overlays.push_back({video_gl::OverlayCommand::Kind::Line,
                              x0, y0, x1, y1, r, g, b, a,
                              thickness, 0.0f, 0.0f, 0.0f,
                              clip_x, clip_y, clip_w, clip_h});
#else
    (void)x0; (void)y0; (void)x1; (void)y1; (void)thickness;
    (void)r; (void)g; (void)b; (void)a;
    (void)clip_x; (void)clip_y; (void)clip_w; (void)clip_h;
#endif
}

void Video_SetFogOverlay(const std::uint8_t* corners, int grid_w, int grid_h,
                         float origin_x, float origin_y,
                         int clip_x, int clip_y, int clip_w, int clip_h) {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!corners || grid_w <= 0 || grid_h <= 0 || g_sdl.offscreen_buffer.empty()) {
        g_sdl.fog_active = false;
        return;
    }
    const std::size_t count = static_cast<std::size_t>(grid_w) * static_cast<std::size_t>(grid_h);
    g_sdl.fog_corners.assign(corners, corners + count);
    g_sdl.fog_grid_w = grid_w;
    g_sdl.fog_grid_h = grid_h;
    g_sdl.fog_origin_x = origin_x;
    g_sdl.fog_origin_y = origin_y;
    g_sdl.fog_clip_x = clip_x;
    g_sdl.fog_clip_y = clip_y;
    g_sdl.fog_clip_w = clip_w;
    g_sdl.fog_clip_h = clip_h;
    g_sdl.pre_fog_buffer = g_sdl.offscreen_buffer;
    g_sdl.fog_active = true;
#else
    (void)corners; (void)grid_w; (void)grid_h;
    (void)origin_x; (void)origin_y;
    (void)clip_x; (void)clip_y; (void)clip_w; (void)clip_h;
#endif
}

void Video_ClearFogOverlay() {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.fog_active = false;
#endif
}

bool Video_LoadShellBackdrop(const char* filename) {
#ifndef DARKREIGN_PORTMASTER
    if (!filename || !*filename) {
        Video_ClearShellBackdrop();
        return false;
    }
    SDL_Surface* loaded = nullptr;
    if (const char* base = SDL_GetBasePath()) {
        std::string full_path = std::string(base) + filename;
        loaded = SDL_LoadBMP(full_path.c_str());
    }
    if (!loaded) loaded = SDL_LoadBMP(filename);
    if (!loaded) {
        Video_ClearShellBackdrop();
        return false;
    }
    SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!rgba || rgba->w <= 0 || rgba->h <= 0) {
        if (rgba) SDL_DestroySurface(rgba);
        Video_ClearShellBackdrop();
        return false;
    }
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(rgba->w) * static_cast<std::size_t>(rgba->h));
    const auto* src = static_cast<const std::uint8_t*>(rgba->pixels);
    const std::size_t row_bytes = static_cast<std::size_t>(rgba->w) * sizeof(std::uint32_t);
    for (int y = 0; y < rgba->h; ++y) {
        std::memcpy(pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rgba->w),
                    src + static_cast<std::size_t>(y) * static_cast<std::size_t>(rgba->pitch),
                    row_bytes);
    }
    const int w = rgba->w;
    const int h = rgba->h;
    SDL_DestroySurface(rgba);
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.backdrop_rgba = std::move(pixels);
    g_sdl.backdrop_w = w;
    g_sdl.backdrop_h = h;
    g_sdl.backdrop_active = true;
    return true;
#else
    (void)filename;
    return false;
#endif
}

void Video_ClearShellBackdrop() {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.backdrop_active = false;
#endif
}

bool Video_HasShellBackdrop() noexcept {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    return g_sdl.backdrop_active;
#else
    return false;
#endif
}

bool Video_PresentMovieFrame(const std::uint8_t* bgra, int width, int height) {
#ifndef DARKREIGN_PORTMASTER
    if (!bgra || width <= 0 || height <= 0) return false;
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.window || !is_main_thread()) return false;
    if (!update_window_rect_locked()) return true;
    if (g_sdl.drawable_width <= 0 || g_sdl.drawable_height <= 0) return true;
    if (!g_sdl.presenter.DrawMovieFrame(bgra, width, height, g_sdl.drawable_width, g_sdl.drawable_height))
        return false;
    return g_sdl.presenter.Swap();
#else
    (void)bgra;
    (void)width;
    (void)height;
    return false;
#endif
}

void Video_ReleaseMovieFrame() {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (is_main_thread()) g_sdl.presenter.ReleaseMovieFrame();
#endif
}

void Video_SetSubpixelScroll(float offset_x, float offset_y,
                             int clip_x, int clip_y, int clip_w, int clip_h) {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.subpixel_scroll = {offset_x, offset_y, clip_x, clip_y, clip_w, clip_h};
#else
    (void)offset_x; (void)offset_y;
    (void)clip_x; (void)clip_y; (void)clip_w; (void)clip_h;
#endif
}

void Video_ClearSubpixelScroll() {
#ifndef DARKREIGN_PORTMASTER
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    g_sdl.subpixel_scroll = {};
#endif
}

void Video_Set_Brightness_Level(int value) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    brightness() = static_cast<std::int8_t>(std::clamp(value, 1, 9));
    rebuild_palette_lut_locked(0, 256);
    present_palette_locked();
    video_error() = 0;
}

int Video_SetPalette(const void* colors, int first, int count) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    set_palette_locked(static_cast<const PALETTEENTRY*>(colors), first, count);
    present_palette_locked();
    video_error() = 0;
    return 0;
}

int Video_Get_Brightness_Level() {
    return brightness();
}

int Video_Get_Brightness_Adjusted_Palette_Element(int value) {
    const auto product = std::bit_cast<int>(static_cast<unsigned>(brightness()) * static_cast<unsigned>(value));
    return std::clamp(product / 5, 0, 255);
}

int Video_Error() { return video_error(); }
int Video_Ok() { return video_error() == 0; }
int Video_OffScreenXSize() { return width(); }
int Video_OffScreenYSize() { return height(); }
int Video_OffScreenPitch() { return pitch(); }
std::uint8_t* Video_OffScreenPtr() { return pixels(); }
bool Video_UsesFullscreenMovieMode() noexcept { return full_screen() != 0; }
int Video_FullScreen() {
    return sdl_video::GetConfig().no_mouse_capture ? 0 : full_screen();
}
void Video_WindowRect(RECT* rect) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    *rect = sdl_video::GetConfig().no_mouse_capture
        ? RECT{0, 0, g_sdl.frame_width > 0 ? g_sdl.frame_width : 640,
                     g_sdl.frame_height > 0 ? g_sdl.frame_height : 480}
        : window_rect();
}

void Video_ClearPrimary() {
    if (!initialized()) return;
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
#ifndef DARKREIGN_PORTMASTER
    g_sdl.overlays.clear();
    g_sdl.fog_active = false;
    g_sdl.subpixel_scroll = {};
#endif
    if (g_sdl.primary_buffer.empty()) return;
    std::memset(g_sdl.primary_buffer.data(), 0, g_sdl.primary_buffer.size());
    if (!uses_gpu_palette_locked()) {
        const std::uint32_t clear_color = g_sdl.offscreen_depth == 8 ? g_sdl.palette_argb[0] : 0xFF000000U;
        std::fill(g_sdl.rgba_buffer.begin(), g_sdl.rgba_buffer.end(), clear_color);
    }
    present_locked(false);
}

void Video_ClearBack() {
    if (!initialized()) return;
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.back_buffer.empty()) std::memset(g_sdl.back_buffer.data(), 0, g_sdl.back_buffer.size());
}

void Video_ClearOffScreen() {
    if (!initialized()) return;
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!g_sdl.offscreen_buffer.empty()) std::memset(g_sdl.offscreen_buffer.data(), 0, g_sdl.offscreen_buffer.size());
}

void Video_Direct(VideoDirectDraw draw, void* context) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!draw || !initialized() || g_sdl.primary_buffer.empty()) return;
    draw(g_sdl.primary_buffer.data(), g_sdl.frame_pitch, g_sdl.frame_height, context);
    if (!uses_gpu_palette_locked()) convert_primary_to_rgba_locked();
    present_locked(false);
}

void Video_DirectOffScreen(VideoDirectDraw draw, void* context) {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!draw || !initialized() || g_sdl.offscreen_buffer.empty()) return;
    draw(g_sdl.offscreen_buffer.data(), g_sdl.frame_pitch, g_sdl.frame_height, context);
}

int Video_x2() {
    std::lock_guard<std::mutex> lock(g_sdl.mutex);
    if (!initialized() || g_sdl.offscreen_buffer.empty() || g_sdl.primary_buffer.empty()) {
        video_error() = E_FAIL;
        return E_FAIL;
    }
    const auto& dest_rect = original_data::fullscreen_blit_rects[0];
    const auto& src_rect = original_data::fullscreen_blit_rects[1];
    if (g_sdl.offscreen_depth == 16) {
        Video_ScaleRgb565RectToArgb(
            g_sdl.rgba_buffer.data(),
            reinterpret_cast<std::uint16_t*>(g_sdl.primary_buffer.data()),
            g_sdl.offscreen_buffer.data(), g_sdl.frame_pitch,
            dest_rect.left, dest_rect.top, dest_rect.right, dest_rect.bottom,
            src_rect.left, src_rect.top, src_rect.right, src_rect.bottom,
            g_sdl.frame_width, g_sdl.frame_height);
    } else {
        Video_ScaleIndexedRectToArgb(
            g_sdl.rgba_buffer.data(), g_sdl.primary_buffer.data(),
            g_sdl.offscreen_buffer.data(), g_sdl.frame_pitch,
            dest_rect.left, dest_rect.top, dest_rect.right, dest_rect.bottom,
            src_rect.left, src_rect.top, src_rect.right, src_rect.bottom,
            g_sdl.frame_width, g_sdl.frame_height, g_sdl.palette_argb.data());
    }
    present_locked(false);
    video_error() = 0;
    return 0;
}

void Video_Change_BitDepth(int depth) {
    if (!is_main_thread()) return;
    Video_Close(application_window());
    if (Video_Init(application_window(), 640, 480, depth, 1)) return;
    const auto indexed = depth == 8;
    error_file() = indexed ? original_data::str_005C8920 : original_data::str_005C8964;
    error_line() = indexed ? 0x582 : 0x58A;
    ::dk::_error(
        4, indexed ? original_data::str_005C8944 : original_data::str_005C8988);
}

int Video_Get_Pixel_Format() {
    return kSmackerPixelFormatRgb565;
}

} // namespace dk
