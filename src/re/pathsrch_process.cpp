#include "pathsrch_process.h"
#include "adv_gameplay.h"
#include "debug.h"
#include "error.h"
#include "pathsrch_astar.h"
#include "pathsrch_trace.h"
#include "pathsrch_unit.h"
#include "unitid.h"
#include "unitmove.h"

#include "dk_globals.h"
#include "dk_platform.h"
#include "path.h"
#include "pathsrch.h"
#include "pathsrch_queue.h"

#include <bit>
#include <cstring>

namespace dk {
namespace {

using Word = std::int32_t;
using Dword = std::uint32_t;
using Va = std::uintptr_t;

inline auto& search_kind() noexcept { return ::dk::path_search_state.algorithm; }
inline auto& search_row_marks() noexcept { return ::dk::path_search_state.row_marks; }
inline auto& search_start_x() noexcept { return ::dk::path_search_state.start.x; }
inline auto& search_start_y() noexcept { return ::dk::path_search_state.start.y; }
inline auto& search_popped_x() noexcept { return ::dk::path_search_state.popped.x; }
inline auto& search_popped_y() noexcept { return ::dk::path_search_state.popped.y; }
inline auto& search_goal_x() noexcept { return ::dk::path_search_state.goal.x; }
inline auto& search_goal_y() noexcept { return ::dk::path_search_state.goal.y; }
inline auto& search_best_x() noexcept { return ::dk::path_search_state.best.x; }
inline auto& search_best_y() noexcept { return ::dk::path_search_state.best.y; }
inline auto& search_best_remaining() noexcept { return ::dk::path_search_state.best_remaining; }
inline auto& search_goal_radius() noexcept { return ::dk::path_search_state.goal_radius; }
inline auto& search_call_work() noexcept { return ::dk::path_search_state.call_work; }
inline auto& search_unit_work() noexcept { return ::dk::path_search_state.unit_work; }
inline auto& search_team_quota() noexcept { return ::dk::path_search_state.remaining_budget; }
inline auto& search_base_budget() noexcept { return ::dk::path_search_state.base_budget; }
inline auto& search_team() noexcept { return ::dk::g_path_team; }
inline auto& search_max_cost() noexcept { return ::dk::path_max_cost; }
inline auto& search_min_cost() noexcept { return ::dk::path_min_cost; }
inline auto& search_max_score() noexcept { return ::dk::path_max_score; }
inline auto& search_min_score() noexcept { return ::dk::path_min_score; }
inline const char*& search_error_file() noexcept { return ::dk::g_error_file; }
inline Word& search_error_line() noexcept { return reinterpret_cast<Word&>(::dk::g_error_line); }

constexpr Dword team_count = 9U;
constexpr Dword last_ring_slot = 999U;

const char* native_string(const char* va) {
    return va;
}

void assert_native(bool condition, Word line, const char* file, const char* expression) {
    if (!condition) {
        ::dk::Debug_Assert(
            line, native_string(file), native_string(expression));
    }
}

UNIT* dequeue(PATH_UNIT_QUEUE& queue) {
    const auto resolve = &::dk::UnitId_Ptr;
    while (queue.count > 0) {
        auto* unit = resolve(&queue.entries[queue.read_index]);
        queue.read_index = queue.read_index == last_ring_slot ? 0U : queue.read_index + 1U;
        --queue.count;
        if (unit) {
            return unit;
        }
    }
    return nullptr;
}

void advance_row_marks() {
    for (Word y = 0; y < map_height(); ++y) {
        auto& mark = search_row_marks()[y];
        if (++mark == 0U) {
            auto* row = path_cell_rows()[y];
            mark = 1;
            for (Word x = 0; x < map_width(); ++x) {
                row[x].stamp = 0;
            }
        }
    }
}

Dword absolute_delta(Word a, Word b) {
    const auto delta = static_cast<Dword>(a) - static_cast<Dword>(b);
    return std::bit_cast<Word>(delta) < 0 ? 0U - delta : delta;
}

void seed_search(UNIT* unit) {
    if (unit->type->movement_effects != path_cached_mobility) {
        path_cached_mobility = nullptr;
    }
    Path_Clear(&unit->path);
    const auto goal_y = unit->movement_words[4];
    const auto goal_x = unit->movement_words[3];
    const auto y = unit->tile_y;
    const auto x = unit->tile_x;

    assert_native(x > 0, 0x5DE, original_data::str_005C3FC0, original_data::str_005C3FB4);
    assert_native(x < map_width(), 0x5DF, original_data::str_005C3FFC, original_data::str_005C3FE8);
    assert_native(y > 0, 0x5E0, original_data::str_005C4030, original_data::str_005C4024);
    assert_native(y < map_height(), 0x5E1, original_data::str_005C406C, original_data::str_005C4058);
    assert_native(goal_x > 0, 0x5E4, original_data::str_005C40A0, original_data::str_005C4094);
    assert_native(goal_x < map_width(), 0x5E5, original_data::str_005C40DC, original_data::str_005C40C8);
    assert_native(goal_y > 0, 0x5E6, original_data::str_005C4110, original_data::str_005C4104);
    assert_native(goal_y < map_height(), 0x5E7, original_data::str_005C414C, original_data::str_005C4138);
    assert_native(path_frontier() != nullptr, 0x5E9, original_data::str_005C4184, original_data::str_005C4174);
    assert_native(path_cell_rows() != nullptr, 0x5EA, original_data::str_005C41C0, original_data::str_005C41AC);
    assert_native(search_row_marks() != nullptr, 0x5EB, original_data::str_005C41FC, original_data::str_005C41E8);

    // The binary inlines row advancement; it does not call its hook entry.
    advance_row_marks();
    path_frontier()->count = 0;
    auto& root = path_cell_rows()[y][x];
    root.cost = 0;
    root.score = static_cast<std::uint16_t>(Pathsrch_Heuristic(unit, x, y, goal_x, goal_y, 0));
    if (root.cost > search_max_cost()) {
        search_max_cost() = root.cost;
    }
    if (root.cost < search_min_cost()) {
        search_min_cost() = root.cost;
    }
    if (root.score > search_max_score()) {
        search_max_score() = root.score;
    }
    if (root.score < search_min_score()) {
        search_min_score() = root.score;
    }
    root.stamp = search_row_marks()[y];
    volatile auto& flags = root.flags;
    const auto open_flags = static_cast<std::uint8_t>(flags & 0xEFU);
    flags = open_flags;
    flags = static_cast<std::uint8_t>(open_flags & 0xF7U);
    PQ_Put(path_frontier(), (static_cast<Dword>(y) << 16U) + static_cast<Dword>(x));

    search_kind() = 0;
    path_current_unit() = unit;
    search_start_x() = x;
    search_start_y() = y;
    search_goal_x() = goal_x;
    search_goal_y() = goal_y;
    search_popped_x() = search_start_x();
    search_unit_work() = 0;
    search_popped_y() = search_start_y();
    search_best_x() = search_popped_x();
    search_best_y() = search_popped_y();
    search_best_remaining() = absolute_delta(goal_y, y) + absolute_delta(goal_x, x);

    search_goal_radius() = ::dk::Pathsrch_CloseEnoughRadius(unit, x, y, goal_x, goal_y);
}

Word continue_search() {
    const auto kind = search_kind();
    if (kind == 0) {
        return ::dk::Pathsrch_ContinueAStarSearch();
    }
    if (kind == 1) {
        return ::dk::Pathsrch_ContinueTraceSearch();
    }
    search_error_file() = native_string(original_data::str_005C4A80);
    search_error_line() = 0x8EB;
    ::dk::_error(
        4, native_string(original_data::str_005C4AA8), kind);
}

} // namespace

void Pathsrch_ProcessQueue() {
    // Advanced: in single player, answer queued path requests sooner. Each
    // search keeps its own cap, so the paths found are the same.
    search_base_budget() = adv::SinglePlayer() ? adv::kStockPathBudget * adv::kPathBudgetMultiplier
                                               : adv::kStockPathBudget;
    search_call_work() = 0;
    Dword advances = 0;
    while (search_base_budget() - 100U > search_call_work()) {
        auto* unit = path_current_unit();
        if (!unit) {
            const auto& queue = path_unit_queues()[search_team()];
            const auto quota = search_team_quota();
            const auto work = queue.work;
            if (quota <= work || queue.count == 0) {
                auto& current_work = path_unit_queues()[search_team()].work;
                current_work = quota <= work ? work - quota : 0;
                do {
                    if (advances >= team_count) {
                        return;
                    }
                    auto& team = search_team();
                    team = team == team_count - 1U ? 0U : team + 1U;
                    ++advances;
                } while (path_unit_queues()[search_team()].count == 0);
                if (advances >= team_count) {
                    return;
                }
            }

            // The selected nonempty queue is not rechecked against its quota
            // here. Do not record a synthetic PathsrchUnitQ_Get call.
            unit = dequeue(path_unit_queues()[search_team()]);
            if (!unit || unit->movement_order != 3) {
                continue;
            }
            seed_search(unit);
        }

        const auto result = continue_search();
        if (result == 0) {
            ::dk::Units_OrderStop(unit);
        } else if (result == 3 || result == 4) {
            unit->path_ready = 1;
        }
    }
}

} // namespace dk
