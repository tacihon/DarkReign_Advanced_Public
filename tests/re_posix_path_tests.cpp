#include "dk_platform_posix.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
namespace fs = std::filesystem;

struct Scratch {
    fs::path path;
    ~Scratch() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

int failures{};

void check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        ++failures;
    }
}
} // namespace

int main() {
    auto pattern = (fs::temp_directory_path() / "re-posix-path-tests-XXXXXX").string();
    const auto* directory = ::mkdtemp(pattern.data());
    if (!directory) {
        std::perror("mkdtemp");
        return 1;
    }
    const Scratch scratch{directory};
    const auto game = scratch.path / "gamedata";
    const auto conf = scratch.path / "conf";
    const auto save = scratch.path / "save";
    const auto units = game / "dark/deftxt/units.txt";
    fs::create_directories(units.parent_path());
    std::ofstream(units) << "units";
    std::ofstream(game / "tactics.cfg") << "tactics";
    std::ofstream(game / "layout.cfg") << "layout";

    using namespace dk::posix;
    ConfigureRoots(game.c_str(), conf.c_str(), save.c_str());
    check(SeedUserConfig(), "config seeding failed");
    check(fs::exists(conf / "TACTICS.CFG") && fs::exists(conf / "LAYOUT.CFG") &&
              fs::is_directory(save), "portable writable roots were not seeded");
    check(ResolveAssetPath("DARK\\DEFTXT\\UNITS.TXT", false) == units, "case-insensitive read failed");
    check(ResolveAssetPath("tactics.cfg", true) == conf / "TACTICS.CFG", "config write route failed");
    check(ResolveAssetPath("save/slot.sav", true) == save / "slot.sav", "save write route failed");
    check(ResolveAssetPath("progress.prg", true) == save / "progress.prg", "progress write route failed");

#ifndef DARKREIGN_PORTMASTER
    const auto scenarios = game / "dark/scenario/single";
    fs::create_directories(scenarios);
    constexpr auto map = "dark/scenario/single/testmap";
    constexpr auto scenario = "dark/scenario/single/testmap/testmap.scn";
    check(ResolveAssetPath(map, true) == scenarios / "testmap", "scenario directory route failed");
    check(ResolveAssetPath("gamedata/DARK/SCENARIO/SINGLE/testmap/testmap.scn", true) ==
              scenarios / "testmap/testmap.scn", "prefixed scenario file route failed");
    check(::_mkdir(map) == 0, "scenario mkdir failed");
    if (auto* file = OpenAsset(scenario, "wb")) {
        check(std::fputs("scenario", file) >= 0, "scenario write failed");
        check(std::fclose(file) == 0, "scenario close failed");
    } else {
        check(false, "scenario open for writing failed");
    }
    check(fs::exists(scenarios / "testmap/testmap.scn"), "scenario file missing");
    check(::_unlink(scenario) == 0, "scenario unlink failed");
    check(::_rmdir(map) == 0, "scenario rmdir failed");
    fs::create_symlink(units, scenarios / "units.scn");
    check(ResolveAssetPath("dark/scenario/single/units.scn", true).empty(), "scenario symlink escaped");
#endif

    for (const auto* path : {"dkreign.exe", "dark/deftxt/units.txt", "../escape.cfg",
                             "dark/scenario/../../escape.scn"}) {
        check(ResolveAssetPath(path, true).empty(), path);
    }
    return failures != 0;
}
