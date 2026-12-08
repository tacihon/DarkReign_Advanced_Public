#pragma once

// Dark Reign Advanced Renewal settings: dkreign_Advanced.ini next to the game.
// The launcher writes it; the game reads it at startup and stores the window
// state back. Plain "key=value" lines under "[Section]" headers.

#include <filesystem>
#include <string>

namespace dk::adv {

inline constexpr const char* kSettingsFile = "dkreign_Advanced.ini";

// Defaults to the working directory, which is the game folder.
void SetSettingsPath(const std::filesystem::path& path);
const std::filesystem::path& SettingsPath();

int GetInt(const char* section, const char* key, int fallback);
// Clamped to [minimum, maximum]; values outside fall back.
int GetInt(const char* section, const char* key, int fallback, int minimum, int maximum);
std::string GetString(const char* section, const char* key, const std::string& fallback);

// Updates the value in memory; Save() writes the file when something changed.
void SetInt(const char* section, const char* key, int value);
void SetString(const char* section, const char* key, const std::string& value);
bool Save();

// Drops what was read so the next Get reads the file again (tests, launcher).
void Reload();

} // namespace dk::adv
