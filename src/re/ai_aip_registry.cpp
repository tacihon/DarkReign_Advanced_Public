#include "ai.h"

#if defined(DARKREIGN_RUNTIME_DATA)
#include "aip.h"
#include "endcond.h"
#include "engine_trace.h"
#include "iparse_records.h"
#include "scenario_team_fields.h"
#include "tfscen.h"

#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace dk {
namespace {
struct AipRegistry {
    int modified;
    StoredData<C_LIST_CELL> cached_cell;
    int count;
    StoredData<C_LIST_CELL> head, tail;
};
DK_ASSERT_SIZE(AipRegistry, 0x14);
DK_GLOBAL(AipRegistry, aip_registry, 0x00718AB0U)
DK_GLOBAL(int, aip_registry_initialized, 0x005EB7F8U)

void release_registry() {
    auto& list = aip_registry();
    while (auto* entry = list.head.get()) {
        AIP_Delete(static_cast<AIP*>(entry->data.get()));
        list.head = entry->next;
        if (list.head) list.head->previous = nullptr;
        else list.tail = nullptr;
        --list.count;
        void* allocation = entry;
        dk_free(&allocation);
    }
    list = {-999, {}, 0, {}, {}};
}
}

void __fastcall AI_AIPInit() {
    DK_HIT(AI_AIPInit);
    if (aip_registry_initialized() || aip_registry().count || aip_registry().head || aip_registry().tail)
        throw std::logic_error("Close the active AIP registry before initialization");
    aip_registry() = {-999, {}, 0, {}, {}};
    aip_registry_initialized() = 1;
}

AIP* __fastcall AI_AIPLoad(int team, const char* name) {
    DK_HIT(AI_AIPLoad);
    if (!aip_registry_initialized() || !name || !*name ||
        team < 0 || team >= ScenarioTeamFields::count)
        throw std::logic_error("Invalid AIP registry load");
    char filename[0x104]{};
    if (!Textfile_EndMakeFilename(filename, name)) return nullptr;
    auto& list = aip_registry();
    if (list.count == std::numeric_limits<int>::max()) throw std::length_error("AIP registry is full");
    auto* profile = AIP_load_AIP(filename);
    if (!profile) return nullptr;
    auto* entry = static_cast<C_LIST_CELL*>(dk_calloc(1, sizeof(C_LIST_CELL)));
    if (!entry) {
        AIP_Delete(profile);
        throw std::bad_alloc();
    }
    entry->data = profile;
    entry->next = list.head;
    if (list.head) list.head->previous = entry;
    else list.tail = entry;
    list.head = entry;
    list.modified = -999;
    ++list.count;
    return profile;
}

void __fastcall AI_AIPClose() {
    DK_HIT(AI_AIPClose);
    if (!aip_registry_initialized()) return;
    release_registry();
    aip_registry_initialized() = 0;
}

void __fastcall Endcond_LoadAIPs() {
    DK_HIT(Endcond_LoadAIPs);
    if (!aip_registry_initialized() || aip_registry().count)
        throw std::logic_error("Condition AIP preload requires an empty initialized registry");
    auto& memory = portmaster::EnginePlatform::current().memory();
    auto* expansion_warning = memory.get(portmaster::LegacyRef<int>{0x0074D708U});
    auto* base_warning = memory.get(portmaster::LegacyRef<int>{0x0074D70CU});
    const auto previous_base_warning = *base_warning;
    const auto previous_expansion_warning = *expansion_warning;
    struct PendingProfile { END_STATE* state; portmaster::LegacyWord address; };
    std::vector<PendingProfile> pending;
    try {
        for (int team = 0; team < ScenarioTeamFields::count; ++team) {
            const auto type = ScenarioTeamFields::get<ScenarioTeamFields::type>(team);
            const auto* tree = Endcond_GetTree(team, true);
            if ((type != 1 && type != 2) || !tree || !tree->states) continue;
            for (auto* entry = tree->states->head.get(); entry; entry = entry->next.get()) {
                auto* state = memory.get(portmaster::LegacyRef<END_STATE>{entry->data_word});
                const auto* bytes = reinterpret_cast<const char*>(state);
                if (portmaster::load_word(bytes + 0x34) || !std::memchr(bytes + 0x24, '\0', 0x10))
                    throw std::logic_error("Invalid condition AIP attachment");
                const auto* name = bytes + 0x24;
                if (!*name) continue;
                auto* profile = AI_AIPLoad(team, name);
                if (!profile) throw std::runtime_error("Missing condition AIP: " + std::string(name));
                pending.push_back({state, memory.encode(profile)});
            }
        }
    } catch (...) {
        release_registry();
        *base_warning = previous_base_warning;
        *expansion_warning = previous_expansion_warning;
        throw;
    }
    for (const auto& entry : pending)
        portmaster::store_word(reinterpret_cast<std::byte*>(entry.state) + 0x34, entry.address);
}
}
#endif
