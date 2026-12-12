#include "mm_instant_match.h"
#include "mm_instant_desktop.h"
#include "mm_instant_entry.h"
#include "mm_instant_chat_state.h"
#include "mm_instant_scenario.h"
#include "net_session.h"

#include "ai.h"
#include "debug.h"
#include "dk_globals.h"
#include "team.h"
#include "tlog.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dk {
namespace mm_instant {
struct Desktop;
}
namespace {

std::uint8_t& slot_flags(int slot) {
    return net_slots[slot].flags;
}

constexpr int kSlots = 8;
constexpr int kAutomaticColour = 8;
constexpr int kHuman = 1;
constexpr int kFirstComputer = 2;
constexpr int kLastComputer = 4;

std::uint8_t& human_slot_assignment() noexcept { return net_local_slot.side_start_bits; }
inline auto& collected_rules() noexcept { return ::dk::net_current_session.rules.options; }
inline auto& collected_credits() noexcept { return ::dk::net_current_session.rules.credits; }
inline auto& collected_tech_level() noexcept { return ::dk::net_current_session.rules.tech_level; }

constexpr std::uint32_t kDisableCheats = 0x0001;
constexpr std::uint32_t kApplyHandicap = 0x0008;
constexpr std::uint32_t kTeamsByGroup = 0x0010;
constexpr std::uint32_t kDisableFog = 0x0020;
constexpr std::uint32_t kDisableShroud = 0x0040;
constexpr std::uint32_t kUseDefaultUnits = 0x0080;
constexpr std::uint32_t kUseScenarioCredits = 0x1000;

inline auto& fog() noexcept { return ::dk::game_rule_flags[0]; }
inline auto& shroud() noexcept { return ::dk::game_rule_flags[1]; }
inline auto& cheats() noexcept { return ::dk::game_rule_flags[2]; }
inline auto& give_credits_disabled() noexcept { return ::dk::game_rule_flags[3]; }
inline auto& fixed_alliances() noexcept { return ::dk::game_rule_flags[4]; }
inline auto& use_default_units() noexcept { return ::dk::game_rule_flags[5]; }
inline auto& override_scenario_credits() noexcept { return ::dk::game_rule_flags[7]; }
inline auto& tech_level() noexcept { return ::dk::g_game_tech_override; }
inline std::int32_t& local_team() noexcept { return ::dk::g_viewing_team; }

inline auto& launch_transport() noexcept { return ::dk::g_launch_transport; }
inline std::int32_t& launch_mode() noexcept { return ::dk::g_video_state; }
inline auto& menu_desktop() noexcept { return ::dk::mm_instant::active_menu.desktop; }

inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
#ifdef DARKREIGN_RUNTIME_DATA
constexpr const auto* kSource = original_data::str_00602564;
#else
constexpr auto kSource = R"(D:\Dev\Projects\DarkReign\MultiMenu\mm_chat.cpp)";
#endif

template<class... Args>
void trace(int line, const char* format, Args... args) {
    trace_file() = kSource;
    trace_line() = line;
    tlog(0x1000, format, args...);
}

bool rule(std::uint32_t flag) {
    return (collected_rules() & flag) != 0;
}

int signed_bits(unsigned value, unsigned mask, int modulus) {
    const auto field = static_cast<int>(value & mask);
    return field >= modulus / 2 ? field - modulus : field;
}

int slot_type(int slot) {
    return net_slots[slot].flags & 7;
}

int slot_colour(int slot) {
    return net_slots[slot].color_bits & 0xF;
}

int slot_start(int slot) {
    return signed_bits(net_slots[slot].side_start_bits >> 4, 0xF, 16);
}

int slot_side(int slot) {
    return signed_bits(net_slots[slot].side_start_bits, 0xF, 16);
}

int slot_group(int slot) {
    return signed_bits(net_slots[slot].team_bits, 0x1F, 32);
}

int slot_at_start(int start) {
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_type(slot) != 0 && slot_start(slot) == start) return slot;
    }
    return -1;
}

void set_controller(int slot, int start, int controller) {
    const bool human = controller == kHuman;
    auto& team = teams()[start];
    team.type = team.controller = controller;

    const auto* name = Team_GetPlayerNameString(start);
    auto* destination = team.player_name;
    // 00549072 / 00549195: strncpy with a 16-byte bound (no forced terminator).
    bool end = false;
    for (std::size_t i = 0; i < 16; ++i) {
        destination[i] = end ? '\0' : name[i];
        end = destination[i] == '\0';
    }

    if (rule(kTeamsByGroup)) return;
    for (int other = 0; other < kSlots; ++other) {
        if (other == start) {
            teams()[start].relations[other] = 4;
        } else if (const int peer = slot_at_start(other); peer < 0) {
            teams()[start].relations[other] = 2;
        } else {
            teams()[start].relations[other] = human ? net_slots[slot].relations[peer]
                                                   : (slot_type(peer) == kHuman ? 1 : 4);
        }
    }
}

void set_group_relations(int slot, int start) {
    trace(0x1BE8, "Teams Being Used");
    for (int other = 0; other < kSlots; ++other) {
        if (other == start) {
            teams()[start].relations[other] = 4;
        } else if (const int peer = slot_at_start(other); peer < 0) {
            teams()[start].relations[other] = 2;
        } else {
            const auto group = slot_group(slot);
            const auto peer_group = slot_group(peer);
            const bool allied = group == peer_group;
            trace(0x1C08, "Start %d : Team %d - Start %d : Team %d : %s",
                  start, group, other, peer_group, allied ? "ALLIANCE" : "ENEMY");
            teams()[start].relations[other] = allied ? 4 : 1;
        }
    }
}

int starting_credits(int slot, int start) {
    std::int32_t base;
    if (rule(kUseScenarioCredits)) {
        base = mm_instant::selected_scenario.places[start].credits;
    } else {
        base = collected_credits();
    }
    if (!rule(kApplyHandicap)) return base;
    const unsigned handicap = net_slots[slot].handicap_bits & 0x3F;
    // x86 IMUL wraps before the signed divide, which truncates toward zero.
    const auto product = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(base) * handicap * 25U);
    return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(base) + static_cast<std::uint32_t>(product / 100));
}

} // namespace

void Mm_InstantPrepareMatch() {
    trace(0x1AF1, "Updating the Game");

    std::array<bool, kSlots> used_colours{};
    for (int team = 0; team < kSlots; ++team) {
        auto& record = teams()[team];
        record.type = record.controller = 0;
        record.player_name[0] = '\0';
    }

    fog() = !rule(kDisableFog);
    shroud() = !rule(kDisableShroud);
    cheats() = !rule(kDisableCheats);
    give_credits_disabled() = 0;
    use_default_units() = rule(kUseDefaultUnits);
    override_scenario_credits() = 1;
    fixed_alliances() = rule(kTeamsByGroup);
    tech_level() = collected_tech_level();

    // Explicit colours are reserved before any automatic colour is assigned.
    // The original also marked an array of occupied starts here, but never read it.
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_type(slot) != 0 && slot_colour(slot) != kAutomaticColour) {
            used_colours[slot_colour(slot)] = true;
        }
    }
    local_team() = signed_bits(human_slot_assignment() >> 4, 0xF, 16);

    for (int slot = 0; slot < kSlots; ++slot) {
        const int type = slot_type(slot);
        if (type == 0) continue;
        const int start = slot_start(slot);
        if (start == -1) Debug_Assert(0x1B24, kSource, "start != -1");

        if (type == kHuman) {
            set_controller(slot, start, kHuman);
        } else if (type >= kFirstComputer && type <= kLastComputer) {
            AI_FSMVariationSet(start, type - kFirstComputer);
            set_controller(slot, start, kFirstComputer);
        }

        const int colour = slot_colour(slot);
        if (colour != kAutomaticColour) {
            Team_SetColour(start, colour);
        } else {
            for (int candidate = 0; candidate < kSlots; ++candidate) {
                if (used_colours[candidate]) continue;
                Team_SetColour(start, candidate);
                used_colours[candidate] = true;
                break;
            }
        }

        const auto credits = starting_credits(slot, start);
        teams()[start].starting_credits = credits;
        Team_SetCredits(start, credits);
        teams()[start].side = slot_side(slot);
        if (rule(kTeamsByGroup)) set_group_relations(slot, start);
    }

    trace(0x1C1E, "Finished Updating the Game");
    net_kick_handler = nullptr;
    net_host_change_handler = nullptr;
    net_transfer_complete_handler = nullptr;
}

void Mm_InstantCommitMatch() {
    trace(0x852, "Launching");
    Mm_InstantPrepareMatch();

    const auto* previous = reinterpret_cast<void*>(::dk::mm_instant::chat_lobby.return_page);
    launch_transport() = previous && previous == ::dk::mm_instant::transport_pages.online_page ? 1
        : previous && previous == mm_instant::lan_setup_page ? 2
        : previous && previous == ::dk::mm_instant::transport_pages.internet_contact_page ? 4 : 0;
    launch_mode() = 2;
    auto* desktop = menu_desktop();
    desktop->result = 0;
    desktop->flags &= ~1U;
}

namespace mm_instant {

int LocalSlot() {
    return net_local_slot_number;
}

int IsLocalHost() {
    return ::dk::g_session_is_host;
}

int SlotType(int slot) {
    return slot_flags(slot) & 7;
}

std::int8_t SlotStart(int slot) {
    return static_cast<std::int8_t>(slot_start(slot));
}

std::uint8_t SlotClearance(int slot) {
    return static_cast<std::uint8_t>((slot_flags(slot) >> 4) & 3U);
}

int SlotForStart(int start) {
    for (int slot = 0; slot < kSlots; ++slot) {
        if (slot_start(slot) == start) return slot;
    }
    return -1;
}

int EmptySlot(int slot) {
    if (slot >= kSlots) Debug_Assert(0x4F, original_data::str_006109F8, original_data::str_00610A28);
    return SlotType(slot) == 0;
}

int HumanSlot(int slot) {
    if (slot >= kSlots) Debug_Assert(0x5B, original_data::str_006109F8, original_data::str_00610A28);
    return slot != -1 && SlotType(slot) == kHuman;
}

void SetSlotReady(int slot, int ready) {
    if (!IsLocalHost()) Debug_Assert(0x161, original_data::str_006109F8, original_data::str_00610A9C);
    auto& flags = slot_flags(slot);
    flags = static_cast<std::uint8_t>((flags & ~8U) | ((static_cast<unsigned>(ready) & 1U) << 3U));
}

void RequestLocalLaunch() {
    ::dk::g_session_launch_pending = 1;
    ::dk::g_session_changed = 0;
}

} // namespace mm_instant
} // namespace dk
