#pragma once

#include "part_type_record.h"

#if defined(DARKREIGN_RUNTIME_DATA)
namespace dk {

struct DISPLAY_ELEMENT;
struct EXPLOSION;
struct UNIT;

struct PART {
    StoredData<PART_TYPE> type;
    std::int32_t id;
    std::int32_t mode;
    std::uint32_t target_angle;
    std::byte unknown_0x10[0x1C];
    std::int32_t order;
    std::uint32_t order_angle;
    std::byte unknown_0x34[0x1C];
    StoredData<SPRITE> sprite;
    std::int32_t base_animation, stop_animation, firing_animation;
    std::uint8_t restored_display;
    std::byte unknown_0x61[3];
    portmaster::LegacyRef<DISPLAY_ELEMENT> element;
    std::uint32_t scan_countdown;
    std::int32_t animation_mode, animation, frame_fixed, animation_rate;
    std::uint32_t relative_angle, angle, rotation_time;
    struct Ammo {
        std::uint32_t remaining, ready_tick;
    } ammo[4];
    portmaster::LegacyRef<EXPLOSION> explosion;
    std::int32_t explosion_id, explosion_health;
    portmaster::LegacyRef<UNIT> owner;
    portmaster::LegacyRef<PART> next, previous;
};
DK_ASSERT_SIZE(PART, 0xC0);
DK_ASSERT_OFFSET(PART, type, 0x00);
DK_ASSERT_OFFSET(PART, id, 0x04);
DK_ASSERT_OFFSET(PART, mode, 0x08);
DK_ASSERT_OFFSET(PART, order, 0x2C);
DK_ASSERT_OFFSET(PART, order_angle, 0x30);
DK_ASSERT_OFFSET(PART, sprite, 0x50);
DK_ASSERT_OFFSET(PART, base_animation, 0x54);
DK_ASSERT_OFFSET(PART, stop_animation, 0x58);
DK_ASSERT_OFFSET(PART, firing_animation, 0x5C);
DK_ASSERT_OFFSET(PART, restored_display, 0x60);
DK_ASSERT_OFFSET(PART, element, 0x64);
DK_ASSERT_OFFSET(PART, scan_countdown, 0x68);
DK_ASSERT_OFFSET(PART, animation_mode, 0x6C);
DK_ASSERT_OFFSET(PART, animation, 0x70);
DK_ASSERT_OFFSET(PART, frame_fixed, 0x74);
DK_ASSERT_OFFSET(PART, animation_rate, 0x78);
DK_ASSERT_OFFSET(PART, relative_angle, 0x7C);
DK_ASSERT_OFFSET(PART, angle, 0x80);
DK_ASSERT_OFFSET(PART, rotation_time, 0x84);
DK_ASSERT_SIZE(PART::Ammo, 8);
DK_ASSERT_OFFSET(PART, ammo, 0x88);
DK_ASSERT_OFFSET(PART, explosion, 0xA8);
DK_ASSERT_OFFSET(PART, explosion_id, 0xAC);
DK_ASSERT_OFFSET(PART, explosion_health, 0xB0);
DK_ASSERT_OFFSET(PART, owner, 0xB4);
DK_ASSERT_OFFSET(PART, next, 0xB8);
DK_ASSERT_OFFSET(PART, previous, 0xBC);

} // namespace dk
#endif
