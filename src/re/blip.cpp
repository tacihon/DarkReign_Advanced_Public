#include "blip.h"
#include "dk_data.h"
#include "debug.h"
#include "graph.h"
#include "tlog.h"

#include "dk_globals.h"
#include "dk_numeric.h"

#include <bit>

namespace dk {

struct BlipInstance {
    BlipForm* form;
    std::uint8_t finished;
    std::uint8_t reserved_05[3];
    float radius;
    int x, y;
    int repeats;
    BlipInstance* previous;
    BlipInstance* next;
};

namespace {

BlipInstance* blip_instances_storage{};
inline auto& blip_instances() noexcept { return blip_instances_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& blip_last_x() noexcept {
    static int value = original_data::blip_last_x_initial;
    return value;
}
inline auto& blip_last_y() noexcept {
    static int value = original_data::blip_last_y_initial;
    return value;
}
#else
int blip_last_x_storage = original_data::blip_last_x_initial;
inline auto& blip_last_x() noexcept { return blip_last_x_storage; }
int blip_last_y_storage = original_data::blip_last_y_initial;
inline auto& blip_last_y() noexcept { return blip_last_y_storage; }
#endif
inline const char*& blip_log_file() noexcept { return ::dk::g_trace_file; }
inline int& blip_log_line() noexcept { return ::dk::g_trace_line; }


void assert_native(bool condition, int line, const char* file, const char* expression) {
    if (!condition) ::dk::Debug_Assert(
        line, file, expression);
}

template<class Node>
void free_list(Node*& head) {
    auto* node = head;
    head = nullptr;
    while (node) {
        void* allocation = node;
        node = node->next;
        dk_free(&allocation);
    }
}

void free_instance(BlipInstance* instance) {
    if (instance->previous) instance->previous->next = instance->next;
    if (instance->next) instance->next->previous = instance->previous;
    if (instance == blip_instances()) blip_instances() = instance->next;
    void* allocation = instance;
    dk_free(&allocation);
}

void delete_finished_instances() {
    for (auto* instance = blip_instances(); instance;) {
        auto* next = instance->next;
        if (instance->finished == 1) free_instance(instance);
        instance = next;
    }
}

int color_component(int value) {
    return value < 0 ? 0 : value > 31 ? 31 : value;
}

int project_coordinate(int position, int view, int screen) {
    return std::bit_cast<int>(std::uint32_t(position) - std::uint32_t(view) + std::uint32_t(screen));
}

} // namespace

void Blip_FreeAllTypes() {
    free_list(blip_forms());
}

void Blip_FreeAllInstances() {
    free_list(blip_instances());
}

void Blip_FreeSingleInstance(BlipInstance* instance) {
    free_instance(instance);
}

void Blip_DeleteFinishedInstances() {
    delete_finished_instances();
}

BlipForm* Blip_AddNewType(int kind) {
    if (kind != 0) {
        blip_log_file() = original_data::str_005DB284;
        blip_log_line() = 0x9E;
        ::dk::tlog(1, original_data::str_005DB2A8, kind);
        return nullptr;
    }
    auto* form = static_cast<BlipForm*>(dk_malloc(sizeof(BlipForm)));
    if (!form) return nullptr;
    *form = {kind, 0x7C0A, 10, 100, 1, blip_forms()};
    blip_forms() = form;
    return form;
}

void Blip_FormCircleColor(BlipForm* form, int red, int green, int blue) {
    assert_native(form != nullptr, 0xC4, original_data::str_005DB2C8, original_data::str_005DB2C0);
    assert_native(form->kind == 0, 0xC5, original_data::str_005DB308, original_data::str_005DB2EC);
    form->color = (color_component(red) << 10) | (color_component(green) << 5) | color_component(blue);
}

void Blip_FormCircleLife(BlipForm* form, int life) {
    assert_native(form != nullptr, 0xD2, original_data::str_005DB334, original_data::str_005DB32C);
    assert_native(form->kind == 0, 0xD3, original_data::str_005DB374, original_data::str_005DB358);
    form->life = life > 0 ? life : 0;
}

void Blip_FormCircleSpeed(BlipForm* form, int speed) {
    assert_native(form != nullptr, 0xDC, original_data::str_005DB3A0, original_data::str_005DB398);
    assert_native(form->kind == 0, 0xDD, original_data::str_005DB3E0, original_data::str_005DB3C4);
    form->speed = speed > 1 ? speed : 1;
}

void Blip_FormCircleRepeats(BlipForm* form, int repeats) {
    assert_native(form != nullptr, 0xE6, original_data::str_005DB40C, original_data::str_005DB404);
    assert_native(form->kind == 0, 0xE7, original_data::str_005DB44C, original_data::str_005DB430);
    form->repeats = repeats > 1 ? repeats : 1;
}

int Blip_NewInstance(BlipForm* form, int x, int y) {
    assert_native(form != nullptr, 0xF4, original_data::str_005DB478, original_data::str_005DB470);
    auto* instance = static_cast<BlipInstance*>(dk_malloc(sizeof(BlipInstance)));
    if (!instance) return 0;
    instance->form = form;
    instance->finished = 0;
    if (form->kind == 0) {
        instance->radius = static_cast<float>(form->life);
        instance->x = x;
        instance->y = y;
        instance->repeats = form->repeats;
    }
    instance->next = blip_instances();
    instance->previous = nullptr;
    blip_instances() = instance;
    if (instance->next) instance->next->previous = instance;
    blip_last_x() = x;
    blip_last_y() = y;
    return 1;
}

void Blip_UpdateInstances() {
    for (auto* instance = blip_instances(); instance; instance = instance->next) {
        const auto* form = instance->form;
        if (form->kind != 0) continue;
        const int step = form->speed / -100;
        instance->radius = static_cast<float>(double(instance->radius) + step);
        // The original uses a signed test of the stored float bits.
        if (std::bit_cast<int>(instance->radius) <= 0) {
            instance->radius = static_cast<float>(form->life);
            instance->repeats = std::bit_cast<int>(std::uint32_t(instance->repeats) - 1U);
        }
        instance->finished = instance->repeats <= 0;
    }
    delete_finished_instances();
}

void Blip_DrawInstances(TILE_BITMAP* bitmap, const GRAPH_CLIP_RECT* clip,
                                   int screen_x, int screen_y, int view_x, int view_y) {
    const auto draw_circle = &::dk::Graph_BmpCircle;
    for (auto* instance = blip_instances(); instance; instance = instance->next) {
        const auto* form = instance->form;
        if (form->kind != 0) continue;
        const int color = rgb555_palette_indices[form->color];
        const int radius = ftol_low_word(instance->radius);
        draw_circle(bitmap, clip, nullptr, project_coordinate(instance->x, view_x, screen_x),
                    project_coordinate(instance->y, view_y, screen_y), radius, color);
    }
}

int Blip_GetLastBlipXY(int* x, int* y) {
    assert_native(x != nullptr, 0x17B, original_data::str_005DB4A0, original_data::str_005DB49C);
    assert_native(y != nullptr, 0x17C, original_data::str_005DB4C8, original_data::str_005DB4C4);
    if (blip_last_x() == -1 || blip_last_y() == -1) return 0;
    *x = blip_last_x();
    *y = blip_last_y();
    return 1;
}

void Blip_Init() {
    free_list(blip_instances());
    free_list(blip_forms());
    blip_last_x() = -1;
    blip_last_y() = -1;
}

void Blip_Close() {
    free_list(blip_instances());
    free_list(blip_forms());
}

} // namespace dk
