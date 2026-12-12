#pragma once

#include "dk_platform.h"

namespace dk {
using IGI_ZoneHandler = void (__fastcall*)(int operation);

#pragma pack(push, 1)
struct IGI_ZONE {
    std::int32_t index;
    std::int32_t state;
    std::int32_t kind;
    std::uint16_t left, top, right, bottom, flags;
    std::uint8_t update, active;
#if defined(DARKREIGN_RUNTIME_DATA)
    portmaster::CallbackRef<IGI_ZoneHandler> handler;
#else
    void* handler;
#endif
    StoredData<void> data;
    StoredData<void> owner;
    std::uint8_t unknown_0x24[0x50];
};
#pragma pack(pop)
DK_ASSERT_SIZE(IGI_ZONE, 0x74);
DK_ASSERT_OFFSET(IGI_ZONE, index, 0x00);
DK_ASSERT_OFFSET(IGI_ZONE, state, 0x04);
DK_ASSERT_OFFSET(IGI_ZONE, kind, 0x08);
DK_ASSERT_OFFSET(IGI_ZONE, left, 0x0C);
DK_ASSERT_OFFSET(IGI_ZONE, flags, 0x14);
DK_ASSERT_OFFSET(IGI_ZONE, update, 0x16);
DK_ASSERT_OFFSET(IGI_ZONE, active, 0x17);
DK_ASSERT_OFFSET(IGI_ZONE, handler, 0x18);
DK_ASSERT_OFFSET(IGI_ZONE, data, 0x1C);
DK_ASSERT_OFFSET(IGI_ZONE, owner, 0x20);

DK_GLOBAL_ARRAY(IGI_ZONE, igi_zones, 98, 0x00743DACU)
DK_GLOBAL(std::int32_t, igi_zone_count, 0x00746A1CU)
} // namespace dk
