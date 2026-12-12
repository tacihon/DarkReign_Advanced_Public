#if defined(DARKREIGN_RUNTIME_DATA)
#include "endcond.h"

#include "build.h"
#include "building_actor_record.h"
#include "engine_trace.h"
#include "genllist.h"
#include "unit_actor_record.h"
#include "unitmisc.h"

#include <bit>
#include <stdexcept>

namespace dk {
namespace {
using portmaster::LegacyRef;
using portmaster::LegacyWord;
using portmaster::load_word;

constexpr int item_capacity = 200;
constexpr std::uint32_t watched_unit = 0x200U;
constexpr std::uint32_t watched_building = 8U;
struct DeadItem {
    std::int32_t id, count;
};
DK_ASSERT_SIZE(DeadItem, 8);
DK_ASSERT_OFFSET(DeadItem, count, 4);

DK_GLOBAL_ARRAY(DeadItem, dead_items, item_capacity, 0x00718B90U)
DK_GLOBAL(int, dead_item_count, 0x00719254U)
DK_GLOBAL(int, marked_items, 0x00718B54U)
DK_GLOBAL(StoredData<const char>, trace_file, 0x00727608U)
DK_GLOBAL(int, trace_line, 0x0072772CU)

template<class T>
T* resolve(LegacyWord word) {
    return portmaster::EnginePlatform::current().memory().get(LegacyRef<T>{word});
}

LegacyWord field(const END_CRITERIA& criterion, unsigned offset) {
    return load_word(reinterpret_cast<const std::byte*>(&criterion) + offset);
}

template<class... Args>
void log(int level, int line, LegacyWord file, LegacyWord format, Args... args) {
    const auto text = [](LegacyWord address) { return reinterpret_cast<const char*>(va_to_addr(address)); };
    trace_file() = text(file);
    trace_line() = line;
    orig_fn<void (__cdecl*)(int, const char*, ...)>(0x00461C90U)(level, text(format), args...);
}

int checked_death_count() {
    const auto count = dead_item_count();
    if (count < 0 || count > item_capacity) throw std::logic_error("Invalid condition dead-item count");
    return count;
}

int first_death_count(int id) {
    const auto count = checked_death_count();
    for (int i = 0; i < count; ++i)
        if (dead_items()[i].id == id) return dead_items()[i].count;
    return -1;
}

void mark(std::uint32_t& flags, std::uint32_t mask) {
    if (flags & mask) return;
    auto& count = marked_items();
    if (count < 0 || count >= item_capacity) throw std::logic_error("Invalid condition marked-item count");
    // Stock terminates when the 200th previously unmarked actor is reached.
    if (count == item_capacity - 1) throw std::overflow_error("Too many actors watched by this condition state");
    ++count;
    flags |= mask;
}

// Like GLL_Traverse, this does not touch the cursor. Integer IDs must not
// pass through GLL's pointer payload decoder.
template<class Visit>
void each_word(const GLL& list, Visit visit) {
    if (list.count < 0) throw std::logic_error("Invalid condition dead-item list count");
    auto word = load_word(&list.head);
    for (int i = 0; i < list.count; ++i) {
        const auto* node = resolve<GLL_NODE>(word);
        if (!node) throw std::logic_error("Truncated condition dead-item list");
        visit(node->data_word, i + 1);
        word = load_word(&node->next);
    }
    if (word) throw std::logic_error("Invalid condition dead-item list length");
}

void mark_criteria(END_CRITERIA* criterion, unsigned depth = 0) {
    if (!criterion) throw std::invalid_argument("Null dead-item criterion");
    if (depth >= 256) throw std::logic_error("Dead-item criterion depth exceeded");
    switch (criterion->kind) {
    case 0: case 1: {
        const auto* list = resolve<GLL>(field(*criterion, 4));
        if (!list) throw std::logic_error("Dead-item Boolean criterion has no list");
        each_word(*list, [depth](LegacyWord word, int) {
            mark_criteria(resolve<END_CRITERIA>(word), depth + 1);
        });
        break;
    }
    case 2: case 31: case 33:
        mark_criteria(resolve<END_CRITERIA>(field(*criterion, 4)), depth + 1);
        break;
    case 35: case 36:
        if (const auto* list = resolve<GLL>(field(*criterion, 0xC))) {
            const auto visit = criterion->kind == 35 ? &Endcond_DeadItemCheckSingleBuilding :
                                                       &Endcond_DeadItemCheckSingleUnit;
            each_word(*list, [visit](LegacyWord word, int index) { visit(std::bit_cast<int>(word), index); });
        }
        break;
    }
}

int poll(END_CRITERIA* criterion, int line, LegacyWord file, LegacyWord format) {
    if (!criterion) throw std::invalid_argument("Null dead-item criterion");
    auto* list = resolve<GLL>(field(*criterion, 0xC));
    if (!list) {
        log(2, line, file, format);
        return 0;
    }
    const auto count = std::bit_cast<int>(field(*criterion, 0x18));
    GLL_First(list);
    while (list->count && list->position <= list->count) {
        if (first_death_count(GLL_GetInteger(list)) == count) GLL_RemoveInteger(list);
        // Stock advances after removal, so adjacent matches need another poll.
        GLL_Next(list);
    }
    return list->count == 0;
}
} // namespace

void Endcond_ResetDeadItems() {
    dead_item_count() = 0;
    marked_items() = 0;
}

void Endcond_MarkInitialStateDeadItems(END_STATE* state) {
    if (!state) throw std::invalid_argument("Null initial state for dead-item marking");
    marked_items() = 0;
    if (const auto* list = resolve<GLL>(load_word(&state->conditions))) {
        each_word(*list, [](LegacyWord word, int index) {
            Endcond_DeadItemCheckCondition(resolve<END_CONDITION>(word), index);
        });
    }
}

int __fastcall Endcond_DeadItemCheckSingleUnit(int id, int) {
    DK_HIT(Endcond_DeadItemCheckSingleUnit);
    if (auto* unit = Units_IdToUnitPtr(id, -1)) mark(unit->flags, watched_unit);
    else log(1, 0x46, 0x005EA3D4U, 0x005EA3F8U, id);
    return 0;
}

int __fastcall Endcond_DeadItemCheckSingleBuilding(int id, int) {
    DK_HIT(Endcond_DeadItemCheckSingleBuilding);
    if (auto* building = Build_ID2Pointer(id)) mark(building->state_flags, watched_building);
    else log(1, 0x66, 0x005EA480U, 0x005EA4A4U, id);
    return 0;
}

int __fastcall Endcond_DeadItemCheckCriteria(END_CRITERIA* criterion, int) {
    DK_HIT(Endcond_DeadItemCheckCriteria);
    mark_criteria(criterion);
    return 0;
}

int __fastcall Endcond_DeadItemCheckCondition(END_CONDITION* condition, int) {
    DK_HIT(Endcond_DeadItemCheckCondition);
    if (!condition) throw std::invalid_argument("Null dead-item condition");
    mark_criteria(resolve<END_CRITERIA>(load_word(&condition->criteria)));
    return 0;
}

void __fastcall Endcond_DeadItemAdd(int id, int count) {
    DK_HIT(Endcond_DeadItemAdd);
    const auto index = checked_death_count();
    if (index == item_capacity) throw std::overflow_error("Condition dead-item table is full");
    dead_items()[index] = {id, count};
    dead_item_count() = index + 1;
}

int __fastcall Endcond_CheckTeamDestroyBuilding(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckTeamDestroyBuilding);
    return poll(criterion, 0x404, 0x005EA7C0U, 0x005EA7E4U);
}

int __fastcall Endcond_CheckTeamDestroyUnit(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckTeamDestroyUnit);
    return poll(criterion, 0x4B7, 0x005EA8C4U, 0x005EA8E8U);
}

} // namespace dk
#endif
