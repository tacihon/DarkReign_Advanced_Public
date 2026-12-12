#pragma once

#include "dk_platform.h"

#include <cstdint>

struct tagRECT;
struct HWND__;
struct HINSTANCE__;
struct tagPOINT;
struct tagPALETTEENTRY;
#ifdef DARKREIGN_PORTMASTER
union SDL_Event;
#endif

namespace dk {

using VideoDirectDraw = void (*)(void* pixels, int pitch, int height, void* context);
using VideoLiveResizeCallback = void (*)(int width, int height);

// SDL3 window & event lifecycle helpers (used by Tactics_WinMain / Tactics_ProcessWinMessages).
HWND__* Video_CreateWindow(HINSTANCE__* instance, const char* class_name, const char* title, int show);
void Video_DestroyWindow();
bool Video_HasSDLWindow() noexcept;
std::uint32_t Video_MainThreadId() noexcept;
bool Video_WindowHasFocus() noexcept;
bool Video_StartupPresentFailed();
bool Video_MouseReleased() noexcept;
void Video_SetRelativeMouse(bool enabled);
bool Video_GetMouseCursor(tagPOINT* point);
void Video_SetMouseCursor(int x, int y);
bool Video_ReleaseMouse();
bool Video_UsesFullscreenMovieMode() noexcept;
void Video_ToggleFullscreen();
void Video_ServicePendingPresent();

// Pumps SDL3 events on the main thread. Returns false when quit was requested.
// Calls on_focus_change(focused) whenever focus is gained/lost or window is minimized/restored.
bool Video_PumpEvents(bool wait_for_focus, void (*on_focus_change)(bool focused));
// Advanced: the game window's native handle (HWND on Windows), or nullptr.
void* Video_NativeWindow();
#ifdef DARKREIGN_PORTMASTER
void Video_SetControllerEventCallback(void (*callback)(const SDL_Event&));
#endif

// Mode changes and framebuffer allocation run on the video thread.
void Video_SetDynamicGameplayMode(bool enabled);
void Video_SetLiveResizeCallback(VideoLiveResizeCallback callback);
bool Video_DynamicGameplayMode() noexcept;
bool Video_ResizeFrame(int width, int height);
bool Video_PollGameplayResize(int* out_width, int* out_height);

// 32-bit GPU translucent overlay primitives (desktop OpenGL 4.5 only; no-op on PortMaster).
void Video_ClearOverlays();
void Video_AddOverlayRing(float cx, float cy, float radius, float thickness,
                          float r, float g, float b, float a,
                          int clip_x, int clip_y, int clip_w, int clip_h);
void Video_AddOverlayBox(float x, float y, float w, float h,
                         float stroke_r, float stroke_g, float stroke_b, float stroke_a,
                         float fill_r, float fill_g, float fill_b, float fill_a,
                         int clip_x, int clip_y, int clip_w, int clip_h);
void Video_AddOverlayLine(float x0, float y0, float x1, float y1, float thickness,
                          float r, float g, float b, float a,
                          int clip_x, int clip_y, int clip_w, int clip_h);
void Video_SetFogOverlay(const std::uint8_t* corners, int grid_w, int grid_h,
                         float origin_x, float origin_y,
                         int clip_x, int clip_y, int clip_w, int clip_h);
void Video_ClearFogOverlay();
bool Video_LoadShellBackdrop(const char* filename);
void Video_ClearShellBackdrop();
bool Video_HasShellBackdrop() noexcept;
bool Video_PresentMovieFrame(const std::uint8_t* bgra, int width, int height);
void Video_ReleaseMovieFrame();
void Video_SetSubpixelScroll(float offset_x, float offset_y,
                             int clip_x, int clip_y, int clip_w, int clip_h);
void Video_ClearSubpixelScroll();

// Pure pixel/palette conversion helpers (exposed for deterministic headless unit tests).
std::uint32_t Video_PackPaletteEntry(std::uint8_t r, std::uint8_t g, std::uint8_t b, int brightness_level) noexcept;
void Video_ConvertIndexedToArgb(std::uint32_t* dst, const std::uint8_t* src,
                                int width, int height, int src_pitch,
                                const std::uint32_t* palette_argb) noexcept;
void Video_ScaleRgb565RectToArgb(std::uint32_t* dst_argb, std::uint16_t* dst_rgb565,
                                 const std::uint8_t* src_bytes, int src_pitch,
                                 int dst_left, int dst_top, int dst_right, int dst_bottom,
                                 int src_left, int src_top, int src_right, int src_bottom,
                                 int frame_width, int frame_height) noexcept;
void Video_ScaleIndexedRectToArgb(std::uint32_t* dst_argb, std::uint8_t* dst_indexed,
                                  const std::uint8_t* src_bytes, int src_pitch,
                                  int dst_left, int dst_top, int dst_right, int dst_bottom,
                                  int src_left, int src_top, int src_right, int src_bottom,
                                  int frame_width, int frame_height,
                                  const std::uint32_t* palette_argb) noexcept;

// Engine Video API (signatures and calling conventions preserved for standalone VA bindings).
int Video_Init(HWND__* window, int width, int height, int depth, int mode);
int Video_Initialize(HWND__* window, int width, int height, int depth, int mode);
void Video_Uninitialize(HWND__* window);
void Video_Close(HWND__* window);
int Video_LockOffScreen();
int Video_UnlockOffScreen();
int Video_BlitOffScreen();
int Video_FlipPages();
int Video_FlipMovieFrame(const tagPALETTEENTRY* colors);
int Video_SetPalette(const void* colors, int first, int count);
void Video_Change_BitDepth(int depth);
void Video_Set_Brightness_Level(int value);
int Video_Get_Brightness_Level();
int Video_Get_Brightness_Adjusted_Palette_Element(int value);
int Video_Error();
int Video_Ok();
int Video_OffScreenXSize();
int Video_OffScreenYSize();
int Video_OffScreenPitch();
std::uint8_t* Video_OffScreenPtr();
int Video_FullScreen();
void Video_WindowRect(tagRECT* rect);
void Video_ClearPrimary();
void Video_ClearBack();
void Video_ClearOffScreen();
void Video_Direct(VideoDirectDraw draw, void* context);
void Video_DirectOffScreen(VideoDirectDraw draw, void* context);
int Video_x2();
int Video_Get_Pixel_Format();

// Legacy VA bindings (dead DirectDraw-internal helpers removed).

} // namespace dk
