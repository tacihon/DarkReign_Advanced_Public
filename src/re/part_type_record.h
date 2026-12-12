#pragma once

#include "dk_platform.h"

namespace dk {

inline constexpr std::uint32_t part_type_table_va = 0x00635748U;
inline constexpr std::uint32_t part_type_count_va = 0x005E3C08U;
inline constexpr int part_type_capacity = 600;

#if defined(DARKREIGN_RUNTIME_DATA)
struct SPRITE;
struct WEAPON_TYPE;
struct HEALTH_EXPLOSION;

struct PartDefinitionWeapon {
    StoredData<WEAPON_TYPE> type;
    int animation;
    int fire_frame;
};
DK_ASSERT_SIZE(PartDefinitionWeapon, 0x0C);
DK_ASSERT_OFFSET(PartDefinitionWeapon, animation, 0x04);
DK_ASSERT_OFFSET(PartDefinitionWeapon, fire_frame, 0x08);

struct PART_TYPE {
    char name[16];
    StoredData<SPRITE> sprite;
    int base_animation, stop_animation, firing_animation;
    PartDefinitionWeapon weapons[4];
    int weapon_count;
    unsigned rotation_speed, rotation_limit;
    int scan_delay;
    StoredData<HEALTH_EXPLOSION> health_explosions;
};
DK_ASSERT_SIZE(PART_TYPE, 0x64);
DK_ASSERT_OFFSET(PART_TYPE, sprite, 0x10);
DK_ASSERT_OFFSET(PART_TYPE, base_animation, 0x14);
DK_ASSERT_OFFSET(PART_TYPE, stop_animation, 0x18);
DK_ASSERT_OFFSET(PART_TYPE, firing_animation, 0x1C);
DK_ASSERT_OFFSET(PART_TYPE, weapons, 0x20);
DK_ASSERT_OFFSET(PART_TYPE, weapon_count, 0x50);
DK_ASSERT_OFFSET(PART_TYPE, rotation_speed, 0x54);
DK_ASSERT_OFFSET(PART_TYPE, rotation_limit, 0x58);
DK_ASSERT_OFFSET(PART_TYPE, scan_delay, 0x5C);
DK_ASSERT_OFFSET(PART_TYPE, health_explosions, 0x60);
#endif

} // namespace dk
