#include "ai.h"
#include "dk_data.h"
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif
#include "debug.h"
#include "grassfire.h"
#include "igievnt.h"
#include "net.h"
#include "save.h"
#include "saveget.h"
#include "stratmap.h"
#include "tlog.h"
#include "unitmisc.h"

#include "aibuild.h"
#include "ai_match.h"
#include "ai_parts.h"
#include "ai_team.h"
#include "aip.h"
#include "build.h"
#include "dk_globals.h"
#include "id.h"
#include "iterate.h"
#include "linklist.h"
#include "random.h"
#include "schedule.h"
#include "team.h"
#include "unitact.h"
#include "unitmove.h"
#include "utils.h"

#include <bit>
#include <algorithm>
#include <cstring>

namespace dk {

namespace {

int ai_initialized_storage{};
inline auto& ai_initialized() noexcept { return ai_initialized_storage; }
int forces_initialized_storage{};
inline auto& forces_initialized() noexcept { return forces_initialized_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& forces_iteration_team() noexcept {
    static int value = original_data::forces_iteration_team_initial;
    return value;
}
#else
int forces_iteration_team_storage = original_data::forces_iteration_team_initial;
inline auto& forces_iteration_team() noexcept { return forces_iteration_team_storage; }
#endif
SPECIAL_FORCES* forces_iteration_group_storage{};
inline auto& forces_iteration_group() noexcept { return forces_iteration_group_storage; }
C_LINKED_LIST special_forces_storage{};
inline auto& special_forces() noexcept { return special_forces_storage; }
int force_unit_cursor_storage{};
inline auto& force_unit_cursor() noexcept { return force_unit_cursor_storage; }
int force_group_cursor_storage{};
inline auto& force_group_cursor() noexcept { return force_group_cursor_storage; }
int aip_initialized_storage{};
inline auto& aip_initialized() noexcept { return aip_initialized_storage; }
int fsm_initialized_storage{};
inline auto& fsm_initialized() noexcept { return fsm_initialized_storage; }
int ai_enabled_storage[9]{};
inline auto& ai_enabled() noexcept { return ai_enabled_storage; }
AiFsmChoice fsm_choices_storage[9]{};
inline auto& fsm_choices() noexcept { return fsm_choices_storage; }
inline const char*& ai_trace_file() noexcept { return ::dk::g_trace_file; }
inline int& ai_trace_line() noexcept { return ::dk::g_trace_line; }


template<class... Args>
void trace(int level, int line, const char* file, const char* message, Args... args) {
    ai_trace_file() = file;
    ai_trace_line() = line;
    ::dk::tlog(level, message, args...);
}

void require(bool valid, int line, const char* file, const char* condition) {
    if (!valid) {
        ::dk::Debug_Assert(line, file, condition);
    }
}

bool valid_team(int index) { return index >= 0 && index < 9; }

bool ai_team(int index) {
    require(valid_team(index), 0x25B, original_data::str_005EBE5C, original_data::str_005EBE34);
    return strategy_map()->teams[index] && teams()[index].type == 2;
}

bool enabled(int index) {
    require(valid_team(index), 0x267, original_data::str_005EBEA4, original_data::str_005EBE7C);
    return ai_team(index) && ai_enabled()[index] == 1;
}

void decrement_construction(int team, int kind) {
    AIBuild_ConstructionEnd(team, kind);
}

void decrement_upgrade(BUILDING* building, int line, const char* file, const char* condition) {
    auto* upgrade = building->type->upgrade;
    require(upgrade != nullptr, line, file, condition);
    decrement_construction(building->team, upgrade->prerequisite_id);
}

void subtract(int& value, int amount) {
    value = std::bit_cast<int>(static_cast<unsigned>(value) - static_cast<unsigned>(amount));
}

bool multiplayer() {
    return ::dk::NET_multiplay() != 0;
}

void delete_force(SPECIAL_FORCES* group) {
    require(group != nullptr, 0x5FC, original_data::str_005EC9F8, original_data::str_005EC9F4);
    C_Linked_List_Remove_Data(&special_forces(), group);
    C_Linked_List_Empty(&group->units);
    void* allocation = group;
    dk_free(&allocation);
    forces_iteration_team() = -1;
    forces_iteration_group() = nullptr;
}

UNIT* unit_by_id(int id) {
    return ::dk::Units_IdToUnitPtr(id, -1);
}

UNIT* force_unit(SPECIAL_FORCES* group, int index) {
    const auto id = reinterpret_cast<std::intptr_t>(C_Linked_List_Return_Data_By_Number(&group->units, index));
    return unit_by_id(static_cast<int>(id));
}

SPECIAL_FORCES* force_group(int index) {
    return static_cast<SPECIAL_FORCES*>(C_Linked_List_Return_Data_By_Number(&special_forces(), index));
}

void subtract_force_unit(int id) {
    if (auto* group = AI_IsSpecialForce(id)) {
        C_Linked_List_Remove_Data(&group->units, reinterpret_cast<void*>(static_cast<std::intptr_t>(id)));
    }
    forces_iteration_team() = -1;
    forces_iteration_group() = nullptr;
}

void assign_morph_target(UNIT* unit) {
    if (unit->type->flags & 2U) {
        for (auto* overlay = overlay_head(); overlay; overlay = overlay->next) {
            auto* type = &overlay_types()[overlay->type];
            if (type->flags & 1U) {
                Units_DoMorphOverlay(unit, type);
                break;
            }
        }
    }
    if (!(unit->type->flags & 4U)) return;
    for (int index = 0; index < 8; ++index) {
        if (Team_GetRelation(unit->team, index) != 1) continue;
        ITERATOR iterator{};
        Iterate_UnitInit(&iterator, index, 0, 6);
        while (auto* candidate = Iterate_UnitNext(&iterator)) {
            if (candidate->type->flags & 8U) {
                Units_DoMorphUnit(unit, candidate->type, index);
                return;
            }
        }
    }
}

} // namespace

int AI_MakeFilename(char* output, const char* name) {
    const auto access = &::_access;
    Utils_MakeFN(output, ::dk::scenario_paths.directory, nullptr, nullptr, name, nullptr);
    if (access(output, 0) != -1) return 1;
    Utils_MakeFN(output, ::dk::tactics_save_state.ai_directory, nullptr, nullptr, name, nullptr);
    if (access(output, 0) != -1) return 1;
    *output = '\0';
    return 0;
}

STRATEGY_MAP* AI_GetMap() {
    return strategy_map();
}

void AI_PartIntoTeam(UNIT* unit) {
    trace(0x100, 0xA1, original_data::str_005EB800, original_data::str_005EB820, static_cast<int>(unit->team), unit->id);
    if (AI_IsSpecialForcePtr(unit)) {
        unit->behavior[0] = unit->default_behavior[0] = 0;
        unit->behavior[2] = unit->default_behavior[2] = 0;
        unit->behavior[1] = unit->default_behavior[1] = 2;
        trace(0x100, 0xB0, original_data::str_005EB838, original_data::str_005EB858, unit->id);
    } else {
        AI_UnitAppeared(unit);
    }
}

void AI_BuildingIntoTeam(BUILDING* building) {
    trace(0x100, 0xBE, original_data::str_005EB888, original_data::str_005EB8A8, building->team, building->id);
    AI_Parts_AddBuildingToTeam(building);
}

void AI_InitTeam(int index, int computer) {
    trace(0x100, 0xD1, original_data::str_005EB8C4, original_data::str_005EB8E4, index);
    auto* team = AI_Team_New(strategy_map(), index, computer);
    strategy_map()->teams[index] = team;
    require(team != nullptr, 0xD3, original_data::str_005EB918, original_data::str_005EB904);
    ITERATOR iterator{};
    Iterate_UnitInit(&iterator, index, 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) AI_PartIntoTeam(unit);
    Iterate_BuildInit(&iterator, index, 0);
    while (auto* building = Iterate_BuildNext(&iterator)) AI_BuildingIntoTeam(building);
}

void AI_Init() {
    trace(0x100, 0xF4, original_data::str_005EB938, original_data::str_005EB958);
    require(!ai_initialized(), 0xF9, original_data::str_005EB984, original_data::str_005EB96C);
    ai_initialized() = 1;
    strategy_map() = ::dk::Strategy_Map_New(
        (map_width() + 7) / 8, (map_height() + 7) / 8, 8);
    for (int index = 0; index < 9; ++index) {
        trace(0x100, 0x105, original_data::str_005EB9A4, original_data::str_005EB9C4, index, static_cast<int>(teams()[index].type == 2));
    }
    AIBuild_Init();
    AI_Match_Init();
    ::dk::Grassfire_Init(strategy_map()->field_0x24, strategy_map()->field_0x28);
    for (auto& value : ai_enabled()) value = 0;
    for (int index = 0; index < 9; ++index) {
        const auto controller = teams()[index].type;
        if (controller == 2) AI_InitTeam(index, 1);
        else if (controller == 1 && multiplayer()) AI_InitTeam(index, 0);
    }
    trace(0x100, 0x129, original_data::str_005EB9D8, original_data::str_005EB9F8);
    trace(0x100, 0x12A, original_data::str_005EBA24, original_data::str_005EBA44);
}

void AI_WarmBoot(int index) {
    trace(4, 0x140, original_data::str_005EBA58, original_data::str_005EBA78, index, timer_cycles());
    auto& state = teams()[index];
    require(state.type == 1, 0x144, original_data::str_005EBAB8, original_data::str_005EBA98);
    auto* team = strategy_map()->teams[index];
    require(team != nullptr, 0x146, original_data::str_005EBAE4, original_data::str_005EBAD8);
    ::dk::Units_ClearConstructQueue();
    ITERATOR iterator{};
    Iterate_BuildInit(&iterator, index, 0);
    while (auto* building = Iterate_BuildNext(&iterator)) {
        if (building->category == 2) {
            trace(4, 0x153, original_data::str_005EBB04, original_data::str_005EBB24);
            Build_Delete(building);
        } else if (building->category == 7) {
            trace(4, 0x158, original_data::str_005EBB50, original_data::str_005EBB70);
            Build_Delete(building);
        } else if (building->category == 6) {
            Build_CancelConstruction(building);
        }
    }
    Iterate_UnitInit(&iterator, index, 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) Units_SOrderStop(unit);
    state.type = 2;
    team->constructor_argument = 1;
    AI_EnableTeam(index);
    Iterate_UnitInit(&iterator, index, 0, 6);
    while (auto* unit = Iterate_UnitNext(&iterator)) AI_PartIntoTeam(unit);
    Iterate_BuildInit(&iterator, index, 0);
    while (auto* building = Iterate_BuildNext(&iterator)) AI_BuildingIntoTeam(building);
    require(team->spending == 0, 0x17B, original_data::str_005EBBC0, original_data::str_005EBB98);
    team->balances[0] = teams()[team->index].credits;
    AIBuild_CreditDistribute(index);
    ::dk::IGI_TriggerInterfaceEvent(2);
}

void AI_Close() {
    trace(0x100, 0x198, original_data::str_005EBBE0, original_data::str_005EBC00);
    if (ai_initialized()) {
        ai_initialized() = 0;
        if (strategy_map()) {
            ::dk::Strategy_Map_Delete(strategy_map());
            strategy_map() = nullptr;
            AIBuild_Close();
            AI_Match_Close();
        }
    } else {
        trace(2, 0x1AD, original_data::str_005EBC14, original_data::str_005EBC34);
    }
    ::dk::Grassfire_Trash();
    trace(0x100, 0x1B4, original_data::str_005EBC64, original_data::str_005EBC84);
}

void AI_VerifyUnitList(AI_TEAM* team) {
    require(team != nullptr, 0x1D7, original_data::str_005EBCA4, original_data::str_005EBC98);
    const int index = team->index;
    require(teams()[index].type == 2, 0x1D9, original_data::str_005EBCF0, original_data::str_005EBCC4);
    for (auto* node = team->lists[0].head; node; node = node->next) {
        const auto* unit = static_cast<const UNIT*>(node->data);
        require(unit != nullptr, 0x1E4, original_data::str_005EBD18, original_data::str_005EBD10);
        require(unit->team == index, 0x1E5, original_data::str_005EBD54, original_data::str_005EBD38);
        require(unit->id != -1, 0x1E6, original_data::str_005EBD84, original_data::str_005EBD74);
    }
}

void AI_Process() {
    for (int index = 0; index < 8; ++index) {
        auto* team = strategy_map()->teams[index];
        auto& state = teams()[index];
        if (!team || state.type != 2 || !enabled(team->index) || !strategy_map()->teams[index]->profile) continue;
        if (state.emp_active && !state.emp_cooldown) continue;
        AI_Team_Update_Team_Strategy(strategy_map(), index);
        AIBuild_TeamProcess(team);
    }
}

int AI_EnableTeam(int index) {
    require(valid_team(index), 0x240, original_data::str_005EBDCC, original_data::str_005EBDA4);
    if (!ai_team(index) || ai_enabled()[index]) return 0;
    ai_enabled()[index] = 1;
    return 1;
}

int AI_DisableTeam(int index) {
    require(valid_team(index), 0x24E, original_data::str_005EBE14, original_data::str_005EBDEC);
    if (!ai_team(index) || ai_enabled()[index] != 1) return 0;
    ai_enabled()[index] = 0;
    return 1;
}

int AI_IsAITeam(int index) {
    return ai_team(index);
}

int AI_IsEnabled(int index) {
    return enabled(index);
}

void AI_UnitAdd(UNIT* unit, BUILDING*) {
    if (teams()[unit->team].type != 2) return;
    decrement_construction(strategy_map()->teams[unit->team]->index, unit->type->prerequisite_id);
    AI_UnitAppeared(unit);
}

void AI_UnitAppeared(UNIT* unit) {
    if (!ai_initialized() || teams()[unit->team].type != 2) return;
    const auto log_unit = [unit](int line, const char* file, const char* message) {
        trace(0x100, line, file, message, static_cast<int>(unit->team), unit->id);
    };
    log_unit(0x2FD, original_data::str_005EBEC4, original_data::str_005EBEE4);
    unit->squad = nullptr;
    unit->resource_words[2] = 0;
    const bool armed = Units_Weapon_Used(unit->type, nullptr) != nullptr;
    unit->behavior[1] = unit->default_behavior[1] = armed ? 2U : 1U;
    unit->behavior[0] = unit->default_behavior[0] = 1;
    unit->behavior[2] = unit->default_behavior[2] = 1;
    if (unit->type->flags & 0x100U) {
        log_unit(0x318, original_data::str_005EBF00, original_data::str_005EBF20);
        AIBuild_UnassignedCCAdd(strategy_map()->teams[unit->team], unit);
    } else if (unit->type->resource_transport[0][0] || unit->type->resource_transport[1][0]) {
        log_unit(0x321, original_data::str_005EBF48, original_data::str_005EBF68);
        AIBuild_UnassignedTransportAdd(strategy_map()->teams[unit->team], unit);
    } else if (unit->category == 2) {
        log_unit(0x328, original_data::str_005EBFA4, original_data::str_005EBFC4);
    } else if (!armed && !(unit->type->flags & 0x10081U) && !unit->type->hold_slots) {
        log_unit(0x335, original_data::str_005EBFFC, original_data::str_005EC01C);
        assign_morph_target(unit);
        Units_SOrderAutomove(unit, 0);
    } else {
        log_unit(0x340, original_data::str_005EC048, original_data::str_005EC068);
        assign_morph_target(unit);
        AI_Parts_AddUnitToTeam(unit);
    }
}

void AI_UnitRemove(UNIT* unit) {
    if (!ai_initialized() || teams()[unit->team].type != 2) return;
    auto* team = strategy_map()->teams[unit->team];
    const auto log_unit = [unit](int line, const char* file, const char* message) {
        trace(0x100, line, file, message, static_cast<int>(unit->team), unit->id);
    };
    log_unit(0x35E, original_data::str_005EC090, original_data::str_005EC0B0);
    if (unit->type->flags & 0x100U) {
        log_unit(0x365, original_data::str_005EC0D0, original_data::str_005EC0F0);
        if (const int construction = std::bit_cast<int>(unit->resource_words[2])) {
            if (unit->resource_words[4]) {
                trace(0x100, 0x36D, original_data::str_005EC11C, original_data::str_005EC13C);
                AIBuild_ReservedAreaRemove(unit->team, std::bit_cast<int>(unit->resource_words[6]));
            } else {
                trace(0x100, 0x374, original_data::str_005EC180, original_data::str_005EC1A0);
                AIBuild_ConstructionEnd(unit->team, construction);
                AIBuild_ReservedAreaRemove(unit->team, std::bit_cast<int>(unit->resource_words[6]));
                AI_SpentCreditRefund(unit->team, nullptr, unit);
            }
        } else {
            trace(0x100, 0x386, original_data::str_005EC1D4, original_data::str_005EC1F4);
            AIBuild_UnassignedCCRemove(strategy_map()->teams[unit->team], unit);
        }
    } else if (unit->type->resource_transport[0][0] || unit->type->resource_transport[1][0]) {
        log_unit(0x38F, original_data::str_005EC220, original_data::str_005EC240);
        AIBuild_UnassignedTransportRemove(team, unit);
        AIBuild_AssignedTransportRemove(team, unit);
    } else if (unit->category == 2) {
        log_unit(0x399, original_data::str_005EC27C, original_data::str_005EC29C);
    } else {
        log_unit(0x39F, original_data::str_005EC2D8, original_data::str_005EC2F8);
        AI_Parts_SubtractUnitFromTeam(unit);
    }
}

void AI_UnitConstructing(UNIT* unit) {
    unit->resource_words[4] = 1;
}

void AI_UnitNotConstructing(UNIT* unit) {
    unit->resource_words[4] = 0;
}

void AI_BuildingCommenced(BUILDING* building, UNIT* builder) {
    if (teams()[building->team].type != 2) return;
    trace(0x100, 0x3CB, original_data::str_005EC324, original_data::str_005EC344, building->team, building->id);
    building->upgrade_words[0] = builder->resource_words[5];
    building->upgrade_words[1] = builder->resource_words[3];
}

void AI_BuildingCompleted(BUILDING* building) {
    if (teams()[building->team].type != 2) return;
    trace(0x100, 0x3E4, original_data::str_005EC370, original_data::str_005EC390, building->team, building->id);
    decrement_construction(building->team, building->type->prerequisite_id);
    AI_Parts_AddBuildingToTeam(building);
}

void AI_BuildingUpgradeCompleted(BUILDING* building) {
    if (teams()[building->team].type != 2) return;
    trace(0x100, 0x400, original_data::str_005EC3BC, original_data::str_005EC3DC, building->team, building->id);
    decrement_upgrade(building, 0x403, original_data::str_005EC434, original_data::str_005EC410);
}

void AI_BuildingRemove(BUILDING* building) {
    if (!ai_initialized()) return;
    auto* ai = strategy_map()->teams[building->team];
    if (teams()[building->team].type != 2) return;
    trace(0x100, 0x420, original_data::str_005EC454, original_data::str_005EC474, building->team, building->id);
    if (building->category == 6) {
        decrement_construction(building->team, building->product->prerequisite_id);
    }
    AI_Parts_SubtractBuildingFromTeam(building);
    AIBuild_ResourceProducerRemove(building->id);
    AIBuild_ResourceConsumerRemove(ai, building->id);
}

void AI_BuildingRemoveUnderConstruction(BUILDING* building) {
    if (!ai_initialized() || teams()[building->team].type != 2) return;
    trace(0x100, 0x447, original_data::str_005EC49C, original_data::str_005EC4BC, building->team, building->id);
    decrement_construction(building->team, building->type->prerequisite_id);
}

void AI_BuildingRemoveUnderUpgrade(BUILDING* building) {
    if (!ai_initialized() || teams()[building->team].type != 2) return;
    trace(0x100, 0x463, original_data::str_005EC4F4, original_data::str_005EC514, building->team, building->id);
    decrement_upgrade(building, 0x467, original_data::str_005EC56C, original_data::str_005EC548);
}

void AI_BuildingStalled(UNIT* unit) {
    if (teams()[unit->team].type != 2) return;
    auto* team = strategy_map()->teams[unit->team];
    trace(0x100, 0x481, original_data::str_005EC58C, original_data::str_005EC5AC, static_cast<int>(unit->team), unit);
    decrement_construction(unit->team, std::bit_cast<int>(unit->resource_words[2]));
    AIBuild_ReservedAreaRemove(unit->team, std::bit_cast<int>(unit->resource_words[6]));
    AI_SpentCreditRefund(unit->team, nullptr, unit);
    AIBuild_UnassignedCCAdd(team, unit);
    ::dk::Units_SOrderStop(unit);
    for (auto& word : std::span(unit->resource_words).subspan(2, 5)) word = 0;
}

void AI_SpentCreditSpend(int index, int account, int amount) {
    auto* team = strategy_map()->teams[index];
    require(team != nullptr, 0x4B4, original_data::str_005EC5DC, original_data::str_005EC5D0);
    auto& balances = team->balances;
    require(balances[0] >= amount, 0x4B5, original_data::str_005EC624, original_data::str_005EC5FC);
    require(account >= 0, 0x4B6, original_data::str_005EC654, original_data::str_005EC644);
    require(account < 32, 0x4B7, original_data::str_005EC694, original_data::str_005EC674);
    require(index >= 0, 0x4B8, original_data::str_005EC6C0, original_data::str_005EC6B4);
    require(index < 9, 0x4B9, original_data::str_005EC6F8, original_data::str_005EC6E0);
    if (account == 0) {
        AI_UnspentCreditRemove(team->index, amount);
    } else {
        subtract(balances[account], amount);
        subtract(balances[0], amount);
    }
}

void AI_SpentCreditRemove(int, BUILDING* building, int amount) {
    auto* team = strategy_map()->teams[building->team];
    if (!team || !team->constructor_argument) return;
    auto& spent = team->spending;
    require(spent >= amount, 0x4D8, original_data::str_005EC748, original_data::str_005EC718);
    subtract(spent, amount);
    if (building->category == 2 || (building->category >= 6 && building->category <= 7)) {
        auto& building_spent = building->upgrade_words[1];
        require(std::bit_cast<int>(building_spent) >= amount, 0x4E0, original_data::str_005EC78C, original_data::str_005EC768);
        building_spent -= static_cast<unsigned>(amount);
    } else {
        require(false, 0x4E6, original_data::str_005EC7B4, original_data::str_005EC7AC);
    }
}

void AI_SpentCreditRefund(int index, BUILDING* building, UNIT* builder) {
    auto* team = strategy_map()->teams[index];
    if (!team || !team->constructor_argument) return;
    int amount{};
    int account{};
    if (builder) {
        require(!building, 0x505, original_data::str_005EC7E0, original_data::str_005EC7D4);
        amount = std::bit_cast<int>(builder->resource_words[3]);
        account = std::bit_cast<int>(builder->resource_words[5]);
    } else if (building) {
        if (building->category == 2 || (building->category >= 6 && building->category <= 7)) {
            amount = std::bit_cast<int>(building->upgrade_words[1]);
            account = std::bit_cast<int>(building->upgrade_words[0]);
        }
    } else {
        require(false, 0x522, original_data::str_005EC808, original_data::str_005EC800);
        amount = index;
        account = index;
    }
    auto& spent = team->spending;
    require(spent >= amount, 0x526, original_data::str_005EC858, original_data::str_005EC828);
    subtract(spent, amount);
    if (amount) {
        if (account) {
            auto& balances = team->balances;
            const auto add = [amount](int& value) {
                value = std::bit_cast<int>(static_cast<unsigned>(value) + static_cast<unsigned>(amount));
            };
            add(balances[0]);
            add(balances[account]);
        } else {
            AIBuild_CreditAdd(index, amount);
        }
    }
}

void AI_UnspentCreditAdd(int team, int amount) {
    if (teams()[team].type == 2) AIBuild_CreditAdd(team, amount);
}

void AI_UnspentCreditRemove(int index, int amount) {
    auto* team = strategy_map()->teams[index];
    if (!team || !team->constructor_argument) return;
    require(team->balances[0] >= amount, 0x55A, original_data::str_005EC8A0, original_data::str_005EC878);
    AIBuild_CreditSubtract(index, amount);
}

int AI_UnspentCredits(int index) {
    auto* team = strategy_map()->teams[index];
    if (team && team->constructor_argument) return team->balances[0];
    return teams()[index].credits;
}

void AI_SpecialForcesInit() {
    if (forces_initialized()) trace(1, 0x59B, original_data::str_005EC8C0, original_data::str_005EC8E0);
    C_Linked_List_Init(&special_forces());
    forces_initialized() = 1;
}

void AI_SpecialForcesClose() {
    if (!forces_initialized()) {
        trace(1, 0x5AF, original_data::str_005EC91C, original_data::str_005EC93C);
        return;
    }
    while (special_forces().count) {
        auto* group = static_cast<SPECIAL_FORCES*>(C_Linked_List_Return_Data_By_Number(&special_forces(), 0));
        require(group != nullptr, 0x5B7, original_data::str_005EC974, original_data::str_005EC970);
        delete_force(group);
    }
    forces_initialized() = 0;
}

SPECIAL_FORCES* AI_SpecialForcesNew(int team, int id) {
    require(forces_initialized() != 0, 0x5D2, original_data::str_005EC9B0, original_data::str_005EC994);
    auto* group = static_cast<SPECIAL_FORCES*>(dk_malloc(sizeof(SPECIAL_FORCES)));
    require(group != nullptr, 0x5D6, original_data::str_005EC9D4, original_data::str_005EC9D0);
    if (id == -1) id = Id_New();
    else Id_Claim(id);
    group->id = id;
    group->team = team;
    group->state = -1;
    for (auto& argument : group->arguments) argument = 0;
    C_Linked_List_Init(&group->units);
    C_Linked_List_Add_Data(&special_forces(), group);
    return group;
}

void AI_SpecialForcesDelete(SPECIAL_FORCES* group) {
    delete_force(group);
}

void AI_SpecialForcesAdd(SPECIAL_FORCES* group, int id) {
    require(forces_initialized() != 0, 0x6BB, original_data::str_005ECAAC, original_data::str_005ECA90);
    require(group != nullptr, 0x6BC, original_data::str_005ECAD0, original_data::str_005ECACC);
    C_Linked_List_Add_Data(&group->units, reinterpret_cast<void*>(static_cast<std::intptr_t>(id)));
}

void AI_SpecialForcesAddPtr(SPECIAL_FORCES* group, UNIT* unit) {
    require(unit != nullptr, 0x6DF, original_data::str_005ECAF8, original_data::str_005ECAF0);
    AI_SpecialForcesAdd(group, unit->id);
}

void AI_SpecialForcesSubtract(int id) {
    subtract_force_unit(id);
}

void AI_SpecialForcesSubtractPtr(UNIT* unit) {
    require(unit != nullptr, 0x703, original_data::str_005ECB20, original_data::str_005ECB18);
    subtract_force_unit(unit->id);
}

SPECIAL_FORCES* AI_IsSpecialForcePtr(UNIT* unit) {
    require(unit != nullptr, 0x718, original_data::str_005ECB48, original_data::str_005ECB40);
    for (int i = 0; i < special_forces().count; ++i) {
        auto* group = force_group(i);
        require(group != nullptr, 0x720, original_data::str_005ECB6C, original_data::str_005ECB68);
        if (group->team == unit->team &&
            C_Linked_List_Already_In_List(&group->units,
                reinterpret_cast<void*>(static_cast<std::intptr_t>(unit->id)))) return group;
    }
    return nullptr;
}

SPECIAL_FORCES* AI_IsSpecialForce(int id) {
    auto* unit = unit_by_id(id);
    return unit ? AI_IsSpecialForcePtr(unit) : nullptr;
}

void AI_UnitRemoveFromSpecialForces(UNIT* unit) {
    auto* id = reinterpret_cast<void*>(static_cast<std::intptr_t>(unit->id));
    for (int i = 0; i < special_forces().count; ++i) C_Linked_List_Remove_Data_Multiple(&force_group(i)->units, id);
}

void AI_SpecialForcesGroupsIterateBegin(int team) {
    force_group_cursor() = 0;
    forces_iteration_team() = team;
}

SPECIAL_FORCES* AI_SpecialForcesGroupsIterateNext() {
    require(forces_iteration_team() != -1, 0x775, original_data::str_005ECBA8, original_data::str_005ECB8C);
    while (force_group_cursor() < special_forces().count) {
        auto* group = force_group(force_group_cursor());
        ++force_group_cursor();
        if (group->team == forces_iteration_team()) return group;
    }
    return nullptr;
}

void AI_SpecialForcesUnitsIterateBegin(SPECIAL_FORCES* group) {
    require(group != nullptr, 0x798, original_data::str_005ECBCC, original_data::str_005ECBC8);
    force_unit_cursor() = 0;
    forces_iteration_group() = group;
}

UNIT* AI_SpecialForcesUnitsIterateNext() {
    require(forces_iteration_group() != nullptr, 0x7A3, original_data::str_005ECC04, original_data::str_005ECBEC);
    if (force_unit_cursor() >= forces_iteration_group()->units.count) return nullptr;
    const auto index = force_unit_cursor()++;
    return force_unit(forces_iteration_group(), index);
}

int AI_SpecialForcesId(SPECIAL_FORCES* group) {
    require(group != nullptr, 0x7BA, original_data::str_005ECC28, original_data::str_005ECC24);
    return group->id;
}

SPECIAL_FORCES* AI_IdToSpecialForces(int id) {
    require(forces_initialized() != 0, 0x7CC, original_data::str_005ECC64, original_data::str_005ECC48);
    for (int i = 0; i < special_forces().count; ++i) {
        auto* group = force_group(i);
        require(group != nullptr, 0x7D7, original_data::str_005ECC88, original_data::str_005ECC84);
        if (group->id == id) return group;
    }
    return nullptr;
}

void AI_SpecialForcesTrigger(SPECIAL_FORCES* group, int left, int top, int right, int bottom) {
    require(forces_initialized() != 0, 0x7FA, original_data::str_005ECCC4, original_data::str_005ECCA8);
    require(group != nullptr, 0x7FB, original_data::str_005ECCE8, original_data::str_005ECCE4);
    const int width = right - left + 1;
    const int height = bottom - top + 1;
    group->state = width;
    group->arguments[0] = height;
    group->arguments[1] = left;
    group->arguments[2] = top;
    for (int i = 0; i < group->units.count; ++i) {
        if (auto* unit = force_unit(group, i)) {
            int x = left + Random_Sync(width);
            int y = top + Random_Sync(height);
            x = (std::min)((std::max)(x, 1), map_width() - 1);
            y = (std::min)((std::max)(y, 1), map_height() - 1);
            Units_SOrderMove(unit, x, y);
        }
    }
}

void AI_SpecialForcesRelease(SPECIAL_FORCES* group) {
    require(forces_initialized() != 0, 0x840, original_data::str_005ECD24, original_data::str_005ECD08);
    require(group != nullptr, 0x841, original_data::str_005ECD48, original_data::str_005ECD44);
    for (int i = 0; i < group->units.count; ++i) {
        if (auto* unit = force_unit(group, i)) {
            trace(0x100, 0x859, original_data::str_005ECD68, original_data::str_005ECD88,
                  unit->type->description, unit->id, static_cast<int>(unit->team), group->id);
            AI_UnitAppeared(unit);
        }
    }
    C_Linked_List_Empty(&group->units);
}

void AI_SpecialForcesGive(SPECIAL_FORCES* group, int team) {
    require(forces_initialized() != 0, 0x86F, original_data::str_005ECDC4, original_data::str_005ECDA8);
    require(group != nullptr, 0x870, original_data::str_005ECDE8, original_data::str_005ECDE4);
    for (int i = 0; i < group->units.count; ++i) {
        auto* unit = force_unit(group, i);
        if (!unit || unit->team == team) continue;
        trace(0x100, 0x88A, original_data::str_005ECE08, original_data::str_005ECE28,
              unit->type->description, unit->id, static_cast<int>(unit->team), team, group->id);
        ::dk::Units_GiveUnitToOtherTeam_Long(unit, team, 1);
    }
}

void AI_AIPInit() {
    if (aip_initialized()) trace(1, 0x951, original_data::str_005ECFD4, original_data::str_005ECFF4);
    C_Linked_List_Init(&loaded_aips());
    aip_initialized() = 1;
}

AIP* AI_AIPLoad(int, const char* name) {
    require(aip_initialized() != 0, 0x968, original_data::str_005ED034, original_data::str_005ED024);
    char filename[0x104]{};
    if (AI_MakeFilename(filename, name)) {
        trace(0x100, 0x970, original_data::str_005ED054, original_data::str_005ED074, filename);
        if (auto* aip = AIP_load_AIP(filename)) {
            C_Linked_List_Add_Data(&loaded_aips(), aip);
            trace(0x100, 0x976, original_data::str_005ED088, original_data::str_005ED0A8);
            return aip;
        }
    }
    trace(1, 0x97B, original_data::str_005ED0B4, original_data::str_005ED0D4, name);
    return nullptr;
}

void AI_AIPSwitch(int index, AIP* aip) {
    const int controller = teams()[index].type;
    if (controller != 2 && (controller != 1 || !multiplayer())) return;
    trace(0x100, 0x994, original_data::str_005ED100, original_data::str_005ED120, index, aip);
    AI_Team_Assign_AIP(strategy_map()->teams[index], aip);
    trace(0x100, 0x996, original_data::str_005ED138, original_data::str_005ED158);
}

void AI_AIPClose() {
    trace(0x100, 0x9A6, original_data::str_005ED168, original_data::str_005ED188);
    if (!aip_initialized()) {
        trace(1, 0x9AA, original_data::str_005ED19C, original_data::str_005ED1BC);
    } else {
        for (int i = 0; i < loaded_aips().count; ++i) {
            auto* aip = static_cast<AIP*>(C_Linked_List_Return_Data_By_Number(&loaded_aips(), i));
            require(aip != nullptr, 0x9B1, original_data::str_005ED1EC, original_data::str_005ED1E8);
            trace(0x100, 0x9B2, original_data::str_005ED20C, original_data::str_005ED22C, aip);
            AIP_Delete(aip);
        }
    }
    aip_initialized() = 0;
    trace(0x100, 0x9BB, original_data::str_005ED244, original_data::str_005ED264);
    C_Linked_List_Empty(&loaded_aips());
    trace(0x100, 0x9BE, original_data::str_005ED288, original_data::str_005ED2A8);
}

void AI_FSMInit() {
    require(!fsm_initialized(), 0xA6A, original_data::str_005ED580, original_data::str_005ED568);
    fsm_initialized() = 1;
    for (auto& choice : fsm_choices()) choice = {};
}

void AI_FSMNew() {
    require(fsm_initialized() != 0, 0xA84, original_data::str_005ED5B0, original_data::str_005ED5A0);
    for (auto& choice : fsm_choices()) {
        choice.variation = 0;
        for (auto*& name : choice.names) {
            if (name) dk_free(reinterpret_cast<void**>(&name));
        }
    }
}

void AI_FSMClose() {
    require(fsm_initialized() != 0, 0xA9C, original_data::str_005ED5E0, original_data::str_005ED5D0);
    for (auto& choice : fsm_choices()) {
        for (auto*& name : choice.names) {
            if (name) dk_free(reinterpret_cast<void**>(&name));
        }
    }
}

void AI_FSMAdd(int team, int option, const char* name) {
    auto*& slot = fsm_choices()[team].names[option];
    if (slot) dk_free(reinterpret_cast<void**>(&slot));
    slot = name ? dk_strdup(name) : nullptr;
}

const char* AI_FSMGetName(int team, int option) {
    return fsm_choices()[team].names[option];
}

void AI_FSMVariationSet(int team, int option) {
    require(option >= 0, 0xAC3, original_data::str_005ED610, original_data::str_005ED600);
    require(option < 3, 0xAC4, original_data::str_005ED648, original_data::str_005ED630);
    fsm_choices()[team].variation = option;
}

int AI_FSMVariationGet(int team) {
    return fsm_choices()[team].variation;
}

const char* AI_FSMGetSetVariationName(int team) {
    const auto& choice = fsm_choices()[team];
    return choice.names[choice.variation];
}

// Native entry is a one-byte return.
void AI_LogState() {}

namespace {

void save_block(int root, void* address, int type, unsigned size) {
    ::dk::Save_Block_(root, address, type, size);
}

void save_register(void (* routine)(void*), void* address) {
    routine(address);
}

void save_sortlist(SORTLIST* list, bool matching) {
    if (!list) return;
    const int type = matching ? 0x75 : 0x73;
    save_block(0, list, type - 1, sizeof(*list));
    Save_RegisterPointerArray(0, list->entries, static_cast<unsigned>(list->capacity),
                              static_cast<unsigned>(list->count), static_cast<unsigned>(type));
    for (int i = 0; i < list->count; ++i) {
        if (matching) require(list->entries[i] != nullptr, 0xB1B, original_data::str_005ED6B8, original_data::str_005ED6A0);
        else require(list->entries[i] != nullptr, 0xAFA, original_data::str_005ED680, original_data::str_005ED668);
        save_block(0, list->entries[i], type, sizeof(SORTLIST_ENTRY));
        if (matching) {
            auto* match = static_cast<SCHEDULE_MATCH*>(static_cast<SORTLIST_ENTRY*>(list->entries[i])->data);
            if (match) save_block(0, match, 0x86, sizeof(*match));
        }
    }
}

void save_matrix(int** matrix, unsigned row_bytes, int rows) {
    if (!matrix) return;
    for (int row = 0; row < rows; ++row) {
        save_block(0, matrix[row], 3, row_bytes);
    }
    Save_RegisterPointerArray(0, matrix, static_cast<unsigned>(rows), static_cast<unsigned>(rows), 3);
}

void save_squad(AI_SQUAD* squad) {
    if (!squad) return;
    save_block(0, squad, 0x29, sizeof(*squad));
    Save_GetUnitList(squad->units.head);
}

void save_grid(void*** grid, int element_type) {
    if (!grid) return;
    for (unsigned row = 0; row < strategy_map()->field_0x24; ++row) {
        for (unsigned column = 0; column < strategy_map()->field_0x28; ++column) {
            if (element_type == 0x76 && grid[row][column])
                save_block(0, grid[row][column], 0x76, sizeof(AITargetCell));
            else if (element_type == 0x29)
                save_squad(static_cast<AI_SQUAD*>(grid[row][column]));
        }
        const auto columns = strategy_map()->field_0x28;
        Save_RegisterPointerArray(0, grid[row], columns, columns, static_cast<unsigned>(element_type));
    }
    const auto rows = strategy_map()->field_0x24;
    Save_RegisterPointerArray(0, grid, rows, rows, 1);
}

void save_squad_list(C_LIST_CELL* head, bool save_squads) {
    for (auto* node = head; node; node = node->next) {
        save_block(0, node, 0x7B, sizeof(*node));
        if (save_squads) save_squad(static_cast<AI_SQUAD*>(node->data));
    }
}

void save_strategy_team(AI_TEAM* team, bool local) {
    save_block(0, team, 0x89, sizeof(*team));
    save_register(&::dk::Save_GetUnitList, team->lists[0].head);
    save_squad_list(team->lists[1].head, true);
    if (local) AI_SaveSquadList(team->lists[2].head, 1);
    else save_squad_list(team->lists[2].head, true);
    AI_SaveTargets(team);
    AI_SaveAIBuild(team);
    if (local) AI_SaveGridcellSquads(team->grid);
    else save_grid(team->grid, 0x29);
}

void save_strategy(bool local) {
    save_block(1, &strategy_map(), 0x8A, sizeof(strategy_map()));
    if (!strategy_map()) return;
    save_block(0, strategy_map(), 0x8B, sizeof(*strategy_map()));
    for (int index = 0; index < 9; ++index)
        if (auto* team = strategy_map()->teams[index]) save_strategy_team(team, local);
}

void save_account(AI_CONSTRUCTION_ACCOUNT* account) {
    if (!account) return;
    save_block(0, account, 0x7E, sizeof(*account));
    if (account->levels)
        save_block(0, account->levels, 0x7D, static_cast<unsigned>(account->count) * sizeof(*account->levels));
    for (int i = 0; i < account->count; ++i) {
        auto& level = account->levels[i];
        if (level.nodes) save_block(0, level.nodes, 0x87, static_cast<unsigned>(level.count) * sizeof(*level.nodes));
    }
}

void save_program(AI_CONSTRUCTION_PROGRAM* program) {
    if (!program) return;
    Save_RegisterPointerArray(0, program->accounts, std::size(program->accounts), std::size(program->accounts), 0x7E);
    for (auto* account : program->accounts) save_account(static_cast<AI_CONSTRUCTION_ACCOUNT*>(account));
}

void save_aips() {
    save_block(1, &loaded_aips(), 0x80, sizeof(loaded_aips()));
    for (auto* node = loaded_aips().head; node; node = node->next) {
        save_block(0, node, 0x81, sizeof(*node));
        auto* aip = static_cast<AIP*>(node->data);
        save_block(0, aip, 0x56, sizeof(*aip));
        save_program(aip->construction_program);
    }
}

void save_special_forces() {
    save_block(1, &special_forces(), 0x82, sizeof(special_forces()));
    for (auto* node = special_forces().head; node; node = node->next) {
        save_block(0, node, 0x83, sizeof(*node));
        auto* group = static_cast<SPECIAL_FORCES*>(node->data);
        save_block(0, group, 0x84, sizeof(*group));
        save_register(&::dk::Save_GetCLLDataNodes, group->units.head);
    }
}

using AiSprintf = int (*)(char*, const char*, ...);
AiSprintf ai_sprintf() { return &std::sprintf; }

int wrap_add(int first, int second) {
    return std::bit_cast<int>(static_cast<unsigned>(first) + static_cast<unsigned>(second));
}

int wrap_multiply(int first, int second) {
    return std::bit_cast<int>(static_cast<unsigned>(first) * static_cast<unsigned>(second));
}

void take_force_unit(SPECIAL_FORCES* group, UNIT* unit) {
    AI_Parts_SubtractUnitFromTeam(unit);
    const int id = unit->id;
    require(forces_initialized() != 0, 0x6BB, original_data::str_005ECAAC, original_data::str_005ECA90);
    require(group != nullptr, 0x6BC, original_data::str_005ECAD0, original_data::str_005ECACC);
    C_Linked_List_Add_Data(&group->units, reinterpret_cast<void*>(static_cast<std::intptr_t>(id)));
    if (group->state == -1) return;
    const auto offset = Random_Sync(group->state);
    int x = wrap_add(group->arguments[1], std::bit_cast<int>(offset));
    const auto offset_y = Random_Sync(group->arguments[0]);
    int y = wrap_add(group->arguments[2], std::bit_cast<int>(offset_y));
    x = (std::min)((std::max)(x, 1), map_width() - 1);
    y = (std::min)((std::max)(y, 1), map_height() - 1);
    Units_SOrderMove(unit, x, y);
}

void scripted_dump(int team) {
    trace(0x100, 0x8E4, original_data::str_005ECED0, original_data::str_005ECEF0);
    trace(0x100, 0x8E5, original_data::str_005ECEF4, original_data::str_005ECF14);
    auto* selected = strategy_map()->teams[team];
    char line[0x1060]{};
    char value[12]{};
    for (int row = 0; row < selected->rows; ++row) {
        line[0] = '\0';
        for (int column = 0; column < selected->columns; ++column) {
            ai_sprintf()(value, original_data::str_005ECF18, selected->targets[row][column]->field_38);
            auto* end = line + std::strlen(line);
            std::memcpy(end, value, std::strlen(value) + 1);
        }
        trace(0x100, 0x8F4, original_data::str_005ECF20, original_data::str_005ECF40, line);
    }
}

int strength_compare(int index, int percentage, bool greater) {
    if (greater) trace(0x100, 0x9D6, original_data::str_005ED2B8, original_data::str_005ED2D8, index, percentage);
    else trace(0x100, 0xA1F, original_data::str_005ED444, original_data::str_005ED464, index, percentage);
    const int own_strength = teams()[index].unit_count;
    bool found = false;
    int enemy_strength{};
    for (int candidate = 0; candidate < 9; ++candidate) {
        if (candidate == index || Team_GetRelation(candidate, index) != 1) continue;
        const int strength = teams()[candidate].unit_count;
        if (greater) trace(0x100, 0x9E7, original_data::str_005ED310, original_data::str_005ED330, candidate, strength);
        else trace(0x100, 0xA2F, original_data::str_005ED498, original_data::str_005ED4B8, candidate, strength);
        if (!found || strength > enemy_strength) {
            found = true;
            enemy_strength = strength;
        }
    }
    if (greater) {
        if (found) trace(0x100, 0x9F4, original_data::str_005ED344, original_data::str_005ED364);
        else trace(0x100, 0x9F7, original_data::str_005ED374, original_data::str_005ED394);
    }
    bool result = greater;
    if (found) {
        if (greater) trace(0x100, 0x9FF, original_data::str_005ED3A8, original_data::str_005ED3C8, own_strength, enemy_strength);
        else trace(0x100, 0xA3E, original_data::str_005ED4CC, original_data::str_005ED4EC, own_strength, enemy_strength);
        const int enemy_scaled = wrap_multiply(enemy_strength, percentage);
        const int own_scaled = wrap_multiply(own_strength, 100);
        result = greater ? enemy_scaled < own_scaled : enemy_scaled > own_scaled;
    }
    if (greater) {
        if (result) trace(0x100, 0xA08, original_data::str_005ED3E8, original_data::str_005ED408);
        else trace(0x100, 0xA0B, original_data::str_005ED414, original_data::str_005ED434);
    } else if (result) trace(0x100, 0xA46, original_data::str_005ED50C, original_data::str_005ED52C);
    else trace(0x100, 0xA49, original_data::str_005ED538, original_data::str_005ED558);
    return result;
}

} // namespace

void AI_SpecialForcesHave(SPECIAL_FORCES* group, UNIT_TYPE* type, int count) {
    require(group != nullptr, 0x61E, original_data::str_005ECA1C, original_data::str_005ECA18);
    require(type != nullptr, 0x61F, original_data::str_005ECA44, original_data::str_005ECA3C);
    require(count > 0, 0x620, original_data::str_005ECA70, original_data::str_005ECA64);
    auto* team = strategy_map()->teams[group->team];
    require(group != nullptr, 0x798, original_data::str_005ECBCC, original_data::str_005ECBC8);
    forces_iteration_group() = group;
    force_unit_cursor() = 0;
    int existing{};
    for (;;) {
        auto* current = forces_iteration_group();
        require(current != nullptr, 0x7A3, original_data::str_005ECC04, original_data::str_005ECBEC);
        if (force_unit_cursor() >= forces_iteration_group()->units.count) break;
        const int index = force_unit_cursor()++;
        auto* unit = force_unit(forces_iteration_group(), index);
        if (!unit) break;
        if (unit->type == type) ++existing;
    }
    int remaining = existing < count ? count - existing : 0;
    for (int index = 0; remaining && index < team->lists[0].count;) {
        auto* unit = static_cast<UNIT*>(C_Linked_List_Return_Data_By_Number(&team->lists[0], index));
        if (unit && !unit->squad) {
            --remaining;
            take_force_unit(group, unit);
        } else ++index;
    }
    for (int index = 0; remaining && index < team->lists[0].count;) {
        auto* unit = static_cast<UNIT*>(C_Linked_List_Return_Data_By_Number(&team->lists[0], index));
        if (unit) {
            --remaining;
            take_force_unit(group, unit);
        } else ++index;
    }
}

void AI_SpecialForcesWrite(_iobuf* file) {
    require(file != nullptr, 0x8A5, original_data::str_005ECE54, original_data::str_005ECE4C);
    const auto print = [&] { return &std::fprintf; };
    for (int i = 0; i < special_forces().count; ++i) {
        auto* group = force_group(i);
        require(group != nullptr, 0x8AC, original_data::str_005ECE78, original_data::str_005ECE74);
        print()(file, original_data::str_005ECE98, group->id, group->team);
        print()(file, original_data::str_005ECEB8);
        for (int j = 0; j < group->units.count; ++j)
            print()(file, original_data::str_005ECEBC, static_cast<int>(
                reinterpret_cast<std::intptr_t>(C_Linked_List_Return_Data_By_Number(&group->units, j))));
        print()(file, original_data::str_005ECEC4);
        print()(file, original_data::str_005ECEC8);
        print()(file, original_data::str_005ECECC);
    }
}

void AI_ScriptedValueDump(int team) {
    scripted_dump(team);
}

void AI_RegionTweak(int team, int value, int first, int second, int left, int top, int right, int bottom) {
    if (teams()[team].type != 2) return;
    trace(0x100, 0x90F, original_data::str_005ECF48, original_data::str_005ECF68, team, value, left, top, right, bottom);
    auto* selected = strategy_map()->teams[team];
    left = (std::max)(0, left / 8);
    top = (std::max)(0, top / 8);
    right = (std::min)(right / 8, selected->columns - 1);
    bottom = (std::min)(bottom / 8, selected->rows - 1);
    for (int row = top; row <= bottom; ++row) {
        for (int column = left; column <= right; ++column) {
            auto* cell = selected->targets[row][column];
            cell->field_38 = value;
            cell->field_3c = first;
            cell->field_40 = second;
        }
    }
    AI_ScriptedValueDump(team);
    trace(0x100, 0x935, original_data::str_005ECFA0, original_data::str_005ECFC0);
}

int AI_StrengthGreater(int team, int percentage) {
    return strength_compare(team, percentage, true);
}

int AI_StrengthWeaker(int team, int percentage) {
    return strength_compare(team, percentage, false);
}

void AI_SaveSortlistTeamMapgrid(SORTLIST* list) {
    save_sortlist(list, false);
}

void AI_SaveSortlistSquadMatching(SORTLIST* list) {
    save_sortlist(list, true);
}

void AI_SaveIntegerMatrix(int** matrix, int columns, int rows) {
    save_matrix(matrix, static_cast<unsigned>(columns) * 4, rows);
}

void AI_SaveTeamMapgrid(void*** grid) {
    save_grid(grid, 0x76);
}

void AI_SaveTargets(AI_TEAM* team) {
    AI_SaveTeamMapgrid(reinterpret_cast<void***>(team->targets));
    if (auto* goals = team->active_goals) {
        save_block(0, goals, 0x78, sizeof(*goals));
        for (auto* node = goals->head; node; node = node->next)
            save_block(0, node, 0x77, sizeof(*node));
    }
    if (auto* matches = team->active_matches) {
        save_block(0, matches, 0x7A, sizeof(*matches));
        for (auto* node = matches->head; node; node = node->next) {
            save_block(0, node, 0x79, sizeof(*node));
            if (node->data) save_block(0, node->data, 0x86, sizeof(SCHEDULE_MATCH));
        }
    }
    const int rows = static_cast<int>(strategy_map()->field_0x24);
    const auto columns = strategy_map()->field_0x28;
    const unsigned row_bytes = columns * 4;
    save_matrix(team->control, row_bytes, rows);
    save_matrix(team->control_distance, row_bytes, rows);
    save_matrix(team->explored, row_bytes, rows);
    save_matrix(team->explored_distance, row_bytes, rows);
    AI_SaveSortlistTeamMapgrid(team->sorted_goals);
    AI_SaveSortlistSquadMatching(team->sorted_matches);
}

void AI_SaveAIBuild(AI_TEAM* team) {
    for (const auto& units : team->construction_units) Save_GetUnitList(units.head);
    for (const auto& consumers : team->resource_consumers) Save_GetCLLDataNodes(consumers.head);
    save_program(team->construction_program);
}

void AI_SaveGridcellSquads(void*** grid) {
    save_grid(grid, 0x29);
}

void AI_SaveSquadList(C_LIST_CELL* head, int save_squads) {
    save_squad_list(head, save_squads != 0);
}

void AI_SaveStrategyMapTeam(AI_TEAM* team) {
    save_strategy_team(team, false);
}

void AI_SaveStrategyMap() {
    save_strategy(false);
}

void AI_SaveAccount(void* account) {
    save_account(static_cast<AI_CONSTRUCTION_ACCOUNT*>(account));
}

void AI_SaveConstructionProgram(void* program) {
    save_program(static_cast<AI_CONSTRUCTION_PROGRAM*>(program));
}

void AI_SaveAIPs() {
    save_aips();
}

void AI_SaveSpecialForces() {
    save_special_forces();
}

void AI_SaveLocal() {
    save_block(1, &fsm_initialized(), 3, 4);
    save_block(1, &ai_initialized(), 3, 4);
    save_block(1, &aip_initialized(), 3, 4);
    save_block(1, &forces_initialized(), 3, 4);
    save_block(1, &forces_iteration_team(), 3, 4);
    save_block(1, &force_group_cursor(), 3, 4);
    save_block(1, &force_unit_cursor(), 3, 4);
    save_block(1, &forces_iteration_group(), 0x88, sizeof(forces_iteration_group()));
    save_block(1, ai_enabled(), 3, 0x24);
    for (auto& fsm : fsm_choices()) {
        save_block(1, &fsm, 0x85, sizeof(fsm));
        for (auto* name : fsm.names) Save_RegisterString(name);
    }
    save_aips();
    save_special_forces();
    save_strategy(true);
}

void Save_GetAI() {
    AI_SaveLocal();
    Aibuild_SaveLocal();
}

void AI_LogIntegerMatrix(int** matrix, int columns, int rows) {
    char line[0x7D0]{};
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column)
            ai_sprintf()(line + column * 4, original_data::str_005ED6D8, matrix[row][column]);
        trace(0x80, 0xD52, original_data::str_005ED6DC, original_data::str_005ED6FC, line);
    }
}

} // namespace dk
