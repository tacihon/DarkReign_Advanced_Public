#pragma once

#include "dk_platform.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace dk {

// Fixed-width TEAM fields in the original table used by Team_SetTacticalAiDefaults
// and the three Team_SetDefault* operations. No other TEAM field is accessed.
inline constexpr std::int32_t tactical_team_count = 9;
struct TeamTacticalDefaults {
    std::int32_t autonomy;
    std::int32_t tenacity;
    std::int32_t self_preservation;
};
DK_ASSERT_SIZE(TeamTacticalDefaults, 0xC);
DK_ASSERT_OFFSET(TeamTacticalDefaults, autonomy, 0);
DK_ASSERT_OFFSET(TeamTacticalDefaults, tenacity, 4);
DK_ASSERT_OFFSET(TeamTacticalDefaults, self_preservation, 8);

inline std::byte* Team_TacticalDefaultsSlot(std::int32_t team) {
    constexpr portmaster::LegacyWord teams = 0x007611A0U;
    constexpr portmaster::LegacyWord stride = 0x274;
    constexpr portmaster::LegacyWord tactical = 0x254;
    static_assert(tactical + sizeof(TeamTacticalDefaults) <= stride);
    static_assert(teams >= kStandaloneDataBegin && teams + tactical_team_count * stride <= kStandaloneDataEnd);
    if (team < 0 || team >= tactical_team_count) throw std::out_of_range("Tactical TEAM index");
    return portmaster::EnginePlatform::current().memory().resolve(
        teams + static_cast<portmaster::LegacyWord>(team) * stride + tactical,
        sizeof(TeamTacticalDefaults));
}

inline void Team_StoreTacticalDefaults(std::int32_t team, std::int32_t tenacity,
                                       std::int32_t self_preservation, std::int32_t autonomy) {
    const TeamTacticalDefaults defaults{
        std::clamp(autonomy, 0, 2), std::clamp(tenacity, 0, 2), std::clamp(self_preservation, 0, 2)};
    std::memcpy(Team_TacticalDefaultsSlot(team), &defaults, sizeof(defaults));
}

} // namespace dk
#endif
