#pragma once

#include "dk_platform.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include <array>
#include <stdexcept>
#include <string>
#include <typeinfo>
#endif

namespace dk {
struct TILE_BITMAP;

namespace mm_instant {

#if defined(DARKREIGN_RUNTIME_DATA)
// The table lives in the engine address space; each word is a typed
// EnginePlatform callback ID, never a PE or host instruction address.
using WidgetSlot = portmaster::LegacyWord;
template<class Function>
using WidgetCallback = portmaster::CallbackRef<Function>;
#else
using WidgetSlot = std::uintptr_t;
template<class Function>
using WidgetCallback = Function;
#endif
using WidgetTable = StoredData<const WidgetSlot>;

static_assert(sizeof(WidgetSlot) == 4);
static_assert(sizeof(WidgetTable) == 4);

#if defined(DARKREIGN_RUNTIME_DATA)
template<class Function>
WidgetSlot widget_callback_id(Function function) {
    return portmaster::EnginePlatform::current().register_callback(function);
}

// Adapt only the owning record and a covariant destructor result. The
// remaining arguments and return value are checked by the callback registry.
template<class Base, auto Method>
struct WidgetMethodAdapter;

template<class Base, class Owner, class Result, class... Args, Result (*Method)(Owner*, void*, Args...)>
struct WidgetMethodAdapter<Base, Method> {
    using SlotResult = std::conditional_t<std::is_same_v<Result, Owner*>, Base*, Result>;
    static SlotResult call(Base* base, void* context, Args... args) {
        if constexpr (std::is_same_v<Result, Owner*>)
            return reinterpret_cast<Base*>(Method(reinterpret_cast<Owner*>(base), context, args...));
        else
            return Method(reinterpret_cast<Owner*>(base), context, args...);
    }
};

template<class Base, auto Method>
WidgetSlot widget_base_slot() {
    return widget_callback_id(&WidgetMethodAdapter<Base, Method>::call);
}

template<std::size_t N>
const WidgetSlot* publish_widget_table(portmaster::LegacyWord va, const std::array<WidgetSlot, N>& table) {
    auto& memory = portmaster::EnginePlatform::current().memory();
    auto* words = reinterpret_cast<WidgetSlot*>(memory.resolve(va, sizeof(table)));
    for (std::size_t i = 0; i < table.size(); ++i) portmaster::store_word(words + i, table[i]);
    return words;
}

template<class Function>
Function widget_method(const WidgetTable& table, std::size_t byte_offset) {
    auto& platform = portmaster::EnginePlatform::current();
    if (byte_offset % sizeof(WidgetSlot) != 0 || byte_offset > PTRDIFF_MAX || !table)
        throw std::out_of_range("Invalid widget virtual-table slot");
    const auto& memory = platform.memory();
    const auto address = memory.offset(portmaster::load_word(&table), static_cast<std::ptrdiff_t>(byte_offset));
    const auto id = portmaster::load_word(memory.resolve(address, sizeof(WidgetSlot)));
    if (!id) throw std::out_of_range("Unbound widget virtual-table slot");
    try {
        return platform.resolve_callback<Function>(id);
    } catch (const std::out_of_range&) {
        throw std::out_of_range("Widget callback signature mismatch: table " +
            std::to_string(portmaster::load_word(&table)) + ", slot " + std::to_string(byte_offset) +
            ", callback " + std::to_string(id) + ", expected " + typeid(Function).name());
    }
}
#endif

struct String {
    StoredData<char> data;
    std::uint32_t capacity;
    std::uint32_t length;
};
static_assert(sizeof(String) == 0x0C);
static_assert(offsetof(String, capacity) == 0x04);
static_assert(offsetof(String, length) == 0x08);

struct LayerRect {
    int x, y, width, height;
};
static_assert(sizeof(LayerRect) == 0x10);

// IRect has a secondary table before the coordinate-only rectangle.
struct NativeRect {
    WidgetTable vtable;
    LayerRect coordinates;
};
static_assert(sizeof(NativeRect) == 0x14);
static_assert(offsetof(NativeRect, coordinates) == 0x04);

struct NativePoint {
    WidgetTable vtable;
    int x, y;
};
static_assert(sizeof(NativePoint) == 0x0C);
static_assert(offsetof(NativePoint, x) == 0x04);
static_assert(offsetof(NativePoint, y) == 0x08);

struct Bitmap {
    NativeRect rect;
    String filename;
    StoredData<TILE_BITMAP> pixels; // Borrowed descriptor owned by the desktop bitmap list.
    std::uint32_t flags;
    StoredData<const void> remap;
    std::uint32_t remap_offset;
};
static_assert(sizeof(Bitmap) == 0x30);
static_assert(offsetof(Bitmap, rect) == 0x00);
static_assert(offsetof(Bitmap, filename) == 0x14);
static_assert(offsetof(Bitmap, pixels) == 0x20);
static_assert(offsetof(Bitmap, flags) == 0x24);
static_assert(offsetof(Bitmap, remap) == 0x28);
static_assert(offsetof(Bitmap, remap_offset) == 0x2C);

struct InterfaceFont {
    StoredData<const std::uint8_t> remap;
    std::uint32_t remap_offset;
    int index;
};
static_assert(sizeof(InterfaceFont) == 0x0C);
static_assert(offsetof(InterfaceFont, remap_offset) == 0x04);
static_assert(offsetof(InterfaceFont, index) == 0x08);

} // namespace mm_instant
} // namespace dk
