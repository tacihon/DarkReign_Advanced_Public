#include "pathsrch_astar.h"
#include "adv_gameplay.h"
#include "debug.h"
#include "display.h"
#include "error.h"
#include "pathsrch_trace.h"
#include "team.h"
#include "tlog.h"
#include "unitid.h"
#include "unitmisc.h"
#include "unitmove.h"

#include "dk_globals.h"
#include "dk_numeric.h"
#include "line.h"
#include "path.h"
#include "pathsrch.h"
#include "pathsrch_queue.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace dk {
namespace {

using Word = std::int32_t;
using Dword = std::uint32_t;
using Va = std::uintptr_t;
using Point = PATH_POINT;

inline auto& search_kind() noexcept { return ::dk::path_search_state.algorithm; }
inline auto& row_marks() noexcept { return ::dk::path_search_state.row_marks; }
inline auto& search_start() noexcept { return ::dk::path_search_state.start; }
inline auto& search_popped() noexcept { return ::dk::path_search_state.popped; }
inline auto& search_goal() noexcept { return ::dk::path_search_state.goal; }
inline auto& search_best() noexcept { return ::dk::path_search_state.best; }
inline auto& search_best_remaining() noexcept { return ::dk::path_search_state.best_remaining; }
inline auto& search_goal_radius() noexcept { return ::dk::path_search_state.goal_radius; }
inline auto& search_call_work() noexcept { return ::dk::path_search_state.call_work; }
inline auto& search_unit_work() noexcept { return ::dk::path_search_state.unit_work; }
inline auto& search_base_budget() noexcept { return ::dk::path_search_state.base_budget; }
inline auto& search_unit_quota() noexcept { return ::dk::path_search_state.triple_budget; }
inline auto& search_team() noexcept { return ::dk::g_path_team; }
inline auto& cached_endpoint() noexcept { return ::dk::path_search_state.cached_endpoint; }
inline auto& cached_goal() noexcept { return ::dk::path_search_state.cached_goal; }
inline auto& max_cost() noexcept { return ::dk::path_max_cost; }
inline auto& min_cost() noexcept { return ::dk::path_min_cost; }
inline auto& max_score() noexcept { return ::dk::path_max_score; }
inline auto& min_score() noexcept { return ::dk::path_min_score; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline Word& log_line() noexcept { return reinterpret_cast<Word&>(::dk::g_trace_line); }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline Word& error_line() noexcept { return reinterpret_cast<Word&>(::dk::g_error_line); }


constexpr Dword max_backtrack = 3000;


void assert_native(bool condition, Word line, const char* file, const char* expression) {
    if (!condition) {
        ::dk::Debug_Assert(
            line, file, expression);
    }
}

constexpr Word add(Word lhs, Word rhs) {
    return std::bit_cast<Word>(static_cast<Dword>(lhs) + static_cast<Dword>(rhs));
}

constexpr Word sub(Word lhs, Word rhs) {
    return std::bit_cast<Word>(static_cast<Dword>(lhs) - static_cast<Dword>(rhs));
}

constexpr Dword magnitude(Word word) {
    const auto bits = static_cast<Dword>(word);
    return word < 0 ? 0U - bits : bits;
}

constexpr bool equal(Point a, Point b) {
    return a.x == b.x && a.y == b.y;
}

constexpr Dword pack(Point point) {
    return static_cast<Dword>(point.x) + (static_cast<Dword>(point.y) << 16U);
}

constexpr Point unpack(Dword xy) {
    return {static_cast<Word>(xy & 0xFFFFU), static_cast<Word>(xy >> 16U)};
}

Point step(Point point, Word direction) {
    // ID % 8 is signed, so the extracted offsets include directions -7 through 7.
    const auto& offset = original_data::path_step_offsets[direction + 7];
    return {add(point.x, offset.x), add(point.y, offset.y)};
}

PATH_CELL& cell(Point point) {
    return path_cell_rows()[point.y][point.x];
}

std::uint16_t score(Dword xy) {
    const volatile auto& item = cell(unpack(xy));
    return item.score;
}

Dword pop_frontier() {
    auto* frontier = path_frontier();
    if (!frontier->count) {
        return UINT32_MAX;
    }
    const auto best = frontier->entries[1];
    frontier->entries[1] = frontier->entries[frontier->count];
    if (--frontier->count != 0U) {
        PQ_ShiftDown(frontier, 1);
    }
    return best;
}

bool allows_step(UNIT* unit, Point from, Point to) {
    if (!::dk::Units_CanTravel(unit, from.x, from.y, to.x, to.y) ||
        ::dk::Units_IsImpassible(unit->type, to.x, to.y) != 0) {
        return false;
    }
    auto* occupant = ::dk::Units_UnitAtMapLevel(unit->map_level, to.x, to.y);
    if (!occupant || occupant->movement_order == 1) {
        return true;
    }
    const auto group = occupant->movement_words[0];
    if (group && group == unit->movement_words[0]) {
        // Advanced: for the player's units a group mate that has stopped (arrived, firing
        // or itself stuck waiting) is in the way like anyone else, so the new path goes
        // round it instead of straight back into the jam.
        const bool stopped = occupant->movement_order != 3; // 3: still waiting for its own path
        if (!(stopped && adv::PlayerTeam(unit->team))) return true;
    }
    auto& order = unit->current_order;
    if (order.kind == 1 && order.data.attack.target.kind == 2) {
        if (UnitId_Ptr(&order.data.attack.target.unit) == occupant) {
            return true;
        }
    }
    if (occupant->type->crush_resistance <= unit->type->crush_strength &&
        Team_GetRelation(unit->team, occupant->team) == 1) {
        return true;
    }
    if ((order.kind == 10 && order.data.unit.handle.pointer == occupant) ||
        ::dk::Units_UnitHasMovementPriority(unit, occupant) != 0) {
        return true;
    }
    return (Line_GetElement(from.x, from.y, original_data::str_005C3990, 0x39D)->height_word & 0x3E0U) == 0xA0U;
}

void update_extrema(const PATH_CELL& item) {
    max_cost() = (std::max)(max_cost(), static_cast<Dword>(item.cost));
    min_cost() = (std::min)(min_cost(), static_cast<Dword>(item.cost));
    max_score() = (std::max)(max_score(), static_cast<Dword>(item.score));
    min_score() = (std::min)(min_score(), static_cast<Dword>(item.score));
}

bool search_messages_enabled() {
    return ::dk::tlog_type_on(0x40U) != 0;
}

void unit_message(const char* message) {
    auto* unit = path_current_unit();
    ::dk::Display_AddMessage(message, unit->id, unit->team);
}

void repair_open(PATH_FRONTIER* frontier, Dword xy, std::uint16_t old_key) {
    const auto count = frontier->count;
    Dword index = 1;
    while (index <= count && frontier->entries[index] != xy) {
        ++index;
    }
    assert_native(index <= count, 0x217, original_data::str_005C390C, original_data::str_005C38FC);
    const auto new_key = score(xy);
    if (new_key > old_key) {
        PQ_ShiftDown(frontier, index);
    } else if (new_key < old_key) {
        const auto item = frontier->entries[index];
        const auto item_key = score(item);
        while (index > 1) {
            const auto parent = index / 2U;
            const auto parent_item = frontier->entries[parent];
            if (score(parent_item) <= item_key) {
                break;
            }
            frontier->entries[index] = parent_item;
            index = parent;
        }
        frontier->entries[index] = item;
    }
}

void relax_neighbor(UNIT* unit, Point from, const PATH_CELL& source, Point to, Point goal, Word direction) {
    if (to.x <= 0 || to.x >= map_width() || to.y <= 0 || to.y >= map_height() ||
        !allows_step(unit, from, to)) {
        return;
    }
    auto& destination = cell(to);
    const bool seen = destination.stamp == row_marks()[to.y];
    const volatile float speed = ::dk::Units_ComputeInverseRelativeSpeed(unit, from.x, from.y, to.x, to.y);
    const auto distance = ftol_low_word(from.x != to.x && from.y != to.y
        ? speed * 0x1.199999999999ap+0 : speed);
    const auto cost = static_cast<std::uint16_t>(static_cast<Dword>(distance) + source.cost);
    if (seen && destination.cost <= cost) {
        return;
    }
    const auto old_key = seen ? destination.score : std::uint16_t{0};
    destination.cost = cost;
    const auto heuristic = Pathsrch_Heuristic(unit, to.x, to.y, goal.x, goal.y,
                                              std::bit_cast<Dword>(static_cast<float>(speed)));
    destination.score = static_cast<std::uint16_t>(static_cast<Dword>(heuristic) + cost);
    update_extrema(destination);

    volatile auto& flags = destination.flags;
    const auto parent_flag = static_cast<std::uint8_t>((flags & 0xF8U) |
                                                       ((static_cast<Dword>(direction) + 4U) & 7U));
    flags = parent_flag;
    const auto xy = pack(to);
    if (!seen) {
        flags = static_cast<std::uint8_t>(parent_flag & 0xEFU);
        flags = static_cast<std::uint8_t>(parent_flag & 0xE7U);
        if (PQ_Put(path_frontier(), xy)) {
            destination.stamp = row_marks()[to.y];
        }
    } else if ((parent_flag & 0x10U) != 0U) {
        if (PQ_Put(path_frontier(), xy)) {
            flags = static_cast<std::uint8_t>(flags & 0xEFU);
        } else {
            if (search_messages_enabled()) {
                unit_message(original_data::str_005C4394);
            }
            Pathsrch_Clobber(path_frontier(), xy);
        }
    } else {
        repair_open(path_frontier(), xy, old_key);
    }
}

void advance_row_marks() {
    for (Word y = 0; y < map_height(); ++y) {
        auto& mark = row_marks()[y];
        if (++mark == 0U) {
            auto* row = path_cell_rows()[y];
            mark = 1;
            for (Word x = 0; x < map_width(); ++x) {
                row[x].stamp = 0;
            }
        }
    }
}

Word reconstruct(PATH* path, Word result) {
    assert_native(search_popped().x > 0, 0x757, original_data::str_005C4410, original_data::str_005C43F8);
    assert_native(search_popped().x < map_width(), 0x758, original_data::str_005C4458, original_data::str_005C4438);
    assert_native(search_popped().y > 0, 0x759, original_data::str_005C4498, original_data::str_005C4480);
    assert_native(search_popped().y < map_height(), 0x75A, original_data::str_005C44E0, original_data::str_005C44C0);

    auto point = search_popped();
    auto* node = &cell(point);
    cached_endpoint().x = search_popped().x;
    cached_endpoint().y = search_popped().y;
    path_cached_mobility = path_current_unit()->type->movement_effects;
    cached_goal() = search_goal();
    Path_Clear(path);

    Dword steps = 0;
    while (!equal(point, search_start())) {
        const auto parent = step(point, node->flags & 7U);
        node = &cell(parent);
        Path_Push(path, point.x, point.y);
        assert_native(parent.x > 0, 0x779, original_data::str_005C4514, original_data::str_005C4508);
        assert_native(parent.x < map_width(), 0x77A, original_data::str_005C4550, original_data::str_005C453C);
        assert_native(parent.y > 0, 0x77B, original_data::str_005C4584, original_data::str_005C4578);
        assert_native(parent.y < map_height(), 0x77C, original_data::str_005C45C0, original_data::str_005C45AC);
        auto* unit = path_current_unit();
        if ((node->flags & 8U) != 0U) {
            log_file() = original_data::str_005C45E8;
            log_line() = 0x780;
            ::dk::tlog(0x40, original_data::str_005C4610, unit->id, unit->team);
            if (search_messages_enabled()) {
                unit_message(original_data::str_005C4640);
            }
            Path_Clear(path);
            result = 0;
            break;
        }
        node->flags |= 8U;
        if (steps++ > max_backtrack) {
            log_file() = original_data::str_005C4670;
            log_line() = 0x78E;
            ::dk::tlog(0x40, original_data::str_005C4698, max_backtrack, unit->id, unit->team);
            unit = path_current_unit();
            ::dk::Display_AddMessage(original_data::str_005C46C4, max_backtrack, unit->id, unit->team);
            Path_Clear(path);
            result = 0;
            break;
        }
        point = parent;
    }
    path_current_unit() = nullptr;
    return result;
}

Word trace_fallback(UNIT* unit) {
    const auto goal = search_goal();
    auto position = search_start();
    assert_native(position.x > 0, 0x576, original_data::str_005C3E00, original_data::str_005C3DF4);
    assert_native(position.x < map_width(), 0x577, original_data::str_005C3E3C, original_data::str_005C3E28);
    assert_native(position.y > 0, 0x578, original_data::str_005C3E70, original_data::str_005C3E64);
    assert_native(position.y < map_height(), 0x579, original_data::str_005C3EAC, original_data::str_005C3E98);
    assert_native(goal.x > 0, 0x57C, original_data::str_005C3EE0, original_data::str_005C3ED4);
    assert_native(goal.x < map_width(), 0x57D, original_data::str_005C3F1C, original_data::str_005C3F08);
    assert_native(goal.y > 0, 0x57E, original_data::str_005C3F50, original_data::str_005C3F44);
    assert_native(goal.y < map_height(), 0x57F, original_data::str_005C3F8C, original_data::str_005C3F78);

    advance_row_marks();
    path_current_unit() = unit;
    search_start() = position;
    search_goal() = goal;
    auto* scratch = &path_search_result();
    Path_Clear(scratch);
    assert_native(unit != nullptr, 0x93A, original_data::str_005C4B08, original_data::str_005C4B04);
    assert_native(scratch != nullptr, 0x93B, original_data::str_005C4B38, original_data::str_005C4B30);
    if (!equal(position, goal)) {
        Path_Clear(scratch);
        const auto dx = sub(goal.x, position.x);
        const auto dy = sub(goal.y, position.y);
        const auto abs_x = std::bit_cast<Word>(magnitude(dx));
        const auto abs_y = std::bit_cast<Word>(magnitude(dy));
        const Word step_x = dx < 0 ? -1 : 1;
        const Word step_y = dy < 0 ? -1 : 1;
        Word error = 0;
        auto previous = position;
        if (abs_x > abs_y) {
            while (position.x != goal.x) {
                previous = position;
                error = add(error, abs_y);
                if (error > abs_x) {
                    error = sub(error, abs_x);
                    position.y = add(position.y, step_y);
                }
                position.x = add(position.x, step_x);
                if (!allows_step(unit, previous, position)) {
                    break;
                }
                Path_Push(scratch, position.x, position.y);
            }
        } else {
            while (position.y != goal.y) {
                previous = position;
                error = add(error, abs_x);
                if (error > 0) {
                    error = sub(error, abs_y);
                    position.x = add(position.x, step_x);
                }
                position.y = add(position.y, step_y);
                if (!allows_step(unit, previous, position)) {
                    break;
                }
                Path_Push(scratch, position.x, position.y);
            }
        }

        const auto ix = add(sub(position.x, previous.x), 1);
        const auto iy = add(sub(position.y, previous.y), 1);
        assert_native(ix >= 0, 0x99B, original_data::str_005C4B68, original_data::str_005C4B60);
        assert_native(iy >= 0, 0x99C, original_data::str_005C4B98, original_data::str_005C4B90);
        assert_native(ix <= 2, 0x99D, original_data::str_005C4BC8, original_data::str_005C4BC0);
        assert_native(iy <= 2, 0x99E, original_data::str_005C4BF8, original_data::str_005C4BF0);
        const auto selector = static_cast<Dword>(ix) + static_cast<Dword>(iy) * 3U;
        const auto direction = original_data::path_move_directions[selector];
        if (direction != UINT32_MAX) {
            search_kind() = 1;
            path_trace_origin = previous;
            path_trace_bounds.min.x = static_cast<Dword>(goal.x) < static_cast<Dword>(previous.x) ? goal.x : previous.x;
            path_trace_bounds.min.y = static_cast<Dword>(previous.y) < static_cast<Dword>(goal.y) ? previous.y : goal.y;
            path_trace_bounds.max.x = static_cast<Dword>(goal.x) > static_cast<Dword>(previous.x) ? goal.x : previous.x;
            path_trace_bounds.max.y = static_cast<Dword>(previous.y) > static_cast<Dword>(goal.y) ? previous.y : goal.y;
            for (Dword i = 0; i < 2; ++i) {
                auto& cursor = path_trace_cursors[i];
                cursor.stopped = 0;
                cursor.direction = (i == 0 ? direction + 2U : direction - 2U) & 7U;
                cursor.position = previous;
                cursor.origin_visits = 0;
            }
            path_trace_normal.x = sub(path_trace_origin.y, search_goal().y);
            search_unit_work() = 0;
            path_trace_normal.y = sub(search_goal().x, path_trace_origin.x);
            const auto kind = search_kind();
            if (kind == 0) {
                return Pathsrch_ContinueAStarSearch();
            }
            if (kind == 1) {
                return ::dk::Pathsrch_ContinueTraceSearch();
            }
            error_file() = original_data::str_005C4A80;
            error_line() = 0x8EB;
            ::dk::_error(4, original_data::str_005C4AA8, kind);
        }
    }
    path_current_unit() = nullptr;
    return 3;
}

} // namespace

Word Pathsrch_ContinueAStarSearch() {
    auto* unit = path_current_unit();
    assert_native(unit != nullptr, 0x64E, original_data::str_005C436C, original_data::str_005C4364);
    auto* path = &unit->path;
    const auto goal = search_goal();
    const auto first_direction = unit->id % 8;

    for (;;) {
        const auto xy = pop_frontier();
        if (xy == UINT32_MAX) {
            break;
        }
        const auto point = unpack(xy);
        auto& source = cell(point);
        search_popped() = point;
        const auto remaining = magnitude(sub(search_goal().y, point.y)) + magnitude(sub(search_goal().x, point.x));
        if (remaining < search_best_remaining()) {
            search_best_remaining() = remaining;
            search_best() = point;
        }
        const bool near_goal = search_goal_radius() >= search_best_remaining();
        if (!near_goal) {
            source.flags |= 0x10U;
            auto direction = first_direction;
            for (int i = 0; i < 8; ++i) {
                relax_neighbor(unit, point, source, step(point, direction), goal, direction);
                direction = direction == 7 ? 0 : direction + 1;
            }
        }

        ++search_call_work();
        ++path_unit_queues()[search_team()].work;
        ++search_unit_work();
        if (near_goal) {
            break;
        }
        if (search_base_budget() <= search_call_work()) {
            return 2;
        }
        if (search_unit_quota() <= search_unit_work()) {
            break;
        }
    }

    if (equal(search_popped(), search_goal())) {
        return reconstruct(path, 3);
    }
    search_popped() = search_best();
    const auto& best = cell(search_best());
    if (best.stamp != row_marks()[search_best().y] && !equal(search_best(), search_start())) {
        if (search_messages_enabled()) {
            unit_message(original_data::str_005C43B8);
        }
        path_current_unit() = nullptr;
        return 0;
    }
    if (equal(search_best(), search_start()) || Pathsrch_UnitsInTheWayOfFoundAStarPath()) {
        return trace_fallback(unit);
    }
    return reconstruct(path, 4);
}

} // namespace dk
