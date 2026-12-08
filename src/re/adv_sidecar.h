#pragma once

// Dark Reign Advanced Renewal: what the game's save format has no room for
// (building number groups, units holding position) goes into a small text
// file next to the save: "<save>.adv".

#include <string>

namespace dk::adv {

std::string Sidecar_Path(const char* save_path);
void Sidecar_Write(const char* save_path);
void Sidecar_Read(const char* save_path);   // after the save's body has been read

} // namespace dk::adv
