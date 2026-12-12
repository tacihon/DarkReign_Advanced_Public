#include "igizone.h"
#include "dk_data.h"
#include "debug.h"
#include "video.h"

#include "dk_globals.h"

#include <algorithm>
#include <bit>

namespace dk {
namespace {

constexpr unsigned zone_capacity = 99;
static_assert(sizeof(igi_zones()) == zone_capacity * sizeof(IGI_ZONE));

IGI_ZONE* active_head_storage{};
inline auto& active_head() noexcept { return active_head_storage; }
IGI_ZONE* active_tail_storage{};
inline auto& active_tail() noexcept { return active_tail_storage; }


void require(bool condition, int line, const char* file, const char* expression) {
    if (!condition)
        ::dk::Debug_Assert(line, file, expression);
}

bool valid_index(int index) { return static_cast<unsigned>(index) < zone_capacity; }

IGI_ZONE* next(const IGI_ZONE& zone) { return zone.next; }
IGI_ZONE* previous(const IGI_ZONE& zone) { return zone.previous; }
IGI_ZoneHandler callback(const IGI_ZONE& zone) { return zone.handler; }

void clear_active() {
    while (auto* zone = active_head()) {
        active_head() = next(*zone);
        zone->previous = nullptr;
        zone->next = nullptr;
    }
    active_tail() = nullptr;
}

void activate(int index) {
    require(valid_index(index), 0x60, original_data::str_005E3648, original_data::str_005E3630);
    auto* zone = &igi_zones()[index];
    if (previous(*zone) || next(*zone)) return;
    if (active_tail()) {
        active_tail()->next = zone;
        zone->previous = active_tail();
        active_tail() = zone;
    } else {
        active_tail() = zone;
        active_head() = zone;
    }
    zone->update = 1;
}

void operate(int index, int operation) {
    const auto& zone = igi_zones()[index];
    if (zone.active) {
        if (const auto handler = callback(zone)) handler(operation);
    }
}

void reset_data() {
    for (auto& zone : igi_zones()) {
        zone.previous = nullptr;
        zone.next = nullptr;
    }
    active_head() = nullptr;
    active_tail() = nullptr;
    igi_zone_count() = 0;
}

} // namespace

void IGI_ZoneCreate(int index, int kind, std::uint16_t left, std::uint16_t top,
                               std::uint16_t right, std::uint16_t bottom, std::uint16_t flags,
                               IGI_ZoneHandler handler) {
    require(valid_index(index), 0x27, original_data::str_005E3418, original_data::str_005E3400);
    require(static_cast<unsigned>(kind) < 6, 0x28, original_data::str_005E3458, original_data::str_005E343C);
    const int max_x = std::max(639, Video_OffScreenXSize() - 1);
    const int max_y = std::max(479, Video_OffScreenYSize() - 1);
    require(left <= max_x, 0x29, original_data::str_005E3490, original_data::str_005E347C);
    require(top <= max_y, 0x2A, original_data::str_005E34C8, original_data::str_005E34B4);
    require(right <= max_x, 0x2B, original_data::str_005E3500, original_data::str_005E34EC);
    require(bottom <= max_y, 0x2C, original_data::str_005E3538, original_data::str_005E3524);
    require(left < right && top < bottom, 0x2D, original_data::str_005E356C, original_data::str_005E355C);
    auto& zone = igi_zones()[index];
    require(!previous(zone), 0x2E, original_data::str_005E35BC, original_data::str_005E3590);
    require(!next(zone), 0x2F, original_data::str_005E360C, original_data::str_005E35E0);

    zone = {};
    zone.index = index;
    zone.state = 0;
    zone.kind = kind;
    zone.left = left;
    zone.top = top;
    zone.right = right;
    zone.bottom = bottom;
    zone.update = 1;
    zone.handler = handler;
    zone.flags = flags;
    zone.active = 1;
    igi_zone_count() = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(igi_zone_count()) + 1U);
}

void IGI_RelocateZone(int index, std::uint16_t left, std::uint16_t top,
                      std::uint16_t right, std::uint16_t bottom) {
    auto& zone = igi_zones()[index];
    if (zone.kind == 1) {
        const int dx = left - zone.left;
        const int dy = top - zone.top;
        zone.text.x = static_cast<std::uint16_t>(zone.text.x + dx);
        zone.text.y = static_cast<std::uint16_t>(zone.text.y + dy);
        if (zone.text.editing) {
            zone.text.editor.x += dx;
            zone.text.editor.text_x += dx;
            zone.text.editor.y += dy;
        }
    }
    zone.left = left;
    zone.top = top;
    zone.right = right;
    zone.bottom = bottom;
    zone.update = 1;
}

void IGI_ClearActiveZones() {
    clear_active();
}

void IGI_ActivateZone(int index) {
    activate(index);
}

void IGI_DeActivateZone(int index) {
    require(valid_index(index), 0x81, original_data::str_005E3684, original_data::str_005E366C);
    auto* zone = &igi_zones()[index];
    auto* before = previous(*zone);
    if (!before && !next(*zone)) return;
    if (before) before->next = next(*zone);
    if (auto* after = next(*zone)) after->previous = before;
    if (active_head() == zone) active_head() = next(*zone);
    if (active_tail() == zone) active_tail() = previous(*zone);
    zone->next = nullptr;
    zone->previous = nullptr;
}

std::uint8_t IGI_IsZoneActive(int index) {
    const auto& zone = igi_zones()[index];
    return next(zone) || previous(zone); // Native does not test the list ends for a singleton.
}

int IGI_GetActiveZoneAt(int x, int y) {
    for (auto* zone = active_head(); zone; zone = next(*zone)) {
        if (zone->active && x >= zone->left && x <= zone->right && y >= zone->top && y <= zone->bottom)
            return zone->index;
    }
    return 0;
}

void IGI_DoZoneOperation(int index, int operation) {
    operate(index, operation);
}

void IGI_ActiveZoneOperation(int operation) {
    for (auto* zone = active_head(); zone; zone = next(*zone)) operate(zone->index, operation);
}

void IGI_ActiveZoneOperationReverse(int operation) {
    for (auto* zone = active_tail(); zone; zone = previous(*zone)) operate(zone->index, operation);
}

void IGI_AllZoneOperation(int operation) {
    for (const auto& zone : igi_zones()) {
        if (const auto handler = callback(zone)) handler(operation);
    }
}

void IGI_SetZoneEnabled(int index, int enabled) {
    require(valid_index(index), 0xFA, original_data::str_005E36C0, original_data::str_005E36A8);
    require(enabled == 0 || enabled == 1, 0xFB, original_data::str_005E3704, original_data::str_005E36E4);
    igi_zones()[index].active = static_cast<std::uint8_t>(enabled);
}

void IGI_ChangeZoneEnabled(int index, int enabled) {
    require(valid_index(index), 0x108, original_data::str_005E3740, original_data::str_005E3728);
    require(enabled == 0 || enabled == 1, 0x109, original_data::str_005E3784, original_data::str_005E3764);
    const auto value = static_cast<std::uint8_t>(enabled);
    for (auto& zone : igi_zones()) {
        if (zone.index != index && (zone.state != index || zone.active == value)) continue;
        if (const auto handler = callback(zone)) handler(enabled == 1 ? 3 : 4);
        zone.active = value;
        zone.update = 1;
    }
}

std::uint8_t IGI_ZoneEnabled(int index) {
    require(valid_index(index), 0x12C, original_data::str_005E37C0, original_data::str_005E37A8);
    return igi_zones()[index].active;
}

void IGI_SetLinkedZone(int index, int linked) {
    require(valid_index(index), 0x134, original_data::str_005E37FC, original_data::str_005E37E4);
    require(valid_index(linked), 0x135, original_data::str_005E3840, original_data::str_005E3820);
    auto& zone = igi_zones()[index];
    zone.state = linked;
    zone.active = 0;
}

void IGI_ClearLinkedZone(int index) {
    require(valid_index(index), 0x13F, original_data::str_005E387C, original_data::str_005E3864);
    igi_zones()[index].state = 0;
}

void IGI_SetUpdateForAllActives() {
    for (auto* zone = active_head(); zone; zone = next(*zone)) zone->update = 1;
}

void IGI_UseZoneGroup(int mask) {
    clear_active();
    for (int index = 0; index < static_cast<int>(zone_capacity); ++index) {
        if (igi_zones()[index].flags & mask) activate(index);
    }
}

void IGI_ResetZoneData() {
    reset_data();
}

void IGI_InitZone() {
    reset_data();
}

void IGI_CloseZone() {
    reset_data();
}

} // namespace dk
