#include "mouse.h"
#include "adv_controls.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include "key.h"

#include "dk_globals.h"
#include "video.h"

#include <bit>
#include <cstring>

namespace dk {
namespace {

int installed_storage{};
inline auto& installed() noexcept { return installed_storage; }
unsigned double_click_interval_storage{};
inline auto& double_click_interval() noexcept { return double_click_interval_storage; }
int shown_storage{};
inline auto& shown() noexcept { return shown_storage; }
int left_double_click_storage{};
inline auto& left_double_click() noexcept { return left_double_click_storage; }
int left_moved_storage{};
inline auto& left_moved() noexcept { return left_moved_storage; }
unsigned last_left_press_storage{};
inline auto& last_left_press() noexcept { return last_left_press_storage; }
TILE_BITMAP cursor_storage{};
inline auto& cursor() noexcept { return cursor_storage; }
int cursor_hotspot_x_storage{};
inline auto& cursor_hotspot_x() noexcept { return cursor_hotspot_x_storage; }
int cursor_hotspot_y_storage{};
inline auto& cursor_hotspot_y() noexcept { return cursor_hotspot_y_storage; }
HANDLE event_handle_storage{};
inline auto& event_handle() noexcept { return event_handle_storage; }
int min_x_storage{};
inline auto& min_x() noexcept { return min_x_storage; }
int min_y_storage{};
inline auto& min_y() noexcept { return min_y_storage; }
int max_x_storage{};
inline auto& max_x() noexcept { return max_x_storage; }
int max_y_storage{};
inline auto& max_y() noexcept { return max_y_storage; }
int drag_x_storage{};
inline auto& drag_x() noexcept { return drag_x_storage; }
int drag_y_storage{};
inline auto& drag_y() noexcept { return drag_y_storage; }
unsigned button_state_storage{};
inline auto& button_state() noexcept { return button_state_storage; }
int dragging_storage{};
inline auto& dragging() noexcept { return dragging_storage; }
int fullscreen_x_storage{};
inline auto& fullscreen_x() noexcept { return fullscreen_x_storage; }
int fullscreen_y_storage{};
inline auto& fullscreen_y() noexcept { return fullscreen_y_storage; }
int right_double_click_storage{};
inline auto& right_double_click() noexcept { return right_double_click_storage; }
int right_moved_storage{};
inline auto& right_moved() noexcept { return right_moved_storage; }
unsigned last_right_press_storage{};
inline auto& last_right_press() noexcept { return last_right_press_storage; }
int double_click_enabled_storage{};
inline auto& double_click_enabled() noexcept { return double_click_enabled_storage; }
bool acquired;

constexpr unsigned left_button = 1;
constexpr unsigned right_button = 2;
constexpr unsigned pressed = 0x80;
constexpr int queue_capacity = 64;

int add(int first, int second) {
    return std::bit_cast<int>(static_cast<unsigned>(first) + static_cast<unsigned>(second));
}

int subtract(int first, int second) {
    return std::bit_cast<int>(static_cast<unsigned>(first) - static_cast<unsigned>(second));
}

int advance(int index, int capacity) {
    return subtract(capacity, index) == 1 ? 0 : add(index, 1);
}

void flush(MOUSE_QUEUE& queue) {
    queue.count = 0;
    queue.write = 0;
    queue.read = 0;
}

void init_queue(MOUSE_QUEUE& queue) {
    queue.capacity = queue_capacity;
    flush(queue);
}

void copy_event(DK_MOUSE_EVENT* destination, const DK_MOUSE_EVENT* source) {
    if (destination != source) std::memcpy(destination, source, sizeof(*source));
}

bool put(MOUSE_QUEUE& queue, const DK_MOUSE_EVENT* event) {
    if (queue.count == queue.capacity) return false;
    copy_event(&queue.events[queue.write], event);
    queue.write = advance(queue.write, queue.capacity);
    queue.count = add(queue.count, 1);
    return true;
}

bool peek(const MOUSE_QUEUE& queue, DK_MOUSE_EVENT* event) {
    if (queue.count == 0) return false;
    copy_event(event, &queue.events[queue.read]);
    return true;
}

bool get(MOUSE_QUEUE& queue, DK_MOUSE_EVENT* event) {
    if (!peek(queue, event)) return false;
    queue.read = advance(queue.read, queue.capacity);
    queue.count = subtract(queue.count, 1);
    return true;
}

void clamp(int& x, int& y) {
    if (x < min_x()) x = min_x();
    if (x > max_x()) x = max_x();
    if (y < min_y()) y = min_y();
    if (y > max_y()) y = max_y();
}

void convert_window_position(int& x, int& y) {
    RECT rect;
    Video_WindowRect(&rect);
    x = subtract(x, static_cast<int>(rect.left));
    y = subtract(y, static_cast<int>(rect.top));
    clamp(x, y);
}

void read_screen_position(int& x, int& y) {
    POINT point;
    // The game uses these writable dispatch slots, not the unwrapped Win32 exports.
    Video_GetMouseCursor(&point);
    x = static_cast<int>(point.x);
    y = static_cast<int>(point.y);
}

void current_position(int& x, int& y) {
    if (Video_MouseReleased()) {
        // Leave the game cursor off-screen while the desktop owns the pointer.
        x = -1;
        y = -1;
        return;
    }
    if (Video_FullScreen()) {
        x = fullscreen_x();
        y = fullscreen_y();
    } else {
        read_screen_position(x, y);
        convert_window_position(x, y);
    }
}

void set_position(int x, int y) {
    if (Video_FullScreen()) {
        fullscreen_x() = x;
        fullscreen_y() = y;
        clamp(fullscreen_x(), fullscreen_y());
    } else {
        RECT rect;
        Video_WindowRect(&rect);
        Video_SetMouseCursor(
            add(x, static_cast<int>(rect.left)), add(y, static_cast<int>(rect.top)));
    }
}

bool middle_origin = false; // Advanced: this right-button event is the middle button

void button_event(unsigned button, bool down, unsigned time, int x, int y) {
    button_state() &= ~button;
    if (down) button_state() |= button;

    // No producer store for motion or the three tail bytes; the queue copies the full record.
    DK_MOUSE_EVENT event{};
    event.x = x;
    event.y = y;
    event.buttons = button_state();
    event.modifiers = static_cast<std::uint8_t>(::dk::Key_CustomKeyState());
    if (middle_origin) event.modifiers = static_cast<std::uint8_t>(event.modifiers | adv::kMiddleButtonModifier);
    event.time = time;

    const bool left = button == left_button;
    int& is_double = left ? left_double_click() : right_double_click();
    int& moved = left ? left_moved() : right_moved();
    unsigned& last_press = left ? last_left_press() : last_right_press();
    if (button_state() & button) {
        const bool double_press = double_click_enabled() && !is_double && !moved
            && time - last_press <= double_click_interval();
        event.flags = double_press ? (left ? 0x20U : 0x40U) : (left ? 2U : 8U);
        is_double = double_press;
        moved = 0;
        last_press = time;
    } else {
        event.flags = is_double ? (left ? 0x80U : 0x100U) : (left ? 4U : 0x10U);
    }

    put(mouse_queue(), &event);
}

} // namespace

int MouseQ_IsEmpty(const MOUSE_QUEUE* queue) {
    return queue->count == 0;
}

int MouseQ_IsFull(const MOUSE_QUEUE* queue) {
    return queue->count == queue->capacity;
}

void MouseQ_Init(MOUSE_QUEUE* queue) {
    init_queue(*queue);
}

int MouseQ_Put(MOUSE_QUEUE* queue, const DK_MOUSE_EVENT* event) {
    return put(*queue, event);
}

// 00485C20 lands in the empty-path XOR, which starts at 00485C1F.
int MouseQ_Get(MOUSE_QUEUE* queue, DK_MOUSE_EVENT* event) {
    return get(*queue, event);
}

int MouseQ_Peek(const MOUSE_QUEUE* queue, DK_MOUSE_EVENT* event) {
    return peek(*queue, event);
}

void MouseQ_Flush(MOUSE_QUEUE* queue) {
    flush(*queue);
}

void Mouse_Init() {
    if (installed()) Mouse_Done();
    acquired = false;
    event_handle() = nullptr;
    min_x() = 0;
    min_y() = 1;
    max_x() = 0;
    max_y() = 1;
    fullscreen_x() = 0;
    fullscreen_y() = 0;
    button_state() = 0;
    shown() = 0;
    cursor() = {nullptr, 1, 0, 0};
    cursor_hotspot_x() = 0;
    cursor_hotspot_y() = 0;
    flush(mouse_queue());
    left_double_click() = 0;
    left_moved() = 1;
    last_left_press() = 0;
    right_double_click() = 0;
    right_moved() = 1;
    last_right_press() = 0;
    double_click_interval() = 500;
    mouse_queue().capacity = queue_capacity;
    double_click_enabled() = 1;

    installed() = 1;
}

void Mouse_Done() {
    if (!installed()) return;
    Mouse_Unacquire();
    installed() = 0;
}

int Mouse_Installed() {
    return installed();
}

void Mouse_SetDoubleClick(int enabled) {
    double_click_enabled() = enabled;
}

void Mouse_SetBounds(int left, int top, int right, int bottom) {
    min_x() = left;
    min_y() = top;
    max_x() = right;
    max_y() = bottom;
    if (subtract(right, left) <= 0) max_x() = add(left, 1);
    if (subtract(bottom, top) <= 0) max_y() = add(top, 1);
}

void Mouse_GetBounds(int* left, int* top, int* right, int* bottom) {
    *left = min_x();
    *top = min_y();
    *right = max_x();
    *bottom = max_y();
}

void Mouse_SetPosition(int x, int y) {
    set_position(x, y);
}

void Mouse_ConvertWinPos(int* x, int* y) {
    convert_window_position(*x, *y);
}

void Mouse_Current(int* x, int* y, unsigned* buttons) {
    current_position(*x, *y);
    *buttons = button_state();
}

// Both entries consume a by-value, four-dword DX3 event on the stack.
void Mouse_LButtonEvent(unsigned, unsigned data, unsigned time, unsigned) {
    int x{}, y{};
    current_position(x, y);
    button_event(left_button, (data & pressed) != 0, time, x, y);
}

void Mouse_RButtonEvent(unsigned, unsigned data, unsigned time, unsigned) {
    int x{}, y{};
    current_position(x, y);
    button_event(right_button, (data & pressed) != 0, time, x, y);
}

void Mouse_UpdateEvents() {
    // SDL events are routed by the window's event pump.
}

void Mouse_HandleMotion(int dx, int dy) {
    if (!acquired || (!dx && !dy)) return;
    if (Video_FullScreen())
        set_position(add(fullscreen_x(), dx), add(fullscreen_y(), dy));
    left_moved() = right_moved() = 1;
}

void Mouse_HandleButton(bool left, bool down, unsigned time, int x, int y) {
    if (!acquired) return;
    const unsigned button = left ? left_button : right_button;
    if (((button_state() & button) != 0) == down) return;
    if (Video_FullScreen()) current_position(x, y);
    else clamp(x, y);
    button_event(button, down, time, x, y);
}

void Mouse_HandleMiddleButton(bool down, unsigned time, int x, int y) {
    if (!acquired) return;
    if (((button_state() & right_button) != 0) == down) return;
    if (Video_FullScreen()) current_position(x, y);
    else clamp(x, y);
    middle_origin = true;
    button_event(right_button, down, time, x, y);
    middle_origin = false;
}

int Mouse_GetBufferedEvent(DK_MOUSE_EVENT* event) {
    return get(mouse_queue(), event);
}

int Mouse_PeekBufferedEvent(DK_MOUSE_EVENT* event) {
    return peek(mouse_queue(), event);
}

void Mouse_FlushBuffer() {
    flush(mouse_queue());
}

void Mouse_ResetButtons() {
    button_state() = 0;
    left_double_click() = right_double_click() = 0;
    left_moved() = right_moved() = 1;
    flush(mouse_queue());
}

void Mouse_SetCursor(std::uint8_t* pixels, int width, int hotspot_x, int hotspot_y) {
    cursor().pixels = pixels;
    cursor().width = width;
    cursor().height = 32;
    cursor_hotspot_x() = hotspot_x;
    cursor_hotspot_y() = hotspot_y;
}

void Mouse_Cursor(TILE_BITMAP** bitmap, int* x, int* y) {
    if (dragging()) {
        *x = drag_x();
        *y = drag_y();
    } else {
        current_position(*x, *y);
    }
    *bitmap = &cursor();
    *x = subtract(*x, cursor_hotspot_x());
    *y = subtract(*y, cursor_hotspot_y());
}

void Mouse_DragOn() {
    current_position(drag_x(), drag_y());
    dragging() = 1;
}

void Mouse_DragOff() {
    set_position(drag_x(), drag_y());
    dragging() = 0;
}

void Mouse_Show() {
    if (!shown()) shown() = 1;
}

void Mouse_Hide() {
    if (shown()) shown() = 0;
}

int Mouse_Vis(int show) {
    const int previous = shown();
    if (show && !previous) shown() = 1;
    if (!show && previous) shown() = 0;
    return previous;
}

int Mouse_Shown() {
    return !Video_MouseReleased() && shown();
}

HRESULT Mouse_Acquire() {
    if (installed() && !Video_MouseReleased()) {
        acquired = true;
        Video_SetRelativeMouse(Video_FullScreen() != 0);
    }
    return S_OK;
}

HRESULT Mouse_Unacquire() {
    acquired = false;
    Video_SetRelativeMouse(false);
    Mouse_ResetButtons();
    return S_OK;
}

HANDLE* Mouse_EventHandle() {
    return &event_handle();
}

} // namespace dk
