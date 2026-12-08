#pragma once

// Dark Reign Advanced Renewal: F1 help screen and the order tab's long tips.

namespace dk::adv {

bool Help_IsOpen();
void Help_SetOpen(bool open);
// Draws the help screen over the whole frame when it is open.
void Help_Draw();
// Long explanation for an order tab button (zones 0x2F..0x38) drawn beside
// the button whose screen rectangle is given; nothing for other zones.
void Help_DrawOrderTip(int zone, int left, int top, int right, int bottom);
// Two-letter code of the help language ("en", "de", "fr", "es", "it", "pt", "ko").
void Help_SetLanguage(const char* code);

} // namespace dk::adv
