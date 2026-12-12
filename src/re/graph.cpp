#include "graph.h"
#include "dk_data.h"
#include "dk_globals.h"
#include <cstdio>
#include "debug.h"
#include "mouse.h"
#include "tactics.h"
#include "tlog.h"

#include "backbuf.h"
#include "graph_blit.h"
#include "video.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk {
namespace {

using Rgb = std::uint8_t[3];
using Rgbx = std::uint8_t[4];
Rgb raw_palette_storage[256]{};
inline auto& raw_palette() noexcept { return raw_palette_storage; }
Rgbx expanded_palette_storage[256]{};
inline auto& expanded_palette() noexcept { return expanded_palette_storage; }
std::uint8_t cursor_background_pixels[32 * 32]{};
#ifdef DARKREIGN_RUNTIME_DATA
TILE_BITMAP cursor_background{};
#else
TILE_BITMAP cursor_background{cursor_background_pixels,
    static_cast<std::uint32_t>(original_data::cursor_background_dimensions[0]),
    original_data::cursor_background_dimensions[1], original_data::cursor_background_dimensions[2]};
#endif
void* pcx_file_storage{};
inline auto& pcx_file() noexcept { return pcx_file_storage; }
std::size_t pcx_read_count_storage{};
inline auto& pcx_read_count() noexcept { return pcx_read_count_storage; }
std::uint8_t pcx_header_storage[128]{};
inline auto& pcx_header() noexcept { return pcx_header_storage; }
float radar_zero_storage{};
inline auto& radar_zero() noexcept { return radar_zero_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& radar_period() noexcept {
    static float value = original_data::radar_constants.period;
    return value;
}
inline auto& radar_scale() noexcept {
    static float value = original_data::radar_constants.scale;
    return value;
}
inline auto& radar_limit() noexcept {
    static double value = original_data::radar_constants.angle_limit;
    return value;
}
inline auto& radar_reciprocal() noexcept {
    static double value = original_data::radar_constants.reciprocal;
    return value;
}
#else
float radar_period_storage = original_data::radar_constants.period;
inline auto& radar_period() noexcept { return radar_period_storage; }
float radar_scale_storage = original_data::radar_constants.scale;
inline auto& radar_scale() noexcept { return radar_scale_storage; }
double radar_limit_storage = original_data::radar_constants.angle_limit;
inline auto& radar_limit() noexcept { return radar_limit_storage; }
double radar_reciprocal_storage = original_data::radar_constants.reciprocal;
inline auto& radar_reciprocal() noexcept { return radar_reciprocal_storage; }
#endif
std::uint8_t circle_steps_storage[512]{};
inline auto& circle_steps() noexcept { return circle_steps_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& old_circle_initial_angle() noexcept {
    static double value = original_data::radar_constants.initial_angle;
    return value;
}
inline auto& old_circle_angle_step() noexcept {
    static double value = original_data::radar_constants.angle_step;
    return value;
}
#else
double old_circle_initial_angle_storage = original_data::radar_constants.initial_angle;
inline auto& old_circle_initial_angle() noexcept { return old_circle_initial_angle_storage; }
double old_circle_angle_step_storage = original_data::radar_constants.angle_step;
inline auto& old_circle_angle_step() noexcept { return old_circle_angle_step_storage; }
#endif


void assert_bitmap(int line, const char* file, const char* condition) {
    ::dk::Debug_Assert(
        line, file, condition);
}

void mark_dirty(GRAPH_DIRTY_GRID* dirty, int x, int y, int width, int height) {
    if (dirty) Graph_DirtyGridFill(dirty, x, y, width, height, 2);
}

bool open_pcx(const char* path) {
    const auto* mode = original_data::str_005F5E64;
    pcx_file() = ::dk::FOPEN(path, mode);
    if (!pcx_file()) return false;
    std::fseek(static_cast<std::FILE*>(pcx_file()), 0, 0);
    pcx_read_count() = std::fread(pcx_header(), 128, 1, static_cast<std::FILE*>(pcx_file()));
    if (pcx_read_count() == 1 && pcx_header()[0] == 0x0A) return true;
    std::fclose(static_cast<std::FILE*>(pcx_file()));
    return false;
}

std::int16_t pcx_extent(int offset) {
    std::int16_t extent;
    std::memcpy(&extent, pcx_header() + offset, sizeof(extent));
    return extent;
}

void set_pcx_word(int offset, std::uint16_t value) {
    std::memcpy(pcx_header() + offset, &value, sizeof(value));
}

template<class Plot>
void plot_shallow_line(int start, int minor, int end, int minor_end, const Plot& plot) {
    if (start > end) {
        std::swap(start, end);
        std::swap(minor, minor_end);
    }
    const int major_span = end - start;
    const int step = minor_end > minor ? 1 : -1;
    const int twice_minor_span = 2 * (minor_end - minor) * step;
    int error = twice_minor_span - major_span;
    for (int major = start;; ++major) {
        plot(major, minor);
        if (major == end) break;
        if (error >= 0) {
            minor += step;
            error -= 2 * major_span;
        }
        error += twice_minor_span;
    }
}

std::uint32_t divide_fixed(int numerator, std::uint32_t denominator) {
    const auto dividend = static_cast<std::uint64_t>(static_cast<std::int64_t>(numerator) * 65536);
    if (static_cast<std::uint32_t>(dividend >> 32) >= denominator) {
#ifdef _WIN32
        RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#else
        dk_integer_divide_fault();
#endif
    }
    return static_cast<std::uint32_t>(dividend / denominator);
}

struct AssertSite {
    int line;
    const char* file;
    const char* condition;

    void check(bool predicate) const {
        if (!predicate) assert_bitmap(line, file, condition);
    }
};

struct BlitAssertions {
    AssertSite dest, dest_pixels, source, source_pixels;
    AssertSite source_x, source_y, source_right, source_bottom;
    AssertSite left_to_right, unsupported;
};

constexpr BlitAssertions copy_assertions{
    {0x5EA, original_data::str_005F4B1C, original_data::str_005F4B14}, {0x5EB, original_data::str_005F4B50, original_data::str_005F4B40},
    {0x5EC, original_data::str_005F4B7C, original_data::str_005F4B74}, {0x5ED, original_data::str_005F4BB0, original_data::str_005F4BA0},
    {0x5F0, original_data::str_005F4BE0, original_data::str_005F4BD4}, {0x5F1, original_data::str_005F4C10, original_data::str_005F4C04},
    {0x5F2, original_data::str_005F4C58, original_data::str_005F4C34}, {0x5F3, original_data::str_005F4CA0, original_data::str_005F4C7C},
    {0x5DF, original_data::str_005F4AF0, original_data::str_005F4AE4}, {0x639, original_data::str_005F4CCC, original_data::str_005F4CC4},
};
constexpr BlitAssertions copy_xlate_assertions{
    {0x665, original_data::str_005F4D28, original_data::str_005F4D20}, {0x666, original_data::str_005F4D5C, original_data::str_005F4D4C},
    {0x667, original_data::str_005F4D88, original_data::str_005F4D80}, {0x668, original_data::str_005F4DBC, original_data::str_005F4DAC},
    {0x66B, original_data::str_005F4DEC, original_data::str_005F4DE0}, {0x66C, original_data::str_005F4E1C, original_data::str_005F4E10},
    {0x66D, original_data::str_005F4E64, original_data::str_005F4E40}, {0x66E, original_data::str_005F4EAC, original_data::str_005F4E88},
    {0x65A, original_data::str_005F4CFC, original_data::str_005F4CF0}, {0x6B4, original_data::str_005F4ED8, original_data::str_005F4ED0},
};
constexpr BlitAssertions overlay_assertions{
    {0x74F, original_data::str_005F52B8, original_data::str_005F52B0}, {0x750, original_data::str_005F52EC, original_data::str_005F52DC},
    {0x751, original_data::str_005F5318, original_data::str_005F5310}, {0x752, original_data::str_005F534C, original_data::str_005F533C},
    {0x765, original_data::str_005F540C, original_data::str_005F5400}, {0x766, original_data::str_005F543C, original_data::str_005F5430},
    {0x767, original_data::str_005F5484, original_data::str_005F5460}, {0x768, original_data::str_005F54CC, original_data::str_005F54A8},
    {0x759, original_data::str_005F53DC, original_data::str_005F53D0}, {0x7AE, original_data::str_005F54F8, original_data::str_005F54F0},
};
constexpr BlitAssertions overlay_xlate_assertions{
    {0x7C8, original_data::str_005F5524, original_data::str_005F551C}, {0x7C9, original_data::str_005F5558, original_data::str_005F5548},
    {0x7CA, original_data::str_005F5584, original_data::str_005F557C}, {0x7CB, original_data::str_005F55B8, original_data::str_005F55A8},
    {0x7D3, original_data::str_005F56A0, original_data::str_005F5694}, {0x7D4, original_data::str_005F56D0, original_data::str_005F56C4},
    {0x7D5, original_data::str_005F5718, original_data::str_005F56F4}, {0x7D6, original_data::str_005F5760, original_data::str_005F573C},
    {}, {},
};

void assert_blit_bitmaps(const BlitAssertions& sites, const TILE_BITMAP* dest, const TILE_BITMAP* source) {
    sites.dest.check(dest != nullptr);
    sites.dest_pixels.check(dest->pixels != nullptr);
    sites.source.check(source != nullptr);
    sites.source_pixels.check(source->pixels != nullptr);
}

template<class Blit>
void clipped_blit(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                  int x, int y, const TILE_BITMAP* source, int sx, int sy, int width, int height,
                  bool flip_x, bool flip_y, const BlitAssertions& sites, const Blit& blit) {
    sites.source_x.check(sx >= 0);
    sites.source_y.check(sy >= 0);
    sites.source_right.check(sx + width <= source->width);
    sites.source_bottom.check(sy + height <= source->height);
    const int left = clip ? std::max(clip->x, 0) : 0;
    const int top = clip ? std::max(clip->y, 0) : 0;
    const int right = clip ? std::min(dest->width, clip->x + clip->width) : dest->width;
    const int bottom = clip ? std::min(dest->height, clip->y + clip->height) : dest->height;
    if (x < left) {
        sx += left - x;
        width -= left - x;
        x = left;
        if (width <= 0) return;
    }
    if (x + width > right) {
        width = right - x;
        if (width <= 0) return;
    }
    if (y < top) {
        if (!flip_y) sy += top - y;
        height -= top - y;
        y = top;
        if (height <= 0) return;
    }
    if (y + height > bottom) {
        if (flip_y) sy += y + height - bottom;
        height = bottom - y;
        if (height <= 0) return;
    }
    if (flip_x) sites.unsupported.check(false);
    else {
        const auto* in = source->pixels + (sy + (flip_y ? height - 1 : 0)) * source->width + sx;
        auto* out = dest->pixels + y * dest->width + x;
        blit(in, out, (flip_y ? -source->width : source->width) - width, dest->width - width, width, height);
    }
    mark_dirty(dirty, x, y, width, height);
}

} // namespace

#ifdef DARKREIGN_RUNTIME_DATA
void original_data::RefreshGraphRuntimeData() {
    cursor_background = {cursor_background_pixels,
        static_cast<std::uint32_t>(cursor_background_dimensions[0]),
        cursor_background_dimensions[1], cursor_background_dimensions[2]};
}
#endif

void Graph_PageUpdate() {
    const auto shown = ::dk::Mouse_Shown();
    ::dk::Tactics_ProcessWinMessages();
    int left = 0, top = 0, width = 0, height = 0;
    if (shown) {
        auto* backbuffer = Backbuf_GetBackbuffer();
        TILE_BITMAP* cursor = nullptr;
        int x = 0, y = 0;
        ::dk::Mouse_Cursor(&cursor, &x, &y);
        left = std::max(x, 0);
        top = std::max(y, 0);
        width = std::min(x + 32, backbuffer->width) - left;
        height = std::min(y + 32, backbuffer->height) - top;
        if (width > 0 && height > 0) Graph_BmpCopy(&cursor_background, nullptr, nullptr, 0, 0, backbuffer, left, top, width, height);
        Graph_BmpOverlay(backbuffer, nullptr, nullptr, x, y, cursor, 0, 0, 32, 32);
    }
    Backbuf_UngetBackbuffer();
    Video_BlitOffScreen();
    if (shown) {
        auto* backbuffer = Backbuf_GetBackbuffer();
        if (width > 0 && height > 0) Graph_BmpCopy(backbuffer, nullptr, nullptr, left, top, &cursor_background, 0, 0, width, height);
    }
    Video_FlipPages();
}

void Graph_PaletteSet(const std::uint8_t* colors, int first, int count) {
    for (int i = 0; i < count; ++i) {
        auto& raw = raw_palette()[first + i];
        auto& expanded = expanded_palette()[first + i];
        for (int channel = 0; channel < 3; ++channel) {
            raw[channel] = colors[i * 3 + channel];
            expanded[channel] = static_cast<std::uint8_t>(colors[i * 3 + channel] << 2U);
        }
        expanded[3] = 0;
    }
    Video_SetPalette(expanded_palette(), first, count);
}

void Graph_PaletteGet(std::uint8_t* colors, int first, int count) {
    if (count > 0) std::memcpy(colors, raw_palette() + first, static_cast<unsigned>(count) * sizeof(Rgb));
}

void Graph_PaletteFade(std::uint8_t* dest, const std::uint8_t* source, int first,
                                  int count, int red, int green, int blue) {
    const unsigned scale[]{static_cast<unsigned>(red), static_cast<unsigned>(green), static_cast<unsigned>(blue)};
    for (int i = first; i < first + count; ++i) {
        for (int channel = 0; channel < 3; ++channel) {
            const auto offset = i * 3 + channel;
            dest[offset] = static_cast<std::uint8_t>((source[offset] * scale[channel]) >> 8U);
        }
    }
}

void Graph_BmpFill(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                             GRAPH_DIRTY_GRID* dirty, int color) {
    if (!bitmap) assert_bitmap(0xEE, original_data::str_005F4608, original_data::str_005F4600);
    Graph_BmpFilledBox(bitmap, clip, dirty, 0, 0, bitmap->width, bitmap->height, color);
}

void Graph_BmpFilledBox(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                  GRAPH_DIRTY_GRID* dirty, int x, int y, int width, int height, int color) {
    if (!bitmap) assert_bitmap(0xFB, original_data::str_005F4634, original_data::str_005F462C);
    if (!bitmap->pixels) assert_bitmap(0xFC, original_data::str_005F4668, original_data::str_005F4658);
    if (width <= 0) assert_bitmap(0xFD, original_data::str_005F4698, original_data::str_005F468C);
    if (height <= 0) assert_bitmap(0xFE, original_data::str_005F46C8, original_data::str_005F46BC);
    auto right = std::min(x + width, bitmap->width);
    auto bottom = std::min(y + height, bitmap->height);
    x = std::max(x, 0);
    y = std::max(y, 0);
    if (clip) {
        x = std::max(x, clip->x);
        y = std::max(y, clip->y);
        right = std::min(right, clip->x + clip->width);
        bottom = std::min(bottom, clip->y + clip->height);
    }
    if (right <= x || bottom <= y) return;
    width = right - x;
    height = bottom - y;
    graph_bmpfill(bitmap->pixels + y * bitmap->width + x, bitmap->width - width, width, height, color);
    mark_dirty(dirty, x, y, width, height);
}

void Graph_BmpPoint(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                              GRAPH_DIRTY_GRID* dirty, int x, int y, int color) {
    if (!bitmap) assert_bitmap(0x26B, original_data::str_005F4754, original_data::str_005F474C);
    if (!bitmap->pixels) assert_bitmap(0x26C, original_data::str_005F4788, original_data::str_005F4778);
    if (clip && (x < clip->x || x >= clip->x + clip->width || y < clip->y || y >= clip->y + clip->height)) return;
    if (x < 0 || x >= bitmap->width || y < 0 || y >= bitmap->height) return;
    bitmap->pixels[y * bitmap->width + x] = static_cast<std::uint8_t>(color);
    mark_dirty(dirty, x, y, 1, 1);
}

void Graph_BmpHollowBox(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                  GRAPH_DIRTY_GRID* dirty, int x, int y, int width, int height, int color) {
    if (width <= 0 || height <= 0) return;
    const auto right = x + width - 1;
    const auto bottom = y + height - 1;
    Graph_BmpLine(bitmap, clip, dirty, x, y, right, y, color);
    if (height <= 1) return;
    Graph_BmpLine(bitmap, clip, dirty, x, bottom, right, bottom, color);
    if (height <= 2) return;
    Graph_BmpLine(bitmap, clip, dirty, x, y + 1, x, bottom - 1, color);
    if (width > 1) Graph_BmpLine(bitmap, clip, dirty, right, y + 1, right, bottom - 1, color);
}

void Graph_BmpLine_Horizontal(TILE_BITMAP* bitmap, int, int, int x1, int x2, int y, int color) {
    if (x1 > x2) std::swap(x1, x2);
    graph_bmphline(bitmap->pixels + y * bitmap->width + x1, x2 - x1 + 1, color);
}

void Graph_BmpLine_Vertical(TILE_BITMAP* bitmap, int, int, int x, int y1, int y2, int color) {
    if (y1 > y2) std::swap(y1, y2);
    graph_bmpvline(bitmap->pixels + y1 * bitmap->width + x, bitmap->width, y2 - y1 + 1, color);
}

void Graph_PointAreaCode(int left, int top, int right, int bottom,
                                    int x, int y, int* x_code, int* y_code) {
    *x_code = x < left ? -1 : x >= right ? 1 : 0;
    *y_code = y < top ? -1 : y >= bottom ? 1 : 0;
}

void Graph_BmpLine_ShallowX(TILE_BITMAP* bitmap, int, int,
                                       int x1, int y1, int x2, int y2, int color) {
    plot_shallow_line(x1, y1, x2, y2, [&](int x, int y) {
        bitmap->pixels[y * bitmap->width + x] = static_cast<std::uint8_t>(color);
    });
}

void Graph_BmpLine_ShallowY(TILE_BITMAP* bitmap, int, int,
                                       int x1, int y1, int x2, int y2, int color) {
    plot_shallow_line(y1, x1, y2, x2, [&](int y, int x) {
        bitmap->pixels[y * bitmap->width + x] = static_cast<std::uint8_t>(color);
    });
}

int Graph_BmpLineClip(int* x1, int* y1, int* x2, int* y2,
                                  int left, int top, int right, int bottom) {
    if (right <= left || bottom <= top) return 0;
    const auto code = [](int coordinate, int low, int high) {
        return coordinate < low ? -1 : coordinate >= high ? 1 : 0;
    };
    const auto cx1 = code(*x1, left, right);
    const auto cy1 = code(*y1, top, bottom);
    const auto cx2 = code(*x2, left, right);
    const auto cy2 = code(*y2, top, bottom);
    if (cx1 * cx2 == 1 || cy1 * cy2 == 1) return 0;
    const auto clip_endpoint = [&](int& x, int& y, int& other_x, int& other_y, int cx, int cy) {
        if (cx) {
            const int edge = cx > 0 ? right - 1 : left;
            const double factor = static_cast<double>(edge - x) / (other_x - x);
            y += static_cast<int>(factor * (other_y - y));
            x = edge;
            cy = code(y, top, bottom);
        }
        if (cy) {
            const int edge = cy > 0 ? bottom - 1 : top;
            const double factor = static_cast<double>(edge - y) / (other_y - y);
            x += static_cast<int>(factor * (other_x - x));
            y = edge;
        }
    };
    clip_endpoint(*x1, *y1, *x2, *y2, cx1, cy1);
    clip_endpoint(*x2, *y2, *x1, *y1, cx2, cy2);
    return 1;
}

void Graph_BmpLine(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                             int x1, int y1, int x2, int y2, int color) {
    if (!bitmap) assert_bitmap(0x239, original_data::str_005F46F4, original_data::str_005F46EC);
    if (!bitmap->pixels) assert_bitmap(0x23A, original_data::str_005F4728, original_data::str_005F4718);
    const int left = clip ? std::max(clip->x, 0) : 0;
    const int top = clip ? std::max(clip->y, 0) : 0;
    const int right = clip ? std::min(bitmap->width, clip->x + clip->width) : bitmap->width;
    const int bottom = clip ? std::min(bitmap->height, clip->y + clip->height) : bitmap->height;
    if (!Graph_BmpLineClip(&x1, &y1, &x2, &y2, left, top, right, bottom)) return;
    const auto dx = std::abs(x2 - x1);
    const auto dy = std::abs(y2 - y1);
    mark_dirty(dirty, std::min(x1, x2), std::min(y1, y2), dx + 1, dy + 1);
    if (!dx && !dy) Graph_BmpPoint(bitmap, clip, dirty, x1, y1, color);
    else if (!dx) Graph_BmpLine_Vertical(bitmap, 0, 0, x1, y1, y2, color);
    else if (!dy) Graph_BmpLine_Horizontal(bitmap, 0, 0, x1, x2, y1, color);
    else if (dy < dx) Graph_BmpLine_ShallowX(bitmap, 0, 0, x1, y1, x2, y2, color);
    else Graph_BmpLine_ShallowY(bitmap, 0, 0, x1, y1, x2, y2, color);
}

void Graph_BmpRemap(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                               int x, int y, int width, int height, const std::uint8_t* colors) {
    if (width < 0) assert_bitmap(0x3FA, original_data::str_005F48A4, original_data::str_005F4898);
    if (height < 0) assert_bitmap(0x3FB, original_data::str_005F48D4, original_data::str_005F48C8);
    const int right = std::min(x + width, bitmap->width);
    const int bottom = std::min(y + height, bitmap->height);
    x = std::max(x, 0);
    y = std::max(y, 0);
    if (right <= x || bottom <= y) return;
    Graph_BmpCopyXlate(bitmap, clip, dirty, x, y, bitmap, x, y, right - x, bottom - y, colors);
}

void Graph_BmpCopy(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                             int x, int y, const TILE_BITMAP* source, int sx, int sy, int width, int height) {
    copy_assertions.left_to_right.check(width >= 0);
    assert_blit_bitmaps(copy_assertions, dest, source);
    clipped_blit(dest, clip, dirty, x, y, source, sx, sy, std::abs(width), std::abs(height),
                 width < 0, height < 0, copy_assertions, graph_bmpcopy);
}

void Graph_BmpCopyXlate(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                                  int x, int y, const TILE_BITMAP* source, int sx, int sy,
                                  int width, int height, const std::uint8_t* colors) {
    copy_xlate_assertions.left_to_right.check(width >= 0);
    assert_blit_bitmaps(copy_xlate_assertions, dest, source);
    clipped_blit(dest, clip, dirty, x, y, source, sx, sy, std::abs(width), std::abs(height),
                 width < 0, height < 0, copy_xlate_assertions, [colors](auto in, auto out, int ss, int ds, int w, int h) {
                     graph_bmpcopyxlate(in, out, ss, ds, w, h, colors);
                 });
}

void Graph_BmpOverlay(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                                int x, int y, const TILE_BITMAP* source, int sx, int sy, int width, int height) {
    assert_blit_bitmaps(overlay_assertions, dest, source);
    if (width <= 0) assert_bitmap(0x755, original_data::str_005F537C, original_data::str_005F5370);
    if (height <= 0) assert_bitmap(0x756, original_data::str_005F53AC, original_data::str_005F53A0);
    overlay_assertions.left_to_right.check(width >= 0);
    clipped_blit(dest, clip, dirty, x, y, source, sx, sy, std::abs(width), std::abs(height),
                 width < 0, height < 0, overlay_assertions, graph_bmpoverlay);
}

void Graph_BmpOverlayXlate(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                                     int x, int y, const TILE_BITMAP* source, int sx, int sy,
                                     int width, int height, const std::uint8_t* colors) {
    assert_blit_bitmaps(overlay_xlate_assertions, dest, source);
    if (!colors || (reinterpret_cast<std::uintptr_t>(colors) & 255U)) {
        assert_bitmap(0x7CC, original_data::str_005F5610, original_data::str_005F55DC);
    }
    if (width <= 0) assert_bitmap(0x7CF, original_data::str_005F5640, original_data::str_005F5634);
    if (height <= 0) assert_bitmap(0x7D0, original_data::str_005F5670, original_data::str_005F5664);
    clipped_blit(dest, clip, dirty, x, y, source, sx, sy, width, height, false, false, overlay_xlate_assertions,
                 [colors](auto in, auto out, int ss, int ds, int w, int h) {
                     graph_bmpoverlayxlate(out, in, w, h, ds, ss, colors);
                 });
}

void Graph_BmpFogBuffer(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID*,
                                  int x, int y, int width, int height, const std::uint8_t* fog) {
    if (!dest) assert_bitmap(0x94B, original_data::str_005F58D4, original_data::str_005F58CC);
    if (!dest->pixels) assert_bitmap(0x94C, original_data::str_005F5908, original_data::str_005F58F8);
    if (!fog) assert_bitmap(0x94D, original_data::str_005F5938, original_data::str_005F592C);
    if (width <= 0) assert_bitmap(0x950, original_data::str_005F5968, original_data::str_005F595C);
    if (height <= 0) assert_bitmap(0x951, original_data::str_005F5998, original_data::str_005F598C);
    const int left = clip ? std::max(clip->x, 0) : 0;
    const int top = clip ? std::max(clip->y, 0) : 0;
    const int right = std::min(x + width, clip ? std::min(dest->width, clip->x + clip->width) : dest->width);
    const int bottom = std::min(y + height, clip ? std::min(dest->height, clip->y + clip->height) : dest->height);
    const int clipped_x = std::max(x, left);
    const int clipped_y = std::max(y, top);
    if (right <= clipped_x || bottom <= clipped_y) return;
    const int columns = right - clipped_x;
    graph_drawfogbuffer(dest->pixels + clipped_y * dest->width + clipped_x, fog + (clipped_y - y) * width,
                         clipped_x - x, columns, bottom - clipped_y, dest->width - columns, width, clipped_y + clipped_x);
}

void Graph_BmpOverlayFog(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                                   int x, int y, int width, int height, const std::uint8_t* fog,
                                   int fog_pitch, const std::uint8_t* colors) {
    if (clip) assert_bitmap(0x9A7, original_data::str_005F59CC, original_data::str_005F59BC);
    if (!dest) assert_bitmap(0x9A8, original_data::str_005F59F8, original_data::str_005F59F0);
    if (!dest->pixels) assert_bitmap(0x9A9, original_data::str_005F5A2C, original_data::str_005F5A1C);
    if (x < 0) assert_bitmap(0x9AA, original_data::str_005F5A58, original_data::str_005F5A50);
    if (y < 0) assert_bitmap(0x9AB, original_data::str_005F5A84, original_data::str_005F5A7C);
    if (x + width > dest->width) assert_bitmap(0x9AC, original_data::str_005F5AC8, original_data::str_005F5AA8);
    if (y + height > dest->height) assert_bitmap(0x9AD, original_data::str_005F5B0C, original_data::str_005F5AEC);
    if (!colors || (reinterpret_cast<std::uintptr_t>(colors) & 255U)) assert_bitmap(0x9AE, original_data::str_005F5B64, original_data::str_005F5B30);
    if (!fog) assert_bitmap(0x9AF, original_data::str_005F5B90, original_data::str_005F5B88);
    graph_bmpoverlayfog(dest->pixels, dest->width, x, y, width, height, fog, fog_pitch, colors);
    mark_dirty(dirty, x, y, width, height);
}

void Graph_SetupRadar(TILE_BITMAP* bitmap) {
    const int center_x = bitmap->width / 2;
    const int center_y = bitmap->height / 2;
    for (int y = 0; y < bitmap->height; ++y) {
        for (int x = 0; x < bitmap->width; ++x) {
            auto& pixel = bitmap->pixels[y * bitmap->width + x];
            if (x == center_x && y == center_y) {
                pixel = 0xFE;
                continue;
            }
            const double angle = std::atan2(static_cast<double>(x - center_x), static_cast<double>(center_y - y));
            double wrapped = static_cast<float>(angle);
            if (angle < radar_zero()) {
                do wrapped += radar_period(); while (wrapped < radar_zero());
                wrapped = static_cast<float>(wrapped);
            }
            if (wrapped >= radar_limit()) {
                do wrapped -= radar_period(); while (wrapped >= radar_limit());
                wrapped = static_cast<float>(wrapped);
            }
            pixel = static_cast<std::uint8_t>(static_cast<int>(wrapped * radar_scale() * radar_reciprocal()));
        }
    }
}

void Graph_BmpRadar(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID*,
                               int x, int y, const TILE_BITMAP* source, int width, int height, int sweep) {
    if (width < 0) assert_bitmap(0x466, original_data::str_005F4904, original_data::str_005F48F8);
    if (height < 0) assert_bitmap(0x467, original_data::str_005F4934, original_data::str_005F4928);
    if (!dest) assert_bitmap(0x46A, original_data::str_005F4960, original_data::str_005F4958);
    if (!dest->pixels) assert_bitmap(0x46B, original_data::str_005F4994, original_data::str_005F4984);
    if (!source) assert_bitmap(0x46C, original_data::str_005F49C0, original_data::str_005F49B8);
    if (!source->pixels) assert_bitmap(0x46D, original_data::str_005F49F4, original_data::str_005F49E4);
    const int left = clip ? std::max(clip->x, 0) : 0;
    const int top = clip ? std::max(clip->y, 0) : 0;
    const int right = std::min(x + width, clip ? std::min(dest->width, clip->x + clip->width) : dest->width);
    const int bottom = std::min(y + height, clip ? std::min(dest->height, clip->y + clip->height) : dest->height);
    const int clipped_x = std::max(x, left);
    const int clipped_y = std::max(y, top);
    if (right <= clipped_x || bottom <= clipped_y) return;
    const auto pos = std::clamp(static_cast<std::int32_t>(static_cast<std::uint32_t>(sweep) * 255U) >> 16, 0, 255);
    const auto* table = radar_sweep_colors + 256 - pos;
    const int columns = right - clipped_x;
    graph_bmpradarremap(source->pixels + (clipped_y - y) * source->width + clipped_x - x,
                        dest->pixels + clipped_y * dest->width + clipped_x, columns, bottom - clipped_y,
                        source->width - columns, dest->width - columns, table);
}

void Graph_BmpCircleBresenham(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                         GRAPH_DIRTY_GRID* dirty, int x, int y, int radius, int color) {
    const auto point = [&](int dx, int dy) { Graph_BmpPoint(bitmap, clip, dirty, x + dx, y + dy, color); };
    int error = 3 - 2 * radius;
    for (int u = 0, v = radius; u <= v; ++u) {
        point(u, v);
        point(u, -v);
        point(-u, v);
        point(-u, -v);
        point(v, u);
        point(v, -u);
        point(-v, u);
        point(-v, -u);
        if (error < 0) error += 4 * u + 6;
        else error += 4 * (u - v--) + 10;
    }
}

void Graph_BmpCircle(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                GRAPH_DIRTY_GRID* dirty, int x, int y, int radius, int color) {
    if (!bitmap) assert_bitmap(0x2B4, original_data::str_005F47B4, original_data::str_005F47AC);
    if (!bitmap->pixels) assert_bitmap(0x2B5, original_data::str_005F47E8, original_data::str_005F47D8);
    if (!clip) assert_bitmap(0x2B6, original_data::str_005F4814, original_data::str_005F480C);
    if (radius >= 512) {
        Graph_BmpCircleBresenham(bitmap, clip, dirty, x, y, radius, color);
        return;
    }
    const int left = std::max(clip->x, 0);
    const int top = std::max(clip->y, 0);
    const int right = std::min(clip->x + clip->width, bitmap->width);
    const int bottom = std::min(clip->y + clip->height, bitmap->height);
    const int xl = x - radius;
    const int xr = x + radius;
    const int yt = y - radius;
    const int yb = y + radius;
    if (right <= xl || left > xr || bottom <= yt || top > yb) return;
    if (!radius) {
        bitmap->pixels[y * bitmap->width + x] = static_cast<std::uint8_t>(color);
        return;
    }
    auto* steps = circle_steps();
    int v = radius;
    int count = 0;
    int error = 3 - 2 * radius;
    for (; count <= v; ++count) {
        steps[count] = error >= 0;
        if (error < 0) error += 4 * count + 6;
        else error += 4 * (count - v--) + 10;
    }
    steps[count] = 0;
    const int diagonal = 1 - ((v - count) & 1);
    const int near_left = x - count + 1;
    const int near_right = x + count - 1;
    const int near_top = y - count + 1;
    const int near_bottom = y + count - 1;
    const int pitch = bitmap->width;
    const auto row = [&](int pos) { return reinterpret_cast<std::uint8_t*>(
        reinterpret_cast<std::uintptr_t>(bitmap->pixels) + static_cast<unsigned>(pos) * pitch); };
    const auto octant = [&](CircleOctant* draw, int origin, int a, int b, int c, int d, int e) {
        draw(row(origin), pitch, steps, a, b, c, d, e, top, right, bottom, color);
    };
    if (left <= near_right && right > x && top <= yb && bottom > near_bottom) {
        graph_circleoctant0(row(yb), pitch, steps, x, std::max(top, near_bottom), std::min(right - 1, near_right),
                            yb, left, top, right, bottom, color);
    }
    if (left <= near_right && right > x && top <= near_top && bottom > yt) {
        octant(graph_circleoctant1, yt, x, yt, std::min(right - 1, near_right), std::min(bottom - 1, near_top), left);
    }
    if (left <= x && right > near_left && top <= yb && bottom > near_bottom) {
        octant(graph_circleoctant2, yb, std::max(left, near_left), std::max(top, near_bottom), x, yb, left);
    }
    if (left <= x && right > near_left && top <= near_top && bottom > yt) {
        octant(graph_circleoctant3, yt, std::max(left, near_left), yt, x, std::min(bottom - 1, near_top), left);
    }
    const int upper_limit = near_bottom - diagonal;
    const int lower_limit = near_top + diagonal;
    if (left <= xr && right > near_right && top <= upper_limit && bottom > y) {
        octant(graph_circleoctant4, y, std::max(left, near_right), y, xr, std::min(bottom - 1, upper_limit), left);
    }
    if (left <= xr && right > near_right && top <= y && bottom > lower_limit) {
        octant(graph_circleoctant5, y, std::max(left, near_right), std::max(top, lower_limit), xr, y, left);
    }
    if (left <= near_left && right > xl && top <= upper_limit && bottom > y) {
        octant(graph_circleoctant6, y, xl, y, std::min(right - 1, near_left), std::min(bottom - 1, upper_limit), left);
    }
    if (left <= near_left && right > xl && top <= y && bottom > lower_limit) {
        octant(graph_circleoctant7, y, xl, std::max(top, lower_limit), std::min(right - 1, near_left), y, left);
    }
}

void Graph_BmpCircleOld(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                   GRAPH_DIRTY_GRID* dirty, int x, int y, int radius, int color) {
    if (!bitmap) assert_bitmap(0x3DE, original_data::str_005F4840, original_data::str_005F4838);
    if (!bitmap->pixels) assert_bitmap(0x3DF, original_data::str_005F4874, original_data::str_005F4864);
    int prev_x = x + static_cast<int>(radius * std::cos(old_circle_initial_angle()));
    int prev_y = y + static_cast<int>(radius * std::sin(old_circle_initial_angle()));
    double angle = std::bit_cast<double>(0x3FA921FB54524550ULL);
    do {
        const int next_x = x + static_cast<int>(radius * std::cos(angle));
        const int next_y = y + static_cast<int>(radius * std::sin(angle));
        Graph_BmpLine(bitmap, clip, dirty, prev_x, prev_y, next_x, next_y, color);
        prev_x = next_x;
        prev_y = next_y;
        angle += old_circle_angle_step();
    } while (angle < radar_limit());
}

void Graph_BmpRemapTriangle(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID*,
                                       int x, int y, int width, int height, const std::uint8_t* colors) {
    if (!height) assert_bitmap(0x4D2, original_data::str_005F4A24, original_data::str_005F4A18);
    if (!width) assert_bitmap(0x4D3, original_data::str_005F4A54, original_data::str_005F4A48);
    int left = width < 0 ? x + width + 1 : x;
    int right = width < 0 ? x : x + width - 1;
    const int y_step = height < 0 ? -1 : 1;
    const float step = -static_cast<float>(static_cast<double>(width) / std::abs(height));
    float edge = static_cast<float>(width < 0 ? left : right);
    for (int rows = std::abs(height); rows > 0; --rows, y += y_step) {
        if (right < left) {
            if (width < 0) left = right;
            else right = left;
        }
        if (y >= clip->y && y < clip->y + clip->height) {
            const int columns = std::min(right, clip->x + clip->width - 1) - std::max(left, clip->x) + 1;
            if (columns > 0) {
                auto* pixels = bitmap->pixels + y * bitmap->width + left;
                graph_bmpcopyxlate(pixels, pixels, 0, 0, columns, 1, colors);
            }
        }
        const double next = static_cast<double>(edge) + step;
        edge = static_cast<float>(next);
        if (width < 0) left = static_cast<int>(next);
        else right = static_cast<int>(next);
    }
}

void Graph_BmpRemapClock(TILE_BITMAP*, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID*,
                                    int x, int y, int width, int height, int percent, const std::uint8_t* colors) {
    if (percent < 0) assert_bitmap(0x537, original_data::str_005F4A88, original_data::str_005F4A78);
    if (percent > 100) assert_bitmap(0x538, original_data::str_005F4AC0, original_data::str_005F4AAC);
    const int left_width = width / 2;
    const int top_height = height / 2;
    const int right_width = width - left_width;
    const int bottom_height = height - top_height;
    const int mid_x = x + left_width;
    const int mid_y = y + top_height;
    const auto box = [&](int bx, int by, int w, int h) {
        Graph_BmpRemap(Backbuf_GetBackbuffer(), clip, nullptr, bx, by, w, h, colors);
    };
    const auto triangle = [&](int bx, int by, int w, int h) {
        Graph_BmpRemapTriangle(Backbuf_GetBackbuffer(), clip, nullptr, bx, by, w, h, colors);
    };
    const auto sector = [](int fraction, int extent) { return (fraction * extent + 6) / 12; };
    if (!percent) {
        box(x, y, width, height);
    } else if (percent <= 12) {
        box(x, y, left_width, height);
        box(mid_x, mid_y, right_width, bottom_height);
        const int part = sector(percent, right_width);
        if (right_width > part) box(mid_x + part, y, right_width - part, top_height);
        if (part > 0) triangle(mid_x + part - 1, mid_y, -part, -top_height);
    } else if (percent <= 24) {
        box(x, y, left_width, height);
        box(mid_x, mid_y, right_width, bottom_height);
        const int part = sector(percent - 13, top_height);
        if (part < top_height) triangle(x + width - 1, mid_y, -right_width, part - top_height);
    } else if (percent == 25) {
        box(x, y, left_width, height);
        box(mid_x, mid_y, right_width, bottom_height);
    } else if (percent <= 37) {
        box(x, y, left_width, height);
        const int part = sector(percent - 26, bottom_height);
        if (bottom_height > part) box(mid_x, mid_y + part, right_width, bottom_height - part);
        if (part > 0) triangle(mid_x, mid_y + part - 1, right_width, -part);
    } else if (percent <= 49) {
        box(x, y, left_width, height);
        const int part = sector(50 - percent, right_width);
        if (part > 0) triangle(mid_x, y + height - 1, part, -bottom_height);
    } else if (percent == 50) {
        box(x, y, left_width, height);
    } else if (percent <= 62) {
        box(x, y, left_width, top_height);
        const int part = sector(63 - percent, left_width);
        if (part > 0) box(x, mid_y, part, bottom_height);
        if (left_width > part) triangle(x + part, mid_y, left_width - part, bottom_height);
    } else if (percent <= 74) {
        box(x, y, left_width, top_height);
        const int part = sector(75 - percent, bottom_height);
        if (part > 0) triangle(x, mid_y, left_width, part);
    } else if (percent == 75) {
        box(x, y, left_width, top_height);
    } else if (percent <= 87) {
        const int part = sector(percent - 76, top_height);
        if (bottom_height > part) box(x, y, left_width, bottom_height - part);
        if (part > 0) triangle(mid_x - 1, mid_y - part, -left_width, part);
    } else if (percent <= 99) {
        const int part = sector(100 - percent, left_width);
        if (part > 0) triangle(mid_x - 1, y, -part, top_height);
    }
}

void FracAdd(std::uint32_t* integer, std::uint32_t* fraction,
                         std::uint32_t add_integer, std::uint32_t add_fraction) {
    const auto sum = static_cast<std::uint64_t>(*fraction) + add_fraction;
    *fraction = static_cast<std::uint32_t>(sum);
    *integer += add_integer + static_cast<std::uint32_t>(sum >> 32U);
}

void FracDiv(std::uint32_t* integer, std::uint32_t* fraction, int numerator, std::uint32_t denominator) {
    const auto quotient = divide_fixed(numerator, denominator);
    *integer = quotient >> 16;
    *fraction = quotient << 16;
}

void Graph_BmpScaledCopy(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID*,
                                    int x, int y, int width, int height, const TILE_BITMAP* source,
                                    int sx, int sy, int source_width, int source_height) {
    const auto x_step = divide_fixed(source_width, width);
    const auto y_step = divide_fixed(source_height, height);
    if (!dest) assert_bitmap(0x707, original_data::str_005F4F04, original_data::str_005F4EFC);
    if (!dest->pixels) assert_bitmap(0x708, original_data::str_005F4F38, original_data::str_005F4F28);
    if (x < 0) assert_bitmap(0x709, original_data::str_005F4F68, original_data::str_005F4F5C);
    if (y < 0) assert_bitmap(0x70A, original_data::str_005F4F98, original_data::str_005F4F8C);
    if (width <= 0) assert_bitmap(0x70B, original_data::str_005F4FCC, original_data::str_005F4FBC);
    if (height <= 0) assert_bitmap(0x70C, original_data::str_005F5000, original_data::str_005F4FF0);
    if (x + width > dest->width) assert_bitmap(0x70D, original_data::str_005F504C, original_data::str_005F5024);
    if (y + height > dest->height) assert_bitmap(0x70E, original_data::str_005F5098, original_data::str_005F5070);
    if (!source) assert_bitmap(0x710, original_data::str_005F50C4, original_data::str_005F50BC);
    if (!source->pixels) assert_bitmap(0x711, original_data::str_005F50F8, original_data::str_005F50E8);
    if (sx < 0) assert_bitmap(0x712, original_data::str_005F5128, original_data::str_005F511C);
    if (sy < 0) assert_bitmap(0x713, original_data::str_005F5158, original_data::str_005F514C);
    if (source_width <= 0) assert_bitmap(0x714, original_data::str_005F518C, original_data::str_005F517C);
    if (source_height <= 0) assert_bitmap(0x715, original_data::str_005F51C0, original_data::str_005F51B0);
    if (sx + source_width > source->width) assert_bitmap(0x716, original_data::str_005F520C, original_data::str_005F51E4);
    if (sy + source_height > source->height) assert_bitmap(0x717, original_data::str_005F5258, original_data::str_005F5230);
    if (clip) assert_bitmap(0x718, original_data::str_005F528C, original_data::str_005F527C);
    auto* out = dest->pixels + y * dest->width + x;
    const auto* base = source->pixels + sy * source->width + sx;
    auto* in = base;
    std::uint64_t v = 0;
    for (int row = 0; row < height; ++row, out += dest->width) {
        std::uint64_t u = 0;
        for (int col = 0; col < width; ++col, u += x_step) out[col] = in[u >> 16];
        // The next source row is computed from the accumulator before it advances.
        in = base + (v >> 16) * source->width;
        v += y_step;
    }
}

void Graph_BmpRleSpriteRender(TILE_BITMAP* dest, const GRAPH_CLIP_RECT* clip, GRAPH_DIRTY_GRID* dirty,
                                         int x, int y, const std::uint8_t* source, int width, int height,
                                         const std::uint8_t* colors, int encoding, int effect) {
    if (effect == 7) return;
    if (!dest) assert_bitmap(0x83B, original_data::str_005F578C, original_data::str_005F5784);
    if (!dest->pixels) assert_bitmap(0x83C, original_data::str_005F57C0, original_data::str_005F57B0);
    if (!source) assert_bitmap(0x83D, original_data::str_005F57F0, original_data::str_005F57E4);
    if (!colors || (reinterpret_cast<std::uintptr_t>(colors) & 255U)) assert_bitmap(0x83E, original_data::str_005F5848, original_data::str_005F5814);
    if (width <= 0) assert_bitmap(0x841, original_data::str_005F5878, original_data::str_005F586C);
    if (height <= 0) assert_bitmap(0x842, original_data::str_005F58A8, original_data::str_005F589C);
    const int left = clip ? std::max(clip->x, 0) : 0;
    const int top = clip ? std::max(clip->y, 0) : 0;
    const int right = std::min(x + width, clip ? std::min(dest->width, clip->x + clip->width) : dest->width);
    const int bottom = std::min(y + height, clip ? std::min(dest->height, clip->y + clip->height) : dest->height);
    const int draw_x = std::max(x, left);
    const int draw_y = std::max(y, top);
    if (right <= draw_x || bottom <= draw_y) return;
    const int columns = right - draw_x;
    const int rows = bottom - draw_y;
    auto* pixels = dest->pixels + draw_y * dest->width + draw_x;
    const auto draw = [&](auto* function, auto... extra) {
        function(pixels, dest->width, source, width, draw_x - x, draw_y - y, columns, rows, colors, extra...);
    };
    if (encoding == 0) {
        switch (effect) {
        case 0: draw(graph_bmprlesprite); break;
        case 1: draw(graph_bmprlespritefullremap); break;
        case 2: draw(graph_bmprlespriteshadow); break;
        case 3:
        case 4:
        case 5:
        case 6: {
            const auto* blend = effect < 5 ? terrain_blend_low : terrain_blend_high;
            draw((effect & 1) ? graph_bmprlespritetranslucenthi : graph_bmprlespritetranslucentlo, blend);
            break;
        }
        case 8: draw(graph_bmprlespriteremapstipple, rgb555_palette_indices[0x3DEF], y); break;
        }
    } else if (encoding == 1 && effect == 2) draw(graph_bmpshdspriteshadow);
    else if (encoding == 2 && effect == 9) draw(graph_bmplgtsprite);
    mark_dirty(dirty, draw_x, draw_y, columns, rows);
}

int Graph_BmpCreate(TILE_BITMAP* bitmap, int width, int height, std::uint8_t* pixels) {
    if (!bitmap) assert_bitmap(0x9C3, original_data::str_005F5BBC, original_data::str_005F5BB4);
    bitmap->width = width;
    bitmap->height = height;
    bitmap->flags = pixels != nullptr;
    bitmap->pixels = pixels ? pixels : static_cast<std::uint8_t*>(
        dk_malloc(static_cast<unsigned>(width) * static_cast<unsigned>(height)));
    return bitmap->pixels != nullptr;
}

void Graph_BmpDispose(TILE_BITMAP* bitmap) {
    if (!bitmap) assert_bitmap(0x9D6, original_data::str_005F5BE8, original_data::str_005F5BE0);
    if (bitmap->pixels && !bitmap->flags) {
        dk_free(reinterpret_cast<void**>(&bitmap->pixels));
        bitmap->pixels = nullptr;
    }
}

int Graph_DirtyGridCreate(GRAPH_DIRTY_GRID* grid, int width, int height, std::uint8_t* cells) {
    if (width <= 0 || height <= 0) {
        assert_bitmap(__LINE__, __FILE__, "width > 0 && height > 0");
        return 0;
    }
    grid->columns = (width - 1) / 16 + 1;
    grid->rows = (height - 1) / 16 + 1;
    const auto count = static_cast<std::size_t>(grid->columns) * grid->rows;
    grid->borrowed = cells != nullptr;
    grid->cells = cells ? cells : static_cast<std::uint8_t*>(dk_malloc(count));
    if (grid->cells) std::memset(grid->cells, 2, count);
    return grid->cells != nullptr;
}

void Graph_DirtyGridDispose(GRAPH_DIRTY_GRID* grid) {
    if (!grid) assert_bitmap(0xA04, original_data::str_005F5CB4, original_data::str_005F5CAC);
    if (grid->cells && !grid->borrowed) {
        dk_free(reinterpret_cast<void**>(&grid->cells));
        grid->cells = nullptr;
    }
}

bool Graph_DirtyGridResize(GRAPH_DIRTY_GRID* grid, int width, int height) {
    Graph_DirtyGridDispose(grid);
    return Graph_DirtyGridCreate(grid, width, height, nullptr) != 0;
}

void Graph_DirtyGridFill(GRAPH_DIRTY_GRID* grid, int x, int y, int width, int height, int value) {
    if (!grid) assert_bitmap(0xA13, original_data::str_005F5CE0, original_data::str_005F5CD8);
    if (!grid->cells) assert_bitmap(0xA14, original_data::str_005F5D10, original_data::str_005F5D04);
    if (width <= 0 || height <= 0 || grid->columns <= 0 || grid->rows <= 0) return;

    const auto last_x = static_cast<std::int64_t>(x) + width - 1;
    const auto last_y = static_cast<std::int64_t>(y) + height - 1;
    const int left = (std::max)(0, x) / 16;
    const int top = (std::max)(0, y) / 16;
    if (last_x < 0 || last_y < 0 || left >= grid->columns || top >= grid->rows) return;

    const auto right = (std::min<std::int64_t>)(last_x / 16, grid->columns - 1);
    const auto bottom = (std::min<std::int64_t>)(last_y / 16, grid->rows - 1);
    const auto columns = static_cast<std::size_t>(right - left + 1);
    for (int row = top; row <= bottom; ++row) {
        const auto offset = static_cast<std::size_t>(row) * grid->columns + left;
        std::memset(grid->cells + offset, value, columns);
    }
}

int Graph_LoadPCXSize(const char* path, int* width, int* height) {
    *width = 0;
    *height = 0;
    if (!open_pcx(path)) return 0;
    *width = pcx_extent(8) + 1;
    *height = pcx_extent(10) + 1;
    std::fclose(static_cast<std::FILE*>(pcx_file()));
    return 1;
}

int Graph_LoadPCXPalette(const char* path, std::uint8_t* palette) {
    if (!open_pcx(path)) return 0;
    std::fseek(static_cast<std::FILE*>(pcx_file()), -768, 2);
    for (int i = 0; i < 256; ++i) {
        Rgb color;
        pcx_read_count() = std::fread(color, sizeof(color), 1, static_cast<std::FILE*>(pcx_file()));
        if (pcx_read_count() != 1) {
            std::fclose(static_cast<std::FILE*>(pcx_file()));
            return 0;
        }
        for (auto component : color) *palette++ = static_cast<std::uint8_t>(component >> 2);
    }
    std::fclose(static_cast<std::FILE*>(pcx_file()));
    return 1;
}

int Graph_LoadPCXBitmap(const char* path, TILE_BITMAP* bitmap) {
    if (!bitmap) assert_bitmap(0xAC3, original_data::str_005F5E70, original_data::str_005F5E68);
    if (!bitmap->pixels) assert_bitmap(0xAC4, original_data::str_005F5EA4, original_data::str_005F5E94);
    if (!open_pcx(path)) return 0;
    const int xmax = pcx_extent(8);
    const int ymax = pcx_extent(10);
    if (bitmap->width < xmax) assert_bitmap(0xACB, original_data::str_005F5EEC, original_data::str_005F5EC8);
    if (bitmap->height < ymax) assert_bitmap(0xACC, original_data::str_005F5F34, original_data::str_005F5F10);
    std::fseek(static_cast<std::FILE*>(pcx_file()), 0, 2);
    const auto length = static_cast<unsigned>(std::ftell(static_cast<std::FILE*>(pcx_file())));
    void* buffer = dk_malloc(length);
    if (!buffer) return 0;
    std::fseek(static_cast<std::FILE*>(pcx_file()), 0, 0);
    std::fread(buffer, 1, length, static_cast<std::FILE*>(pcx_file()));
    auto* source = static_cast<const std::uint8_t*>(buffer) + 128;
    auto* dest = bitmap->pixels;
    for (int remaining = (xmax + 1) * (ymax + 1); remaining > 0;) {
        const auto code = *source++;
        const int count = code < 0xC0 ? 1 : code & 0x3F;
        const auto color = code < 0xC0 ? code : *source++;
        std::memset(dest, color, count);
        dest += count;
        remaining -= count;
    }
    dk_free(&buffer);
    std::fclose(static_cast<std::FILE*>(pcx_file()));
    return 1;
}

void* Graph_SavePCX_Header(const char* path, const TILE_BITMAP* bitmap) {
    std::memset(pcx_header(), 0, 128);
    const std::uint8_t signature[]{0x0A, 5, 1, 8};
    std::memcpy(pcx_header(), signature, sizeof(signature));
    set_pcx_word(8, static_cast<std::uint16_t>(bitmap->width - 1));
    set_pcx_word(10, static_cast<std::uint16_t>(bitmap->height - 1));
    pcx_header()[65] = 1;
    set_pcx_word(66, static_cast<std::uint16_t>(bitmap->width));
    set_pcx_word(68, 1);
    const auto* mode = original_data::str_005F5F58;
    auto* file = std::fopen(path, mode);
    if (file) std::fwrite(pcx_header(), 128, 1, static_cast<std::FILE*>(file));
    return file;
}

int Graph_SavePCX_Bitmap(void* file, const TILE_BITMAP* bitmap) {
    const auto* pixel = bitmap->pixels;
    const std::uint8_t escape = 0xC1;
    for (int y = 0; y < bitmap->height; ++y) {
        for (int x = 0; x < bitmap->width; ++x, ++pixel) {
            const auto color = *pixel;
            if (color >= 0xC0) std::fwrite(&escape, 1, 1, static_cast<std::FILE*>(file));
            std::fwrite(&color, 1, 1, static_cast<std::FILE*>(file));
        }
    }
    return 1;
}

int Graph_SavePCX_Palette(void* file, const std::uint8_t* palette) {
    const std::uint8_t marker = 0x0C;
    std::fwrite(&marker, 1, 1, static_cast<std::FILE*>(file));
    for (int i = 0; i < 256; ++i) {
        Rgb color;
        for (auto& component : color) component = static_cast<std::uint8_t>(*palette++ << 2);
        if (std::fwrite(color, sizeof(color), 1, static_cast<std::FILE*>(file)) != 1) {
            std::fclose(static_cast<std::FILE*>(file));
            return 0;
        }
    }
    std::fclose(static_cast<std::FILE*>(file));
    return 1;
}

int Graph_SavePCX(const char* path, const TILE_BITMAP* bitmap, const std::uint8_t* palette) {
    if (!bitmap) assert_bitmap(0xB8E, original_data::str_005F5F64, original_data::str_005F5F5C);
    if (!bitmap->pixels) assert_bitmap(0xB8F, original_data::str_005F5F98, original_data::str_005F5F88);
    if (!palette) assert_bitmap(0xB92, original_data::str_005F5FC4, original_data::str_005F5FBC);
    if (!path) assert_bitmap(0xB93, original_data::str_005F5FF4, original_data::str_005F5FE8);
    if (!*path) assert_bitmap(0xB94, original_data::str_005F6024, original_data::str_005F6018);
    auto* file = Graph_SavePCX_Header(path, bitmap);
    if (!file) return 0;
    Graph_SavePCX_Bitmap(file, bitmap);
    return Graph_SavePCX_Palette(file, palette);
}

void Graph_ScreenClear() {
    Video_ClearPrimary();
    Video_ClearBack();
    Video_ClearOffScreen();
}

int Graph_ScreenPCXSave(const char*) { return 0; }

void Graph_ScreenClose() {}

int Graph_ScreenOpen() {
    return 1;
}

} // namespace dk
