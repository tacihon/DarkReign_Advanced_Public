#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>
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

// How the game frame is scaled into the window (desktop presenter).
enum class Filter { nearest = 0, linear = 1, catmull_rom = 2, lanczos = 3, xbr = 4 };

struct PresentOptions {
    Filter filter = Filter::xbr;
    // Colour adjustment, 1.0 = unchanged for each.
    float contrast = 1.0f;
    float saturation = 1.0f;
    float brightness = 1.0f;
    float gamma = 1.0f;
    // Contrast Adaptive Sharpening (CAS) strength: 0.0 = off, 1.0 = max.
    float sharpen = 0.0f;
    // Emissive Bloom intensity: 0.0 = off, 1.0 = max.
    float bloom = 0.0f;
};

#ifndef DARKREIGN_PORTMASTER
struct OverlayCommand {
    enum class Kind : std::uint8_t { Ring = 0, Box = 1, Line = 2 };
    Kind kind = Kind::Ring;
    float x = 0.0f, y = 0.0f;
    float w = 0.0f, h = 0.0f; // Ring: radius, thickness; Box: w, h; Line: x1, y1
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 0.5f;
    float fill_r = 0.0f, fill_g = 0.0f, fill_b = 0.0f, fill_a = 0.0f; // Line: fill_r = thickness
    int clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
};

struct FogLayer {
    bool active = false;
    int grid_w = 0, grid_h = 0;
    float origin_x = 0.0f, origin_y = 0.0f;
    int clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
    const std::uint8_t* corners = nullptr;
    const std::uint32_t* ui_mask = nullptr;
    int mask_w = 0, mask_h = 0;
};

struct SubpixelScroll {
    float offset_x = 0.0f;
    float offset_y = 0.0f;
    int clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
};
#endif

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
// Desktop OpenGL 4.5 core (Windows/Linux).
struct DesktopFunctions;
const char* DesktopVertexShaderSource() noexcept;
const char* DesktopFragmentShaderSource() noexcept;
const char* DesktopXbrShaderSource() noexcept;
const char* DesktopPaletteShaderSource() noexcept;
const char* DesktopBloomExtractShaderSource() noexcept;
const char* DesktopBloomBlurShaderSource() noexcept;
const char* DesktopOverlayShaderSource() noexcept;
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
    // Without SetOptions, `linear` picks smooth or pixel scaling. With them, the
    // options' filter decides and `linear` is ignored.
    void SetOptions(const PresentOptions& options) noexcept;
#ifndef DARKREIGN_PORTMASTER
    void SetOverlays(const std::vector<OverlayCommand>& overlays);
    void ClearOverlays() noexcept;
    void SetFogLayer(const FogLayer& fog) noexcept;
    void ClearFogLayer() noexcept;
    void SetShellBackdrop(const std::uint32_t* rgba, int width, int height);
    void ClearShellBackdrop() noexcept;
    bool DrawMovieFrame(const std::uint8_t* bgra, int width, int height,
                        int drawable_width, int drawable_height, std::string* error = nullptr);
    void ReleaseMovieFrame() noexcept;
    void SetSubpixelScroll(const SubpixelScroll& scroll) noexcept;
    void ClearSubpixelScroll() noexcept;
#endif
    bool AllocateFrame(int width, int height, bool linear, std::string& error);
    void ReleaseFrame();
    bool Draw(const std::uint32_t* argb, Viewport viewport, int drawable_height, std::string* error = nullptr);
#ifndef DARKREIGN_PORTMASTER
    bool DrawIndexed(const std::uint8_t* indices, const std::uint32_t* palette_argb,
                     Viewport viewport, int drawable_height, std::string* error = nullptr);
#endif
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
    unsigned xbr_program_ = 0;
    unsigned xbr_texture_ = 0;
    unsigned xbr_framebuffer_ = 0;
    unsigned palette_program_ = 0;
    unsigned palette_texture_ = 0;
    unsigned index_texture_ = 0;
    unsigned palette_framebuffer_ = 0;
    unsigned fog_corners_texture_ = 0;
    unsigned fog_mask_texture_ = 0;
    int fog_grid_w_ = 0;
    int fog_grid_h_ = 0;
    int fog_mask_w_ = 0;
    int fog_mask_h_ = 0;
    FogLayer fog_layer_{};
    bool fog_was_active_ = false;
    float cached_fog_origin_x_ = 0.0f;
    float cached_fog_origin_y_ = 0.0f;
    std::array<int, 4> cached_fog_clip_{};
    std::vector<std::uint8_t> cached_fog_corners_;
    int palette_fog_on_location_ = -1;
    int palette_fog_origin_location_ = -1;
    int palette_fog_grid_location_ = -1;
    int palette_fog_clip_location_ = -1;
    int palette_key_zero_location_ = -1;
    unsigned backdrop_texture_ = 0;
    int backdrop_width_ = 0;
    int backdrop_height_ = 0;
    bool backdrop_active_ = false;
    bool backdrop_was_active_ = false;
    std::vector<std::uint32_t> pending_backdrop_rgba_;
    int pending_backdrop_w_ = 0;
    int pending_backdrop_h_ = 0;
    bool pending_backdrop_dirty_ = false;
    unsigned movie_texture_ = 0;
    int movie_width_ = 0;
    int movie_height_ = 0;
    unsigned bloom_extract_program_ = 0;
    unsigned bloom_blur_program_ = 0;
    unsigned bloom_sampler_ = 0;
    unsigned overlay_program_ = 0;
    std::array<unsigned, 2> bloom_textures_{};
    std::array<unsigned, 2> bloom_framebuffers_{};
    int bloom_width_ = 0;
    int bloom_height_ = 0;
    bool bloom_valid_ = false;
    bool bloom_unavailable_ = false;
    std::vector<OverlayCommand> overlays_;
    std::array<std::uint32_t, 256> cached_palette_{};
    bool palette_uploaded_ = false;
    static constexpr std::size_t kUploadRingSlots = 3;
    unsigned upload_pbo_ = 0;
    std::uint8_t* upload_mapped_ = nullptr;
    std::size_t upload_slot_bytes_ = 0;
    std::size_t upload_slot_index_ = 0;
    std::array<void*, kUploadRingSlots> upload_fences_{};
    bool upload_ring_disabled_ = false;
    bool debug_enabled_ = false;
    std::vector<std::uint8_t> shadow_pixels_;
    int shadow_bpp_ = 0;
    bool shadow_valid_ = false;
    bool xbr_valid_ = false;
    int default_framebuffer_ = 0;
    int final_size_location_ = -1;
    int final_mode_location_ = -1;
    int final_grade_location_ = -1;
    int final_grade_on_location_ = -1;
    int final_sharpen_location_ = -1;
    int final_bloom_location_ = -1;
    int final_subpixel_rect_location_ = -1;
    int final_subpixel_shift_location_ = -1;
    SubpixelScroll subpixel_scroll_{};
    int xbr_size_location_ = -1;
    int bloom_extract_size_location_ = -1;
    int bloom_blur_size_location_ = -1;
    int bloom_blur_dir_location_ = -1;
    int overlay_kind_location_ = -1;
    int overlay_frame_size_location_ = -1;
    int overlay_rect_location_ = -1;
    int overlay_stroke_location_ = -1;
    int overlay_fill_location_ = -1;
    Filter active_filter_ = Filter::nearest;
    void ReleaseUploadRing();
    void ReleaseBloomTargets();
    bool EnsureBloomTargets();
    bool EnsureUploadRing(std::size_t frame_bytes);
    void RenderOverlays(Viewport viewport, int drawable_height);
    void UploadTextureRect(unsigned target_texture, unsigned format, int bpp, int alignment,
                           const void* frame_data, int x, int y, int rw, int rh);
    bool ComputeDirtyRect(const void* frame_data, int bpp, int& x, int& y, int& rw, int& rh);
    bool PresentCurrentTexture(Viewport viewport, int drawable_height, bool dirty,
                               int dx, int dy, int dw, int dh, std::string* error);
#endif
    PresentOptions options_{};
    bool has_options_ = false;
    int swap_interval_ = 0;
};

} // namespace dk::video_gl
