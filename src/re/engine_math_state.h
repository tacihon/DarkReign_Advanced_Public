#pragma once

#include "dk_platform.h"

#if defined(DARKREIGN_STANDALONE) && !defined(DARKREIGN_RUNTIME_DATA)
#include "dk_data.h"
#endif

namespace dk {
DK_GLOBAL(std::int32_t, next_id, 0x006441A8U)
DK_GLOBAL(std::uint32_t, random_non_sync_seed, 0x0070CB90U)
DK_GLOBAL(std::uint32_t, random_sync_seed, 0x0070CB94U)
DK_GLOBAL(volatile std::uint32_t, timer_cycles, 0x007275BCU)
#if defined(DARKREIGN_STANDALONE) && !defined(DARKREIGN_RUNTIME_DATA)
inline const auto& geom_cosines() noexcept { return original_data::geom_cosines; }
#else
DK_GLOBAL_ARRAY(float, geom_cosines, 1024, 0x005DA270U)
#endif
} // namespace dk
