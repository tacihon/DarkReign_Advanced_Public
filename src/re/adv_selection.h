#pragma once

// Dark Reign Advanced Renewal: buildings selected together with the primary
// selected building (Shift+click adds one, Ctrl+click or a double click picks
// every building of that kind on screen). Production, repair, power and sell
// commands then apply to all of them.

#include "buildid.h"
#include "dk_structs.h"

#include <vector>

namespace dk::adv {

inline std::vector<BUILD_ID> g_extra_buildings;

// Visit the extra buildings that still exist and belong to `team`.
template <class Visit>
void ForEachExtraBuilding(int team, Visit visit) {
    for (auto& handle : g_extra_buildings) {
        auto* building = BuildId_Valid(&handle) ? BuildId_Ptr(&handle) : nullptr;
        if (building && building->team == team) visit(building);
    }
}

} // namespace dk::adv
