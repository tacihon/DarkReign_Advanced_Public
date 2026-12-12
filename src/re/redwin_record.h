#pragma once

#include "dk_platform.h"

namespace dk {

struct REDWIN_WINDOW;
using RedwinWord = std::uint32_t;
using RedwinProc = int (__fastcall*)(REDWIN_WINDOW*, unsigned, RedwinWord, RedwinWord, RedwinWord, RedwinWord);
using RedwinDirectoryFilter = int (__fastcall*)(const char*);

#if defined(DARKREIGN_RUNTIME_DATA)
class RedwinProcSlot {
public:
    RedwinProcSlot() = default;
    RedwinProcSlot(RedwinProc callback) { *this = callback; }
    RedwinProcSlot& operator=(RedwinProc);
    operator RedwinProc() const;
private:
    std::byte value_[4]{};
};
DK_ASSERT_SIZE(RedwinProcSlot, 4);
static_assert(std::is_trivially_copyable_v<RedwinProcSlot>);
#else
using RedwinProcSlot = RedwinProc;
#endif

#pragma pack(push, 1)
struct REDWIN_WINDOW {
    StoredData<REDWIN_WINDOW> next;
    StoredData<REDWIN_WINDOW> parent;
    StoredData<REDWIN_WINDOW> children;
    std::uint32_t type, id, flags, state;
    StoredData<void> owned;
    StoredData<const void> picture;
    std::int16_t normal_x, normal_y, active_x, active_y, pressed_x, pressed_y;
    StoredData<REDWIN_WINDOW> scroll_up;
    std::uint32_t scroll_up_held;
    StoredData<REDWIN_WINDOW> scroll_down;
    std::uint32_t scroll_down_held;
    int x, y, width, height, draw_x, draw_y, draw_width, draw_height;
    std::uint32_t data;
    RedwinProcSlot proc;
};
#pragma pack(pop)
DK_ASSERT_SIZE(REDWIN_WINDOW, 0x68);
DK_ASSERT_OFFSET(REDWIN_WINDOW, next, 0x00);
DK_ASSERT_OFFSET(REDWIN_WINDOW, parent, 0x04);
DK_ASSERT_OFFSET(REDWIN_WINDOW, children, 0x08);
DK_ASSERT_OFFSET(REDWIN_WINDOW, type, 0x0C);
DK_ASSERT_OFFSET(REDWIN_WINDOW, flags, 0x14);
DK_ASSERT_OFFSET(REDWIN_WINDOW, owned, 0x1C);
DK_ASSERT_OFFSET(REDWIN_WINDOW, picture, 0x20);
DK_ASSERT_OFFSET(REDWIN_WINDOW, normal_x, 0x24);
DK_ASSERT_OFFSET(REDWIN_WINDOW, active_x, 0x28);
DK_ASSERT_OFFSET(REDWIN_WINDOW, pressed_x, 0x2C);
DK_ASSERT_OFFSET(REDWIN_WINDOW, scroll_up, 0x30);
DK_ASSERT_OFFSET(REDWIN_WINDOW, scroll_down_held, 0x3C);
DK_ASSERT_OFFSET(REDWIN_WINDOW, x, 0x40);
DK_ASSERT_OFFSET(REDWIN_WINDOW, y, 0x44);
DK_ASSERT_OFFSET(REDWIN_WINDOW, width, 0x48);
DK_ASSERT_OFFSET(REDWIN_WINDOW, height, 0x4C);
DK_ASSERT_OFFSET(REDWIN_WINDOW, draw_x, 0x50);
DK_ASSERT_OFFSET(REDWIN_WINDOW, data, 0x60);
DK_ASSERT_OFFSET(REDWIN_WINDOW, proc, 0x64);

} // namespace dk
