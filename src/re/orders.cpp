#include "orders.h"
#include "adv_gameplay.h"
#include "adv_attackmove.h"
#include "dk_data.h"
#include <cstdio>
#include "ai.h"
#include "debug.h"
#include "error.h"
#include "igievnt.h"
#include "net.h"
#include "net_slot.h"
#include "tactics.h"
#include "tlog.h"
#include "unitinit.h"
#include "utils.h"

#include "build.h"
#include "dk_globals.h"
#include "gamemsg.h"
#include "iterate.h"
#include "map.h"
#include "random.h"
#include "save.h"
#include "save_archive.h"
#include "syncstr.h"
#include "target.h"
#include "team.h"
#include "timer.h"
#include "trail.h"
#include "unitact.h"
#include "unitid.h"
#include "unitlist.h"
#include "unitmisc.h"
#include "unitmove.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iterator>

namespace dk {
namespace {

inline auto& pending_orders() noexcept { return ::dk::g_primary_orders; }
UNIT_LIST previous_selection_storage{};
inline auto& previous_selection() noexcept { return previous_selection_storage; }
UNIT_LIST cycle_selection_storage[9]{};
inline auto& cycle_selection() noexcept { return cycle_selection_storage; }
UNIT_LIST interpreted_selection_storage[9]{};
inline auto& interpreted_selection() noexcept { return interpreted_selection_storage; }
int orders_initialized_storage{};
inline auto& orders_initialized() noexcept { return orders_initialized_storage; }
int order_state_storage{};
inline auto& order_state() noexcept { return order_state_storage; }
inline int& orders_viewing_team() noexcept { return ::dk::g_viewing_team; }
inline int& multiplayer_quit() noexcept { return ::dk::g_video_state; }
inline const char*& orders_log_file() noexcept { return ::dk::g_trace_file; }
inline int& orders_log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& orders_error_file() noexcept { return ::dk::g_error_file; }
inline int& orders_error_line() noexcept { return ::dk::g_error_line; }
inline auto& orders_sync_file() noexcept { return ::dk::g_orders_sync_file; }
inline auto& orders_sync_line() noexcept { return ::dk::g_orders_sync_line; }
inline auto& orders_log_enabled() noexcept { return ::dk::tactics_run_options.orders_log_enabled; }
inline auto& suppress_alliance_message() noexcept { return ::dk::game_rule_flags[4]; }
const auto& order_names() noexcept { return original_data::order_names; }

UNIT_LIST* payload_list(ORDER* order) { return &order->selected_units; }

bool queued_selection_matches(int team, const UNIT_LIST& units) {
    auto* remaining = units.head;
    bool matches = true;
    // Compare the replayed IDs without copying the selection. A clear can
    // discard a mismatching prefix, so keep replaying after a mismatch.
    const auto append = [&](const UNIT_LIST& list) {
        for (auto* node = list.head; matches && node; node = node->next) {
            if (!remaining || remaining->handle.id != node->handle.id) {
                matches = false;
                break;
            }
            remaining = remaining->next;
        }
    };
    append(cycle_selection()[team]);
    for (const auto* queue : {&order_queue(), &pending_orders()}) {
        for (auto* order = queue->head; order; order = order->next) {
            if (order->flags != team) continue;
            if (order->type == 0) {
                remaining = units.head;
                matches = true;
            } else if (order->type == 1) {
                append(*payload_list(order));
            }
        }
    }
    return matches && !remaining;
}

int add_word(int a, int b) { return std::bit_cast<int>(std::uint32_t(a) + std::uint32_t(b)); }


BUILDING* building_for(int id) { return ::dk::Build_ID2Pointer(id); }
UNIT_TYPE* unit_type_for(int id) { return ::dk::Units_GetTypePtr(id); }

GAME_MSG* order_message(std::size_t index) { return game_message_slots[index]; }


void assert_native(bool condition, int line, const char* file, const char* expression) {
    if (!condition) {
        ::dk::Debug_Assert(line, file, expression);
    }
}

template<class... Args>
void action_log(int level, int line, const char* file, const char* format, Args... args) {
    orders_log_file() = file;
    orders_log_line() = line;
    ::dk::tlog(level, format, args...);
}

template<class T>
void put(ORDER& order, unsigned offset, int value) {
    const T stored = static_cast<T>(value);
    std::memcpy(order.payload + offset, &stored, sizeof(stored));
}

template<class T>
T get(const ORDER& order, unsigned offset) {
    T value{};
    std::memcpy(&value, order.payload + offset, sizeof(value));
    return value;
}

template<class T>
void write_one(void* stream, const T& value) { std::fwrite(&value, 1, sizeof(value), static_cast<std::FILE*>(stream)); }

template<class T>
T read_one(void* stream) {
    T value{};
    std::fread(&value, 1, sizeof(value), static_cast<std::FILE*>(stream));
    return value;
}

template<class Fill>
bool enqueue(int team, int type, int length, Fill fill) {
    auto* order = Orders_AllocOrder(type, length, team);
    if (!order) return false;
    fill(*order);
    Orders_Add(&pending_orders(), order);
    return true;
}

void enqueue_empty(int team, int type) { enqueue(team, type, 0, [](ORDER&) {}); }
void enqueue_byte(int team, int type, int value) {
    enqueue(team, type, 1, [&](ORDER& order) { put<std::uint8_t>(order, 0, value); });
}
void enqueue_word(int team, int type, int value) {
    enqueue(team, type, 4, [&](ORDER& order) { put<std::int32_t>(order, 0, value); });
}
void enqueue_location(int team, int type, int id, int x, int y) {
    enqueue(team, type, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 0, id);
        put<std::uint16_t>(order, 4, x);
        put<std::uint16_t>(order, 6, y);
    });
}
void enqueue_move(int team, const UNIT_LIST* units, int type, int x, int y, int mode) {
    Orders_UpdateSelected(team, units);
    enqueue(team, type, 6, [&](ORDER& order) {
        put<std::uint16_t>(order, 2, x);
        put<std::uint16_t>(order, 4, y);
        put<std::uint8_t>(order, 0, mode);
    });
}
void enqueue_target(int team, const UNIT_LIST* units, int type, int id, int mode) {
    Orders_UpdateSelected(team, units);
    enqueue(team, type, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 0, id);
        put<std::uint8_t>(order, 4, mode);
    });
}

void interpret_unphase(UNIT* unit, ORDER*) { Units_SOrderUnPhase(unit); }
void interpret_unmorph(UNIT* unit, ORDER*) { Units_SOrderUnMorph(unit); }
void interpret_automove_off(UNIT* unit, ORDER*) {
    unit->next_order.kind = 0;
    Units_SOrderStop(unit);
}
void interpret_special(UNIT* unit, ORDER*) { Units_InitiateSpecialFunction(unit); }

void order_attack(UNIT* unit, TARGET* target, int mode) {
    Orders_StopAutoMoveAndClearNextState(unit);
    Units_SOrderStop(unit);
    unit->behavior[0] = mode == 1 || (mode == 2 && unit->type->default_attack_mode == 1) ? 0 : 2;
    Units_SOrderAttack(unit, target, unit->tile_x, unit->tile_y, -1, -1);
}

} // namespace

void Orders_GroupLocation(UNIT_LIST* units, int* x, int* y) {
    *y = 0;
    *x = 0;
    if (!units->count) return;
    for (auto* node = units->head; node; node = node->next) {
        if (!UnitId_Valid(&node->handle)) continue;
        *x = add_word(*x, node->handle.pointer->tile_x);
        *y = add_word(*y, node->handle.pointer->tile_y);
    }
    *x /= units->count;
    *y /= units->count;
}

void Orders_UpdateSelected(int team, const UNIT_LIST* units) {
    assert_native(units != nullptr, 0xB1, original_data::str_005FC188, original_data::str_005FC178);
    auto* previous = &previous_selection();
    if (Units_ListAreSame(units, previous) &&
        static_cast<unsigned>(team) < std::size(cycle_selection()) &&
        queued_selection_matches(team, *units)) return;
    Units_ListClear(previous);
    Units_ListAppendList(previous, units);
    if (auto* order = Orders_AllocOrder(0, 0, team)) Orders_Add(&pending_orders(), order);
    else return;
    if (!previous->head) return;
    if (auto* order = Orders_AllocOrder(1, 12, team)) {
        Units_ListInit(payload_list(order));
        Units_ListAppendList(payload_list(order), previous);
        Orders_Add(&pending_orders(), order);
    }
}

void Orders_QueueClear(ORDER_QUEUE* queue) {
    auto* order = queue->head;
    while (order) {
        auto* next = order->next;
        Orders_FreeOrder(order);
        order = next;
    }
    *queue = {};
}

int Orders_Init() {
    order_state() = 0;
    if (orders_initialized()) return 0;
    pending_orders() = {};
    order_queue() = {};
    order_free() = nullptr;
    for (int team = 0; team < 9; ++team) {
        Units_ListInit(&interpreted_selection()[team]);
        Units_ListInit(&cycle_selection()[team]);
    }
    Units_ListInit(&previous_selection());
    orders_initialized() = 1;
    return 1;
}

int Orders_Close() {
    if (!orders_initialized()) return 0;
    Orders_QueueClear(&pending_orders());
    Orders_QueueClear(&order_queue());
    for (int team = 0; team < 9; ++team) {
        Units_ListClose(&interpreted_selection()[team]);
        Units_ListClose(&cycle_selection()[team]);
    }
    Units_ListClose(&previous_selection());
    Orders_FreeOrdersList(order_free());
    order_free() = nullptr;
    orders_initialized() = 0;
    return 0;
}

namespace {

bool capture_selection(const UNIT_LIST& list, std::vector<std::int32_t>& ids) {
    if (list.count < 0) return false;
    for (auto* node = list.head; node; node = node->next) {
        if (ids.size() >= static_cast<std::size_t>(list.count)) return false;
        ids.push_back(node->handle.id);
    }
    return ids.size() == static_cast<std::size_t>(list.count);
}

bool valid_archive_order(const OrderSaveState::Entry& order) {
    return order.type < 72 && order.flags < 9 && order.command <= order.payload.size() &&
           (order.type == 1 || order.selected_ids.empty());
}

bool write_selection(SaveWriter& writer, const std::vector<std::int32_t>& ids) {
    if (ids.size() > UINT32_MAX) return false;
    writer.write_u32(static_cast<std::uint32_t>(ids.size()));
    for (const auto id : ids) writer.write_i32(id);
    return writer.good();
}

bool read_selection(SaveReader& reader, std::vector<std::int32_t>& ids) {
    const auto count = reader.read_u32();
    if (!reader.good() || count > reader.remaining_bytes() / 4) return false;
    ids.resize(count);
    for (auto& id : ids) id = reader.read_i32();
    return reader.good();
}

} // namespace

bool Orders_CaptureArchive(OrderSaveState& state) {
    OrderSaveState captured;
    const std::array sources{&pending_orders(), &order_queue()};
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const auto& source = *sources[i];
        auto& queue = captured.queues[i];
        if (source.count < 0) return false;
        for (auto* order = source.head; order; order = order->next) {
            if (queue.size() >= static_cast<std::size_t>(source.count)) return false;
            auto& record = queue.emplace_back();
            record.type = order->type;
            record.command = order->command;
            record.flags = order->flags;
            if (!valid_archive_order(record)) return false;
            if (order->type == 1) {
                if (!capture_selection(*payload_list(order), record.selected_ids)) return false;
            } else {
                std::copy_n(order->payload, order->command, record.payload.begin());
            }
        }
        if (queue.size() != static_cast<std::size_t>(source.count)) return false;
    }
    for (std::size_t team = 0; team < captured.interpreted.size(); ++team) {
        if (!capture_selection(interpreted_selection()[team], captured.interpreted[team]) ||
            !capture_selection(cycle_selection()[team], captured.cycle[team])) return false;
    }
    if (!capture_selection(previous_selection(), captured.previous)) return false;
    captured.sync_error = order_state();
    state = std::move(captured);
    return true;
}

bool Orders_WriteArchive(SaveWriter& writer, const OrderSaveState& state) {
    for (const auto& queue : state.queues) {
        if (queue.size() > UINT32_MAX) return false;
        writer.write_u32(static_cast<std::uint32_t>(queue.size()));
        for (const auto& record : queue) {
            if (!valid_archive_order(record)) return false;
            writer.write_u8(record.type);
            writer.write_u8(record.command);
            writer.write_u8(record.flags);
            if (record.type == 1) {
                if (!write_selection(writer, record.selected_ids)) return false;
            } else {
                writer.write_bytes(std::as_bytes(std::span{record.payload}.first(record.command)));
            }
        }
    }
    for (std::size_t team = 0; team < state.interpreted.size(); ++team) {
        if (!write_selection(writer, state.interpreted[team]) ||
            !write_selection(writer, state.cycle[team])) return false;
    }
    if (!write_selection(writer, state.previous)) return false;
    writer.write_i32(state.sync_error);
    return writer.good();
}

bool Orders_ReadArchive(SaveReader& reader, OrderSaveState& state) {
    OrderSaveState decoded;
    for (auto& queue : decoded.queues) {
        const auto count = reader.read_u32();
        if (!reader.good() || count > reader.remaining_bytes() / 3) return false;
        for (std::uint32_t i = 0; i < count; ++i) {
            auto& record = queue.emplace_back();
            record.type = reader.read_u8();
            record.command = reader.read_u8();
            record.flags = reader.read_u8();
            if (!reader.good() || !valid_archive_order(record)) return false;
            if (record.type == 1) {
                if (!read_selection(reader, record.selected_ids)) return false;
            } else if (!reader.read_bytes(std::as_writable_bytes(std::span{record.payload}.first(record.command)))) {
                return false;
            }
        }
    }
    for (std::size_t team = 0; team < decoded.interpreted.size(); ++team) {
        if (!read_selection(reader, decoded.interpreted[team]) ||
            !read_selection(reader, decoded.cycle[team])) return false;
    }
    if (!read_selection(reader, decoded.previous)) return false;
    decoded.sync_error = reader.read_i32();
    if (!reader.at_end()) return false;
    state = std::move(decoded);
    return true;
}

bool Orders_ApplyArchive(const OrderSaveState& state) {
    struct StagedOrders {
        ORDER_QUEUE queues[2]{};
        UNIT_LIST interpreted[9]{}, cycle[9]{}, previous{};
        ~StagedOrders() {
            for (auto& queue : queues) Orders_QueueClear(&queue);
            for (auto& list : interpreted) Units_ListClose(&list);
            for (auto& list : cycle) Units_ListClose(&list);
            Units_ListClose(&previous);
        }
    } staged;
    for (std::size_t i = 0; i < state.queues.size(); ++i) {
        for (const auto& record : state.queues[i]) {
            if (!valid_archive_order(record)) return false;
            auto* order = Orders_AllocOrder(record.type, record.command, record.flags);
            if (!order) return false;
            Orders_Add(&staged.queues[i], order);
            if (record.type == 1) {
                auto* list = payload_list(order);
                Units_ListInit(list);
                for (const auto id : record.selected_ids) Units_ListAppend(list, nullptr, id);
                if (static_cast<std::size_t>(list->count) != record.selected_ids.size()) return false;
            } else {
                std::copy_n(record.payload.begin(), record.command, order->payload);
            }
        }
    }
    const auto stage_selection = [](UNIT_LIST& list, const auto& ids, int team) {
        for (const auto id : ids) Units_ListAppend(&list, Units_IdToUnitPtrOffMap(id, team), id);
        return static_cast<std::size_t>(list.count) == ids.size();
    };
    for (int team = 0; team < 9; ++team) {
        if (!stage_selection(staged.interpreted[team], state.interpreted[team], team) ||
            !stage_selection(staged.cycle[team], state.cycle[team], team)) return false;
    }
    if (!stage_selection(staged.previous, state.previous, -1)) return false;
    std::swap(staged.queues[0], pending_orders());
    std::swap(staged.queues[1], order_queue());
    for (int team = 0; team < 9; ++team) {
        std::swap(staged.interpreted[team], interpreted_selection()[team]);
        std::swap(staged.cycle[team], cycle_selection()[team]);
    }
    std::swap(staged.previous, previous_selection());
    order_state() = state.sync_error;
    return true;
}

ORDER* Orders_AllocOrder(int type, int length, int team) {
    auto* order = order_free();
    if (order) order_free() = order->next;
    else order = static_cast<ORDER*>(dk_malloc(sizeof(ORDER)));
    if (!order) return nullptr;
    *order = {};
    order->type = static_cast<std::uint8_t>(type);
    order->command = static_cast<std::uint8_t>(length);
    order->flags = static_cast<std::uint8_t>(team);
    return order;
}

void Orders_FreeOrder(ORDER* order) {
    if (order->type == 1) Units_ListClose(payload_list(order));
    order->next = order_free();
    order_free() = order;
}

void Orders_FreeOrdersList(ORDER* order) {
    while (order) {
        auto* next = order->next;
        void* allocation = order;
        dk_free(&allocation);
        order = next;
    }
}

void Orders_Add(ORDER_QUEUE* queue, ORDER* order) {
    order->next = nullptr;
    if (queue->tail) queue->tail->next = order;
    else queue->head = order;
    queue->tail = order;
    queue->count = add_word(queue->count, 1);
}

ORDER* Orders_Get(ORDER_QUEUE* queue) {
    auto* order = queue->head;
    if (order) {
        queue->head = order->next;
        if (!queue->head) queue->tail = nullptr;
        queue->count = add_word(queue->count, -1);
    }
    return order;
}

ORDER* Orders_Peek(const ORDER_QUEUE* queue) {
    return queue->head;
}

int Orders_MoveAll(ORDER_QUEUE* source, ORDER_QUEUE* destination) {
    while (auto* order = Orders_Get(source)) Orders_Add(destination, order);
    return destination->count;
}

int Orders_OrdersQueued() {
    return Orders_MoveAll(&pending_orders(), &order_queue());
}

void Orders_InterpretUnitOrders(ORDER* order, OrderUnitHandler handler) {
    Units_ListValidateTeam(&interpreted_selection()[order->flags], order->flags);
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &interpreted_selection()[order->flags]);
    while (auto* unit = Iterate_UnitNextList(&iterator)) handler(unit, order);
}

void Orders_StopAutoMoveAndClearNextState(UNIT* unit) {
    if (unit->current_order.kind == 18) Units_SOrderStop(unit);
    unit->next_order.kind = 0;
}

void Orders_InterpretUnitStop(UNIT* unit, ORDER*) {
    unit->next_order.kind = 0;
    Units_SOrderStop(unit);
}

void Orders_InterpretUnitMoveOrders(ORDER* order) {
    auto* selection = &interpreted_selection()[order->flags];
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, selection);
    while (auto* unit = Iterate_UnitNextList(&iterator)) Orders_StopAutoMoveAndClearNextState(unit);
    const bool attack_move = order->payload[0] == adv::kAttackMoveMode && adv::SinglePlayer();
    Units_SOrderMoveGroup(selection, get<std::uint16_t>(*order, 2), get<std::uint16_t>(*order, 4),
                          attack_move ? 0 : order->payload[0], order->flags);
    if (attack_move) adv::AttackMove_Begin(selection);
}

void Orders_InterpretUnitRotate(UNIT* unit, ORDER* order) {
    Units_SOrderRotate(unit, get<std::uint16_t>(*order, 2), get<std::uint16_t>(*order, 4));
}

void Orders_InterpretUnitFireAtGround(UNIT* unit, ORDER* order) {
    TARGET target{};
    Target_Setup(&target, 1, nullptr, nullptr, get<std::uint16_t>(*order, 0), get<std::uint16_t>(*order, 2));
    // Advanced: the player's Shift+A on the ground (stock: fire only from where the
    // unit stands) moves the unit until the spot is within range, then fires.
    int mode = order->payload[4];
    if (mode == 1 && adv::PlayerTeam(unit->team)) mode = 0;
    order_attack(unit, &target, mode);
}

void Orders_InterpretUnitSelfDestruct(UNIT* unit, ORDER*) {
    Units_SOrderSelfDestruct(unit);
}

void Orders_InterpretDumpResources(UNIT* unit, ORDER*) {
    Units_DumpResources(unit);
}

void Orders_InterpretUnitPhase(UNIT* unit, ORDER*) {
    Units_SOrderPhase(unit);
}

void Orders_InterpretUnitGrabUnit(UNIT*, ORDER* order) {
    ITERATOR iterator{};
    auto* selection = &interpreted_selection()[order->flags];
    Iterate_UnitInitList(&iterator, selection);
    while (auto* unit = Iterate_UnitNextList(&iterator)) Orders_StopAutoMoveAndClearNextState(unit);
    auto* victim = Units_IdToUnitPtr(get<int>(*order, 0), -1);
    if (!victim) return;
    TARGET target{};
    Target_Setup(&target, 2, victim, nullptr, 0, 0);
    ITERATOR attackers{};
    Iterate_UnitInitList(&attackers, &interpreted_selection()[order->flags]);
    while (auto* unit = Iterate_UnitNextList(&attackers)) {
        unit->behavior[0] = 2;
        Units_SOrderAttack(unit, &target, unit->tile_x, unit->tile_y, -1, -1);
    }
}

void Orders_InterpretFireAtUnit(ORDER* order) {
    auto* victim = Units_IdToUnitPtr(get<int>(*order, 0), -1);
    if (!victim) return;
    TARGET target{};
    Target_Setup(&target, 2, victim, nullptr, 0, 0);
    auto* selection = &interpreted_selection()[order->flags];
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, selection);
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        // Advanced (single player): medics/repairers treat a friend even when
        // several of them were sent together.
        const bool friendly = Team_AgreedRelation(unit->team, victim->team, 4) != 0;
        if ((unit->type->flags & 0x04000000U) &&
            ((!adv::SinglePlayer() && interpreted_selection()[order->flags].count != 1) || !friendly)) continue;
        order_attack(unit, &target, order->payload[4]);
    }
}

void Orders_InterpretFireAtBuilding(ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building) return;
    TARGET target{};
    int x{}, y{};
    ITERATOR iterator{};
    Iterate_UnitInitList(&iterator, &interpreted_selection()[order->flags]);
    while (auto* unit = Iterate_UnitNextList(&iterator)) {
        if (!::dk::Build_CalcAttackPos(building, unit, &x, &y)) continue;
        Target_Setup(&target, 3, nullptr, building, x, y);
        order_attack(unit, &target, order->payload[4]);
    }
}

void Orders_InterpretUnitScatter(UNIT* unit, ORDER*) {
    int dx = Random_Sync(6) + 2;
    int dy = Random_Sync(6) + 2;
    const int x_sign = Random_Sync(2);
    const int y_sign = Random_Sync(2);
    if (!x_sign) dx = -dx;
    if (!y_sign) dy = -dy;
    const int x = add_word(unit->tile_x, dx);
    const int y = add_word(unit->tile_y, dy);
    if (Map_ValidLocation(x, y)) Units_SOrderMove(unit, x, y);
}

void Orders_InterpretUnitAddLocal(UNIT* unit, ORDER* order) {
    Trail_AddWaypoint(unit->local_trail, order->payload[0], get<std::uint16_t>(*order, 2),
                     get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6));
}

void Orders_InterpretUnitClearLocal(UNIT* unit, ORDER*) {
    Units_ClearUnitTrails(unit);
    Units_SOrderStop(unit);
}

void Orders_InterpretUnitExeLocal(UNIT* unit, ORDER* order) {
    Units_SOrderFollowLocalTrail(unit, order->payload[0]);
}

void Orders_InterpretUnitExeGlobal(UNIT* unit, ORDER* order) {
    Units_SOrderFollowGlobalTrail(unit, order->payload[1], order->payload[0]);
}

void Orders_InterpretUnitGive(UNIT* unit, ORDER* order) {
    const int recipient = order->payload[0];
    if ((unit->type->side <= 3 && !(unit->type->special_flags & 1U)) ||
        teams()[recipient].expansion_units) Units_GiveUnitToOtherTeam(unit, recipient);
}

void Orders_InterpretUnitMorphIntoUnit(UNIT* unit, ORDER* order) {
    unit_type_for(order->payload[0]);
    auto* type = unit_type_for(order->payload[0]);
    Units_SOrderMorphUnit(unit, type, order->payload[1]);
}

void Orders_InterpretUnitMorphIntoOvl(UNIT* unit, ORDER* order) {
    Units_SOrderMorphOverlay(unit, &overlay_types()[order->payload[0]]);
}

void Orders_InterpretUnitBoardUnit(UNIT* unit, ORDER* order) {
    if (auto* carrier = Units_IdToUnitPtr(get<int>(*order, 0), order->flags)) Units_SOrderBoard(unit, carrier);
}

void Orders_InterpretUnitBoardBuilding(UNIT* unit, ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 0))) Units_SOrderBoardBuilding(unit, building);
}

void Orders_InterpretUnitTenacity(UNIT* unit, ORDER* order) {
    // Advanced (single player): a unit on a mission keeps the mission's pursuit.
    if (adv::SinglePlayer() && unit->current_order.kind == 18) return;
    Orders_StopAutoMoveAndClearNextState(unit);
    Units_SetUserTenacity(unit, order->payload[0]);
}

void Orders_InterpretUnitSelfPreservation(UNIT* unit, ORDER* order) {
    // Advanced (single player): changing damage tolerance does not end a mission.
    if (!(adv::SinglePlayer() && unit->current_order.kind == 18)) Orders_StopAutoMoveAndClearNextState(unit);
    Units_SetUserSelfPreservation(unit, order->payload[0]);
}

void Orders_InterpretUnitAutonomy(UNIT* unit, ORDER* order) {
    // Advanced (single player): a unit on a mission keeps the mission's autonomy.
    if (adv::SinglePlayer() && unit->current_order.kind == 18) return;
    Orders_StopAutoMoveAndClearNextState(unit);
    Units_SetUserAutonomy(unit, order->payload[0]);
}

void Orders_InterpretUnitSabotageBuilding(UNIT* unit, ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 0))) Units_SOrderSabotageBuilding(unit, building);
}

void Orders_InterpretUnitPowerSpike(UNIT* unit, ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 0))) Units_SOrderPowerSpike(unit, building);
}

void Orders_InterpretUnitEmpPulse(UNIT* unit, ORDER* order) {
    const auto id = get<int>(*order, 0);
    if (!id) Units_SOrderEmpPulse(unit, nullptr);
    else if (auto* building = building_for(id)) Units_SOrderEmpPulse(unit, building);
}

void Orders_InterpretDoBlend(UNIT* unit, ORDER*) {
    Units_ToggleBlend(unit);
}

void Orders_InterpretDoAlternateState(UNIT* unit, ORDER*) {
    Units_SOrderAlternateState(unit);
}

void Orders_InterpretGotoRepair(UNIT* unit, ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building) return;
    if (Team_GetRelation(building->team, unit->team) != 4) {
        action_log(2, 0x681, original_data::str_005FC524, original_data::str_005FC548);
        return;
    }
    const bool aircraft = (unit->type->flags & 0x400U) != 0;
    if (unit->hp >= unit->type->max_hp && (!unit->action_state[3] || !aircraft)) return;
    if (building->type->flags & (aircraft ? 0x80U : 8U)) {
        Units_SOrderRepairSelf(unit, building);
    }
}

void Orders_InterpretGotoRearm(UNIT* unit, ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building) return;
    if (Team_GetRelation(building->team, unit->team) != 4) {
        action_log(2, 0x6AE, original_data::str_005FC578, original_data::str_005FC59C);
        return;
    }
    const int maximum = Units_AmmoMax(unit);
    if (maximum <= Units_AmmoLeft(unit)) return;
    if (building->type->flags & (unit->category ? 0x10U : 0x20U)) {
        Units_SOrderRearmSelf(unit, building);
    }
}

void Orders_InterpretRepairSelf(UNIT* unit, ORDER*) {
    if (unit->hp == unit->type->max_hp) return;
    const std::uint8_t aircraft = (unit->type->flags & 0x400U) ? 0xFF : 0;
    auto* building = ::dk::Build_FindRepairBuilding(
        unit->team, aircraft, unit->tile_x, unit->tile_y);
    if (building) Units_SOrderRepairSelf(unit, building);
}

void Orders_InterpretRearmSelf(UNIT* unit, ORDER*) {
    const int maximum = Units_AmmoMax(unit);
    if (maximum <= Units_AmmoLeft(unit)) return;
    const std::uint8_t aircraft = unit->category == 0;
    auto* building = ::dk::Build_FindRearmBuilding(
        unit->team, aircraft, unit->tile_x, unit->tile_y);
    if (building) Units_SOrderRearmSelf(unit, building);
}

void Orders_InterpretSetupTransport(UNIT* unit, ORDER* order) {
    const int index = get<int>(*order, 0);
    if (!native_building_types() || index < 0 || index >= g_building_type_count) return;
    if (!Units_MatchedTransportPair(unit, &native_building_types()[index])) {
        action_log(2, 0x701, original_data::str_005FC5CC, original_data::str_005FC5F0);
        return;
    }
    if (auto* building = ::dk::Build_TileIsBuilding(
            get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6))) {
        Units_SetupReusedTransportTrail(unit, building);
    }
}

void Orders_InterpretAutoMoveOn(UNIT* unit, ORDER* order) {
    Units_SOrderAutomove(unit, order->payload[0]);
}

#define DK_DEFINE_BUILDING_INTERPRETER(va, name, callee_va, callee) \
    void name(ORDER* order) { \
        if (auto* building = building_for(get<int>(*order, 0))) { \
            callee(building); \
        } \
    }
DK_ORDERS_BUILDING_INTERPRETERS(DK_DEFINE_BUILDING_INTERPRETER)
#undef DK_DEFINE_BUILDING_INTERPRETER

void Orders_InterpretConstructBuilding(ORDER* order) {
    if (auto* unit = Units_IdToUnitPtr(get<int>(*order, 4), order->flags)) {
        Units_SOrderConstruct(unit, order->payload[0], get<std::uint16_t>(*order, 8), get<std::uint16_t>(*order, 10));
    }
}

void Orders_InterpretConstructUnit(ORDER* order) {
    auto* building = building_for(get<int>(*order, 4));
    auto* type = unit_type_for(order->payload[0]);
    if (!building || !type) return;
    if (building->team == orders_viewing_team()) building->disable_flags &= ~0xFFU;
    ::dk::Build_ConstructUnit(building, type);
}

void Orders_InterpretClearSelected(ORDER* order) {
    Units_ListClear(&cycle_selection()[order->flags]);
    Units_ListClear(&interpreted_selection()[order->flags]);
}

void Orders_UpdateSelectedUnitsTeam(int team) {
    auto* destination = &interpreted_selection()[team];
    Units_ListClear(destination);
    if (teams()[team].emp_active && !teams()[team].emp_cooldown) return;
    for (auto* node = cycle_selection()[team].head; node; node = node->next) {
        if (!UnitId_Valid(&node->handle)) continue;
        auto* unit = node->handle.pointer;
        if (unit->team == team && (unit->flags & 0x80U)) Units_ListAppend(destination, unit, node->handle.id);
    }
}

void Orders_UpdateSelectedUnits() {
    for (int team = 0; team < 9; ++team) Orders_UpdateSelectedUnitsTeam(team);
}

void Orders_InterpretAddSelected(ORDER* order) {
    Units_ListUpdatePtrs(payload_list(order), order->flags);
    Units_ListAppendList(&cycle_selection()[order->flags], payload_list(order));
    Orders_UpdateSelectedUnitsTeam(order->flags);
}

void Orders_InterpretGlobalAddWaypoint(ORDER* order) {
    Trail_AddWaypoint(&teams()[order->flags].trails[order->payload[0]], order->payload[1],
                     get<std::uint16_t>(*order, 2), get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6));
}

void Orders_InterpretDisembark(ORDER* order) {
    if (auto* unit = Units_IdToUnitPtr(get<int>(*order, 4), order->flags)) {
        if (order->payload[0]) Units_HoldDropAll(unit);
        else Units_HoldDropLast(unit);
    }
}

void Orders_InterpretUnitSpy(ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 4))) {
        Units_SOrderSpy(get<int>(*order, 0), order->flags, building, get<std::uint16_t>(*order, 8),
                        get<std::uint16_t>(*order, 10));
    }
}

void Orders_InterpretDisembarkBld(ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 4))) {
    (order->payload[0] ? &::dk::Build_HoldEjectAll : &::dk::Build_HoldEjectLast)(building);
    }
}

void Orders_InterpretTeleport(ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building || !building_category_actions[0xD2 + building->category]) {
        return;
    }
    ::dk::Build_HoldTeleportAll(
        building, get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6));
}

void hexdump(void* stream, const void* buffer, int size) {
    const auto* bytes = static_cast<const std::uint8_t*>(buffer);
    char ascii[17]{};
    for (int i = 0; i < size; ++i) {
        const int column = i & 15;
        if (!column) {
            if (i) std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC1AC, ascii);
            std::memset(ascii, ' ', 16);
            std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC1B8, i);
        }
        const int value = bytes[i];
        const int classified = _isctype(value, 0x157);
        ascii[column] = classified ? static_cast<char>(value) : '.';
        std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC1C0, value, i + 1 != size && column == 7 ? '-' : ' ');
    }
}

void Orders_DumpBuilding(const BUILDING* building, void* stream) {
    std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC1C8, building->id, building->team, building->tile_x, building->tile_y,
                   building->hp, building->category, building->type->description);
}

void Orders_DumpUnit(const UNIT* unit, void* stream) {
    std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC214, unit->id, int(unit->team), unit->tile_x, unit->tile_y, unit->hp,
                   unit->type->description);
}

void Orders_InterpretDumpLists(ORDER*) {
    char filename[260]{};
    ::dk::Utils_MakeFN(filename, ::dk::tactics_save_state.working_directory, original_data::str_005FC268, original_data::str_005FC264,
                                      original_data::str_005FC258, original_data::str_005FC250);
    auto* stream = std::fopen(filename, original_data::str_005FC26C);
    if (!stream) {
        action_log(2, 0x532, original_data::str_005FC490, original_data::str_005FC4B4);
        return;
    }
    std::setvbuf(stream, nullptr, 0, 4096);
    action_log(4, 0x4A4, original_data::str_005FC270, original_data::str_005FC294, filename);
    const auto time = Timer_GetCycles();
    std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC2B0, orders_viewing_team(), time);
    if (::dk::NET_multiplay()) {
        SyncStr_Dump(stream);
        for (int team = 0; team < 9; ++team) {
            const auto* name = Team_GetPlayerNameString(team);
            const auto& row = teams()[team];
            std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC2D8, team, name, row.type,
                           row.side, row.credits, row.unit_count, row.autonomy, row.tenacity, row.self_preservation);
        }
        const auto matrix = [&](const int (TEAM::*column)[9], const char* heading, const char* cell, const char* row_end) {
            std::fputs(heading, static_cast<std::FILE*>(stream));
            for (const auto& team : teams()) {
                for (int value : team.*column) std::fprintf(static_cast<std::FILE*>(stream), cell, value);
                std::fputs(row_end, static_cast<std::FILE*>(stream));
            }
        };
        matrix(&TEAM::relations, original_data::str_005FC330, original_data::str_005FC344, original_data::str_005FC348);
        matrix(&TEAM::shared_vision, original_data::str_005FC34C, original_data::str_005FC364, original_data::str_005FC368);
        matrix(&TEAM::seen_resources, original_data::str_005FC36C, original_data::str_005FC384, original_data::str_005FC388);
        std::fputs(original_data::str_005FC38C, static_cast<std::FILE*>(stream));
        for (const auto& team : teams()) {
            for (const auto& resource : team.resources) {
                std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC3A0,
                             resource.supply, resource.usage, resource.efficiency);
            }
            std::fputs(original_data::str_005FC3B0, static_cast<std::FILE*>(stream));
        }
        std::fputs(original_data::str_005FC3B4, static_cast<std::FILE*>(stream));
        for (int team = 0; team < 9; ++team) {
            const auto& row = teams()[team];
            std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC3C4, team,
                         std::bit_cast<int>(row.unit_kills), std::bit_cast<int>(row.building_kills),
                         std::bit_cast<int>(row.unit_losses), std::bit_cast<int>(row.building_losses),
                         std::bit_cast<int>(row.units_created), std::bit_cast<int>(row.buildings_completed));
            for (const int resource : row.resources_collected) {
                std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC428, resource);
            }
            std::fputs(original_data::str_005FC42C, static_cast<std::FILE*>(stream));
        }
    }
    std::fputs(original_data::str_005FC430, static_cast<std::FILE*>(stream));
    for (auto* building = building_head(); building; building = building->next) Orders_DumpBuilding(building, stream);
    std::fputs(original_data::str_005FC444, static_cast<std::FILE*>(stream));
    ITERATOR iterator{};
    Iterate_UnitInitAll(&iterator);
    while (auto* unit = Iterate_UnitNext(&iterator)) Orders_DumpUnit(unit, stream);
    action_log(4, 0x52E, original_data::str_005FC454, original_data::str_005FC478);
    std::fclose(static_cast<std::FILE*>(stream));
}

void Orders_InterpretGiveCredit(ORDER* order) {
    const int requested = (std::max)(0, get<int>(*order, 4));
    put<int>(*order, 4, requested);
    const int team = order->flags;
    const int recipient = order->payload[0];
    const int amount = (std::min)(teams()[team].credits, requested);
    Team_ChangeCredits(team, add_word(~amount, 1));
    ::dk::AI_UnspentCreditRemove(order->flags, amount);
    Team_ChangeCredits(order->payload[0], amount);
    ::dk::AI_UnspentCreditAdd(order->payload[0], amount);
    if (orders_viewing_team() == recipient) {
        const auto* sender_name = Team_GetPlayerNameString(team);
        GameMsg_TriggerVarXY(order_message(51), teams()[team].start.x,
                            teams()[team].start.y, amount, sender_name);
    } else if (orders_viewing_team() == team) {
        GameMsg_TriggerVar(order_message(52), amount, Team_GetPlayerNameString(recipient));
    }
}

void Orders_InterpretCheckSync(ORDER* order) {
    const auto expected = get<std::uint32_t>(*order, 0);
    const int team = order->flags;
    SyncStr_UnMark(team);
    if (SyncStr_CRC() == expected || order_state()) return;
    Orders_QueueDumpLists(orders_viewing_team());
    orders_log_file() = original_data::str_005FC4D4;
    orders_log_line() = 0x581;
    const auto crc = SyncStr_CRC();
    const auto cycles = Timer_GetCycles();
    ::dk::tlog(1, original_data::str_005FC4F8, cycles, crc, team, expected);
    order_state() = 1;
    ::dk::IGI_DoOutOfSyncWindow();
}

void Orders_InterpretUpgradeBuilding(ORDER* order) {
    if (auto* building = building_for(get<int>(*order, 0))) building->operational_flags |= 4U;
}

void Orders_InterpretChangeAlly(ORDER* order) {
    const int team = order->flags;
    const int recipient = order->payload[0];
    const auto team_to_slot = &::dk::NET_SLOT_team2slot;
    const auto slot_valid = &::dk::NET_SLOT_valid;
    if (!suppress_alliance_message() && recipient == orders_viewing_team() &&
        ::dk::NET_multiplay() && slot_valid(team_to_slot(team)) &&
        slot_valid(team_to_slot(recipient))) {
        const int outgoing = Team_GetRelation(team, recipient);
        const int incoming = Team_GetRelation(recipient, team);
        if (outgoing != 4 && incoming != 4 && order->payload[1] == 4) {
            const auto* name = Team_GetPlayerNameString(team);
            GameMsg_TriggerVarXY(order_message(53), teams()[team].start.x,
                                teams()[team].start.y, name);
        }
        GameMsg_TriggerStdXY(order_message(order->payload[1] == 1 ? 55 : 54),
                            teams()[team].start.x, teams()[team].start.y);
    }
    Team_SetRelation(order->flags, order->payload[0], order->payload[1]);
}

void Orders_InterpretUnpackBuilding(ORDER* order) {
    if (auto* unit = Units_IdToUnitPtr(get<int>(*order, 0), order->flags); unit && unit->package) {
        Units_DoUnpackBuilding(unit, get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6));
    }
}

void Orders_InterpretSetBldDest(ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building || building->team != order->flags) return;
    building->rally = {get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6)};
    building->exit = building->rally;
}

void Orders_InterpretSetClustDest(ORDER* order) {
    auto* building = building_for(get<int>(*order, 0));
    if (!building || building->team != order->flags) return;
    building->cluster = {get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6)};
}

void Orders_InterpretAITakeOver(ORDER* order) {
    ::dk::AI_WarmBoot(order->flags);
}

void Orders_InterpretGameSpeed(ORDER* order) {
    ::dk::Tactics_SetGameSpeed(get<int>(*order, 0));
    ::dk::IGI_TriggerInterfaceEventEx(0, order->flags);
}

void Orders_InterpretTacticalAI(ORDER* order) {
    const auto apply = [&](unsigned offset, void (* address)(int, int)) {
        const int value = get<int>(*order, offset);
        if (value != 3) address(order->flags, value);
    };
    apply(0, &::dk::Team_SetDefaultTenacity);
    apply(8, &::dk::Team_SetDefaultAutonomy);
    apply(4, &::dk::Team_SetDefaultSelfPres);
}

void Orders_InterpretSaveGame(ORDER*) {
    char filename[260]{};
    const auto directory = ::dk::tactics_save_state.saves_directory;
    const auto make = &::dk::Utils_MakeFN;
    make(filename, directory, original_data::str_005FC634, original_data::str_005FC630, original_data::str_005FC624, original_data::str_005FC620);
    ::dk::Save_DebugOn(filename);
    make(filename, directory, original_data::str_005FC64C, original_data::str_005FC648, original_data::str_005FC63C, original_data::str_005FC638);
    ::dk::Save_WriteGame(filename, 0);
}

void Orders_InterpretMultiPlayerQuit(ORDER* order) {
    action_log(4, 0x767, original_data::str_005FC650, original_data::str_005FC674, int(order->flags));
    if (order->flags == orders_viewing_team()) {
        action_log(4, 0x76B, original_data::str_005FC690, original_data::str_005FC6B4);
        multiplayer_quit() = get<int>(*order, 0);
        return;
    }
    action_log(4, 0x771, original_data::str_005FC6D4, original_data::str_005FC6F8, int(order->flags));
    const auto team_to_slot = &::dk::NET_SLOT_team2slot;
    if (::dk::NET_SLOT_valid(team_to_slot(order->flags))) {
        ::dk::NET_SLOT_quit(team_to_slot(order->flags));
    }
    if (get<int>(*order, 4)) {
        teams()[order->flags].surrendered = 1;
        teams()[order->flags].type = 0;
    } else {
        Orders_InterpretAITakeOver(order);
    }
}

void Orders_InterpretSpeedOrders(ORDER* order) {
    ::dk::IGI_SpeedOrders(get<int>(*order, 0));
}

void Orders_InterpretFlagMap(ORDER* order) {
    ::dk::IGI_FlagMap(
        order->flags, get<int>(*order, 0), get<std::uint16_t>(*order, 4), get<std::uint16_t>(*order, 6));
}

void Orders_LogOrder(void* stream, ORDER* order) {
    const auto* name = order->type < 72 ? order_names()[order->type] : original_data::str_005FC714;
    std::fprintf(static_cast<std::FILE*>(stream), original_data::str_005FC71C, Timer_GetCycles(), name,
                   int(order->type), int(order->command), int(order->flags));
    std::fflush(static_cast<std::FILE*>(stream));
}

void Orders_WriteOrder(void* stream, ORDER* order) {
    write_one(stream, order->type);
    if (order->type == 1) {
        const auto* list = payload_list(order);
        write_one(stream, static_cast<std::uint16_t>(list->count));
        write_one(stream, order->flags);
        for (auto* node = list->head; node; node = node->next) write_one(stream, node->handle.id);
    } else {
        write_one(stream, order->command);
        write_one(stream, order->flags);
        if (order->command && order->command <= sizeof(order->payload)) {
            std::fwrite(order->payload, 1, order->command, static_cast<std::FILE*>(stream));
        }
    }
}

ORDER* Orders_ReadOrder(void* stream) {
    const auto type = read_one<std::uint8_t>(stream);
    if (type == 1) {
        const auto count = read_one<std::uint16_t>(stream);
        const auto team = read_one<std::uint8_t>(stream);
        auto* order = Orders_AllocOrder(type, 12, team);
        if (!order) return nullptr;
        auto* list = payload_list(order);
        Units_ListInit(list);
        for (unsigned i = 0; i < count; ++i) Units_ListAppend(list, nullptr, read_one<int>(stream));
        return order;
    }
    const auto length = read_one<std::uint8_t>(stream);
    const auto team = read_one<std::uint8_t>(stream);
    if (length > sizeof(ORDER::payload)) {
        std::uint8_t discarded[255]{};
        std::fread(discarded, 1, length, static_cast<std::FILE*>(stream));
        return nullptr;
    }
    auto* order = Orders_AllocOrder(type, length, team);
    if (order && length) std::fread(order->payload, 1, length, static_cast<std::FILE*>(stream));
    return order;
}

void Orders_WriteOrderQueue(void* stream, ORDER_QUEUE* queue) {
    const auto count = static_cast<std::uint16_t>(queue->count);
    if (count) {
        write_one(stream, Timer_GetCycles());
        write_one(stream, count);
        for (auto* order = queue->head; order; order = order->next) Orders_WriteOrder(stream, order);
    }
    std::fflush(static_cast<std::FILE*>(stream));
}

void Orders_ReadOrderQueue(void* stream, ORDER_QUEUE* queue) {
    const auto count = read_one<std::uint16_t>(stream);
    for (unsigned i = 0; i < count; ++i) {
        if (auto* order = Orders_ReadOrder(stream)) Orders_Add(queue, order);
    }
}

std::uint32_t Orders_ReadUnitCycle(void* stream) {
    std::uint32_t cycle{};
    return std::fread(&cycle, 1, sizeof(cycle), static_cast<std::FILE*>(stream)) ? cycle : 0;
}

int Orders_InterpretOrder() {
    auto* order = Orders_Get(&order_queue());
    if (!order) return 0;
    Random_Sync(16);
    const auto log = &::dk::tlog;
    const int team = order->flags;
    if (order->type >= 72 || team >= 9) {
        Orders_FreeOrder(order);
        return 1;
    }
    if (orders_log_enabled() && order->type != 0x17) {
        orders_log_file() = original_data::str_005FC740;
        orders_log_line() = 0x88B;
        log(0x2000, original_data::str_005FC764, std::uint32_t(timer_cycles()), int(order->flags), int(order->type),
            int(order->command), order_names()[order->type]);
    }
    orders_sync_file() = original_data::str_005FC77C;
    orders_sync_line() = 0x893;
    const auto* type = SyncStr_Dec(order->type);
    const auto* credits = SyncStr_Dec(::dk::AI_UnspentCredits(team));
    const auto* funds = SyncStr_Dec(teams()[team].credits);
    const auto* owner = SyncStr_Dec(team);
    const auto* random = SyncStr_Dec(static_cast<int>(Random_Sync(999)));
    SyncStr_Add(original_data::str_005FC7C8, random, original_data::str_005FC7C0, owner, original_data::str_005FC7B4, funds,
                original_data::str_005FC7A8, credits, original_data::str_005FC7A0, type, order_names()[order->type], nullptr);
    if (teams()[order->flags].type != 1) {
        orders_log_file() = original_data::str_005FC7D0;
        orders_log_line() = 0x897;
        log(4, original_data::str_005FC7F4);
        Orders_FreeOrder(order);
        return 1;
    }
    const auto each = [&](OrderUnitHandler handler) { Orders_InterpretUnitOrders(order, handler); };
    // Advanced: any new order for units ends their attack-move.
    switch (order->type) {
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x0A: case 0x0D:
    case 0x1D: case 0x1E: case 0x1F: case 0x20: case 0x21: case 0x2E: case 0x32: case 0x34:
    case 0x37: case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3E: case 0x45: case 0x46:
        adv::AttackMove_Cancel(&interpreted_selection()[team]);
        break;
    default: break;
    }
    switch (order->type) {
    case 0x00: Orders_InterpretClearSelected(order); break;
    case 0x01: Orders_InterpretAddSelected(order); break;
    case 0x02:
        each(Orders_InterpretUnitStop);
        if (adv::Hold_TakeRequest(team) && adv::SinglePlayer()) adv::Hold_Begin(&interpreted_selection()[team]);
        break;
    case 0x03: Orders_InterpretUnitMoveOrders(order); break;
    case 0x04: each(Orders_InterpretUnitRotate); break;
    case 0x05: each(Orders_InterpretUnitFireAtGround); break;
    case 0x06: Orders_InterpretFireAtUnit(order); break;
    case 0x07: Orders_InterpretFireAtBuilding(order); break;
    case 0x08: each(Orders_InterpretUnitAddLocal); break;
    case 0x09: each(Orders_InterpretUnitClearLocal); break;
    case 0x0A: each(Orders_InterpretUnitExeLocal); break;
    case 0x0B: Orders_InterpretGlobalAddWaypoint(order); break;
    case 0x0C: Units_ClearGlobal(order->flags, order->payload[0]); break;
    case 0x0D: each(Orders_InterpretUnitExeGlobal); break;
    case 0x0E: Orders_InterpretConstructBuilding(order); break;
    case 0x0F: Orders_InterpretConstructUnit(order); break;
    case 0x10: Orders_InterpretDisembark(order); break;
    case 0x11: Orders_InterpretDisembarkBld(order); break;
    case 0x12: Orders_InterpretSellBuilding(order); break;
    case 0x13: Orders_InterpretCancelBuilding(order); break;
    case 0x14: Orders_InterpretTeleport(order); break;
    case 0x15:
        if (auto* node = interpreted_selection()[team].head) {
            if (auto* unit = Units_IdToUnitPtr(node->handle.id, team)) {
                const int viewer = orders_viewing_team();
                if (order->payload[0] == viewer) {
                    GameMsg_TriggerStdXY(order_message(49), unit->tile_x, unit->tile_y);
                } else if (unit->team == viewer) {
                    GameMsg_TriggerStdXY(order_message(50), unit->tile_x, unit->tile_y);
                }
            }
        }
        each(Orders_InterpretUnitGive);
        break;
    case 0x16: Orders_InterpretGiveCredit(order); break;
    case 0x17: Orders_InterpretCheckSync(order); break;
    case 0x18: Orders_InterpretChangeAlly(order); break;
    case 0x19: Orders_InterpretUpgradeBuilding(order); break;
    case 0x1A: each(Orders_InterpretUnitTenacity); break;
    case 0x1B: each(Orders_InterpretUnitSelfPreservation); break;
    case 0x1C: each(Orders_InterpretUnitAutonomy); break;
    case 0x1D: each(Orders_InterpretUnitMorphIntoUnit); break;
    case 0x1E: each(Orders_InterpretUnitMorphIntoOvl); break;
    case 0x1F: each(Orders_InterpretUnitBoardUnit); break;
    case 0x20: each(Orders_InterpretUnitBoardBuilding); break;
    case 0x21: each(Orders_InterpretUnitScatter); break;
    case 0x22: Orders_InterpretRepairBuilding(order); break;
    case 0x23: Orders_InterpretPauseConstruct(order); break;
    case 0x24: Orders_InterpretUnpauseConstruct(order); break;
    case 0x25: Orders_InterpretCancelConstruct(order); break;
    case 0x26: Orders_InterpretPackBuilding(order); break;
    case 0x27: Orders_InterpretUnpackBuilding(order); break;
    case 0x28: Orders_InterpretSetBldDest(order); break;
    case 0x29: Orders_InterpretSetClustDest(order); break;
    case 0x2A: Orders_InterpretDumpLists(order); break;
    case 0x2B: Orders_InterpretPowerToggle(order); break;
    case 0x2C: each(Orders_InterpretDoBlend); break;
    case 0x2D: each(Orders_InterpretDoAlternateState); break;
    case 0x2E: each(Orders_InterpretUnitSelfDestruct); break;
    case 0x2F: Orders_InterpretSellResource(order); break;
    case 0x30: each(Orders_InterpretUnitPhase); break;
    case 0x31: each(interpret_unphase); break;
    case 0x32: each(Orders_InterpretUnitGrabUnit); break;
    case 0x33: Orders_InterpretUnitSpy(order); break;
    case 0x34: each(Orders_InterpretUnitSabotageBuilding); break;
    case 0x35: each(interpret_unmorph); break;
    case 0x36: each(Orders_InterpretDumpResources); break;
    case 0x37: each(Orders_InterpretGotoRepair); break;
    case 0x38: each(Orders_InterpretGotoRearm); break;
    case 0x39: each(Orders_InterpretRepairSelf); break;
    case 0x3A: each(Orders_InterpretRearmSelf); break;
    case 0x3B: each(Orders_InterpretSetupTransport); break;
    case 0x3C: Orders_InterpretAITakeOver(order); break;
    case 0x3D: Orders_InterpretGameSpeed(order); break;
    case 0x3E: each(Orders_InterpretAutoMoveOn); break;
    case 0x3F: each(interpret_automove_off); break;
    case 0x40: each(interpret_special); break;
    case 0x41: Orders_InterpretTacticalAI(order); break;
    case 0x42: Orders_InterpretSaveGame(order); break;
    case 0x43: Orders_InterpretMultiPlayerQuit(order); break;
    case 0x44: Orders_InterpretSpeedOrders(order); break;
    case 0x45: each(Orders_InterpretUnitPowerSpike); break;
    case 0x46: each(Orders_InterpretUnitEmpPulse); break;
    case 0x47: Orders_InterpretFlagMap(order); break;
    default:
        orders_error_file() = original_data::str_005FC828;
        orders_error_line() = 0x9E7;
        ::dk::_error(4, original_data::str_005FC84C, int(order->type));
        break;
    }
    Orders_FreeOrder(order);
    return 1;
}

#define DK_DEFINE_ORDER_SIMPLE(va, name, type) \
    void name(int team) { \
        enqueue_empty(team, type); \
    }
DK_ORDERS_QUEUE_SIMPLE(DK_DEFINE_ORDER_SIMPLE)
#undef DK_DEFINE_ORDER_SIMPLE

#define DK_DEFINE_ORDER_SELECTION(va, name, type) \
    void name(int team, const UNIT_LIST* units) { \
        Orders_UpdateSelected(team, units); \
        enqueue_empty(team, type); \
    }
DK_ORDERS_QUEUE_SELECTION(DK_DEFINE_ORDER_SELECTION)
#undef DK_DEFINE_ORDER_SELECTION

#define DK_DEFINE_ORDER_SELECTION_BYTE(va, name, type) \
    void name(int team, const UNIT_LIST* units, int value) { \
        Orders_UpdateSelected(team, units); \
        enqueue_byte(team, type, value); \
    }
DK_ORDERS_QUEUE_SELECTION_BYTE(DK_DEFINE_ORDER_SELECTION_BYTE)
#undef DK_DEFINE_ORDER_SELECTION_BYTE

#define DK_DEFINE_ORDER_SELECTION_ID(va, name, type) \
    void name(int team, const UNIT_LIST* units, int value) { \
        Orders_UpdateSelected(team, units); \
        enqueue_word(team, type, value); \
    }
DK_ORDERS_QUEUE_SELECTION_ID(DK_DEFINE_ORDER_SELECTION_ID)
#undef DK_DEFINE_ORDER_SELECTION_ID

#define DK_DEFINE_ORDER_ID(va, name, type) \
    void name(int team, int value) { \
        enqueue_word(team, type, value); \
    }
DK_ORDERS_QUEUE_ID(DK_DEFINE_ORDER_ID)
#undef DK_DEFINE_ORDER_ID

#define DK_DEFINE_ORDER_LOCATION(va, name, type) \
    void name(int team, int value, int x, int y) { \
        enqueue_location(team, type, value, x, y); \
    }
DK_ORDERS_QUEUE_LOCATION(DK_DEFINE_ORDER_LOCATION)
#undef DK_DEFINE_ORDER_LOCATION

void Orders_QueueGlobalClear(int team, int trail) {
    enqueue_byte(team, 0x0C, trail);
}

void Orders_QueueGlobalAddWaypoint(int team, int trail, int action, int x, int y, int delay) {
    enqueue(team, 0x0B, 8, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, trail);
        put<std::uint8_t>(order, 1, action);
        put<std::uint16_t>(order, 2, x);
        put<std::uint16_t>(order, 4, y);
        put<std::uint16_t>(order, 6, delay);
    });
}

void Orders_QueueChangeGlobalTrail(int team, int trail, const TRAIL* route) {
    assert_native(trail >= 0, 0xA28, original_data::str_005FC870, original_data::str_005FC860);
    assert_native(trail < 30, 0xA29, original_data::str_005FC8B4, original_data::str_005FC894);
    Orders_QueueGlobalClear(team, trail);
    if (!route) return;
    for (auto* waypoint = route->head; waypoint; waypoint = waypoint->next) {
        Orders_QueueGlobalAddWaypoint(team, trail, waypoint->action, waypoint->x, waypoint->y, waypoint->delay);
    }
}

void Orders_QueueExecuteGlobalTrail(int team, const UNIT_LIST* units, int trail, int mode) {
    assert_native(trail >= 0, 0xA44, original_data::str_005FC8E8, original_data::str_005FC8D8);
    assert_native(trail < 30, 0xA45, original_data::str_005FC92C, original_data::str_005FC90C);
    Orders_UpdateSelected(team, units);
    if (enqueue(team, 0x0D, 2, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, trail);
        put<std::uint8_t>(order, 1, mode);
    }) && orders_viewing_team() == team) GameMsg_TriggerStd(order_message(56));
}

void Orders_QueueLocalAddWaypoint(int team, int action, int x, int y, int delay) {
    enqueue(team, 8, 8, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, action);
        put<std::uint16_t>(order, 2, x);
        put<std::uint16_t>(order, 4, y);
        put<std::uint16_t>(order, 6, delay);
    });
}

void Orders_QueueChangeLocalTrail(int team, const UNIT_LIST* units, const TRAIL* route) {
    Orders_UpdateSelected(team, units);
    Orders_QueueLocalClear(team);
    if (!route) return;
    for (auto* waypoint = route->head; waypoint; waypoint = waypoint->next) {
        Orders_QueueLocalAddWaypoint(team, waypoint->action, waypoint->x, waypoint->y, waypoint->delay);
    }
}

void Orders_QueueExecuteLocalTrail(int team, const UNIT_LIST* units, int mode) {
    Orders_UpdateSelected(team, units);
    if (enqueue(team, 0x0A, 1, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, mode);
    }) && orders_viewing_team() == team) GameMsg_TriggerStd(order_message(56));
}

void Orders_QueueRotate(int team, const UNIT_LIST* units, int x, int y, int mode) {
    enqueue_move(team, units, 4, x, y, mode);
}

void Orders_QueueMove(int team, const UNIT_LIST* units, int x, int y, int mode) {
    enqueue_move(team, units, 3, x, y, mode);
}

void Orders_QueueFireAtGround(int team, const UNIT_LIST* units, int x, int y, int mode) {
    Orders_UpdateSelected(team, units);
    enqueue(team, 5, 6, [&](ORDER& order) {
        put<std::uint16_t>(order, 0, x);
        put<std::uint16_t>(order, 2, y);
        put<std::uint8_t>(order, 4, mode);
    });
}

void Orders_QueueFireAtUnit(int team, const UNIT_LIST* units, int id, int mode) {
    enqueue_target(team, units, 6, id, mode);
}

void Orders_QueueFireAtBuilding(int team, const UNIT_LIST* units, int id, int mode) {
    enqueue_target(team, units, 7, id, mode);
}

void Orders_QueueSellBuilding(int team, int id) {
    assert_native(id != -1, 0xBCD, original_data::str_005FC964, original_data::str_005FC950);
    enqueue_word(team, 0x12, id);
}

void Orders_QueueCancelBuilding(int team, int id) {
    assert_native(id != -1, 0xBE1, original_data::str_005FC99C, original_data::str_005FC988);
    enqueue_word(team, 0x13, id);
}

void Orders_QueueMorphIntoUnit(int team, const UNIT_LIST* units, int type, int owner) {
    Orders_UpdateSelected(team, units);
    enqueue(team, 0x1D, 2, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, type);
        put<std::uint8_t>(order, 1, owner);
    });
}

void Orders_QueueDisembark(int team, int id, int index) {
    assert_native(id != -1, 0xC4B, original_data::str_005FCA08, original_data::str_005FC9F8);
    enqueue(team, 0x10, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 4, id);
        put<std::uint8_t>(order, 0, index);
    });
}

void Orders_QueueDisembarkBld(int team, int id, int index) {
    assert_native(id != -1, 0xC60, original_data::str_005FCA3C, original_data::str_005FCA2C);
    enqueue(team, 0x11, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 4, id);
        put<std::uint8_t>(order, 0, index);
    });
}

void Orders_QueueGiveCredits(int team, int recipient, int amount) {
    enqueue(team, 0x16, 8, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, recipient);
        put<std::int32_t>(order, 4, amount);
    });
}

void Orders_QueueCheckSync(int team) {
    if (SyncStr_Mark()) {
        enqueue(team, 0x17, 4, [&](ORDER& order) {
            std::uint32_t crc = SyncStr_CRC();
            std::memcpy(order.payload, &crc, sizeof(crc));
        });
    }
}

void Orders_QueueChangeAlly(int team, int recipient, int relation) {
    enqueue(team, 0x18, 2, [&](ORDER& order) {
        put<std::uint8_t>(order, 0, recipient);
        put<std::uint8_t>(order, 1, relation);
    });
}

void Orders_QueueConstructUnit(int team, int type, BUILDING* building) {
    if (enqueue(team, 0x0F, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 4, building->id);
        put<std::uint8_t>(order, 0, type);
    })) {
        building->disable_flags = (building->disable_flags & ~0xFFU) | 1U;
    }
}

void Orders_QueueConstructBuilding(int team, int id, int type, int x, int y) {
    enqueue(team, 0x0E, 12, [&](ORDER& order) {
        put<std::int32_t>(order, 4, id);
        put<std::uint8_t>(order, 0, type);
        put<std::uint16_t>(order, 8, x);
        put<std::uint16_t>(order, 10, y);
    });
}

void Orders_QueueSpy(int team, int unit_id, int building_id, int command, int prerequisite) {
    enqueue(team, 0x33, 12, [&](ORDER& order) {
        put<std::int32_t>(order, 0, unit_id);
        put<std::int32_t>(order, 4, building_id);
        put<std::uint16_t>(order, 8, command);
        put<std::uint16_t>(order, 10, prerequisite);
    });
}

void Orders_QueueSetupTransport(int team, const UNIT_LIST* units, int id, int x, int y) {
    Orders_UpdateSelected(team, units);
    enqueue_location(team, 0x3B, id, x, y);
}

void Orders_QueueGameSpeed(int speed) {
    enqueue_word(orders_viewing_team(), 0x3D, speed);
}

void Orders_QueueChangeTacticalAi(int team, int autonomy, int preservation, int tenacity) {
    enqueue(team, 0x41, 12, [&](ORDER& order) {
        put<std::int32_t>(order, 0, autonomy);
        put<std::int32_t>(order, 4, preservation);
        put<std::int32_t>(order, 8, tenacity);
    });
}

void Orders_QueueSaveGame() {
    enqueue_empty(orders_viewing_team(), 0x42);
}

void Orders_QueueMultiPlayerQuit(int team, int first, int second) {
    enqueue(team, 0x43, 8, [&](ORDER& order) {
        put<std::int32_t>(order, 0, first);
        put<std::int32_t>(order, 4, second);
    });
}

void Orders_QueuePowerToggle(int team, int building_id) {
    enqueue_word(team, 0x2B, building_id);
}

} // namespace dk
