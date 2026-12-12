#pragma once

#include "dk_platform.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include <stdexcept>

namespace dk {

// Scenario-owned accesses to the engine's TEAM table. This view does not
// depend on the unresolved pointer-rich TEAM declarations.
struct ScenarioTeamFields {
    static constexpr portmaster::LegacyWord base = 0x007611A0U;
    static constexpr portmaster::LegacyWord stride = 0x274U;
    static constexpr int count = 9;
    static constexpr unsigned type = 0x00, group = 0x18, credits = 0x8C, override_credits = 0x90;
    static constexpr unsigned cpu = 0xD4, side = 0x10C, start_x = 0x24C, start_y = 0x250, unrestricted_side = 0x270;
    static_assert(base >= kStandaloneDataBegin && base + stride * count <= kStandaloneDataEnd);

    template<unsigned Offset>
    static std::int32_t& get(int team) {
        static_assert(Offset % alignof(std::int32_t) == 0 && Offset + sizeof(std::int32_t) <= stride);
        if (team < 0 || team >= count) throw std::out_of_range("Scenario TEAM index");
        return *portmaster::EnginePlatform::current().memory().get(portmaster::LegacyRef<std::int32_t>{
            base + stride * static_cast<portmaster::LegacyWord>(team) + Offset});
    }
};

} // namespace dk
#endif
