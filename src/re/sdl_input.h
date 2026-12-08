#pragma once

#include <SDL3/SDL.h>

namespace dk {

// Coordinates for pointer events are projected by the owner of the SDL window.
void Input_HandleSdlEvent(const SDL_Event& event, int x = 0, int y = 0);

#ifdef DARKREIGN_PORTMASTER
void Input_SetTextFocus(bool focused);
bool Input_TextFocused();
void Input_QueueSdlEditEvent(const SDL_Event& event);
#endif

} // namespace dk
