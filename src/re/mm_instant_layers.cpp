#include "mm_instant_layers.h"
#include "mm_instant_entry.h"
#include "dk_globals.h"
#include "dk_data.h"

#include "backbuf.h"
#include "bmp.h"
#include "debug.h"
#include "dk_platform.h"
#include "font.h"
#include "graph.h"
#include "mm_instant_config.h"
#include "mm_instant_desktop.h"
#include "mm_instant_maps.h"
#include "mlstring.h"
#include "tlog.h"
#include "utils.h"

#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>

namespace dk::mm_instant {

struct BitmapListEntry {
    const std::uintptr_t* vtable;
    BitmapListEntry* next;
    BitmapListEntry* previous;
    String filename;
    TILE_BITMAP bitmap;
    std::uint32_t flags;
};

struct BitmapList {
    BitmapListEntry* first;
    BitmapListEntry* last;
    std::uint32_t count;
    const char* directory;
};

namespace {

struct StaticLabelBox {
    Layer base;
    String text;
    InterfaceFont* font;
    int alignment;
};

inline std::uint32_t& default_object_flags() noexcept { return ::dk::g_desktop_default_flags; }
inline auto& popup_desktop() noexcept { return ::dk::mm_instant::active_native_desktop; }
struct popup_results_array_layout { int values[5]; };
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& popup_results() noexcept {
    static auto value = std::bit_cast<popup_results_array_layout>(original_data::menu_popup_results);
    return value.values;
}
#else
auto popup_results_storage = std::bit_cast<popup_results_array_layout>(original_data::menu_popup_results);
inline auto& popup_results() noexcept { return popup_results_storage.values; }
#endif
auto& active_bitmap_list() noexcept { return active_desktop_bitmaps; }
inline auto& frame_colors() noexcept { return ::dk::interface_frame_palette; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }


void log_location(const char* file, int line) {
    log_file() = file;
    log_line() = line;
}

template<class Function>
std::uintptr_t address(Function function) {
    return reinterpret_cast<std::uintptr_t>(function);
}

void empty_object_operation(Layer*, void*) {}
void empty_object_log(Layer*, void*, const char*) {}
void empty_object_message(Layer*, void*, int, mm_instant_ui::Mouse*, void*) {}
void empty_object_event(Layer*, void*, Layer*, int, mm_instant_ui::Mouse*) {}

const char* object_stat(Layer*, void*) {
    return original_data::str_005FE548;
}

// 0059FF90 passes the preceding route entry to the routed object's slot 0x30.
void forward_update(Layer*, void*, Layer** route, DesktopKey* key) {
    if (auto* target = *route) {
        using Update = void (*)(Layer*, void*, Layer**, DesktopKey*);
        const auto update = reinterpret_cast<Update>(target->vtable[0x30 / 4]);
        update(target, nullptr, route - 1, key);
    }
}

int coordinate_end(int origin, int size) {
    return std::bit_cast<int>(static_cast<unsigned>(origin) + static_cast<unsigned>(size));
}

int coordinate_difference(int end, int start) {
    return std::bit_cast<int>(static_cast<unsigned>(end) - static_cast<unsigned>(start));
}

// 005A00D0 selects the first containing child whose 0x4000 bit is set.
Layer* hit_test(Layer* layer, void*, const mm_instant_ui::Mouse* mouse) {
    for (auto* child = layer->child; child; child = child->next) {
        const auto& point = *reinterpret_cast<const DesktopMouseState*>(mouse);
        const auto& rect = child->rect.coordinates;
        if (point.x >= rect.x && point.x < coordinate_end(rect.x, rect.width)
            && point.y >= rect.y && point.y < coordinate_end(rect.y, rect.height)
            && (child->flags & 0x4000U) != 0) {
            using HitTest = Layer* (*)(Layer*, void*, const mm_instant_ui::Mouse*);
            const auto test = reinterpret_cast<HitTest>(child->vtable[0x38 / 4]);
            return test(child, nullptr, mouse);
        }
    }
    return layer;
}

// 004E6190: scalar deleting destructor for the LTreeNode subobject.
Layer* delete_tree_node(Layer* object, void*, unsigned flags);

const std::uintptr_t* tree_vtable() {
    // 005B27E8
    static const std::array table{address(delete_tree_node)};
    return table.data();
}

Layer* delete_tree_node(Layer* object, void*, unsigned flags) {
    object->vtable = tree_vtable();
    if (flags & 1U) DeleteObject(object);
    return object;
}

const std::uintptr_t* rect_vtable() {
    // 005B2780
    static const std::array table{address(LoadRect), address(SaveRect)};
    return table.data();
}

int load_point(NativePoint* point, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_00612680);
    ConfigReadInt(config, nullptr, original_data::str_00612688, &point->x);
    ConfigReadInt(config, nullptr, original_data::str_0061268C, &point->y);
    return 1;
}

int save_point(const NativePoint* point, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_00612690);
    ConfigWriteInt(config, nullptr, original_data::str_00612698, &point->x);
    ConfigWriteInt(config, nullptr, original_data::str_0061269C, &point->y);
    return 1;
}

using DeletingDestructor = Layer* (*)(Layer*, void*, unsigned);

template<DeletingDestructor Delete, bool HasBitmap>
const std::uintptr_t* layer_vtable() {
    // The IRect table immediately precedes the primary table in each class:
    // IObj 005B32F8/005B3300, ILayer 005B3388/005B3390,
    // TILayer 005B38A0/005B38A8.
    using namespace mm_instant_ui;
    static const std::array<std::uintptr_t, 17> table{
        address(LoadObjectRect), // IRect load override
        address(SaveObjectRect), // IRect save override
        address(Delete),
        address(object_event),
        address(object_disable),
        address(object_enable),
        address(empty_object_operation), // 004E60B0
        address(object_update),
        address(empty_object_message),   // 004E6090
        address(empty_object_event),     // 004E60A0
        HasBitmap ? address(DrawTILayer) : address(object_draw),
        HasBitmap ? address(InitializeTILayer) : address(empty_object_operation),
        address(object_stat),            // 004E60D0
        address(empty_object_log),        // 004E60E0
        address(forward_update),          // 0059FF90
        address(empty_object_operation), // 004E60F0
        address(hit_test),                // 005A00D0
    };
    return table.data() + 2;
}

void set_static_bitmap(StaticLabel*, void*, const Bitmap*);
void localize_static_text(StaticLabel*, void*);

const std::uintptr_t* static_label_vtable() {
    using namespace mm_instant_ui;
    // 005B3090/005B3098
    static const std::array table{
        address(LoadObjectRect),
        address(SaveObjectRect),
        address(DeleteStaticLabel),
        address(object_event),
        address(object_disable),
        address(object_enable),
        address(empty_object_operation),
        address(object_update),
        address(empty_object_message),
        address(empty_object_event),
        address(DrawStaticLabel),
        address(InitStaticLabel),
        address(object_stat),
        address(empty_object_log),
        address(forward_update),
        address(LocalizeStaticLabel),
        address(hit_test),
        address(SetStaticLabelBitmap),
        address(SetStaticLabelText),
        address(MoveStaticLabel),
    };
    return table.data() + 2;
}

const std::uintptr_t* dynamic_label_vtable() {
    using namespace mm_instant_ui;
    // IRect and TIStaticStrFunc, 005B35C0/005B35C8.
    static const std::array table{
        address(LoadObjectRect), address(SaveObjectRect), address(DeleteDynamicLabel),
        address(object_event), address(object_disable), address(object_enable),
        address(empty_object_operation), address(object_update), address(empty_object_message),
        address(DynamicLabelObjectEvent), address(DrawDynamicLabel), address(InitializeDynamicLabel),
        address(object_stat), address(empty_object_log), address(forward_update),
        address(empty_object_operation), address(hit_test),
    };
    return table.data() + 2;
}

const std::uintptr_t* static_label_box_vtable() {
    using namespace mm_instant_ui;
    static const std::array table{
        address(LoadObjectRect), address(SaveObjectRect), address(DeleteStaticLabelBox),
        address(object_event), address(object_disable), address(object_enable),
        address(empty_object_operation), address(object_update), address(empty_object_message),
        address(empty_object_event), address(DrawStaticLabelBox), address(empty_object_operation),
        address(object_stat), address(empty_object_log), address(forward_update),
        address(LocalizeStaticLabelBox), address(hit_test),
    };
    return table.data() + 2;
}

void redraw_static(StaticLabel* label) {
    if (mm_instant_ui::object_is_hidden(reinterpret_cast<mm_instant_ui::Object*>(label), nullptr)) return;
    using Draw = void (*)(StaticLabel*, void*, const NativeRect*);
    reinterpret_cast<Draw>(label->base.vtable[0x20 / 4])(label, nullptr, nullptr);
}

void set_static_bitmap(StaticLabel* label, void*, const Bitmap* bitmap) {
    Bitmap assigned;
    assigned.flags = 0;
    AssignBitmap(&label->bitmap, nullptr, &assigned, bitmap);
    DestroyBitmap(&assigned, nullptr);
    redraw_static(label);
}

void localize_static_text(StaticLabel* label, void*) {
    if (!label->text.length) return;
    char key[0x4C];
    std::memcpy(key, label->base.name.data, label->base.name.length + 1);
    std::memcpy(key + label->base.name.length, original_data::str_00612D0C, 12);
    const auto* result = MLString_KeyLookupPtrDef(key, 1, label->text.data);
    String assigned;
    AssignString(&label->text, nullptr, &assigned, result);
    DestroyString(&assigned);
}

// 005A0220 returns a deep copy with the source capacity, including when the
// source length is smaller than its allocation.
void copy_string(String& destination, const String& source) {
    if (!source.data) {
        destination.capacity = 0;
        destination.length = 0;
        destination.data = nullptr;
        return;
    }
    destination.capacity = source.capacity;
    destination.length = source.length;
    destination.data = static_cast<char*>(AllocateObject(destination.capacity));
    std::memcpy(destination.data, source.data, destination.length + 1U);
}

// 005A0380: assignment from an IString, followed by copy construction of
// the by-value return. Copying through a C string would lose capacity.
void assign_string(String& destination, String& result, const String& source) {
    if (destination.capacity == source.capacity && destination.length != 0) {
        destination.length = source.length;
        if (destination.data != source.data)
            std::memcpy(destination.data, source.data, destination.length + 1U);
    } else {
        destination.length = source.length;
        destination.capacity = source.capacity;
        if (destination.data) DeleteObject(destination.data);
        if (destination.capacity) {
            destination.data = static_cast<char*>(AllocateObject(destination.capacity));
            std::memcpy(destination.data, source.data, destination.length + 1U);
        } else {
            destination.data = nullptr;
        }
    }
    copy_string(result, destination);
}

void copy_rect(LayerRect& destination, const LayerRect& source) {
    destination.x = source.x;
    destination.y = source.y;
    destination.width = source.width;
    destination.height = source.height;
}

void copy_bitmap_flags(volatile std::uint32_t& destination, std::uint32_t source) {
    destination = (destination & ~1U) | (source & 1U);
    destination = (destination & ~2U) | (source & 2U);
}

void initialize_layer_bitmap(Bitmap& bitmap) {
    bitmap.filename.data = nullptr;
    bitmap.filename.length = 0;
    bitmap.rect.vtable = rect_vtable();
    bitmap.filename.capacity = 0;
    bitmap.remap_offset = 0;
    bitmap.rect.vtable = BitmapVtable();
    bitmap.pixels = nullptr;
    bitmap.rect.coordinates.height = 0;
    bitmap.rect.coordinates.width = 0;
    bitmap.rect.coordinates.y = 0;
    bitmap.rect.coordinates.x = 0;
    volatile auto& flags = bitmap.flags;
    flags = flags & ~2U;
    flags = flags & ~1U;
    bitmap.remap = ::dk::palette_remaps;
}

TILE_BITMAP* backbuffer() {
    return ::dk::Backbuf_GetBackbuffer();
}

void draw_bitmap(const Bitmap& bitmap, int x, int y, const NativeRect* clip, bool allow_overlay) {
    if (!bitmap.pixels && !(bitmap.flags & 2U)) return;

    GRAPH_CLIP_RECT graph_clip;
    if (clip) {
        const auto& rect = clip->coordinates;
        graph_clip = {rect.x, rect.y, rect.width, rect.height};
    }
    const auto* region = clip ? &graph_clip : nullptr;
    const auto& source = bitmap.rect.coordinates;
    if (!bitmap.pixels) {
        const auto remap = reinterpret_cast<std::uintptr_t>(bitmap.remap) + bitmap.remap_offset;
        ::dk::Graph_BmpRemap(
            backbuffer(), region, nullptr, x, y, source.width, source.height,
            reinterpret_cast<const std::uint8_t*>(remap));
    } else {
        const auto blit = (allow_overlay && (bitmap.flags & 1U) ? &::dk::Graph_BmpOverlay : &::dk::Graph_BmpCopy);
        blit(backbuffer(), region, nullptr, x, y, bitmap.pixels,
             source.x, source.y, source.width, source.height);
    }
}

// The frame helpers take inclusive endpoints, unlike the graph box primitives.
struct Frame {
    int left, top, right, bottom;
};

Frame inset(Frame frame, int amount) {
    return {coordinate_end(frame.left, amount), coordinate_end(frame.top, amount),
            coordinate_difference(frame.right, amount), coordinate_difference(frame.bottom, amount)};
}

void draw_line(int x, int y, int end_x, int end_y, int color) {
    ::dk::Graph_BmpLine(
        backbuffer(), nullptr, nullptr, x, y, end_x, end_y, color);
}

void draw_box(Frame frame, int color) {
    ::dk::Graph_BmpHollowBox(
        backbuffer(), nullptr, nullptr, frame.left, frame.top,
        coordinate_end(coordinate_difference(frame.right, frame.left), 1),
        coordinate_end(coordinate_difference(frame.bottom, frame.top), 1), color);
}

// 005A89A0. Only modes 0–3 initialize colors in the original.
void draw_bevel(Frame frame, unsigned mode, bool fill) {
    if (mode > 3) std::abort();
    const auto* colors = frame_colors();
    const int upper = colors[mode == 0 ? 0 : 2];
    const int lower = colors[mode == 0 ? 2 : 0];
    const int center = colors[mode == 2 ? 4 : mode == 3 ? 3 : 1];
    draw_line(frame.left, frame.top, frame.right, frame.top, upper);
    draw_line(frame.left, frame.top, frame.left, frame.bottom, upper);
    draw_line(frame.right, frame.top, frame.right, frame.bottom, lower);
    draw_line(frame.left, frame.bottom, frame.right, frame.bottom, lower);
    if (fill) {
        ::dk::Graph_BmpFilledBox(
            backbuffer(), nullptr, nullptr, coordinate_end(frame.left, 1), coordinate_end(frame.top, 1),
            coordinate_end(coordinate_difference(frame.right, frame.left), -1),
            coordinate_end(coordinate_difference(frame.bottom, frame.top), -1), center);
    }
}

void draw_layer_button(Frame frame) {
    DrawButtonFrame(frame.left, frame.top, frame.right, frame.bottom, 0, 0);
}

void draw_layer_frame(Frame frame) {
    DrawBlackFrame(frame.left, frame.top, frame.right, frame.bottom, 1, 0);
}

template<class Fn>
Fn popup_desktop_slot(std::size_t slot) {
    const auto* table = *reinterpret_cast<const std::uintptr_t* const*>(popup_desktop());
    return reinterpret_cast<Fn>(table[slot / 4]);
}

using SetDesktopKeys = void (*)(Desktop*, void*, DesktopKeyHandler);
using GetDesktopKeys = DesktopKeyHandler (*)(Desktop*, void*);

void popup_draw(Popup* popup, void*, const NativeRect* clip) {
    auto& object = popup->layer.base;
    DrawTILayer(&object, nullptr, clip);
    if (!(popup->layer.flags & 2U)) return;
    const auto& rect = object.rect.coordinates;
    const auto right = coordinate_difference(coordinate_end(rect.x, rect.width), 7);
    const auto left = coordinate_end(rect.x, 8);
    int heading_height = 0;
    if (popup->heading.length) {
        const auto* font = popup->font;
        heading_height = ::dk::g_latin_fonts
            ? ::dk::font_slot_height(font->index)
            : ::dk::japanese_font_height_word();
        heading_height = coordinate_end(heading_height, 8);
        draw_bevel({left, coordinate_end(rect.y, 8), right,
                    coordinate_end(coordinate_end(rect.y, heading_height), 7)}, 0, false);
        const auto width = ::dk::Font_Width(popup->heading.data, font->index);
        const auto x = coordinate_end(rect.x, rect.width / 2 - width / 2);
        ::dk::Font_XPrint(x, coordinate_end(rect.y, 12), popup->heading.data, 0,
                                                   font->index, font->remap + font->remap_offset,
                                                   nullptr, backbuffer());
    }
    draw_bevel({left, coordinate_end(coordinate_end(rect.y, heading_height), 8), right,
                coordinate_difference(coordinate_end(rect.y, rect.height), 7)}, 0, false);
}

void popup_keys(Popup* popup, void*, Layer** route, DesktopKey* key) {
    if (auto* child = *route) {
        using Update = void (*)(Layer*, void*, Layer**, DesktopKey*);
        reinterpret_cast<Update>(child->vtable[0x30 / 4])(child, nullptr, route - 1, key);
    }
    int slot;
    switch (key->scan) {
    case 1: slot = popup->buttons[1] ? 1 : 3; break;
    case 21: slot = 2; break;
    case 28: slot = popup->buttons[0] ? 0 : 2; break;
    case 30: slot = 4; break;
    case 49: slot = 3; break;
    default: return;
    }
    if (popup->buttons[slot]) {
        popup_desktop()->flags &= ~2U;
        popup_desktop()->modal_result = popup_results()[slot];
    }
}

void popup_localize(Popup* popup, void*) {
    if (!popup->heading.length) return;
    const auto& name = popup->layer.base.name;
    char key[0x4C];
    std::memcpy(key, name.data, name.length);
    std::memcpy(key + name.length, original_data::str_006130F4, 11);
    const auto* localized = MLString_KeyLookupPtrDef(key, 1, popup->heading.data);
    String assigned;
    AssignString(&popup->heading, nullptr, &assigned, localized);
    DestroyString(&assigned);
}

const std::uintptr_t* popup_table() {
    using namespace mm_instant_ui;
    static const std::array table{
        address(LoadObjectRect), address(SaveObjectRect), address(DeletePopup),
        address(object_event), address(object_disable), address(object_enable),
        address(empty_object_operation), address(object_update), address(empty_object_message),
        address(InstantMapPopupListen), address(popup_draw), address(InitializeTILayer),
        address(object_stat), address(empty_object_log), address(popup_keys), address(popup_localize),
        address(hit_test), std::uintptr_t{},
    };
    return table.data() + 2;
}

BitmapListEntry* delete_bitmap_list_entry(BitmapListEntry*, void*, unsigned);
BitmapListEntry* delete_list_node(BitmapListEntry*, void*, unsigned);

const std::uintptr_t* bitmap_entry_vtable() {
    // 005B3570: a single deleting destructor.
    static const std::array table{address(delete_bitmap_list_entry)};
    return table.data();
}

const std::uintptr_t* list_node_vtable() {
    // 005B2794: 004E5FA0.
    static const std::array table{address(delete_list_node)};
    return table.data();
}

BitmapListEntry* delete_list_node(BitmapListEntry* entry, void*, unsigned flags) {
    entry->vtable = list_node_vtable();
    if (flags & 1U) DeleteObject(entry);
    return entry;
}

BitmapListEntry* delete_bitmap_list_entry(BitmapListEntry* entry, void*, unsigned flags) {
    entry->vtable = bitmap_entry_vtable();
    FreeBitmapPixels(&entry->bitmap);
    DestroyString(&entry->filename);
    return delete_list_node(entry, nullptr, flags);
}

} // namespace

void* DeleteBitmapListEntry(void* entry, void*, unsigned flags) {
    return delete_bitmap_list_entry(static_cast<BitmapListEntry*>(entry), nullptr, flags);
}

void FreeBitmapPixels(TILE_BITMAP* bitmap) {
    if (bitmap->pixels) {
        ::dk::Debug_ReleaseFree(reinterpret_cast<void**>(bitmap));
    }
    ::dk::Graph_BmpDispose(bitmap);
}

void DrawBevelBox(int x, int y, int right, int bottom, int mode, int fill) {
    draw_bevel({x, y, right, bottom}, static_cast<unsigned>(mode), fill != 0);
}

void DrawButtonFrame(int x, int y, int right, int bottom, int mode, int focus) {
    const Frame frame{x, y, right, bottom};
    draw_box(frame, frame_colors()[focus ? (mode ? 7 : 6) : 5]);
    draw_bevel(inset(frame, 1), static_cast<unsigned>(mode), false);
    draw_bevel(inset(frame, 2), static_cast<unsigned>(mode), true);
}

void DrawBlackFrame(int x, int y, int right, int bottom, int fill, int border) {
    Frame frame{x, y, right, bottom};
    const auto* colors = frame_colors();
    const int edge = border != 0;
    if (edge) {
        draw_box(frame, colors[5]);
    } else {
        frame.right = coordinate_end(right, -1);
        frame.bottom = coordinate_end(bottom, -1);
    }
    draw_bevel(inset(frame, edge), colors[4], false);
    draw_box(inset(frame, edge + 1), colors[1]);
    draw_box(inset(frame, edge + 2), colors[1]);
    draw_box(inset(frame, edge + 4), colors[4]);
    draw_bevel(inset(frame, edge + 3), 2, fill != 0);
}

void DrawVerticalSlider(int x, int y, int length, int, int, int, int) {
    draw_box({x, y, coordinate_end(x, 12), coordinate_end(y, length)}, frame_colors()[5]);
    ::dk::Graph_BmpFilledBox(
        backbuffer(), nullptr, nullptr, coordinate_end(x, 1), coordinate_end(y, 1),
        11, coordinate_end(length, -1), frame_colors()[3]);
}

void DrawHorizontalSlider(int x, int y, int length, int, int, int, int) {
    draw_box({x, y, coordinate_end(x, length), coordinate_end(y, 12)}, frame_colors()[5]);
    ::dk::Graph_BmpFilledBox(
        backbuffer(), nullptr, nullptr, coordinate_end(x, 1), coordinate_end(y, 1),
        coordinate_end(length, -1), 11, frame_colors()[3]);
}

Layer* ConstructStaticLabelBox(Layer* layer, void*, const char* name, LayerEvent event,
                                          const NativeRect* rect, const char* title, InterfaceFont* font,
                                          int alignment) {
    ConstructIObj(layer, nullptr, name, event);
    auto& box = *reinterpret_cast<StaticLabelBox*>(layer);
    box.text = {};
    layer->vtable = static_label_box_vtable();
    layer->rect.vtable = layer->vtable - 2;
    layer->rect.coordinates = rect->coordinates;
    String result;
    AssignString(&box.text, nullptr, &result, title);
    DestroyString(&result);
    box.font = font;
    box.alignment = alignment;
    layer->flags &= ~0x14000U;
    return layer;
}

void LocalizeStaticLabelBox(Layer* layer, void*) {
    auto& label = reinterpret_cast<StaticLabelBox*>(layer)->text;
    if (!label.length) return;
    char key[0x4C];
    std::memcpy(key, layer->name.data, layer->name.length);
    std::memcpy(key + layer->name.length, original_data::str_00612D18, 12);
    String result;
    AssignString(&label, nullptr, &result, MLString_KeyLookupPtrDef(key, 1, label.data));
    DestroyString(&result);
}

void DrawStaticLabelBox(Layer* layer, void*, const NativeRect*) {
    const auto& box = *reinterpret_cast<const StaticLabelBox*>(layer);
    const auto& rect = layer->rect.coordinates;
    const auto& font = *box.font;
    const int height = ::dk::g_latin_fonts ? ::dk::font_slot_height(font.index)
        : ::dk::japanese_font_height_word();
    const int bottom = rect.y + rect.height;
    const int right = rect.x + rect.width;
    const int top = rect.y + height / 2 - 1;
    DrawBevelBox(rect.x, top, right, bottom, 1, 0);
    DrawBevelBox(rect.x + 1, top + 1, right - 1, bottom - 1, 0, 0);
    const int width = ::dk::Font_Width(box.text.data, font.index);
    ::dk::Graph_BmpFilledBox(
        backbuffer(), nullptr, nullptr, rect.x + 8, rect.y, width + 3, height + 1, frame_colors()[1]);
    if (!box.text.length || box.alignment < 0 || box.alignment > 2) return;
    const int offsets[]{10, rect.width / 2 - width / 2, rect.width - width - 10};
    const auto remap = reinterpret_cast<std::uintptr_t>(font.remap) + font.remap_offset;
    ::dk::Font_XPrint(
        rect.x + offsets[box.alignment], rect.y, box.text.data, 0, font.index,
        reinterpret_cast<const std::uint8_t*>(remap), nullptr, backbuffer());
}

Layer* DeleteStaticLabelBox(Layer* layer, void*, unsigned flags) {
    layer->vtable = static_label_box_vtable();
    layer->rect.vtable = layer->vtable - 2;
    DestroyString(&reinterpret_cast<StaticLabelBox*>(layer)->text);
    DestroyIObj(layer, nullptr);
    if (flags & 1U) DeleteObject(layer);
    return layer;
}

String* AssignStringObject(String* string, void*, String* result, const String* source) {
    assign_string(*string, *result, *source);
    return result;
}

NativeRect MakeNativeRect(LayerRect coordinates) {
    return {rect_vtable(), coordinates};
}

NativePoint MakeNativePoint(int x, int y) {
    static const std::array table{address(load_point), address(save_point)};
    return {table.data(), x, y};
}

int LoadNativePoint(NativePoint* point, void*, ConfigTree* config, const char* key) {
    return load_point(point, nullptr, config, key);
}

int SaveNativePoint(const NativePoint* point, void*, ConfigTree* config, const char* key) {
    return save_point(point, nullptr, config, key);
}

void RouteObjectKey(Layer* layer, void*, Layer** route, DesktopKey* key) {
    forward_update(layer, nullptr, route, key);
}

Layer* FindObjectAt(Layer* layer, void*, const NativePoint* point) {
    return hit_test(layer, nullptr, reinterpret_cast<const mm_instant_ui::Mouse*>(point));
}

int LoadRect(NativeRect* rect, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_006126A0);
    ConfigReadInt(config, nullptr, original_data::str_006126A8, &rect->coordinates.x);
    ConfigReadInt(config, nullptr, original_data::str_006126AC, &rect->coordinates.y);
    ConfigReadInt(config, nullptr, original_data::str_006126B0, &rect->coordinates.width);
    ConfigReadInt(config, nullptr, original_data::str_006126B4, &rect->coordinates.height);
    return 1;
}

int SaveRect(const NativeRect* rect, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_006126B8);
    ConfigWriteInt(config, nullptr, original_data::str_006126C0, &rect->coordinates.x);
    ConfigWriteInt(config, nullptr, original_data::str_006126C4, &rect->coordinates.y);
    ConfigWriteInt(config, nullptr, original_data::str_006126C8, &rect->coordinates.width);
    ConfigWriteInt(config, nullptr, original_data::str_006126CC, &rect->coordinates.height);
    return 1;
}

int LoadObjectRect(NativeRect* rect, void*, ConfigTree* config, const char* key) {
    auto* object = rect->owner;
    ConfigPush(config, nullptr, key ? key : object->name.data);
    LoadRect(rect, nullptr, config, nullptr);
    ConfigPop(config, nullptr);
    constexpr const char* flag_keys[]{
        original_data::str_006126D0, original_data::str_006126DC, original_data::str_006126E8,
        original_data::str_006126F4, original_data::str_00612700, original_data::str_0061270C,
        original_data::str_00612718, original_data::str_00612724, original_data::str_0061272C,
    };
    for (unsigned i = 0; i < std::size(flag_keys); ++i) {
        int value{}; // The pinned load does not initialize the missing-key default.
        ConfigReadInt(config, nullptr, flag_keys[i], &value);
        object->flags = (object->flags & ~(1U << i)) | ((static_cast<unsigned>(value) & 1U) << i);
    }
    return 1;
}

int SaveObjectRect(const NativeRect* rect, void*, ConfigTree* config, const char* key) {
    const auto* object = rect->owner;
    ConfigPush(config, nullptr, key ? key : object->name.data);
    SaveRect(rect, nullptr, config, nullptr);
    ConfigPop(config, nullptr);
    constexpr const char* flag_keys[]{
        original_data::str_00612734, original_data::str_00612740, original_data::str_0061274C,
        original_data::str_00612758, original_data::str_00612764, original_data::str_00612770,
        original_data::str_0061277C, original_data::str_00612788, original_data::str_00612790,
    };
    for (unsigned i = 0; i < std::size(flag_keys); ++i) {
        const int value = (object->flags >> i) & 1U;
        ConfigWriteInt(config, nullptr, flag_keys[i], &value);
    }
    return 1;
}

int LoadBitmapConfig(Bitmap* bitmap, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_00612C00);
    LoadRect(&bitmap->rect, nullptr, config, nullptr);
    ConfigPop(config, nullptr);
    ConfigReadString(config, nullptr, original_data::str_00612C08, &bitmap->filename);
    return 1;
}

int SaveBitmapConfig(const Bitmap* bitmap, void*, ConfigTree* config, const char* key) {
    ConfigPush(config, nullptr, key ? key : original_data::str_00612C10);
    SaveRect(&bitmap->rect, nullptr, config, nullptr);
    ConfigPop(config, nullptr);
    ConfigWriteString(config, nullptr, original_data::str_00612C18, &bitmap->filename);
    return 1;
}

const std::uintptr_t* BitmapVtable() {
    // 005B2788
    static const std::array table{address(LoadBitmapConfig), address(SaveBitmapConfig), address(InitializeBitmap)};
    return table.data();
}

Bitmap* ConstructBitmap(Bitmap* bitmap, void*, const String* filename,
                                   const NativeRect* rect, int requested_flags) {
    bitmap->rect.vtable = rect_vtable();
    bitmap->filename.data = nullptr;
    bitmap->filename.length = 0;
    bitmap->filename.capacity = 0;
    bitmap->remap_offset = 0;
    bitmap->rect.vtable = BitmapVtable();
    bitmap->remap = ::dk::palette_remaps;
    bitmap->pixels = nullptr;

    String assigned;
    assign_string(bitmap->filename, assigned, *filename);
    DestroyString(&assigned);

    volatile auto& flags = bitmap->flags;
    flags = flags & ~2U;
    copy_rect(bitmap->rect.coordinates, rect->coordinates);
    flags = (flags & ~1U) | (static_cast<unsigned>(requested_flags) & 1U);
    return bitmap;
}

Bitmap* AssignBitmap(Bitmap* bitmap, void*, Bitmap* result, const Bitmap* source) {
    copy_rect(bitmap->rect.coordinates, source->rect.coordinates);
    String assigned;
    assign_string(bitmap->filename, assigned, source->filename);
    DestroyString(&assigned);
    bitmap->pixels = source->pixels;
    copy_bitmap_flags(bitmap->flags, source->flags);
    bitmap->remap = source->remap;
    bitmap->remap_offset = source->remap_offset;

    result->rect.vtable = rect_vtable();
    copy_rect(result->rect.coordinates, bitmap->rect.coordinates);
    copy_string(result->filename, bitmap->filename);
    result->pixels = bitmap->pixels;
    copy_bitmap_flags(result->flags, bitmap->flags);
    result->remap = bitmap->remap;
    result->remap_offset = bitmap->remap_offset;
    result->rect.vtable = BitmapVtable();
    return result;
}

void DestroyBitmap(Bitmap* bitmap, void*) {
    DestroyString(&bitmap->filename);
}

namespace {

StaticLabel* construct_static_label(StaticLabel* label, const char* name, LayerEvent event,
                                    const NativeRect* rect, const Bitmap* bitmap, const char* title,
                                    InterfaceFont* font, const int* alignment) {
    ConstructIObj(&label->base, nullptr, name, event);
    label->text = {};
    initialize_layer_bitmap(label->bitmap);
    label->base.vtable = static_label_vtable();
    label->base.rect.vtable = label->base.vtable - 2;
    label->base.rect.coordinates = rect->coordinates;
    if (bitmap) {
        Bitmap assigned;
        assigned.flags = 0;
        AssignBitmap(&label->bitmap, nullptr, &assigned, bitmap);
        DestroyBitmap(&assigned, nullptr);
    }
    String assigned;
    AssignString(&label->text, nullptr, &assigned, title);
    DestroyString(&assigned);
    if (alignment) label->alignment = *alignment;
    label->font = font;
    label->base.flags &= ~0x14000U;
    label->style &= ~1U;
    return label;
}

} // namespace

StaticLabel* ConstructStaticLabel(StaticLabel* label, void*, const char* name, LayerEvent event,
                                             const NativeRect* rect, const char* title, InterfaceFont* font,
                                             int alignment) {
    return construct_static_label(label, name, event, rect, nullptr, title, font, &alignment);
}

StaticLabel* ConstructStaticBitmap(StaticLabel* label, void*, const char* name, LayerEvent event,
                                               const NativeRect* rect, const Bitmap* bitmap) {
    return construct_static_label(label, name, event, rect, bitmap, nullptr, nullptr, nullptr);
}

StaticLabel* ConstructStaticBitmapLabel(StaticLabel* label, void*, const char* name, LayerEvent event,
                                                    const NativeRect* rect, const Bitmap* bitmap, const char* title,
                                                    InterfaceFont* font, int alignment) {
    return construct_static_label(label, name, event, rect, bitmap, title, font, &alignment);
}

void SetStaticLabelBitmap(StaticLabel* label, void*, const Bitmap* bitmap) {
    set_static_bitmap(label, nullptr, bitmap);
}

void MoveStaticLabel(StaticLabel* label, void*, const NativeRect* rect) {
    label->base.rect.coordinates = rect->coordinates;
}

void LocalizeStaticLabel(StaticLabel* label, void*) {
    localize_static_text(label, nullptr);
}

DynamicLabel* ConstructDynamicLabel(DynamicLabel* label, void*, const char* name, LayerEvent event,
                                                const NativeRect* rect, DynamicLabelText refresh,
                                                InterfaceFont* font, int alignment) {
    ConstructIObj(&label->base, nullptr, name, event);
    label->text = {};
    initialize_layer_bitmap(label->bitmap);
    label->base.vtable = dynamic_label_vtable();
    label->base.rect = {label->base.vtable - 2, rect->coordinates, &label->base};
    label->refresh_text = refresh;
    label->font = font;
    label->style |= 1U;
    label->alignment = alignment;
    return label;
}

DynamicLabel* ConstructBitmapDynamicLabel(DynamicLabel* label, void*, const char* name, LayerEvent event,
                                                      const NativeRect* rect, const Bitmap* bitmap,
                                                      DynamicLabelText refresh, InterfaceFont* font, int alignment) {
    ConstructDynamicLabel(label, nullptr, name, event, rect, refresh, font, alignment);
    label->style &= ~1U;
    Bitmap assigned;
    assigned.flags = 0;
    AssignBitmap(&label->bitmap, nullptr, &assigned, bitmap);
    DestroyBitmap(&assigned, nullptr);
    return label;
}

void DrawDynamicLabel(DynamicLabel* label, void*, const NativeRect*) {
    const auto& rect = label->base.rect.coordinates;
    if (label->style & 1U) {
        ::dk::Graph_BmpFilledBox(
            backbuffer(), nullptr, nullptr, rect.x, rect.y, coordinate_end(rect.width, 1),
            coordinate_end(rect.height, 1), frame_colors()[1]);
    }
    if (label->bitmap.pixels || (label->bitmap.flags & 2U)) {
        DrawBitmap(&label->bitmap, nullptr, rect.x, rect.y);
    }
    label->refresh_text(&label->text);
    if (!label->text.length) return;
    const auto* font = label->font;
    const auto* string = label->text.data;
    int x = rect.x;
    switch (label->alignment) {
    case 0: break;
    case 1: {
        const int width = ::dk::Font_Width(string, font->index);
        x = coordinate_end(x, rect.width / 2 - width / 2 + 1);
        break;
    }
    case 2: {
        const int width = ::dk::Font_Width(string, font->index);
        x = coordinate_end(x, coordinate_difference(rect.width, width));
        break;
    }
    default: return;
    }
    ::dk::Font_XPrint(x, rect.y, string, 0, font->index,
                                               font->remap + font->remap_offset, nullptr, backbuffer());
}

void InitializeDynamicLabel(DynamicLabel* label, void*) {
    using Init = void (*)(Bitmap*, void*);
    reinterpret_cast<Init>(label->bitmap.rect.vtable[2])(&label->bitmap, nullptr);
}

void DynamicLabelObjectEvent(DynamicLabel* label, void*, Layer*, int event, mm_instant_ui::Mouse*) {
    if (event != 0xC) return;
    using Draw = void (*)(DynamicLabel*, void*, const NativeRect*);
    reinterpret_cast<Draw>(label->base.vtable[0x20 / 4])(label, nullptr, nullptr);
}

DynamicLabel* DeleteDynamicLabel(DynamicLabel* label, void*, unsigned flags) {
    DestroyBitmap(&label->bitmap, nullptr);
    DestroyString(&label->text);
    DestroyIObj(&label->base, nullptr);
    if (flags & 1U) DeleteObject(label);
    return label;
}

void DrawStaticLabel(StaticLabel* label, void*, const NativeRect*) {
    if (!(label->base.flags & 0x2000U)) return;
    const auto& rect = label->base.rect.coordinates;
    if (label->bitmap.pixels || (label->bitmap.flags & 2U)) {
        DrawBitmap(&label->bitmap, nullptr, rect.x, rect.y);
    }
    if (label->style & 1U) {
        ::dk::Graph_BmpFilledBox(
            backbuffer(), nullptr, nullptr, rect.x, rect.y, coordinate_end(rect.width, 1),
            coordinate_end(rect.height, 1), frame_colors()[1]);
    }
    if (!label->text.length) return;
    const auto* font = label->font;
    const auto* string = label->text.data;
    int x = rect.x;
    int y = rect.y;
    switch (label->alignment) {
    case 0:
        break;
    case 1: {
        const int height = ::dk::g_latin_fonts
            ? ::dk::font_slot_height(font->index)
            : ::dk::japanese_font_height_word();
        y = coordinate_end(y, rect.height / 2 - height / 2);
        const auto width = ::dk::Font_Width(string, font->index);
        x = coordinate_end(x, rect.width / 2 - width / 2);
        break;
    }
    case 2: {
        const auto width = ::dk::Font_Width(string, font->index);
        x = coordinate_end(x, coordinate_difference(rect.width, width));
        break;
    }
    default:
        return;
    }
    ::dk::Font_XPrint(x, y, string, 0, font->index,
                                               font->remap + font->remap_offset, nullptr, backbuffer());
}

void InitStaticLabel(StaticLabel* label, void*) {
    using Init = void (*)(Bitmap*, void*);
    reinterpret_cast<Init>(label->bitmap.rect.vtable[2])(&label->bitmap, nullptr);
}

void SetStaticLabelText(StaticLabel* label, void*, const char* title) {
    String assigned;
    AssignString(&label->text, nullptr, &assigned, title);
    DestroyString(&assigned);
    redraw_static(label);
}

void DestroyStaticLabel(StaticLabel* label, void*) {
    DestroyBitmap(&label->bitmap, nullptr);
    DestroyString(&label->text);
    DestroyIObj(&label->base, nullptr);
}

StaticLabel* DeleteStaticLabel(StaticLabel* label, void*, unsigned flags) {
    DestroyStaticLabel(label, nullptr);
    if (flags & 1U) DeleteObject(label);
    return label;
}

int LoadBitmapPixels(TILE_BITMAP* bitmap, const char* filename, const char* directory) {
    char path[0x104];
    ::dk::Utils_MakeFN(
        path, ::dk::tactics_save_state.interface_directory, directory, filename,
        original_data::str_00612D98, original_data::str_00612D94);
    bitmap->pixels = nullptr;
    std::uint8_t* pixels;
    int width, height, depth;
    const auto error = ::dk::BMP_Read(
        path, &pixels, nullptr, &width, &height, &depth);
    if (error) {
        log_location(original_data::str_00612D9C, 0x46);
        tlog(1, original_data::str_00612DCC, path, static_cast<int>(error));
        return 0;
    }
    if (depth != 8) {
        log_location(original_data::str_00612DEC, 0x4D);
        tlog(1, original_data::str_00612E1C, path);
        return 0;
    }
    if (!::dk::Graph_BmpCreate(bitmap, width, height, pixels)) {
        log_location(original_data::str_00612E38, 0x54);
        tlog(1, original_data::str_00612E68, path);
        return 0;
    }
    return 1;
}

TILE_BITMAP* LoadBitmapListEntry(BitmapList* list, void*, const char* filename) {
    auto* entry = list->first;
    while (entry && ::_stricmp(filename, entry->filename.data) != 0) {
        entry = entry->next;
    }
    if (!entry) {
        entry = static_cast<BitmapListEntry*>(AllocateObject(sizeof(BitmapListEntry)));
        if (!entry) Debug_Assert(0x2B, original_data::str_00612BCC, original_data::str_00612BC8);

        entry->vtable = list_node_vtable();
        entry->next = nullptr;
        entry->previous = nullptr;
        entry->filename = {};
        entry->vtable = bitmap_entry_vtable();
        String assigned;
        AssignString(&entry->filename, nullptr, &assigned, filename);
        DestroyString(&assigned);
        entry->flags &= ~1U;

        if (!LoadBitmapPixels(&entry->bitmap, filename, list->directory)) entry->flags |= 1U;
        if (list->first) {
            entry->next = list->first;
            list->first->previous = entry;
        } else {
            list->last = entry;
        }
        list->first = entry;
        ++list->count;
    }
    // Failed reads are cached as well; the returned descriptor is borrowed.
    return entry->flags & 1U ? nullptr : &entry->bitmap;
}

void DestroyBitmapList(BitmapList* list, void*) {
    while (auto* entry = list->first) {
        if (entry->previous) entry->previous->next = entry->next;
        else list->first = entry->next;
        if (entry->next) entry->next->previous = entry->previous;
        else list->last = entry->previous;
        entry->next = nullptr;
        entry->previous = nullptr;
        --list->count;
        using DeleteEntry = BitmapListEntry* (*)(BitmapListEntry*, void*, unsigned);
        reinterpret_cast<DeleteEntry>(entry->vtable[0])(entry, nullptr, 1);
    }
}

void InitializeBitmap(Bitmap* bitmap, void*) {
    if (active_bitmap_list() && bitmap->filename.length != 0) {
        bitmap->pixels = LoadBitmapListEntry(active_bitmap_list(), nullptr, bitmap->filename.data);
    }
    const auto& source = bitmap->rect.coordinates;
    if (bitmap->pixels) {
        const int width = bitmap->pixels->width;
        if (source.width < 0 || static_cast<std::int64_t>(source.x) + source.width > width) {
            log_location(original_data::str_00612C20, 0x54);
            tlog(0x80, original_data::str_00612C54, bitmap->filename.data, source.x, source.width, width);
            bitmap->pixels = nullptr;
        }
    }
    if (bitmap->pixels) {
        const int height = bitmap->pixels->height;
        if (source.height < 0 || static_cast<std::int64_t>(source.y) + source.height > height) {
            log_location(original_data::str_00612C70, 0x59);
            tlog(0x80, original_data::str_00612CA4, bitmap->filename.data, source.y, source.height, height);
            bitmap->pixels = nullptr;
        }
    }
    if (source.x < 0 || source.y < 0) {
        log_location(original_data::str_00612CC0, 0x60);
        tlog(0x80, original_data::str_00612CF4, bitmap->filename.data, source.x, source.y);
        bitmap->pixels = nullptr;
    }
}

void DrawBitmap(const Bitmap* bitmap, void*, int x, int y) {
    draw_bitmap(*bitmap, x, y, nullptr, true);
}

void DrawBitmapClipped(const Bitmap* bitmap, void*, int x, int y, const NativeRect* clip) {
    draw_bitmap(*bitmap, x, y, clip, true);
}

void DrawBitmapAtPoint(const Bitmap* bitmap, void*, const NativePoint* point, const NativeRect* clip) {
    // Both bitmap branches in 005A73C0 call Graph_BmpCopy, unlike 005A7250.
    draw_bitmap(*bitmap, point->x, point->y, clip, false);
}

void DrawBitmapPoint(const Bitmap* bitmap, void*, const NativePoint* destination) {
    DrawBitmap(bitmap, nullptr, destination->x, destination->y);
}

void DrawBitmapExtent(const Bitmap* bitmap, void*, const NativePoint* destination,
                                  const NativePoint* size) {
    if (!bitmap->pixels) {
        if (!(bitmap->flags & 2U)) return;
        const auto remap = reinterpret_cast<std::uintptr_t>(bitmap->remap) + bitmap->remap_offset;
        // The pinned remap path passes the destination x in both coordinates.
        ::dk::Graph_BmpRemap(
            backbuffer(), nullptr, nullptr, destination->x, destination->x, size->x, size->y,
            reinterpret_cast<const std::uint8_t*>(remap));
        return;
    }
    const auto& source = bitmap->rect.coordinates;
    const auto blit = (bitmap->flags & 1U ? &::dk::Graph_BmpOverlay : &::dk::Graph_BmpCopy);
    blit(backbuffer(), nullptr, nullptr, destination->x, destination->y, bitmap->pixels,
         source.x, source.y, size->x, size->y);
}

void DrawBitmapSubrect(const Bitmap* bitmap, void*, const NativePoint* destination,
                                   const NativePoint* size, const NativePoint* offset) {
    if (!bitmap->pixels) return;
    const auto& source = bitmap->rect.coordinates;
    const auto blit = (bitmap->flags & 1U ? &::dk::Graph_BmpOverlay : &::dk::Graph_BmpCopy);
    blit(backbuffer(), nullptr, nullptr, destination->x, destination->y, bitmap->pixels,
         coordinate_end(source.x, offset->x), coordinate_end(source.y, offset->y), size->x, size->y);
}

Layer* ConstructIObj(Layer* object, void*, const char* name, LayerEvent event) {
    object->vtable = tree_vtable();
    object->parent = nullptr;
    object->child = nullptr;
    object->next = nullptr;
    object->name.data = nullptr;
    object->rect.vtable = rect_vtable();
    object->name.length = 0;
    object->name.capacity = 0;
    object->secondary_name.data = nullptr;
    object->secondary_name.length = 0;
    object->secondary_name.capacity = 0;
    object->vtable = layer_vtable<DeleteIObj, false>();
    object->rect.vtable = object->vtable - 2;
    object->rect.owner = object;
    object->rect.coordinates.height = 0;
    object->flags = default_object_flags();
    object->rect.coordinates.width = 0;
    object->rect.coordinates.y = 0;
    object->rect.coordinates.x = 0;
    object->event = event;

    String assigned;
    AssignString(&object->name, nullptr, &assigned, name);
    DestroyString(&assigned);
    object->field_44 = nullptr;
    return object;
}

Layer* ConstructEmptyIObj(Layer* object, void*) {
    object->vtable = layer_vtable<DeleteIObj, false>();
    object->next = object->child = object->parent = nullptr;
    object->rect = {object->vtable - 2, {}, object};
    object->flags = default_object_flags();
    object->event = nullptr;
    object->name = {};
    object->secondary_name = {};
    object->field_44 = nullptr;
    return object;
}

Layer* ConstructILayer(Layer* layer, void*, const char* name, LayerEvent event) {
    ConstructIObj(layer, nullptr, name, event);
    layer->vtable = layer_vtable<DeleteILayer, false>();
    layer->rect.vtable = layer->vtable - 2;
    volatile auto& flags = layer->flags;
    flags = flags | 0x4000U;
    flags = flags & ~0x10000U;
    return layer;
}

Layer* ConstructTILayer(Layer* layer, void*, const char* name, LayerEvent event,
                                  const NativeRect* rect, const Bitmap* source) {
    ConstructILayer(layer, nullptr, name, event);
    auto& derived = *reinterpret_cast<BitmapLayer*>(layer);
    initialize_layer_bitmap(derived.bitmap);
    const auto* table = layer_vtable<DeleteTILayer, true>();
    layer->rect.vtable = table - 2;
    layer->vtable = table;
    copy_rect(layer->rect.coordinates, rect->coordinates);

    Bitmap assigned;
    assigned.flags = 0; // Only the returned temporary's filename is used after assignment.
    AssignBitmap(&derived.bitmap, nullptr, &assigned, source);
    DestroyBitmap(&assigned, nullptr);

    volatile auto& flags = derived.flags;
    flags = flags & ~1U;
    layer->flags |= 0x4000U;
    flags = flags & ~2U;
    flags = flags & ~4U;
    return layer;
}

Layer* ConstructPlainTILayer(Layer* layer, void*, const char* name, LayerEvent event,
                                       const NativeRect* rect, int) {
    ConstructILayer(layer, nullptr, name, event);
    auto& derived = *reinterpret_cast<BitmapLayer*>(layer);
    initialize_layer_bitmap(derived.bitmap);
    layer->vtable = layer_vtable<DeleteTILayer, true>();
    layer->rect.vtable = layer->vtable - 2;
    copy_rect(layer->rect.coordinates, rect->coordinates);
    derived.flags = (derived.flags & ~6U) | 1U;
    return layer;
}

void DrawTILayer(Layer* layer, void*, const NativeRect* clip) {
    if (!(layer->flags & 0x2000U)) return;
    const auto& derived = *reinterpret_cast<const BitmapLayer*>(layer);
    const auto& rect = layer->rect.coordinates;
    if (derived.bitmap.pixels || (derived.bitmap.flags & 2U)) {
        if (clip) DrawBitmapClipped(&derived.bitmap, nullptr, rect.x, rect.y, clip);
        else DrawBitmap(&derived.bitmap, nullptr, rect.x, rect.y);
    } else if (derived.flags & 1U) {
        const Frame frame{rect.x, rect.y, coordinate_end(rect.x, rect.width),
                          coordinate_end(rect.y, rect.height)};
        if (derived.flags & 2U) draw_layer_button(frame);
        else if (derived.flags & 4U) draw_layer_frame(frame);
        else draw_bevel({frame.left, frame.top, coordinate_end(frame.right, -1),
                         coordinate_end(frame.bottom, -1)}, 0, true);
    }
    mm_instant_ui::object_draw(reinterpret_cast<mm_instant_ui::Object*>(layer), nullptr,
                              reinterpret_cast<const mm_instant_ui::Rect*>(clip));
}

void InitializeTILayer(Layer* layer, void* edx) {
    auto* bitmap = &reinterpret_cast<BitmapLayer*>(layer)->bitmap;
    using InitBitmap = void (*)(Bitmap*, void*);
    reinterpret_cast<InitBitmap>(bitmap->rect.vtable[2])(bitmap, edx);
}

static Layer* initialize_popup(Layer* layer, const NativePoint* size, InterfaceFont* font, const char* heading) {
    auto& popup = *reinterpret_cast<Popup*>(layer);
    popup.heading = {};
    layer->vtable = popup_table();
    layer->rect.vtable = layer->vtable - 2;
    const int width = size->x;
    const int height = size->y;
    const int x = coordinate_difference(320, width / 2);
    const int y = coordinate_difference(220, height / 2);
    layer->rect.coordinates = {x, y, width, height};
    String assigned;
    AssignString(&popup.heading, nullptr, &assigned, heading);
    DestroyString(&assigned);
    popup.font = font;
    popup.unused_position.vtable = MakeNativePoint(0, 0).vtable;
    popup.button_anchor = MakeNativePoint(coordinate_difference(coordinate_end(x, width), 12),
                                         coordinate_difference(coordinate_end(y, height), 12));
    for (auto& button : popup.buttons) button = nullptr;
    layer->flags |= 0x40000U;
    popup.previous_keys = popup_desktop_slot<GetDesktopKeys>(0x94)(popup_desktop(), nullptr);
    popup_desktop_slot<SetDesktopKeys>(0x90)(popup_desktop(), nullptr, nullptr);
    return layer;
}

Layer* ConstructPopup(Layer* layer, void*, const char* name, LayerEvent event,
                                const NativePoint* size, const Bitmap* background) {
    const auto rect = MakeNativeRect({});
    ConstructTILayer(layer, nullptr, name, event, &rect, background);
    return initialize_popup(layer, size, nullptr, nullptr);
}

Layer* ConstructTextPopup(Layer* layer, void*, const char* name, LayerEvent event,
                                     const NativePoint* size, InterfaceFont* font, const char* heading) {
    const auto rect = MakeNativeRect({});
    ConstructPlainTILayer(layer, nullptr, name, event, &rect, 0);
    reinterpret_cast<BitmapLayer*>(layer)->flags |= 2U;
    return initialize_popup(layer, size, font, heading);
}

void AddPopupButton(Layer* layer, void*, Layer* button, int slot) {
    auto& popup = *reinterpret_cast<Popup*>(layer);
    auto& bounds = button->rect.coordinates;
    if (!bounds.x && !bounds.y) {
        bounds.x = coordinate_difference(popup.button_anchor.x, bounds.width);
        bounds.y = coordinate_difference(popup.button_anchor.y, bounds.height);
        popup.button_anchor.x = bounds.x;
    }
    button->field_44 = layer;
    mm_instant_ui::object_add(reinterpret_cast<mm_instant_ui::Object*>(layer), nullptr,
                              reinterpret_cast<mm_instant_ui::Object*>(button));
    popup.buttons[slot] = button;
}

void DestroyPopup(Layer* layer, void*) {
    auto& popup = *reinterpret_cast<Popup*>(layer);
    layer->vtable = popup_table();
    layer->rect.vtable = layer->vtable - 2;
    popup_desktop_slot<SetDesktopKeys>(0x90)(popup_desktop(), nullptr, popup.previous_keys);
    DestroyString(&popup.heading);
    DestroyTILayer(layer, nullptr);
}

void DrawPopup(Layer* layer, void*, const NativeRect* clip) {
    popup_draw(reinterpret_cast<Popup*>(layer), nullptr, clip);
}

void UpdatePopupKey(Layer* layer, void*, Layer** route, DesktopKey* key) {
    popup_keys(reinterpret_cast<Popup*>(layer), nullptr, route, key);
}

void LocalizePopup(Layer* layer, void*) {
    popup_localize(reinterpret_cast<Popup*>(layer), nullptr);
}

Layer* DeletePopup(Layer* layer, void*, unsigned flags) {
    DestroyPopup(layer, nullptr);
    if (flags & 1U) DeleteObject(layer);
    return layer;
}

void DestroyIObj(Layer* object, void*) {
    DestroyString(&object->secondary_name);
    DestroyString(&object->name);
    object->vtable = tree_vtable();
}

void DestroyILayer(Layer* layer, void*) {
    DestroyIObj(layer, nullptr);
}

void DestroyTILayer(Layer* layer, void*) {
    DestroyBitmap(&reinterpret_cast<BitmapLayer*>(layer)->bitmap, nullptr);
    DestroyILayer(layer, nullptr);
}

Layer* DeleteIObj(Layer* object, void*, unsigned flags) {
    DestroyIObj(object, nullptr);
    if (flags & 1U) DeleteObject(object);
    return object;
}

Layer* DeleteILayer(Layer* layer, void*, unsigned flags) {
    DestroyILayer(layer, nullptr);
    if (flags & 1U) DeleteObject(layer);
    return layer;
}

Layer* DeleteTILayer(Layer* layer, void*, unsigned flags) {
    DestroyTILayer(layer, nullptr);
    if (flags & 1U) DeleteObject(layer);
    return layer;
}

Layer* ConstructBackdrop(void* storage, const char* name) {
    return ConstructILayer(static_cast<Layer*>(storage), nullptr, name, nullptr);
}

Layer* ConstructBitmapLayer(void* storage, const char* name, const char* background,
                            LayerRect bitmap, LayerRect layer) {
    String filename;
    ConstructString(&filename, nullptr, background);
    const auto bitmap_rect = MakeNativeRect(bitmap);
    Bitmap source;
    source.flags = 0; // Only the two initialized bits are copied by TIBitmap::operator=.
    ConstructBitmap(&source, nullptr, &filename, &bitmap_rect, 0);
    const auto layer_rect = MakeNativeRect(layer);
    auto* result = ConstructTILayer(static_cast<Layer*>(storage), nullptr, name, nullptr,
                                   &layer_rect, &source);
    DestroyBitmap(&source, nullptr);
    DestroyString(&filename);
    return result;
}

} // namespace dk::mm_instant
