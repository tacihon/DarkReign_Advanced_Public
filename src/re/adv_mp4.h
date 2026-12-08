#pragma once

// Dark Reign Advanced Renewal: MP4 intro pack. When "<movie>.mp4" sits next to
// the game's "<movie>.smk", the MP4 plays instead (Windows, Media Foundation).
// Without the pack nothing changes.

namespace dk::adv {

// Plays the MP4 in the game window until it ends or `interrupted()` returns
// true. Returns false when the file could not be played (the caller then plays
// the SMK as usual).
bool PlayMp4(const char* path, bool (*interrupted)());

} // namespace dk::adv
