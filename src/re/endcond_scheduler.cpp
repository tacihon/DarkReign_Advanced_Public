#include "endcond.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include "engine_trace.h"
#include "genllist.h"
#include "scenario_team_fields.h"

#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>

namespace dk {
namespace {
DK_GLOBAL(int, condition_team_cursor, 0x005EA3A8U)
DK_GLOBAL(int, condition_tick_cursor, 0x005EA3ACU)
DK_GLOBAL(int, condition_process_all_teams, 0x0074D714U)
DK_GLOBAL_ARRAY(std::uint8_t, condition_mission_flags, 8, 0x00719258U)
DK_GLOBAL_ARRAY(StoredData<char>, condition_objective_names, 9, 0x00717A90U)

int add_ticks(int value, unsigned delta) {
    return std::bit_cast<int>(static_cast<unsigned>(value) + delta);
}
}

void __fastcall Endcond_Init() {
    DK_HIT(Endcond_Init);
    for (int team = 0; team < ScenarioTeamFields::count; ++team)
        if (condition_objective_names()[team] || Endcond_GetTree(team, false) || Endcond_GetTree(team, true))
            throw std::logic_error("Close the active condition state before initializing");
    condition_team_cursor() = 0;
    condition_tick_cursor() = 0;
    std::fill_n(condition_mission_flags(), 8, std::uint8_t{});
    Endcond_ResetDeadItems();
}

int __fastcall Endcond_CheckEndCond(int* team) {
    DK_HIT(Endcond_CheckEndCond);
    const auto selected = condition_team_cursor();
    if (!team || selected < 0 || selected >= ScenarioTeamFields::count)
        throw std::invalid_argument("Invalid scenario condition dispatch");
    const auto tick = add_ticks(condition_tick_cursor(), 1);
    int result = 0;
    const bool fsm = add_ticks(tick, 2) % 4 == 0;
    if ((tick % 4 == 0 || fsm) && (condition_process_all_teams() || ScenarioTeamFields::get<4>(selected)))
        result = Endcond_ProcessCondTree(Endcond_GetTree(selected, fsm), selected, fsm);
    // Keep the scheduler at the same tick if the native tree preflight refuses.
    condition_tick_cursor() = tick;
    *team = selected;
    if (fsm) condition_team_cursor() = (selected + 1) % ScenarioTeamFields::count;
    return result;
}

void __fastcall Endcond_InitStates() {
    DK_HIT(Endcond_InitStates);
    auto& platform = portmaster::EnginePlatform::current();
    auto& memory = platform.memory();
    const auto stamp = platform.milliseconds();
    std::array<std::array<END_STATE*, 2>, ScenarioTeamFields::count> states{};
    for (int team = 0; team < ScenarioTeamFields::count; ++team) {
        for (int kind = 0; kind < 2; ++kind) {
            auto* tree = Endcond_GetTree(team, kind != 0);
            if (!tree || !tree->states) continue;
            const auto* head = tree->states->head.get();
            if (!head || tree->current != 1)
                throw std::logic_error("Invalid initial condition tree state");
            auto* first = memory.get(portmaster::LegacyRef<END_STATE>{head->data_word});
            if (kind == 1 && ScenarioTeamFields::get<ScenarioTeamFields::type>(team) == 2 &&
                first->unknown_0x24[0] && !portmaster::load_word(first->unknown_0x24 + 0x10))
                throw std::logic_error("Native condition runtime cannot start or switch AIP");
            Endcond_PreflightStateAt(first, team, stamp);
            states[team][kind] = first;
        }
    }
    for (int team = 0; team < ScenarioTeamFields::count; ++team)
        for (int kind = 0; kind < 2; ++kind)
            if (auto* first = states[team][kind]) {
                const auto* tree = Endcond_GetTree(team, kind != 0);
                GLL_First(tree->states.get());
                Endcond_EnterStateAt(first, team, stamp);
                Endcond_MarkInitialStateDeadItems(first);
            }
}
}
#endif
