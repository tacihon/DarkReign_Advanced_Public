#include "endcond.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include "build.h"
#include "building_actor_record.h"
#include "engine_trace.h"
#include "genllist.h"
#include "prereq.h"
#include "region.h"
#include "scenario_team_fields.h"
#include "unitmisc.h"

#include <cstring>
#include <bit>
#include <stdexcept>

namespace dk {
namespace {
template<std::size_t Offset, class T>
T criterion_field(const END_CRITERIA& criterion) {
    static_assert(Offset + sizeof(T) <= sizeof(END_CRITERIA));
    T value;
    std::memcpy(&value, reinterpret_cast<const std::byte*>(&criterion) + Offset, sizeof(T));
    return value;
}

template<class Predicate>
int poll_actor_ids(END_CRITERIA* criterion, Predicate matched, int remaining = 0) {
    if (!criterion) throw std::invalid_argument("Missing actor criterion");
    auto& memory = portmaster::EnginePlatform::current().memory();
    auto* list = memory.get(criterion_field<0xC, portmaster::LegacyRef<GLL>>(*criterion));
    if (!list) return 0;
    GLL_First(list);
    while (list->count && list->position <= list->count) {
        if (matched(GLL_GetInteger(list))) GLL_RemoveInteger(list);
        // The stock polled list advances after removal as well.
        GLL_Next(list);
    }
    return list->count <= remaining;
}

PrereqId building_prerequisite(const BUILDING_TYPE& type) {
    PrereqId id;
    std::memcpy(&id, type.prerequisite_data + 4, sizeof(id));
    return id;
}

int count_buildings(int team, END_CRITERIA* criterion, bool begun) {
    if (!criterion || team < 0 || team >= ScenarioTeamFields::count)
        throw std::invalid_argument("Invalid building construction criterion");
    auto& memory = portmaster::EnginePlatform::current().memory();
    if (!*memory.get(portmaster::LegacyRef<std::uint8_t>{0x005FA66CU}))
        throw std::logic_error("Building criterion requires initialized prerequisites");
    auto prerequisite = criterion_field<0x10, int>(*criterion);
    if (!prerequisite) {
        const auto* name = memory.get(criterion_field<0xC, portmaster::LegacyRef<char>>(*criterion));
        if (!name) throw std::logic_error("Building criterion has no authored definition name");
        prerequisite = PREREQ_WhatIs(name);
        if (!prerequisite) prerequisite = -1;
        std::memcpy(reinterpret_cast<std::byte*>(criterion) + 0x10, &prerequisite, sizeof(prerequisite));
    }
    if (prerequisite == -1) return 0;
    const auto* region = memory.get(criterion_field<8, portmaster::LegacyRef<REGION>>(*criterion));
    const auto word = [](int value) { return static_cast<unsigned>(value); };
    const auto pixel = [&](int tile) { return std::bit_cast<int>(word(tile) * 24U - 12U); };
    const auto end_pixel = [&](int first, int size) { return std::bit_cast<int>(word(first) + word(size) * 24U); };
    const auto dimension = [](unsigned placement) { return static_cast<int>((placement & 15U) ^ 8U) - 8; };
    const auto head = *memory.get(portmaster::LegacyRef<portmaster::LegacyRef<BUILDING>>{0x0071792CU});
    auto remaining = *memory.get(portmaster::LegacyRef<int>{0x00717920U});
    int count = 0;
    for (auto* actor = memory.get(head); actor; actor = actor->next.get()) {
        if (remaining-- <= 0) throw std::logic_error("Invalid building criterion actor chain");
        if (actor->team != team || (!begun && !(actor->state_flags & 1U))) continue;
        const auto* type = actor->type.get();
        if (!type) throw std::logic_error("Building criterion actor has no definition");
        if (building_prerequisite(*type) != prerequisite) {
            if (!begun || actor->category != 7) continue;
            const auto* upgrade = type->upgrade.get();
            if (!upgrade) throw std::logic_error("Building criterion actor has no pending upgrade");
            if (building_prerequisite(*upgrade) != prerequisite) continue;
        }
        if (region) {
            const auto x = pixel(actor->tile_x), y = pixel(actor->tile_y);
            if (region->x > x || region->y > y ||
                region->right_or_radius < end_pixel(x, dimension(type->placement >> 16)) ||
                region->bottom < end_pixel(y, dimension(type->placement >> 20))) continue;
        }
        ++count;
    }
    if (remaining) throw std::logic_error("Invalid building criterion actor count");
    return count >= criterion_field<0x14, int>(*criterion);
}
}

int __fastcall Endcond_CheckBuildBuilding(int team, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckBuildBuilding);
    return count_buildings(team, criterion, false);
}

int __fastcall Endcond_CheckBeginBuildBuilding(int team, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckBeginBuildBuilding);
    return count_buildings(team, criterion, true);
}

int __fastcall Endcond_CheckMoveUnitsToRegion(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckMoveUnitsToRegion);
    if (!criterion) throw std::invalid_argument("Missing unit move criterion");
    auto& memory = portmaster::EnginePlatform::current().memory();
    const auto* region = memory.get(criterion_field<8, portmaster::LegacyRef<REGION>>(*criterion));
    if (!region) throw std::logic_error("Unit move criterion has no region");
    return poll_actor_ids(criterion, [region](int id) {
        const auto* unit = Units_IdToUnitPtr(id, -1);
        return unit && Region_IsTileXYInRegion(region, unit->tile_x, unit->tile_y);
    }, criterion_field<0x14, int>(*criterion));
}

int __fastcall Endcond_CheckDestroyBuilding(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckDestroyBuilding);
    return poll_actor_ids(criterion, [](int id) { return !Build_ID2Pointer(id); });
}

int __fastcall Endcond_CheckDestroyUnit(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckDestroyUnit);
    return poll_actor_ids(criterion, [](int id) {
        return !Units_IdToUnitPtrOffMap(id, -1) && !Units_IdToUnitPtr(id, -1);
    });
}

int __fastcall Endcond_CheckCaptureUnit(int, END_CRITERIA* criterion) {
    DK_HIT(Endcond_CheckCaptureUnit);
    return poll_actor_ids(criterion, [](int id) {
        const auto* unit = Units_IdToUnitPtr(id, -1);
        return unit && (unit->flags & 1U);
    });
}
}
#endif
