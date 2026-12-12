#include "shell_cdrom.h"

#include "dk_data.h"
#include "dk_platform.h"

#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk {


namespace {

char selected_cd_drive_storage{};
inline auto& selected_cd_drive() noexcept { return selected_cd_drive_storage; }
#ifdef _WIN32
char volume_name_storage[32]{};
inline auto& volume_name() noexcept { return volume_name_storage; }
#endif

} // namespace

int CD_GetCDDrives() {
    // 005884F0: xor eax, eax; ret. The on-disk patch bypasses drive enumeration.
    return 0;
}

char CD_CDDriveLetter() {
    return selected_cd_drive();
}

int CD_SelectVolume(const char*) {
    // The pinned 1.4 patch bypasses the volume lookup and selects ','.
    selected_cd_drive() = ',';
    return 1;
}

const char* CD_GetVolumeName(char drive) {
#ifdef DARKREIGN_RUNTIME_DATA
    (void)drive;
    return nullptr;
#else
    char root[32]{};
    std::memcpy(root, original_data::cd_root_template, sizeof(original_data::cd_root_template));
    root[0] = drive;
    char filesystem[32]{};
    DWORD serial{}, maximum_component{}, flags{};
    const auto query = &::GetVolumeInformationA;
    return query(root, volume_name(), 32, &serial, &maximum_component, &flags, filesystem, 32)
        ? volume_name() : nullptr;
#endif
}

} // namespace dk
