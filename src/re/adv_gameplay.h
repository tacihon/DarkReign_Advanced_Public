#pragma once

// Dark Reign Advanced Renewal: single-player gameplay tuning. Multiplayer keeps
// the stock values so lockstep games stay in sync with other clients.

#include "dk_globals.h"

namespace dk::adv {

inline bool SinglePlayer() noexcept { return ::dk::g_multiplayer_active == 0; }

// The human player's own team in single player. Behaviour tweaks (pursuit, damage
// tolerance, leaving the repair bay) apply to these units only: computer teams
// keep the stock behaviour.
inline bool PlayerTeam(int team) noexcept {
    return SinglePlayer() && team >= 0 && team < 9 && ::dk::teams()[team].type == 1;
}

// Hulls and infantry bodies (parts without a parent) turn this many times faster.
inline constexpr unsigned kTurnSpeedMultiplier = 3;
// The pathfinder's node budget per tick is this many times the stock one.
inline constexpr unsigned kStockPathBudget = 200; // Pathsrch_Init(50, 50, 200)
inline constexpr unsigned kPathBudgetMultiplier = 30;
// A vehicle moves off once its hull is within this angle of the step direction
// (full turn = 2^24); infantry and hover units move off at once.
inline constexpr unsigned kTurnGoAngle = 0x1000000u * 90u / 360u;
// The player's units: how long (timer cycles, stock 100) a unit blocked by another
// waits before it looks for a new way, and how long when the other is on the move.
inline constexpr unsigned kBlockedWait = 40;
inline constexpr unsigned kBlockedWaitForMover = 20;
// Damage tolerance "high": retreat for repair at this share of health.
inline constexpr int kHighToleranceRetreatPercent = 10;

} // namespace dk::adv
