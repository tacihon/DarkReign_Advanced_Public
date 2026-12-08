#include "adv_sidecar.h"

#include "adv_attackmove.h"
#include "build.h"
#include "igievnt.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace dk::adv {

std::string Sidecar_Path(const char* save_path) {
    std::filesystem::path path(save_path ? save_path : "");
    path.replace_extension(".adv");
    return path.string();
}

void Sidecar_Write(const char* save_path) {
    if (!save_path || !*save_path) return;
    std::ostringstream text;
    for (int group = 0; group < 10; ++group) {
        int ids[64];
        const int count = IGI_AdvBuildingGroupIds(group, ids, 64);
        if (!count) continue;
        text << "G " << group;
        for (int i = 0; i < count; ++i) text << ' ' << ids[i];
        text << "\r\n";
    }
    for (int i = 0; i < Hold_Count(); ++i) {
        int id{}, team{};
        Hold_Get(i, id, team);
        text << "H " << id << ' ' << team << "\r\n";
    }
    const auto path = Sidecar_Path(save_path);
    std::error_code error;
    if (text.str().empty()) {
        std::filesystem::remove(path, error);
        return;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text.str();
}

void Sidecar_Read(const char* save_path) {
    IGI_AdvClearBuildingGroups();
    std::ifstream in(Sidecar_Path(save_path), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        char kind{};
        fields >> kind;
        if (kind == 'G') {
            int group = -1, id = 0;
            fields >> group;
            while (fields >> id)
                if (auto* building = Build_ID2Pointer(id)) IGI_AdvAddToBuildingGroup(group, building);
        } else if (kind == 'H') {
            int id = 0, team = -1;
            if (fields >> id >> team) Hold_Add(id, team);
        }
    }
}

} // namespace dk::adv
