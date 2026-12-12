#pragma once

#include "anim_records.h"
#include "overlay_type_records.h"

#if defined(DARKREIGN_RUNTIME_DATA)
namespace dk {

// Sortdisp bucket and connected-series links are independent.
struct DISPLAY_ELEMENT {
    std::uint32_t flags, render_flags;
    std::int32_t x, y;
    StoredData<SPRITE> sprite;
    portmaster::LegacyRef<DISPLAY_ELEMENT> connected_next, connected_previous;
    portmaster::LegacyRef<DISPLAY_ELEMENT> next, previous;
};
DK_ASSERT_SIZE(DISPLAY_ELEMENT, 0x24);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, flags, 0x00);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, render_flags, 0x04);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, x, 0x08);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, y, 0x0C);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, sprite, 0x10);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, connected_next, 0x14);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, connected_previous, 0x18);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, next, 0x1C);
DK_ASSERT_OFFSET(DISPLAY_ELEMENT, previous, 0x20);

struct OVERLAY {
    std::int32_t owner_id;
    portmaster::LegacyRef<DISPLAY_ELEMENT> element, secondary_element;
    ANIM_ITERATOR animation, secondary_animation;
    std::int32_t type, team_color;
    std::int32_t tile_x, tile_y;
    std::int32_t x_extent, y_extent;
    std::int32_t frame;
    std::int32_t x, y;
    std::int32_t health;
    std::uint8_t explosion_handle[8];
    std::uint32_t unknown_0x7C;
    std::uint8_t hidden, pending_delete;
    std::uint8_t padding_0x82[2];
    portmaster::LegacyRef<OVERLAY> next, previous;
    portmaster::LegacyRef<OVERLAY> grid_next, grid_previous;
};
DK_ASSERT_SIZE(OVERLAY, 0x94);
DK_ASSERT_OFFSET(OVERLAY, owner_id, 0x00);
DK_ASSERT_OFFSET(OVERLAY, element, 0x04);
DK_ASSERT_OFFSET(OVERLAY, secondary_element, 0x08);
DK_ASSERT_OFFSET(OVERLAY, animation, 0x0C);
DK_ASSERT_OFFSET(OVERLAY, secondary_animation, 0x2C);
DK_ASSERT_OFFSET(OVERLAY, type, 0x4C);
DK_ASSERT_OFFSET(OVERLAY, team_color, 0x50);
DK_ASSERT_OFFSET(OVERLAY, tile_x, 0x54);
DK_ASSERT_OFFSET(OVERLAY, tile_y, 0x58);
DK_ASSERT_OFFSET(OVERLAY, x_extent, 0x5C);
DK_ASSERT_OFFSET(OVERLAY, y_extent, 0x60);
DK_ASSERT_OFFSET(OVERLAY, frame, 0x64);
DK_ASSERT_OFFSET(OVERLAY, x, 0x68);
DK_ASSERT_OFFSET(OVERLAY, y, 0x6C);
DK_ASSERT_OFFSET(OVERLAY, health, 0x70);
DK_ASSERT_OFFSET(OVERLAY, explosion_handle, 0x74);
DK_ASSERT_OFFSET(OVERLAY, unknown_0x7C, 0x7C);
DK_ASSERT_OFFSET(OVERLAY, hidden, 0x80);
DK_ASSERT_OFFSET(OVERLAY, pending_delete, 0x81);
DK_ASSERT_OFFSET(OVERLAY, next, 0x84);
DK_ASSERT_OFFSET(OVERLAY, previous, 0x88);
DK_ASSERT_OFFSET(OVERLAY, grid_next, 0x8C);
DK_ASSERT_OFFSET(OVERLAY, grid_previous, 0x90);

} // namespace dk
#endif
