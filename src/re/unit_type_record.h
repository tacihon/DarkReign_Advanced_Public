#pragma once

#include "dk_platform.h"

namespace dk {

inline constexpr std::uint32_t unit_type_table_va = 0x00644F28U;
inline constexpr std::uint32_t unit_type_count_va = 0x005E6EC0U;
inline constexpr int unit_type_capacity = 200;

#if defined(DARKREIGN_RUNTIME_DATA)
struct PART_TYPE;
struct SPRITE;

// Definition record only. Actor and part instances have separate layouts.
struct UNIT_TYPE {
    std::int32_t index;
    char name[0x40], label[0x40];
    std::uint8_t unknown_0x84[0x10];
    StoredData<SPRITE> first_sprite;
    std::uint8_t unknown_0x98[0x10];
    StoredData<SPRITE> second_sprite;
    std::uint8_t unknown_0xAC[0x48];
    std::int32_t map_level;
    std::uint8_t unknown_0xF8[4];
    std::int8_t defense;
    std::uint8_t unknown_0xFD[3];
    std::int32_t damage_scale;
    std::uint8_t damage_inset;
    std::uint8_t unknown_0x105[0x97];
    std::int32_t max_hp;
    std::uint8_t unknown_0x1A0[0x0E];
    std::uint8_t sight;
    std::uint8_t unknown_0x1AF[0xB35];
    std::uint32_t flags;
    std::uint8_t unknown_0xCE8[0x224];
    std::uint32_t garrison_damage_scale;
    std::uint8_t unknown_0xF10[0x70];
    std::uint32_t idle_delay_min, idle_delay_max;
    std::uint8_t unknown_0xF88[8];
    std::int32_t part_count;
    StoredData<PART_TYPE> part_types[3];
    std::uint8_t side;
    std::uint8_t unknown_0xFA1[0x27];
};
DK_ASSERT_SIZE(UNIT_TYPE, 0xFC8);
DK_ASSERT_OFFSET(UNIT_TYPE, index, 0x00);
DK_ASSERT_OFFSET(UNIT_TYPE, name, 0x04);
DK_ASSERT_OFFSET(UNIT_TYPE, label, 0x44);
DK_ASSERT_OFFSET(UNIT_TYPE, first_sprite, 0x94);
DK_ASSERT_OFFSET(UNIT_TYPE, second_sprite, 0xA8);
DK_ASSERT_OFFSET(UNIT_TYPE, map_level, 0xF4);
DK_ASSERT_OFFSET(UNIT_TYPE, defense, 0xFC);
DK_ASSERT_OFFSET(UNIT_TYPE, damage_scale, 0x100);
DK_ASSERT_OFFSET(UNIT_TYPE, damage_inset, 0x104);
DK_ASSERT_OFFSET(UNIT_TYPE, max_hp, 0x19C);
DK_ASSERT_OFFSET(UNIT_TYPE, sight, 0x1AE);
DK_ASSERT_OFFSET(UNIT_TYPE, flags, 0xCE4);
DK_ASSERT_OFFSET(UNIT_TYPE, garrison_damage_scale, 0xF0C);
DK_ASSERT_OFFSET(UNIT_TYPE, idle_delay_min, 0xF80);
DK_ASSERT_OFFSET(UNIT_TYPE, idle_delay_max, 0xF84);
DK_ASSERT_OFFSET(UNIT_TYPE, part_count, 0xF90);
DK_ASSERT_OFFSET(UNIT_TYPE, part_types, 0xF94);
DK_ASSERT_OFFSET(UNIT_TYPE, side, 0xFA0);
#endif

} // namespace dk
