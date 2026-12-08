#pragma once

// Dark Reign Advanced Renewal: mouse scheme. [Controls] Scheme in
// dkreign_Advanced.ini: 1 (default) StarCraft style - left button selects,
// right button gives the order when pressed, middle-button drag scrolls the
// view, Ctrl+Tab releases a captured mouse. 0 = the stock scheme.

#include "adv_settings.h"

#include <atomic>

namespace dk::adv {

inline bool StarCraftControls() {
    static const bool enabled = GetInt("Controls", "Scheme", 1, 0, 1) == 1;
    return enabled;
}

// Set in a mouse event's modifiers when the game's right button event came
// from the middle button (StarCraft scheme: middle-button drag scrolls).
inline constexpr unsigned kMiddleButtonModifier = 0x80;

// Mouse wheel notches (positive = away from the user) waiting for the game
// loop; the build list consumes them while the pointer is over it.
inline std::atomic<int> g_wheel_steps{0};

} // namespace dk::adv
