#include "ai_match.h"
#include "dk_globals.h"
#include "dk_data.h"
#include "debug.h"
#include "save_archive.h"
#include "tlog.h"

#include "dk_numeric.h"
#include "dk_structs.h"
#include "unitinit.h"

#include <bit>

namespace dk {
namespace {

AiMatchSaveState match_state{};
inline auto& damage_rates() noexcept { return match_state.damage_rates; }
inline auto& base_strengths() noexcept { return match_state.base_strengths; }
inline auto& weighted_rates() noexcept { return match_state.weighted_rates; }
inline auto& weighted_bases() noexcept { return match_state.weighted_bases; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }
float default_basic_storage{};
inline auto& default_basic() noexcept { return default_basic_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& basic_scale() noexcept {
    static float value = original_data::basic_scale_initial;
    return value;
}
#else
float basic_scale_storage = original_data::basic_scale_initial;
inline auto& basic_scale() noexcept { return basic_scale_storage; }
#endif


void require(bool condition, int line, const char* file, const char* expression) {
    if (!condition) ::dk::Debug_Assert(line, file, expression);
}

template<class... Args>
void log(int line, const char* file, const char* format, Args... args) {
    log_file() = file;
    log_line() = line;
    ::dk::tlog(0x100, format, args...);
}

float rate(int damage, int period) {
    return period > 0 ? static_cast<float>(static_cast<double>(damage) / period) : static_cast<float>(damage);
}

} // namespace

void AI_Match_Get_Weapon_Details(const UNIT_TYPE* type, int* damage, int* period) {
    *damage = 0;
    *period = 1;
    require(type->part_count > 0, 0x55, original_data::str_005DF220, original_data::str_005DF200);
    for (int part_index = 0; part_index < type->part_count; ++part_index) {
        const auto* part = type->part_types[part_index];
        require(part != nullptr, 0x5D, original_data::str_005DF254, original_data::str_005DF248);
        const int count = part->weapon_count;
        require(count < 5, 0x60, original_data::str_005DF298, original_data::str_005DF27C);
        require(count >= 0, 0x61, original_data::str_005DF2DC, original_data::str_005DF2C0);
        for (int i = 0; i < count; ++i) {
            const auto* weapon = part->weapons[i].type;
            if (!weapon) continue;
            const auto raw = weapon->offense.base;
            *damage = raw < 0 ? std::bit_cast<int>(0U - unsigned(raw)) : raw;
            *period = weapon->reload_time;
            return;
        }
    }
}

float AI_Match_Get_Unit_Type_Per_Hitpoint_Strength(const UNIT_TYPE* type) {
    int damage{}, period{};
    AI_Match_Get_Weapon_Details(type, &damage, &period);
    return rate(damage, period);
}

float AI_Match_Get_Unit_Type_Basic_Strength(const UNIT_TYPE*) {
    return default_basic();
}

void AI_Match_Team_Unit_Strength_Recalculate(AI_TEAM* team) {
    const auto* aip = team->profile;
    const auto* multiplier = aip->force_weight;
    for (int i = 0; i < 200; ++i) {
        weighted_rates()[team->index][i] = multiplier[i] * damage_rates()[i];
        weighted_bases()[team->index][i] = multiplier[i] * base_strengths()[i];
    }
}

void AI_Match_Init() {
    log(0x112, original_data::str_005DF304, original_data::str_005DF32C);
    for (int i = 0; i < Units_UnitTypeCount(); ++i) {
        const auto* type = Units_GetTypePtr(i);
        require(type != nullptr, 0x117, original_data::str_005DF348, original_data::str_005DF33C);
        int damage{}, period{};
        AI_Match_Get_Weapon_Details(type, &damage, &period);
        auto& damage_rate = damage_rates()[i];
        auto& basic = base_strengths()[i];
        damage_rate = rate(damage, period);
        basic = 0.0f;
        if (std::bit_cast<int>(damage_rate) < 0x3F800000 && (type->flags & 0x410281U)) {
            damage_rate = 0.75f;
            basic = static_cast<float>(static_cast<double>(type->max_hp) * basic_scale());
        }
        log(0x133, original_data::str_005DF370, original_data::str_005DF398, type->name, type->description,
            static_cast<double>(damage_rate), static_cast<double>(basic));
    }
}

void AI_Match_Close() {
    // Native body is a single RET.
}

void AI_Match_Team_Init(AI_TEAM* team) {
    for (int i = 0; i < 200; ++i) {
        weighted_rates()[team->index][i] = 1.0f;
        weighted_bases()[team->index][i] = 1.0f;
    }
}

void AI_Match_Team_Close(AI_TEAM*) {
    // Native body is a single RET.
}

int AI_Match_Get_Unit_Strength(const UNIT* unit, const AI_TEAM* team) {
    require(unit != nullptr, 0x1A5, original_data::str_005DF3DC, original_data::str_005DF3D0);
    require(unit->type != nullptr, 0x1A6, original_data::str_005DF414, original_data::str_005DF404);
    require(team != nullptr, 0x1A7, original_data::str_005DF448, original_data::str_005DF43C);
    const auto index = unit->type->index;
    require(index >= 0, 0x1A9, original_data::str_005DF480, original_data::str_005DF470);
    require(index < Units_UnitTypeCount(), 0x1AA, original_data::str_005DF4CC, original_data::str_005DF4A8);
    const int strength = ftol_low_word(static_cast<double>(unit->hp) * weighted_rates()[team->index][index] +
                                      weighted_bases()[team->index][index]);
    return strength < 1 ? 1 : strength;
}

template<class State, class Visit>
void visit_match_state(State& state, Visit visit) {
    for (auto& value : state.damage_rates) visit(value);
    for (auto& value : state.base_strengths) visit(value);
    for (auto& row : state.weighted_rates)
        for (auto& value : row) visit(value);
    for (auto& row : state.weighted_bases)
        for (auto& value : row) visit(value);
}

void AI_WriteMatchState(SaveWriter& writer) {
    visit_match_state(match_state, [&](float value) { writer.write_f32(value); });
}

bool AI_ReadMatchState(SaveReader& reader, AiMatchSaveState& state) {
    visit_match_state(state, [&](float& value) { value = reader.read_f32(); });
    return reader.good();
}

void AI_ApplyMatchState(const AiMatchSaveState& state) {
    match_state = state;
}

} // namespace dk
