#pragma once

#include <cstdint>
#include <string>
#ifdef DARKREIGN_PORTMASTER
#include <optional>
#endif

struct SDL_Window;

namespace dk::video_gl {

struct Viewport {
    int x{}, y{}, w{}, h{};
};

struct Point {
    int x{}, y{};
};

bool IsDesktopVersionSupported(const char* version) noexcept;
Viewport FitViewport(int frame_w, int frame_h, int drawable_w, int drawable_h) noexcept;
Point LogicalToClient(Viewport viewport, int x, int y, int frame_w, int frame_h,
                      int drawable_w, int drawable_h, int client_w, int client_h) noexcept;

#ifdef DARKREIGN_PORTMASTER
std::optional<Point> TouchToLogical(Viewport viewport, float x, float y, int frame_w, int frame_h,
                                    int drawable_w, int drawable_h) noexcept;
#endif

#ifdef DARKREIGN_PORTMASTER
struct GlesFunctions;
const char* GlesVertexShaderSource() noexcept;
const char* GlesFragmentShaderSource() noexcept;
#else
// Desktop OpenGL 3.3 core (Windows).
struct DesktopFunctions;
const char* DesktopVertexShaderSource() noexcept;
const char* DesktopFragmentShaderSource() noexcept;
#endif

// The window owner calls all presenter operations on its own thread.
// The context belongs to the window, independent of the current frame texture.
class Presenter {
public:
    static bool RequestAttributes(std::string& error);
    static SDL_Window* CreateGlWindow(const char* title, int width, int height,
                                      std::uint64_t flags, std::string& error);
    bool Open(SDL_Window* window, std::string& info, std::string& error);
    void Close();
    bool AllocateFrame(int width, int height, bool linear, std::string& error);
    void ReleaseFrame();
    bool Draw(const std::uint32_t* argb, Viewport viewport, int drawable_height, std::string* error = nullptr);
    bool Swap(std::string* error = nullptr);
    int SwapInterval() const noexcept { return swap_interval_; }
    bool HasFrame() const noexcept { return texture_ != 0; }

private:
    SDL_Window* window_ = nullptr;
    void* context_ = nullptr;
    unsigned texture_ = 0;
    int width_ = 0;
    int height_ = 0;
#ifdef DARKREIGN_PORTMASTER
    GlesFunctions* gles_ = nullptr;
    unsigned program_ = 0;
    int position_location_ = -1;
    int uv_location_ = -1;
#else
    DesktopFunctions* gl_ = nullptr;
    unsigned program_ = 0;
    unsigned vertex_array_ = 0;
    unsigned vertex_buffer_ = 0;
#endif
    int swap_interval_ = 0;
};

} // namespace dk::video_gl
