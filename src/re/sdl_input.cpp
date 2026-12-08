#include "sdl_input.h"
#include "adv_controls.h"

#include "key.h"
#include "mouse.h"
#ifdef DARKREIGN_PORTMASTER
#include "dk_globals.h"
#include "handheld_input.h"
#endif

#include <array>

namespace dk {
namespace {

#ifdef DARKREIGN_PORTMASTER
bool text_focused{};

void QueueEditKey(std::uint32_t scan, std::uint8_t key, std::uint8_t modifiers = 0) {
    const DK_KEY_EVENT event{scan, key, modifiers};
    KeyboardQ_Put(&keyboard_queue(), &event);
}
#endif

// USB positions mapped to the game's PC scan codes, including extended keys.
// Glyphs remain in Key_SetupXlate so localized game tables still take priority.
constexpr std::array scan_codes = [] {
    std::array<std::uint8_t, SDL_SCANCODE_COUNT> codes{};
    constexpr SDL_Scancode standard[]{
        SDL_SCANCODE_ESCAPE,
        SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
        SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0,
        SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB,
        SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T,
        SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P,
        SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_RETURN, SDL_SCANCODE_LCTRL,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
        SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_SEMICOLON,
        SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_BACKSLASH,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B,
        SDL_SCANCODE_N, SDL_SCANCODE_M, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH,
        SDL_SCANCODE_RSHIFT, SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE,
        SDL_SCANCODE_CAPSLOCK,
        SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5,
        SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9, SDL_SCANCODE_F10,
        SDL_SCANCODE_NUMLOCKCLEAR, SDL_SCANCODE_SCROLLLOCK,
        SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_MINUS,
        SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_PLUS,
        SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3, SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD,
    };
    for (std::size_t i = 0; i < std::size(standard); ++i)
        codes[standard[i]] = static_cast<std::uint8_t>(i + 1);
    codes[SDL_SCANCODE_NONUSBACKSLASH] = 0x56;
    codes[SDL_SCANCODE_F11] = 0x57;
    codes[SDL_SCANCODE_F12] = 0x58;
    codes[SDL_SCANCODE_KP_ENTER] = 0x9C;
    codes[SDL_SCANCODE_RCTRL] = 0x9D;
    codes[SDL_SCANCODE_KP_DIVIDE] = 0xB5;
    codes[SDL_SCANCODE_PRINTSCREEN] = 0xB7;
    codes[SDL_SCANCODE_RALT] = 0xB8;
    codes[SDL_SCANCODE_PAUSE] = 0xC5;
    codes[SDL_SCANCODE_HOME] = 0xC7;
    codes[SDL_SCANCODE_UP] = 0xC8;
    codes[SDL_SCANCODE_PAGEUP] = 0xC9;
    codes[SDL_SCANCODE_LEFT] = 0xCB;
    codes[SDL_SCANCODE_RIGHT] = 0xCD;
    codes[SDL_SCANCODE_END] = 0xCF;
    codes[SDL_SCANCODE_DOWN] = 0xD0;
    codes[SDL_SCANCODE_PAGEDOWN] = 0xD1;
    codes[SDL_SCANCODE_INSERT] = 0xD2;
    codes[SDL_SCANCODE_DELETE] = 0xD3;
    codes[SDL_SCANCODE_LGUI] = 0xDB;
    codes[SDL_SCANCODE_RGUI] = 0xDC;
    codes[SDL_SCANCODE_APPLICATION] = 0xDD;
    return codes;
}();

} // namespace

#ifdef DARKREIGN_PORTMASTER
bool Input_TextFocused() { return text_focused; }

void Input_SetTextFocus(bool focused) {
    if (text_focused == focused) return;
    text_focused = focused;
    Key_FlushBuffer();
    if (auto* window = SDL_GetKeyboardFocus()) {
        if (focused) SDL_StartTextInput(window);
        else SDL_StopTextInput(window);
    }
}

void Input_QueueSdlEditEvent(const SDL_Event& event) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
        for (const auto* byte = reinterpret_cast<const unsigned char*>(event.text.text); *byte; ++byte) {
            if (*byte >= 0x20 && *byte <= 0x7E) QueueEditKey(0, *byte);
        }
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        const auto modifiers = static_cast<std::uint8_t>((event.key.mod & SDL_KMOD_CTRL) ? 4 : 0);
        switch (event.key.key) {
            case SDLK_BACKSPACE: QueueEditKey(0xE, 8, modifiers); break;
            case SDLK_RETURN: case SDLK_KP_ENTER: QueueEditKey(0x1C, 13); break;
            case SDLK_ESCAPE: QueueEditKey(1, 27); break;
            case SDLK_DELETE: QueueEditKey(0xD3, 0, modifiers); break;
            case SDLK_LEFT: QueueEditKey(0xCB, 0, modifiers); break;
            case SDLK_RIGHT: QueueEditKey(0xCD, 0, modifiers); break;
            case SDLK_HOME: QueueEditKey(0xC7, 0); break;
            case SDLK_END: QueueEditKey(0xCF, 0); break;
            default: break; // Printable characters arrive only through SDL_EVENT_TEXT_INPUT.
        }
    }
}
#endif

void Input_HandleSdlEvent(const SDL_Event& event, int x, int y) {
    switch (event.type) {
#ifdef DARKREIGN_PORTMASTER
        case SDL_EVENT_TEXT_INPUT:
            if (Input_TextFocused()) Input_QueueSdlEditEvent(event);
            break;
#endif
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const auto code = static_cast<unsigned>(event.key.scancode);
#ifdef DARKREIGN_PORTMASTER
            if (Input_TextFocused() && event.type == SDL_EVENT_KEY_DOWN) {
                Input_QueueSdlEditEvent(event);
                break;
            }
#endif
            if (!event.key.repeat && code < scan_codes.size() && scan_codes[code])
                Key_HandleScan(scan_codes[code], event.type == SDL_EVENT_KEY_DOWN);
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.which != SDL_TOUCH_MOUSEID) {
                // SDL3 reports relative motion as floats; carry the fraction so
                // high-DPI or scaled devices do not lose sub-pixel movement.
                static float carry_x{}, carry_y{};
                carry_x += event.motion.xrel;
                carry_y += event.motion.yrel;
                const auto dx = static_cast<int>(carry_x);
                const auto dy = static_cast<int>(carry_y);
                carry_x -= static_cast<float>(dx);
                carry_y -= static_cast<float>(dy);
#ifdef DARKREIGN_PORTMASTER
                if (dx || dy) Handheld_PointerTakeover();
#endif
                Mouse_HandleMotion(dx, dy);
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
            // Advanced: wheel notches scroll the build list (consumed in the game loop).
            int steps = event.wheel.integer_y;
            if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) steps = -steps;
            if (steps) adv::g_wheel_steps += steps;
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.which != SDL_TOUCH_MOUSEID && event.button.button == SDL_BUTTON_MIDDLE &&
                adv::StarCraftControls())
                Mouse_HandleMiddleButton(event.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
                                         static_cast<Uint32>(SDL_NS_TO_MS(event.button.timestamp)), x, y);
            else if (event.button.which != SDL_TOUCH_MOUSEID &&
                (event.button.button == SDL_BUTTON_LEFT || event.button.button == SDL_BUTTON_RIGHT))
                Mouse_HandleButton(event.button.button == SDL_BUTTON_LEFT, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
                                   static_cast<Uint32>(SDL_NS_TO_MS(event.button.timestamp)), x, y);
            break;
    }
}

} // namespace dk
