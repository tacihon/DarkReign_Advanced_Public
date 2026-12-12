#include "ai_debug.h"
#include <cstdio>
#include "ai.h"
#include "deb_cons.h"
#include "tlog.h"

#include "ai_team.h"
#include "aip.h"
#include "dk_globals.h"
#include "utils.h"

#include <cstring>

namespace dk {
namespace {

#ifdef DARKREIGN_RUNTIME_DATA
int& selected_team() noexcept {
    static int value = original_data::ai_selected_team_initial;
    return value;
}
#else
int selected_team_storage{original_data::ai_selected_team_initial};
int& selected_team() noexcept { return selected_team_storage; }
#endif
inline const char*& debug_file() noexcept { return ::dk::g_trace_file; }
inline int& debug_line() noexcept { return ::dk::g_trace_line; }


void print(const char* message) {
    ::dk::DebCons_PutString(message);
}


void parse() { ::dk::DebCons_Parse(); }
const char* word() { return ::dk::DebCons_GetWord(); }
int number() { return ::dk::DebCons_GetNumber(); }

constexpr int team_count = 9;
bool team_selected() { return selected_team() >= 0 && selected_team() < team_count; }

void set_team_processing(bool enable, const char* format, char* output) {
    const auto address = enable ? &::dk::AI_EnableTeam : &::dk::AI_DisableTeam;
    address(selected_team());
    std::sprintf(output, format, selected_team());
    print(output);
}

} // namespace

void AIDebug_Debug() {
    char output[200]{};
    char path[260]{};
    char parameter[32]{};
    bool space_before_command = true;
    ::dk::DebCons_SetPrompt(original_data::str_005E0E48);
    print(original_data::str_005E0E50);
    print(original_data::str_005E0E54);
    print(original_data::str_005E0E68);
    for (;;) {
        if (space_before_command) print(original_data::str_005E0E7C);
        space_before_command = true;
        ::dk::DebCons_GetString();
        parse();
        const char* command = word();
        const auto is = [command](const char* value) { return std::strcmp(command, value) == 0; };
        if (is(original_data::str_005E0E80)) {
            parse();
            const int team = number();
            if (team < 0 || team >= team_count) {
                print(original_data::str_005E0E9C);
            } else {
                selected_team() = team;
                std::sprintf(output, original_data::str_005E0E88, team);
                print(output);
            }
        } else if (is(original_data::str_005E0EA8) || is(original_data::str_005E0ED8)) {
            const bool enable = is(original_data::str_005E0EA8);
            for (selected_team() = 0; selected_team() < team_count; ++selected_team()) {
                if (teams()[selected_team()].type == 2)
                    set_team_processing(enable, enable ? original_data::str_005E0EB4 : original_data::str_005E0EE4, output);
            }
        } else if (is(original_data::str_005E0F08) || is(original_data::str_005E0F7C)) {
            const bool enable = is(original_data::str_005E0F08);
            if (!team_selected()) print(enable ? original_data::str_005E0F50 : original_data::str_005E0FC4);
            else if (teams()[selected_team()].type != 2) print(enable ? original_data::str_005E0F34 : original_data::str_005E0FA8);
            else set_team_processing(enable, enable ? original_data::str_005E0F10 : original_data::str_005E0F84, output);
        } else if (is(original_data::str_005E0FF0)) {
            parse();
            const char* filename = word();
            if (!filename) {
                print(original_data::str_005E1090);
            } else if (!team_selected()) {
                print(original_data::str_005E106C);
            } else {
                auto* team = strategy_map()->teams[selected_team()];
                Utils_MakeFN(path, ::dk::tactics_save_state.data_directory, nullptr, nullptr, filename, nullptr);
                if (auto* aip = AIP_load_AIP(path)) {
                    AI_Team_Assign_AIP(team, aip);
                } else {
                    print(original_data::str_005E0FFC);
                    debug_file() = original_data::str_005E1018;
                    debug_line() = 0xBB;
                    ::dk::tlog(0x100, original_data::str_005E1040, path);
                }
            }
        } else if (is(original_data::str_005E10A4) || is(original_data::str_005E10B0)) {
            parse();
            const int x = number();
            parse();
            const int y = number();
            if (team_selected()) {
                ::dk::AI_Team_GridCell_Debug(strategy_map()->teams[selected_team()], x, y);
            } else {
                print(original_data::str_005E10B4);
            }
        } else if (is(original_data::str_005E10D8) || is(original_data::str_005E10DC)) {
            parse();
            const char* kind = word();
            if (team_selected()) {
                ::dk::AI_Team_Print_Debug_Map(strategy_map()->teams[selected_team()], kind);
            } else {
                print(original_data::str_005E10E0);
            }
        } else if (is(original_data::str_005E1104) || is(original_data::str_005E1108)) {
            // The native 'm' alias is already consumed by the map command.
            if (!team_selected()) {
                print(original_data::str_005E1118);
                continue;
            }
            auto* team = strategy_map()->teams[selected_team()];
            parse();
            const auto* name = word();
            std::memcpy(parameter, name, std::strlen(name) + 1);
            if (std::strcmp(parameter, original_data::str_005E110C) == 0 || std::strcmp(parameter, original_data::str_005E1114) == 0) {
                ::dk::AI_Team_Debug_Display_AIP(team);
            } else {
                parse();
                ::dk::AI_Team_Debug_Change_AIP_Param(team, parameter, number());
            }
        } else if (is(original_data::str_005E113C) || is(original_data::str_005E1144)) {
            return;
        } else if (is(original_data::str_005E1148) || is(original_data::str_005E114C)) {
            print(original_data::str_005E1154);
            print(original_data::str_005E1160);
            print(original_data::str_005E117C);
        } else if (*command == *original_data::str_005E1190) {
            space_before_command = false;
        } else {
            print(original_data::str_005E1194);
        }
    }
}

} // namespace dk
