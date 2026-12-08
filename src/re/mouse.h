#pragma once

#include "dk_structs.h"

#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk {

int MouseQ_IsEmpty(const MOUSE_QUEUE* queue);
int MouseQ_IsFull(const MOUSE_QUEUE* queue);
void MouseQ_Init(MOUSE_QUEUE* queue);
int MouseQ_Put(MOUSE_QUEUE* queue, const DK_MOUSE_EVENT* event);
int MouseQ_Get(MOUSE_QUEUE* queue, DK_MOUSE_EVENT* event);
int MouseQ_Peek(const MOUSE_QUEUE* queue, DK_MOUSE_EVENT* event);
void MouseQ_Flush(MOUSE_QUEUE* queue);
void Mouse_Init();
void Mouse_Done();
int Mouse_Installed();
void Mouse_SetDoubleClick(int enabled);
void Mouse_SetBounds(int left, int top, int right, int bottom);
void Mouse_GetBounds(int* left, int* top, int* right, int* bottom);
void Mouse_SetPosition(int x, int y);
void Mouse_ConvertWinPos(int* x, int* y);
void Mouse_Current(int* x, int* y, unsigned* buttons);
void Mouse_LButtonEvent(unsigned offset, unsigned data, unsigned time, unsigned sequence);
void Mouse_RButtonEvent(unsigned offset, unsigned data, unsigned time, unsigned sequence);
void Mouse_UpdateEvents();
void Mouse_HandleMotion(int dx, int dy);
void Mouse_HandleButton(bool left, bool down, unsigned time, int x, int y);
// Advanced (StarCraft scheme): the middle button as a right-button event marked
// with adv::kMiddleButtonModifier, which the game view uses to scroll.
void Mouse_HandleMiddleButton(bool down, unsigned time, int x, int y);
int Mouse_GetBufferedEvent(DK_MOUSE_EVENT* event);
int Mouse_PeekBufferedEvent(DK_MOUSE_EVENT* event);
void Mouse_FlushBuffer();
void Mouse_ResetButtons();
void Mouse_SetCursor(std::uint8_t* pixels, int width, int hotspot_x, int hotspot_y);
void Mouse_Cursor(TILE_BITMAP** bitmap, int* x, int* y);
void Mouse_DragOn();
void Mouse_DragOff();
void Mouse_Show();
void Mouse_Hide();
int Mouse_Vis(int show);
int Mouse_Shown();
HRESULT Mouse_Acquire();
HRESULT Mouse_Unacquire();
HANDLE* Mouse_EventHandle();

} // namespace dk
