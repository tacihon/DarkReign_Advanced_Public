#include "mm_mouse.h"

#include "cursor.h"
#include "dk_platform.h"
#include "mm_instant_entry.h"

namespace dk::mm_instant {
namespace {

using Worker = MenuCursorWorker;
auto& worker() noexcept { return menu_cursor_worker; }

} // namespace

void MenuMouseStart() {
    if (worker()) return;
    Cursor_SetCursor(0x36);
    auto* storage = static_cast<Worker*>(AllocateObject(sizeof(Worker)));
    if (storage) {
        storage->thread = nullptr;
        storage->id = 0;
    }
    worker() = storage;
}

void MenuMouseEnd() {
    if (!worker()) return;
    DeleteObject(worker());
    worker() = nullptr;
    Cursor_SetCursor(0x35);
}

} // namespace dk::mm_instant
