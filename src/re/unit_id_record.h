#pragma once

#include "dk_platform.h"

namespace dk {

struct UNIT;

#if defined(DARKREIGN_RUNTIME_DATA)
// This is a weak actor reference paired with the legacy actor ID, not an
// entry in the numeric ID allocator or an owning handle to a UNIT.
struct UNIT_ID {
    portmaster::LegacyRef<UNIT> pointer;
    std::int32_t id;
};
DK_ASSERT_SIZE(UNIT_ID, 8);
DK_ASSERT_OFFSET(UNIT_ID, pointer, 0);
DK_ASSERT_OFFSET(UNIT_ID, id, 4);
#endif

} // namespace dk
