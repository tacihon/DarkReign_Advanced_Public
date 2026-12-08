#pragma once

// Dark Reign Advanced Renewal: attack-move (single player). A + click on the
// ground moves the selection, and each unit stops to fight what it meets on
// the way (medics and repairers treat damaged friends instead), then carries
// on to its own spread-out destination.

#include "dk_structs.h"

namespace dk::adv {

// Move order mode (payload byte) that marks an attack-move.
inline constexpr int kAttackMoveMode = 2;

void AttackMove_Begin(const UNIT_LIST* units);
void AttackMove_Cancel(const UNIT_LIST* units);
void AttackMove_Tick();
void AttackMove_Reset();
bool AttackMove_Active(const UNIT* unit);

// Hold position (H): the unit stays where it is, fires at what comes into
// range, never chases and never pulls back. Ends with the unit's next order.
void Hold_Request(int team);          // the team's next Stop order starts a hold
bool Hold_TakeRequest(int team);
void Hold_Begin(const UNIT_LIST* units);
bool Hold_Active(const UNIT* unit);

// For the save sidecar: the units that hold position, and restoring one.
int Hold_Count();
void Hold_Get(int index, int& id, int& team);
void Hold_Add(int id, int team);

} // namespace dk::adv
