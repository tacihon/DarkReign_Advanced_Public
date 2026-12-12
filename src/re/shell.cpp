#include "shell.h"
#include "adv_sidecar.h"
#include "adv_settings.h"
#include "timer.h"
#include "dk_data.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#include "sdl_input.h"
#endif
#include <cstdlib>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <mbstring.h>
#endif

#include "backbuf.h"
#include "cursor.h"
#include "dk_globals.h"
#include "edit.h"
#include "error.h"
#include "font.h"
#include "graph.h"
#include "mlstring.h"
#ifdef DARKREIGN_PORTMASTER
#include "mm_instant_entry.h"
#endif
#include "packman.h"
#include "parse_it.h"
#include "random.h"
#include "save.h"
#include "shell_cdrom.h"
#include "shell_chunks.h"
#include "shell_redsmk.h"
#include "shell_redwin.h"
#include "sound.h"
#include "tactics.h"
#include "tlog.h"
#include "utils.h"
#include "video.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace dk {
namespace {

char shell_text_first[0xFF]{};
char shell_text_second[0xFF]{};
char* shell_string{shell_text_first};
#ifdef DARKREIGN_RUNTIME_DATA
decltype(original_data::shell_layout_defaults) shell_layout{};
#else
auto shell_layout = original_data::shell_layout_defaults;
#endif

#ifdef DARKREIGN_PORTMASTER
struct ShellTextFocus {
    const int& editing;
    ~ShellTextFocus() { Input_SetTextFocus(editing != 0); }
};
#endif
int shell_credits_mode{};
int shell_suppress_escape{};
int shell_layout_loaded{};
int shell_configured{};
int screen_reset_storage{};
inline auto& screen_reset() noexcept { return screen_reset_storage; }
int screen_dirty_storage{};
inline auto& screen_dirty() noexcept { return screen_dirty_storage; }
void* credits_storage[4]{};
inline auto& credits() noexcept { return credits_storage; }
void* shell_chunks_storage[8]{};
inline auto& shell_chunks() noexcept { return shell_chunks_storage; }
SOUND_EFFECT shell_effects_storage[14]{};
inline auto& shell_effects() noexcept { return shell_effects_storage; }
SHELL_ARCHIVE_NODE* archive_root_storage{};
inline auto& archive_root() noexcept { return archive_root_storage; }
char briefing_storage[0x1388]{};
inline auto& briefing() noexcept { return briefing_storage; }
inline int& single_byte_text() noexcept { return ::dk::g_latin_fonts; }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline int& log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }

char configured_fonts[18][32]{};
void* dialog_image{};
int dialog_animation_frames{}, dialog_timeout{}, delay_countdown{}, cd_error_reason{};
#ifdef DARKREIGN_RUNTIME_DATA
int training_mission_base{}, credits_height{};
#else
int training_mission_base = original_data::training_mission_base_initial;
int credits_height = original_data::credits_height_initial;
#endif
int credits_scroll_y{}, credits_scroll_speed{}, credits_scroll_delay{};
GRAPH_CLIP_RECT credits_clip{};
SOUND_EFFECT shell_themes[3]{};
RedwinWord delay_action{}, mission_confirm_action{}, mission_last_key{}, campaign_last_key{};
EDIT_ZONE mission_edit_zone{}, campaign_edit_zone{};
int mission_editing{}, mission_edit_minimum{}, mission_confirming{}, mission_has_selection{};
int campaign_editing{}, campaign_edit_minimum{}, campaign_overwrite{}, expansion_mission_highlight{};
ShellProgressState mission_save_info{}, mission_previous_progress{}, campaign_save_info{}, scenario_save_info{};
char mission_file_name[0x104]{}, mission_file_path[0x104]{}, mission_edit_buffer[0x100]{}, mission_format_key[0x100]{};
char campaign_file_name[0x100]{}, campaign_file_path[0x100]{}, campaign_edit_buffer[0x100]{};
char scenario_file_name[0x100]{}, scenario_file_path[0x100]{}, archive_row_text[0x80]{};
SHELL_ARCHIVE_NODE* archive_selected_node{};
REDWIN_WINDOW *fixed_mission_heading{}, *fixed_mission_first_flag{}, *fixed_mission_second_flag{}, *fixed_mission_return{};
REDWIN_WINDOW* fixed_mission_buttons[12]{};
REDWIN_WINDOW* expansion_mission_buttons[14]{};
REDWIN_WINDOW* training_buttons[2]{};
REDWIN_WINDOW* credits_controls[3]{};
REDWIN_WINDOW* archive_rows[20]{};
REDWIN_WINDOW* campaign_fields[5]{};
REDWIN_WINDOW *mission_selected_row{}, *mission_save_list{}, *mission_save_heading{}, *mission_name_label{},
              *mission_briefing_list{}, *mission_save_hover_row{}, *mission_result_list{}, *mission_mode_label{},
              *mission_briefing_title{};
REDWIN_WINDOW *scenario_list{}, *scenario_selected_row{}, *scenario_name{}, *scenario_author{}, *scenario_description{},
              *scenario_selected_list{}, *scenario_save_list{};
REDWIN_WINDOW *campaign_save_list{}, *campaign_selected_list{}, *training_briefing_list{}, *expansion_briefing_list{},
              *expansion_selected_mission{}, *expansion_result_list{}, *expansion_summary_list{}, *archive_list{},
              *credits_title{};

void draw_window_picture(REDWIN_WINDOW* window) {
    if (!window->parent && Video_HasShellBackdrop()) {
        if (auto* bb = Backbuf_GetBackbuffer(); bb && bb->pixels) {
            Graph_BmpFill(bb, nullptr, nullptr, 0);
        }
        return;
    }
    if (const auto* picture = window->picture) {
        redwinDrawPIXL(picture, window->x, window->y,
            window->width, window->height, 0, 0);
    }
}

RedwinWord word(const void* pointer) {
    return reinterpret_cast<RedwinWord>(pointer);
}

REDWIN_WINDOW* save_notice_window{};
const char* save_notice{};

RedwinWord load_selected_save(REDWIN_WINDOW* window, const char* filename, ShellProgressState* info) {
    save_notice_window = window;
    save_notice = nullptr;
    if (Save_ReadShellInfo(filename, info)) {
        save_notice = "This saved game is invalid or could not be read.";
        return 0;
    }
    const bool expansion = Save_GameExpansion();
    if (expansion && !Tactics_ExpansionInstalled()) {
        save_notice = "This saved game needs the installed Expansion data.";
        return 0;
    }
    shell_suppress_escape = 0;
    if (!info->progress_only) {
        Save_SetReadGame(filename);
        return 8;
    }
    const auto installed = shell_progress.expansion_authorized;
    shell_progress = *info;
    shell_progress.expansion_authorized = installed;
    shell_progress.progress_only = 0;
    Tactics_SelectCampaignRules(expansion);
    return expansion ? 17 : 25;
}

std::uint16_t pixl_dimension(const void* picture, std::size_t offset) {
    std::uint16_t value{};
    std::memcpy(&value, static_cast<const std::byte*>(picture) + offset, sizeof(value));
    return value;
}

char* lookup_shell_string(const char* key) {
    shell_string = shell_string == shell_text_first ? shell_text_second : shell_text_first;
    *shell_string = '\0';
    MLString_KeyLookup(key, shell_string, 0xFF, 1);
    return shell_string;
}

REDWIN_WINDOW* text_button(REDWIN_WINDOW* parent, int x, int y, int width, int height, RedwinWord action,
                           const char* label, RedwinWord font) {
    auto* button = redwinInit(0x4254544EU, parent, 0, x, y, width, height, action, 0, 0, 0);
    redwinInit(0x54455854U, button, 0xA3, 0, 0, width, height, word(label), font, font + 1, font + 2);
    return button;
}

const void* attach_picture(REDWIN_WINDOW* button, const char* image) {
    auto* allocation = chunkLoad(image, 0x2E464C54U, nullptr);
    redwinSendMsg(button, 0x80, word(allocation), 0, 0, 0);
    return chunkFind(allocation, 0x5049584CU);
}

REDWIN_WINDOW* graphic_button(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                             const char* label, const char* image, RedwinWord draw_x, RedwinWord draw_y, RedwinWord font,
                             int text_x, int text_y, unsigned text_flags) {
    auto* button = redwinInit(0x4254544EU, window, 0, x, y, width, height, action, 0, 0, 0);
    if (!button) return nullptr;
    const auto* picture = attach_picture(button, image);
    redwinInit(0x54455854U, button, text_flags, text_x, text_y, width, height, word(label), font, font + 1, font + 2);
    if (picture) {
        redwinSendMsg(button, 0x11, word(picture), 0xFFFFFFFFU, 0xFFFFFFFFU, 0);
        const auto h = pixl_dimension(picture, 0xE), w = pixl_dimension(picture, 0xC);
        redwinSendMsg(button, 0x12, draw_x, draw_y, w, h);
    }
    return button;
}

template<class... Args>
void log(int channel, int line, const char* source, const char* message, Args... args) {
    log_file() = source;
    log_line() = line;
    tlog(channel, message, args...);
}

using NativeFile = std::FILE;

constexpr auto archive_capacity = std::extent_v<decltype(SHELL_ARCHIVE_NODE::children)>;

SHELL_ARCHIVE_NODE*& node_child(SHELL_ARCHIVE_NODE* node, int index) {
    return node->children[index];
}

void load_credits(const char* name, void** buffer) {
    char path[0x104]{};
    const auto format = &std::sprintf;
    format(path, original_data::str_0060E4F4, ::dk::tactics_save_state.data_directory, name);
#ifdef DARKREIGN_RUNTIME_DATA
    auto* file = posix::OpenAsset(path, original_data::str_0060E500);
#else
    auto* file = std::fopen(path, original_data::str_0060E500);
#endif
    if (!file) return;

    const auto seek = &std::fseek;
    if (seek(file, 0, 2)) log(0x200, 0x1211, original_data::str_0060E504, original_data::str_0060E52C);
    const auto tell = &std::ftell;
    auto* dest = static_cast<char*>(dk_malloc(static_cast<std::uint32_t>(tell(file)) + 1U));
    *buffer = dest;
    if (!dest) log(0x200, 0x1218, original_data::str_0060E554, original_data::str_0060E57C);
    if (seek(file, 0, 0)) log(0x200, 0x121C, original_data::str_0060E5A4, original_data::str_0060E5CC);

    const auto get = &std::fgetc;
    char* cursor = dest;
    while (!std::feof(file)) {
        *cursor++ = static_cast<char>(get(file));
        if (std::ferror(file)) {
            error_file() = original_data::str_0060E5F4;
            error_line() = 0x1229;
            _error(4, original_data::str_0060E61C);
        }
    }
    *(cursor != dest ? cursor - 1 : dest) = '\0';
    std::fclose(file);
}

void set_debrief(int mode) {
    shell_progress.scenario_mode = mode;
    shell_progress.mission_won = 0;
    shell_progress.screen_next = shell_progress.screen_current = 7;
    screen_reset() = screen_dirty() = 1;
}

} // namespace

#ifdef DARKREIGN_RUNTIME_DATA
void original_data::RefreshShellRuntimeData() {
    shell_layout = shell_layout_defaults;
    training_mission_base = training_mission_base_initial;
    credits_height = credits_height_initial;
}
#endif

int Shell_Configure() {
    log(0x200, 0x1A0, original_data::str_0060C78C, original_data::str_0060C7B4);
    auto* domain = IParse_New_Domain();
    char path[0x104]{};
    std::sprintf(path, original_data::str_0060C7D0, ::dk::tactics_save_state.data_directory);
    int result = IParse_Parse_File(path, domain);
    if (result) {
        if (result == 10) log(0x200, 0x1AD, original_data::str_0060C7E4, original_data::str_0060C80C, path);
        else log(0x200, 0x1B4, original_data::str_0060C830, original_data::str_0060C858, path);
        shell_layout_loaded = 0;
        return 0;
    }
    if (single_byte_text()) {
        for (unsigned i = 0; i < 18; ++i) {
#ifdef DARKREIGN_RUNTIME_DATA
            char key[24]{};
            std::snprintf(key, sizeof key, "FONT_%u_NAME", i);
#else
            const auto* key = i < 11 ? original_data::shell_font_keys_short[i].data()
                                     : original_data::shell_font_keys_long[i - 11].data();
#endif
            IParse_Get_Runtime_String(domain, key, &result, configured_fonts[i]);
        }
    }
    constexpr const char* keys[]{
        original_data::str_0060C970, original_data::str_0060C984, original_data::str_0060C998, original_data::str_0060C9AC, original_data::str_0060C9C4, original_data::str_0060C9D8, original_data::str_0060C9EC, original_data::str_0060CA00,
        original_data::str_0060CA14, original_data::str_0060CA28, original_data::str_0060CA3C, original_data::str_0060CA54, original_data::str_0060CA6C, original_data::str_0060CA80, original_data::str_0060CA94, original_data::str_0060CAA4,
        original_data::str_0060CAB4, original_data::str_0060CAC8, original_data::str_0060CADC, original_data::str_0060CAEC, original_data::str_0060CAFC, original_data::str_0060CB14, original_data::str_0060CB2C, original_data::str_0060CB40,
        original_data::str_0060CB54, original_data::str_0060CB68, original_data::str_0060CB7C, original_data::str_0060CB90, original_data::str_0060CBA4, original_data::str_0060CBBC, original_data::str_0060CBD4, original_data::str_0060CBE8,
        original_data::str_0060CBFC, original_data::str_0060CC10, original_data::str_0060CC24, original_data::str_0060CC3C, original_data::str_0060CC54, original_data::str_0060CC68, original_data::str_0060CC7C, original_data::str_0060CC94,
        original_data::str_0060CCAC, original_data::str_0060CCC0, original_data::str_0060CCD4, original_data::str_0060CCF0, original_data::str_0060CD04, original_data::str_0060CD18, original_data::str_0060CD34, original_data::str_0060CD4C,
        original_data::str_0060CD64, original_data::str_0060CD84, original_data::str_0060CD98, original_data::str_0060CDAC, original_data::str_0060CDC4, original_data::str_0060CDDC, original_data::str_0060CDF0, original_data::str_0060CE04,
        original_data::str_0060CE1C, original_data::str_0060CE34, original_data::str_0060CE4C, original_data::str_0060CE64, original_data::str_0060CE7C, original_data::str_0060CE94, original_data::str_0060CEAC, original_data::str_0060CEC4,
        original_data::str_0060CED8, original_data::str_0060CEEC, original_data::str_0060CF00, original_data::str_0060CF18, original_data::str_0060CF34, original_data::str_0060CF4C, original_data::str_0060CF64, original_data::str_0060CF7C,
        original_data::str_0060CF94, original_data::str_0060CFA8, original_data::str_0060CFBC, original_data::str_0060CFD0, original_data::str_0060CFE4, original_data::str_0060D000, original_data::str_0060D01C, original_data::str_0060D030,
        original_data::str_0060D040, original_data::str_0060D054, original_data::str_0060D068, original_data::str_0060D080, original_data::str_0060D098, original_data::str_0060D0B0, original_data::str_0060D0C8, original_data::str_0060D0E4,
        original_data::str_0060D100, original_data::str_0060D11C, original_data::str_0060D134, original_data::str_0060D14C, original_data::str_0060D164, original_data::str_0060D17C, original_data::str_0060D190, original_data::str_0060D1AC,
    };
    for (unsigned i = 0; i < 96; ++i) {
        const auto target = i < 14 ? i : i < 55 ? 18 + (i - 14) : 90 + (i - 55);
        const int value = IParse_Get_Runtime_Int(domain, keys[i], &result);
#ifdef DARKREIGN_RUNTIME_DATA
        if (!result)
#endif
            shell_layout[target] = value;
    }
    IParse_Trash_Domain(domain);
    shell_layout_loaded = 1;
    return 1;
}

char* shellStringGet(const char* key) {
    return lookup_shell_string(key);
}

void shellBriefingLoad(const char* name) {
    char filename[0x100]{};
    char* const root = ::dk::scenario_paths.directory;
#ifdef DARKREIGN_RUNTIME_DATA
    const auto open = &posix::OpenAsset;
#else
    const auto open = &std::fopen;
#endif
    Utils_MakeFN(filename, root, original_data::str_0060D3D0, original_data::str_0060D3CC, name, original_data::str_0060D3C4);
    auto* file = open(filename, original_data::str_0060D3D4);
    if (!file) {
        log(2, 0x2B5, original_data::str_0060D3D8, original_data::str_0060D400, filename);
        Utils_MakeFN(filename, root, original_data::str_0060D42C, original_data::str_0060D428, name, original_data::str_0060D420);
        file = open(filename, original_data::str_0060D430);
        if (!file) log(2, 0x2B9, original_data::str_0060D434, original_data::str_0060D45C, filename);
    }
    std::size_t bytes = 0;
    if (file) {
        bytes = std::fread(briefing(), 1, 0x1384, file);
        std::fclose(file);
    }
    std::memset(briefing() + bytes, 0, 4);
}

const char* shellToken(char* token, const char* input) {
    while (*input && static_cast<unsigned char>(*input) <= ' ') ++input;
    if (!*input) {
        token[0] = 1;
        token[1] = 'x';
        token[2] = '\0';
        return input;
    }
    auto* output = token;
    for (auto ch = static_cast<unsigned char>(*input++); ch > ' ';
         ch = static_cast<unsigned char>(*input++)) {
        if (ch == '\\') {
            const char escape = *input++;
            if (escape != '\\') {
                if (output != token) {
                    *output = '\0';
                    return input - 2;
                }
                token[0] = 1;
                token[1] = escape ? escape : 'x';
                token[2] = '\0';
                return input;
            }
        }
        *output++ = static_cast<char>(ch);
    }
    *output = '\0';
    return input;
}

const char* shellCreateLine(char* output, const char* input, int font, int width, int) {
    char token[4000]{};
    char* cursor = output;
    *cursor = '\0';
    int spaces = 0;
    while (true) {
        const char* before = input;
        input = shellToken(token, input);
        if (static_cast<std::uint8_t>(*token) < 32) {
            const char command = token[1];
            if (command == 'c') {
                dialog_animation_frames = 2;
                continue;
            }
            if (command == 'n') {
                auto& count = dialog_animation_frames;
                if (count) count = static_cast<int>(static_cast<unsigned>(count) - 1U);
                return input;
            }
            if (command == 's' || command == 't') {
                token[0] = ' ';
                token[1] = '\0';
                spaces = 0;
            } else if (command >= '0' && command <= '9') {
                if (spaces) return before;
                cursor[0] = 1;
                cursor[1] = command;
                cursor[2] = '\0';
                return input;
            } else {
                return spaces ? before : nullptr;
            }
        }
        auto* end = cursor;
        while (spaces--) *cursor++ = ' ';
        const auto length = std::strlen(token);
        std::memcpy(cursor, token, length + 1);
        cursor += length;
        spaces = length && token[length - 1] == '.' ? 2 : 1;
        int actual_width{};
        redwinFontSize(font, output, &actual_width, nullptr);
        if (actual_width > width) {
            *end = '\0';
            return before;
        }
    }
}

const char* shellBriefingFind(int section) {
    const auto marker = static_cast<unsigned char>(static_cast<unsigned>(section) + '0');
    const char* input = briefing();
    unsigned char ch{};
    do {
        ch = static_cast<unsigned char>(*input++);
        if (!single_byte_text() && ch > 0x7F && (ch < 0xA0 || ch > 0xDF)) ++input;
        if (ch == '\\') {
            ch = static_cast<unsigned char>(*input++);
            if (ch == marker) return input;
        }
    } while (ch);
    return nullptr;
}

void shellBriefingParse(const char* name, int section, REDWIN_WINDOW* list, int type, int width) {
    const bool wrapped = !single_byte_text() && !::dk::g_expansion_authorized;
    shellBriefingLoad(name);
    const auto* input = shellBriefingFind(section);
    if (!input) input = briefing();
    if (wrapped) {
        shellTextParse(input, list, type, width);
    } else {
        char line[256]{};
        while (input) {
            *line = '\0';
            input = shellCreateLine(line, input, 0, width, 255);
            if (!input || *line == 1) break;
            redwinSendMsg(list, 0x60, word(line), 0, 0, 0);
        }
    }
}

REDWIN_WINDOW* shellSmkAnim(REDWIN_WINDOW* window, const char* name, RedSmkWord flags, RedSmkWord x, RedSmkWord y) {
    char filename[256]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.data_directory, original_data::str_0060D488, original_data::str_0060D484, name, original_data::str_0060D47C);
    return redsmkInit(window, flags, x, y, 0, 0, word(filename), 0, 0, 0);
}

void Shell_MiniMap_Load(const char* name, void* minimap) {
    auto* file = FOPEN(name, original_data::str_0060D490);
    if (!file) {
        constexpr std::uint16_t empty{};
        std::memcpy(minimap, &empty, sizeof(empty));
        return;
    }
    std::uint32_t ignored_a{}, ignored_b{};
    const auto read = &std::fread;
    read(minimap, 576, 1, file);
    read(&ignored_a, 4, 1, file);
    read(&ignored_b, 4, 1, file);
    std::fclose(file);
}

std::intptr_t shellProcDIAL(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& timer = dialog_timeout;
    switch (message & 0xFFFFU) {
    case 1: {
        auto& image = dialog_image;
        image = chunkLoad(reinterpret_cast<const char*>(a), 0x2E464C54U, image);
        if (!image) return -1;
        if (const auto* rgb = static_cast<const std::byte*>(chunkFind(image, 0x52474233U))) {
            redwinPaletteChange(rgb + 8, 0, 256);
            redwinPaletteSaveTemp(rgb + 8);
        }
        window->picture = chunkFind(image, 0x5049584CU);
        if (const auto* art = reinterpret_cast<const char*>(a)) {
            if (std::strcmp(art, "main") == 0) Video_LoadShellBackdrop("dark\\HD\\main_hd.bmp");
            else if (std::strcmp(art, "single") == 0) Video_LoadShellBackdrop("dark\\HD\\single_hd.bmp");
            else Video_ClearShellBackdrop();
        } else {
            Video_ClearShellBackdrop();
        }
        window->proc = reinterpret_cast<RedwinProc>(b);
        timer = -1;
        return redwinSendMsg(window, message, a, b, c, d);
    }
    case 3:
        if (!timer && shell_progress.screen_current >= 25 && shell_progress.screen_current <= 33) {
            Sound_Effect(&shell_effects()[Random_NonSync(14)], -1);
        } else if (timer < 0) {
            timer = static_cast<int>(Random_NonSync(300)) + 600;
        }
        timer = static_cast<int>(static_cast<unsigned>(timer) - 1U);
        break;
    case 2:
        Video_ClearShellBackdrop();
        if (save_notice_window == window) {
            save_notice_window = nullptr;
            save_notice = nullptr;
        }
        break;
    case 0x10:
        draw_window_picture(window);
        if (save_notice_window == window && save_notice) {
            Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, 45, 45, 550, 21, 0);
            redwinFontDrawClip(13, 54, 48, save_notice, nullptr);
        }
        break;
    case 0x2C:
        if (static_cast<std::uint8_t>(a) == 27 && !shell_suppress_escape) {
            const int screen = shell_progress.screen_current;
            window->data = (screen >= 24 && screen <= 33) ? 34 : 3;
        }
        break;
    case 0x30:
        window->data = a;
        break;
    }
    return redwinProcDefault(window, message, a, b, c, d);
}

std::intptr_t shellProcPOPP(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& allocation = window->popup_art;
    switch (message & 0xFFFFU) {
    case 1: {
        allocation = chunkLoad(reinterpret_cast<const char*>(a), 0x2E464C54U, nullptr);
        const auto* picture = static_cast<const std::byte*>(chunkFind(allocation, 0x5049584CU));
        window->picture = picture;
        if (picture) {
            std::uint16_t width{}, height{};
            std::memcpy(&width, picture + 0xC, sizeof(width));
            std::memcpy(&height, picture + 0xE, sizeof(height));
            window->width = width;
            window->height = height;
            window->x = 320 - width / 2;
            window->y = 240 - height / 2;
        }
        break;
    }
    case 2:
        if (allocation) dk_free(&allocation);
        allocation = nullptr;
        break;
    case 0x10:
        draw_window_picture(window);
        break;
    case 0x30:
        window->data = a;
        break;
    }
    return redwinProcDefault(window, message, a, b, c, d);
}

std::intptr_t shellProcSTAT(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& font = window->normal_x;
    auto& outline = window->active_x;
    auto& value = window->stat_value;
    switch (message & 0xFFFFU) {
    case 1:
        font = static_cast<std::int16_t>(b);
        value = static_cast<int>(a);
        outline = a == c ? static_cast<std::int16_t>(d) : 0;
        break;
    case 0x10: {
        char number[16]{};
        std::sprintf(number, original_data::str_0060D494, value);
        int width{}, height{};
        redwinFontSize(font, number, &width, &height);
        const int x = window->x + (window->width - width) / 2;
        const int y = window->y + (window->height - height) / 2;
        redwinFontDraw(font, x, y, number);
        if (outline) redwinDrawBox(window, outline);
        break;
    }
    }
    return redwinProcDefault(window, message, a, b, c, d);
}

std::intptr_t shellProcDelay(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& action = delay_action;
    auto& countdown = delay_countdown;
    if ((message & 0xFFFFU) == 1) {
        action = c;
        countdown = static_cast<int>(d);
        return 0;
    }
    if ((message & 0xFFFFU) == 3) {
        const int before = countdown;
        countdown = static_cast<int>(static_cast<unsigned>(before) - 1U);
        if (before < 0) window->data = action;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

void shellScenarioSet(int mission, int campaign) {
    if (mission >= 0) shell_progress.mission_selection = mission;
    if (campaign >= 0) shell_progress.campaign_selection = campaign;
    Tactics_SetScenarioDir(shell_progress.scenario_mode == 237);
    constexpr unsigned campaign_label_offsets[]{14, 32, 46, 54};
    const auto selected = static_cast<unsigned>(shell_progress.campaign_selection) - 219U;
    if (selected < std::size(campaign_label_offsets)) {
        const auto label = campaign_label_offsets[selected] + static_cast<unsigned>(shell_progress.mission_selection) - 200U;
        if (label < original_data::shell_labels.size() && original_data::shell_labels[label]) {
            Tactics_SetScenarioName(original_data::shell_labels[label]);
        }
    } else {
        log(1, 0x466, original_data::str_0060D498, original_data::str_0060D4C0);
    }
    const auto format = &std::sprintf;
    char lookup[64]{};
    const char* key = lookup;
    if (shell_progress.campaign_selection == 221) {
        format(lookup, original_data::str_0060D4D4, static_cast<int>(static_cast<unsigned>(shell_progress.mission_selection) - 203U));
    } else if (shell_progress.campaign_selection == 222) {
        format(lookup, original_data::str_0060D4E8, static_cast<int>(static_cast<unsigned>(shell_progress.mission_selection) - 203U));
    } else {
        constexpr const char* titles[]{original_data::str_0060D4F8, original_data::str_0060D50C, original_data::str_0060D520, original_data::str_0060D538};
        const auto index = static_cast<unsigned>(shell_progress.mission_selection) - 200U;
        if (index < 4) key = titles[index];
        else format(lookup, original_data::str_0060D550, static_cast<int>(static_cast<unsigned>(shell_progress.mission_selection) - 203U));
    }
    MLString_KeyLookup(key, shell_progress.scenario_title, 63, 1);
}

void shellSmackPlay(const char* file) {
    char filename[0x100]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.data_directory, original_data::str_0060D574, original_data::str_0060D570, file, original_data::str_0060D568);
    redsmkPlayMenuTransition(filename);
}

REDWIN_WINDOW* shellButton(REDWIN_WINDOW* parent, int x, int y, int width, int height, RedwinWord action, const char* label) {
    return text_button(parent, x, y, width, height, action, label, 2);
}

REDWIN_WINDOW* shellButtonExp(REDWIN_WINDOW* parent, int x, int y, int width, int height, RedwinWord action, const char* label) {
    return text_button(parent, x, y, width, height, action, label, 15);
}

REDWIN_WINDOW* shellButtonBlue(REDWIN_WINDOW* parent, int x, int y, int width, int height, RedwinWord action, const char* label) {
    auto* button = redwinInit(0x4254544EU, parent, 0, x, y, width, height, action, 0, 0, 0);
    return button ? redwinInit(0x54455854U, button, 0xA3, 0, 0, width, height, word(label), 10, 11, 12) : nullptr;
}

REDWIN_WINDOW* shellButtonGraphic(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                                            const char* label, const char* image, RedwinWord draw_x, RedwinWord draw_y) {
    return graphic_button(window, x, y, width, height, action, label, image, draw_x, draw_y, 2, 0, 0, 0xA3);
}

REDWIN_WINDOW* shellButtonGraphic2(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                                             const char* label, int text_x, int text_y, const char* image,
                                             RedwinWord draw_x, RedwinWord draw_y) {
    const bool centered = text_x < 0 && text_y < 0;
    return graphic_button(window, x, y, width, height, action, label, image, draw_x, draw_y,
        2, centered ? 0 : text_x, centered ? 0 : text_y, centered ? 0xA3 : 3);
}

REDWIN_WINDOW* shellButtonGraphicExp(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                                               const char* label, const char* image, RedwinWord draw_x, RedwinWord draw_y) {
    return graphic_button(window, x, y, width, height, action, label, image, draw_x, draw_y, 15, 0, 0, 0xA3);
}

REDWIN_WINDOW* shellGraphic(REDWIN_WINDOW* window, int x, int y, const char* image) {
    auto* button = redwinInit(0x4254544EU, window, 0, x, y, -1, -1, 0, 0, 0, 0);
    if (!button) return nullptr;
    if (const auto* picture = attach_picture(button, image)) {
        redwinSendMsg(button, 0x11, word(picture), 0, 0, 0);
        const auto h = pixl_dimension(picture, 0xE), w = pixl_dimension(picture, 0xC);
        redwinSendMsg(button, 0x12, x, y, w, h);
    }
    return button;
}

void shellSetupCubeArrows(REDWIN_WINDOW* window, const char* top, const char* bottom,
                                   const char* left, const char* right) {
    struct Arrow {
        const char* key;
        int image, x, y, height, draw_x, draw_y, flags, label_x, label_y, label_height;
    };
    const bool japanese = single_byte_text() != 0;
    const Arrow arrows[]{
        {top, 0, 280, 0, 50, 290, 0, 0x23, 40, japanese ? 25 : 33, 0},
        {bottom, shell_progress.screen_current == 25 ? 4 : 1, 280, 430, 50, 290, 445, 0x63, 40, japanese ? 27 : 23, 0},
        {left, 2, 0, 200, 80, 0, 210, 0x83, japanese ? 37 : 33, 40, 0},
        {right, 3, 560, 200, 80, 595, 210, 0x93, 47, 40, 0},
    };
    for (unsigned i = 0; i < 4; ++i) {
        const auto& arrow = arrows[i];
        if (!arrow.key) continue;
        const auto* picture = chunkFind(shell_chunks()[arrow.image], 0x5049584CU);
        if (!picture) continue;
        auto* button = redwinInit(0x4254544EU, window, 0, arrow.x, arrow.y, 80, arrow.height, 100 + i, 0, 0, 0);
        redwinSendMsg(button, 0x11, word(picture), 0xFFFFFFFFU, 0xFFFFFFFFU, 0);
        const auto h = pixl_dimension(picture, 0xE), w = pixl_dimension(picture, 0xC);
        redwinSendMsg(button, 0x12, arrow.draw_x, arrow.draw_y, w, h);
        const auto* label = lookup_shell_string(arrow.key);
        redwinInit(0x54455854U, button, arrow.flags, arrow.label_x, arrow.label_y, 0, arrow.label_height, word(label), 2, 3, 4);
    }
}

REDWIN_WINDOW* shellButtonGraphicT2(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                                              const char* first, const char* second, const char* image, RedwinWord draw_x, RedwinWord draw_y) {
    auto* button = redwinInit(0x4254544EU, window, 0, x, y, width, height, action, 0, 0, 0);
    if (!button) return nullptr;
    auto* allocation = chunkLoad(image, 0x2E464C54U, nullptr);
    redwinSendMsg(button, 0x80, word(allocation), 0, 0, 0);
    const auto* picture = chunkFind(allocation, 0x5049584CU);
    redwinInit(0x54455854U, button, 0xA3, 0, 4, width, height / 2, word(first), 2, 3, 4);
    redwinInit(0x54455854U, button, 0xA3, 0, height / 2 - 3, width, height / 2, word(second), 2, 3, 4);
    if (picture) {
        redwinSendMsg(button, 0x11, word(picture), 0xFFFFFFFFU, 0xFFFFFFFFU, 0);
        const auto h = pixl_dimension(picture, 0xE), w = pixl_dimension(picture, 0xC);
        redwinSendMsg(button, 0x12, draw_x, draw_y, w, h);
    }
    return button;
}

REDWIN_WINDOW* shellButtonGraphic3(REDWIN_WINDOW* window, int x, int y, int width, int height, RedwinWord action,
                                             const char* label, const char* image, RedwinWord draw_x, RedwinWord draw_y, int rows) {
    auto* button = redwinInit(0x4254544EU, window, 0, x, y, width, height, action, 0, 0, 0);
    if (!button) return nullptr;
    auto* allocation = chunkLoad(image, 0x2E464C54U, nullptr);
    redwinSendMsg(button, 0x80, word(allocation), 0, 0, 0);
    const auto* picture = chunkFind(allocation, 0x5049584CU);
    redwinInit(0x54455854U, button, 0xA3, 0, 0, width, height, word(label), 2, 3, 4);
    if (picture) {
        redwinSendMsg(button, 0x11, word(picture), 0, 0, 0);
        const auto h = pixl_dimension(picture, 0xE) / rows, w = static_cast<int>(pixl_dimension(picture, 0xC));
        redwinSendMsg(button, 0x12, draw_x, draw_y, w, h);
    }
    return button;
}

void Shell_Single_Draw_CD(int reason) {
    const int height = shell_layout[37], width = shell_layout[36];
    const int y = shell_layout[35], x = shell_layout[34];
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, width, height, 0);
    constexpr const char* messages[][2]{{original_data::str_0060D57C, original_data::str_0060D58C}, {original_data::str_0060D590, original_data::str_0060D5A8},
        {original_data::str_0060D5AC, original_data::str_0060D5C4}, {original_data::str_0060D5C8, original_data::str_0060D5E8}, {original_data::str_0060D5EC, original_data::str_0060D60C}};
    char rendered[0x190]{};
    const auto index = static_cast<unsigned>(reason) - 1U;
    if (index < 5) {
        const auto* translated = lookup_shell_string(messages[index][0]);
        std::sprintf(rendered, messages[index][1], translated);
    } else {
        error_file() = original_data::str_0060D610;
        error_line() = 0x5B0;
        _error(4, original_data::str_0060D638);
    }
    Font_XPrint(shell_layout[38], shell_layout[39], rendered, 0, 0,
        palette_remaps, nullptr, nullptr);
}

#ifdef DARKREIGN_PORTMASTER
bool Shell_IsMainMenuTargetAllowed(int screen_id) noexcept {
    switch (screen_id) {
    case 2: case 3: case 4: case 6: case 10: case 11: case 12: case 14: case 15: return true;
    default: return false;
    }
}
#endif


namespace {
// Advanced: main menu edition buttons in the language chosen in the launcher
// (Korean text uses the Korean pack's double-byte font codes).
struct EditionLabels { const char* original; const char* expansion; const char* missing; };
EditionLabels edition_labels() {
    const auto language = adv::GetString("Game", "Language", "en");
    if (language == "ko")
        return {"\x8E""\xAE""\x89""\x85""\x90""\xA2""\x83""\xCB", "\x94""\xF0""\x8F""\xB2""\x93""\xD6",
                "\x94""\xF0""\x8F""\xB2""\x93""\xD6"" \x84""\xDF""\x8F""\x99""\x92""\xF3""\x81""\x82"" \x8C""\x85""\x91""\xE8""\x87""\x82""\x8D""\xFD"" \x8F""\xA3""\x90""\xA2"" \x8D""\xD9""\x8C""\xF0""\x84""\xAB""\x84""\xB5""."};
    if (language == "de") return {"Original", "Erweiterung", "Die Erweiterung ist nicht installiert."};
    if (language == "fr") return {"Original", "Extension", "L'extension n'est pas install\xE9""e."};
    if (language == "es") return {"Original", "Expansi\xF3""n", "La expansi\xF3""n no est\xE1"" instalada."};
    if (language == "it") return {"Originale", "Espansione", "L'espansione non \xE8"" installata."};
    if (language == "pt") return {"Original", "Expans\xE3""o", "A expans\xE3""o n\xE3""o est\xE1"" instalada."};
    return {"Original", "Expansion", "Expansion data is not installed."};
}
} // namespace

// Advanced: shell screen number of the Options screen (main menu button action too).
constexpr RedwinWord kOptionsScreen = 38;

std::intptr_t shellProcMain(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& cd_reason = cd_error_reason;
    switch (message & 0xFFFFU) {
    case 1: {
        cd_reason = 0;
        const auto* title = lookup_shell_string(original_data::str_0060D64C);
        standalone_startup_stage(title);
        redwinInit(0x54455854U, window, 0x20, 320, 0, 0, 30, word(title), 13, 0, 0);
        struct MainButton { const char* key; std::size_t position; int action; };
        // Advanced: the edition (Original / Expansion) is chosen in the Single Player
        // menu, so the main menu buttons move up one row.
        constexpr MainButton buttons[]{{original_data::str_0060D65C, 4, 10}, {original_data::str_0060D670, 6, 11},
            {original_data::str_0060D680, 8, 12}, {original_data::str_0060D694, 10, 6}};
        // Advanced: the freed row holds Options (its own screen, see shellProcOptions).
        shellButtonBlue(window, shell_layout[12], shell_layout[13], 160, 30, kOptionsScreen, lookup_shell_string("SS_OPTIONS"));
        for (const auto& btn : buttons) {
#ifdef DARKREIGN_PORTMASTER
            const auto* label = btn.action == 6 ? "HANDHELD OPTIONS" : lookup_shell_string(btn.key);
#else
            const auto* label = lookup_shell_string(btn.key);
#endif
            const int x = shell_layout[btn.position], y = shell_layout[btn.position + 1];
#ifdef DARKREIGN_PORTMASTER
            if (!Shell_IsMainMenuTargetAllowed(btn.action)) {
                redwinInit(0x54455854U, window, 0xA1, x, y, 160, 30, word(label), 0, 0, 0);
                continue;
            }
#endif
            shellButtonBlue(window, x, y, 160, 30, btn.action, label);
        }
        const bool japanese = single_byte_text() != 0;
        const auto* up = lookup_shell_string(japanese ? original_data::str_0060D6B8 : original_data::str_0060D6D8);
        shellButtonBlue(window, shell_layout[14] - (japanese ? 0 : 9), shell_layout[15], 80, 30, 239, up);
        const auto* down = lookup_shell_string(japanese ? original_data::str_0060D6C4 : original_data::str_0060D6E4);
        shellButtonBlue(window, shell_layout[16] + (japanese ? 0 : 5), shell_layout[17], 80, 30, 240, down);
        const auto* quit = lookup_shell_string(original_data::str_0060D6F8);
        shellButtonBlue(window, shell_layout[18], shell_layout[19], 160, 30, 4, quit);
        const auto* second = lookup_shell_string(original_data::str_0060D700);
        shellButtonBlue(window, shell_layout[22], shell_layout[23], 160, 30, 242, second);
        const auto* first = lookup_shell_string(original_data::str_0060D708);
        shellButtonBlue(window, shell_layout[20], shell_layout[21], 160, 30, 241, first);
        return 0;
    }
    case 0x10: {
        const auto result = shellProcDIAL(window, message, a, b, c, d);
        if (cd_reason) Shell_Single_Draw_CD(cd_reason);
        return result;
    }
    case 0x30:
#ifdef DARKREIGN_PORTMASTER
        if (a == 6) {
            window->data = a;
            return 0;
        }
#endif
        switch (a) {
        case kOptionsScreen:
            window->data = kOptionsScreen;
            return 0;
        case 6: case 10: case 12:
            if (::dk::g_check_game_cd && Tactics_CDOk()) {
                window->data = a;
            } else {
                cd_reason = ::dk::g_original_authorized ? 4 : ::dk::g_expansion_authorized ? 5 : 1;
                Shell_Single_Draw_CD(cd_reason);
                window->data = 0;
            }
            return 0;
        case 239: case 240:
            window->data = 14;
            shell_credits_mode = a == 240;
            return 0;
        case 241: case 242: {
            const auto level = static_cast<unsigned>(Video_Get_Brightness_Level());
            Video_Set_Brightness_Level(static_cast<int>(a == 241 ? level + 1U : level - 1U));
            return 0;
        }
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcSingle(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    constexpr RedwinWord expansion_campaign = 18, original_campaign = 24;
    // Advanced: both campaigns are offered here (the main menu no longer has the
    // Original / Expansion choice); picking one selects that edition.
    static char original_label[64]{};
    switch (message & 0xFFFFU) {
    case 1: {
        const auto* title = lookup_shell_string(original_data::str_0060D714);
        redwinInit(0x54455854U, window, 0x20, 320, 0, 0, 30, word(title), 13, 0, 0);
        std::snprintf(original_label, sizeof(original_label), "DARK REIGN %s", edition_labels().original);
        const bool expansion_installed = Tactics_ExpansionInstalled();
        constexpr const char* keys[]{original_data::str_0060D730, original_data::str_0060D744, original_data::str_0060D758, original_data::str_0060D76C, original_data::str_0060D784};
        constexpr RedwinWord actions[]{expansion_campaign, original_campaign, 15, 16, 3};
        for (unsigned i = 0; i < 5; ++i) {
            const auto position = 24 + i * 2;
            const char* label = actions[i] == original_campaign ? original_label : lookup_shell_string(keys[i]);
            if (actions[i] == expansion_campaign && !expansion_installed) {
                redwinInit(0x54455854U, window, 0xA1, shell_layout[position], shell_layout[position + 1], 160, 30,
                           word(label), 0, 0, 0);
                continue;
            }
            auto* button = redwinInit(0x4254544EU, window, 0, shell_layout[position], shell_layout[position + 1],
                160, 30, actions[i], 0, 0, 0);
            if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, 160, 30, word(label), 10, 11, 12);
        }
        return 0;
    }
    case 0x30: {
        auto& next = window->data;
        switch (a) {
        case 15: case 16:
            next = a;
            return 0;
        case expansion_campaign: case original_campaign: {
            const bool expansion = a == expansion_campaign;
            if (expansion && !Tactics_ExpansionInstalled()) return 0;
            Tactics_SelectEdition(expansion);
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
            if (expansion == Tactics_ExpansionEditionSelected()) next = a;
            return 0;
        }
        default:
            return shellProcDIAL(window, message, a, b, c, d);
        }
    }
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

// Advanced: Options screen - for now the Single Player menu background with its
// title and a Previous Menu button at the bottom; the option controls come later.
std::intptr_t shellProcOptions(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    constexpr RedwinWord back = 3;
    switch (message & 0xFFFFU) {
    case 1: {
        const auto* title = lookup_shell_string("SS_OPTIONS");
        redwinInit(0x54455854U, window, 0x20, 320, 0, 0, 30, word(title), 13, 0, 0);
        const auto* label = lookup_shell_string(original_data::str_0060D784);
        // Same place as the Single Player menu's Previous Menu button (on the same art).
        auto* button = redwinInit(0x4254544EU, window, 0, shell_layout[32], shell_layout[33], 160, 30, back, 0, 0, 0);
        if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, 160, 30, word(label), 10, 11, 12);
        return 0;
    }
    case 0x30:
        if (a == back) {
            window->data = back;
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

void UpdateMissionStates(REDWIN_WINDOW* button, int index, int mission, REDWIN_WINDOW* first, REDWIN_WINDOW* second) {
    const int action = static_cast<int>(static_cast<unsigned>(mission) + 204U);
    char label[32]{};
    std::sprintf(label, original_data::str_0060DD54,
        static_cast<int>(static_cast<unsigned>(mission) + 1U));
    redwinSendMsg(button, 0x32, action, 0, 0, 0);
    if (shell_progress.mission_highlight == action) redwinSendMsg(button, 0x70, word(label), 7, 7, 7);
    else if (shell_progress.mission_unlocked < action) redwinSendMsg(button, 0x70, word(label), 2, 2, 2);
    else redwinSendMsg(button, 0x70, word(label), 2, 3, 4);
    const auto mask = 1U << (static_cast<unsigned>(mission) & 31U);
    const bool second_won = (shell_progress.campaign_completion[2] & mask) != 0;
    const bool first_won = (shell_progress.campaign_completion[0] & mask) != 0;
    if (index >= 12) return;
    if (!index) {
        const auto set_flag = [](REDWIN_WINDOW* flag, bool lit) {
            const auto* picture = flag->picture;
            const auto shift = lit ? static_cast<RedwinWord>(pixl_dimension(picture, 0xE) >> 1) << 16 : 0U;
            redwinSendMsg(flag, 0x11, word(picture), shift, shift, shift);
        };
        set_flag(second, second_won);
        set_flag(first, first_won);
        return;
    }
    const auto* picture = button->picture;
    const unsigned state = static_cast<unsigned>(second_won) | (static_cast<unsigned>(first_won) << 1);
    unsigned offset{};
    if (state) {
        const unsigned h = pixl_dimension(picture, 0xE);
        offset = state == 1 ? h / 2 : state == 2 ? h / 4 : (h * 3) / 4;
    }
    const RedwinWord coordinates = offset << 16;
    redwinSendMsg(button, 0x11, word(picture), coordinates, coordinates, coordinates);
    const auto geometry = static_cast<unsigned>(index) * 2U;
    const auto h = pixl_dimension(picture, 0xE) >> 2, w = static_cast<int>(pixl_dimension(picture, 0xC));
    redwinSendMsg(button, 0x12, original_data::shell_mission_geometry[geometry],
        original_data::shell_mission_geometry[geometry + 1], w, h);
}

std::intptr_t shellProcMissions(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& heading = fixed_mission_heading;
    auto& first_flag = fixed_mission_first_flag;
    auto& second_flag = fixed_mission_second_flag;
    auto* mission_buttons = fixed_mission_buttons;
    const auto update = [&] {
        int mission = static_cast<int>(static_cast<unsigned>(shell_progress.mission_highlight) - 204U);
        for (int i = 0; i < 12; ++i) {
            UpdateMissionStates(mission_buttons[i], i, mission, first_flag, second_flag);
            if (++mission >= 12) mission = 0;
        }
    };
    const auto button = [window](int x, int y, int width, int height, RedwinWord action, const char* label) {
        auto* result = redwinInit(0x4254544EU, window, 0, x, y, width, height, action, 0, 0, 0);
        if (result) redwinInit(0x54455854U, result, 0xA3, 0, 0, width, height, word(label), 2, 3, 4);
        return result;
    };
    switch (message & 0xFFFFU) {
    case 1: {
        char first[256]{}, second[256]{};
        MLString_KeyLookup(original_data::str_0060DD58, first, 255, 1);
        MLString_KeyLookup(original_data::str_0060DD6C, second, 255, 1);
        shellButtonGraphicT2(window, shell_layout[107], shell_layout[108], shell_layout[109],
            shell_layout[110], 29, first, second, original_data::str_0060DD84, 0, 70);
        MLString_KeyLookup(original_data::str_0060DD8C, first, 255, 1);
        MLString_KeyLookup(original_data::str_0060DDA4, second, 255, 1);
        shellButtonGraphicT2(window, shell_layout[103], shell_layout[104], shell_layout[105],
            shell_layout[106], 30, first, second, original_data::str_0060DDC0, 484, 70);
        shellScenarioSet(shell_progress.mission_highlight, 219);
        heading = redwinInit(0x54455854U, window, 0x20, 320, 68, 0, 30, word(shell_progress.scenario_title), 6, 0, 0);
        first_flag = shellButtonGraphic3(window, 235, 105, 45, 40, 219, nullptr, original_data::str_0060DDC8, 235, 105, 2);
        second_flag = shellButtonGraphic3(window, 365, 105, 45, 40, 220, nullptr, original_data::str_0060DDD4, 365, 105, 2);
        mission_buttons[0] = button(310, 134, 20, 20, 204, original_data::str_0060DDE0);
        redwinSendMsg(mission_buttons[0], 0x70, 0, 7, 7, 7);
        constexpr int x[]{363, 402, 415, 402, 363, 310, 257, 218, 205, 218, 257};
        constexpr int y[]{163, 200, 253, 305, 345, 359, 345, 305, 253, 200, 163};
        for (int i = 0; i < 11; ++i) {
            const auto geometry = 2 * (i + 1);
            const auto* image = original_data::shell_mission_buttons[i].data();
            mission_buttons[i + 1] = shellButtonGraphic3(window, x[i], y[i], 20, 20, 205 + i,
                image + 8, image, original_data::shell_mission_geometry[geometry],
                original_data::shell_mission_geometry[geometry + 1], 4);
        }
        if (shell_progress.previous_mission) {
            const int return_x = shell_layout[111], return_y = shell_layout[112];
            fixed_mission_return = shellButtonGraphic3(
                window, return_x, return_y, 39, 24, 223, nullptr, original_data::str_0060DE68, return_x, return_y, 1);
            shellSetupCubeArrows(window, original_data::str_0060DE98, original_data::str_0060DE88, original_data::str_0060DE7C, original_data::str_0060DE70);
        } else {
            shellSetupCubeArrows(window, original_data::str_0060DEBC, nullptr, original_data::str_0060DEB0, original_data::str_0060DEA4);
        }
        update();
        if (static_cast<int>(static_cast<unsigned>(shell_layout[101]) * 3U + 9U) / 5 == 96) {
            button(30, 440, 40, 40, 106, original_data::str_0060DEC8);
        }
        char movie_key[32]{}, filename[256]{};
        std::sprintf(
            movie_key, original_data::str_0060DED0, static_cast<int>(static_cast<unsigned>(shell_progress.mission_unlocked) - 204U));
        const auto movie = [&](const char* name, RedSmkWord flags) {
            Utils_MakeFN(filename, ::dk::tactics_save_state.data_directory, original_data::str_0060D488, original_data::str_0060D484, name, original_data::str_0060D47C);
            redsmkInit(window, flags, 248, 190, 0, 0, word(filename), 0, 0, 0);
        };
        if (shell_progress.mission_unlocked == 216) {
            movie(movie_key, 0);
            movie(original_data::str_0060DEDC, 0x180000);
        } else {
            movie(movie_key, 0x80000);
        }
        if (shell_progress.mission_unlocked >= 216) button(248, 190, 144, 140, 216, original_data::str_0060DEE8);
        return 0;
    }
    case 0x30:
        switch (a) {
        case 100: window->data = 28; return 0;
        case 101: window->data = 33; return 0;
        case 102: window->data = 26; return 0;
        case 103: window->data = 27; return 0;
        case 106: shell_progress.mission_unlocked = 216; return 0;
        case 216:
            shellScenarioSet(216, -1);
            window->data = 36;
            return 0;
        case 219: case 220:
            shellScenarioSet(-1, static_cast<int>(a));
            window->data = 32;
            return 0;
        default:
            if (a >= 204 && a <= 215) {
                if (shell_progress.mission_unlocked >= static_cast<int>(a)) {
                    shell_progress.mission_highlight = static_cast<int>(a);
                    shellScenarioSet(static_cast<int>(a), -1);
                    redwinSendMsg(heading, 0x70, word(shell_progress.scenario_title), 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU);
                    update();
                }
                return 0;
            }
            break;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcMissionOptions(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& confirming = mission_confirming;
    auto& confirmation = mission_confirm_action;
    auto& editing = mission_editing;
#ifdef DARKREIGN_PORTMASTER
    const ShellTextFocus text_focus{editing};
#endif
    auto& last_key = mission_last_key;
    auto& has_selection = mission_has_selection;
    auto& selected = mission_selected_row;
    auto& list = mission_save_list;
    auto& minimum = mission_edit_minimum;
    auto& zone = mission_edit_zone;
    auto& next = window->data;
    auto* name = mission_file_name;
    auto* filename = mission_file_path;
    auto* edit_buffer = mission_edit_buffer;
    auto* info = &mission_save_info;
    const auto format = &std::sprintf;
    const int x = shell_layout[124], y = shell_layout[125];
    const int width = shell_layout[126], height = shell_layout[127];
    const int edit_x = shell_layout[121], edit_y = shell_layout[122];
    const auto clear_box = [&] { Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, width, height, 0); };
    const auto draw_prompt = [&] {
        clear_box();
        char key[96]{}, prompt[400]{};
        format(key, original_data::str_0060DF14, lookup_shell_string(original_data::str_0060DF00));
        key[1] = '\0';
        format(prompt, lookup_shell_string(original_data::str_0060DF18), key);
        Font_XPrint(edit_x, edit_y, prompt, 0, 0, ::dk::palette_remaps, nullptr, nullptr);
    };
    const auto set_text = [](REDWIN_WINDOW* result, const char* caption) {
        constexpr RedwinWord unchanged = static_cast<RedwinWord>(-1);
        redwinSendMsg(result, 0x70, word(caption), unchanged, unchanged, unchanged);
    };
    const auto clear_selection = [&](const std::array<const char*, 2>& labels) {
        *name = *filename = '\0';
        set_text(mission_name_label, labels[0]);
        set_text(mission_mode_label, labels[1]);
    };
    const auto populate = [&](const std::array<const char*, 4>& path) {
        Utils_MakeFN(name, ::dk::tactics_save_state.saves_directory, path[3], path[2], path[1], path[0]);
        redwinSendMsg(list, 0x62, word(name), 2, reinterpret_cast<RedwinWord>(Shell_Is_Fixed_Mission), 0);
    };
    const auto save = [&](const std::array<const char*, 4>& path, const std::array<const char*, 2>& labels) {
        const char* entry = edit_buffer + minimum;
        if (*entry != *original_data::str_0060DEEC) {
            char output[0x104]{};
            Utils_MakeFN(output, ::dk::tactics_save_state.saves_directory, original_data::str_0060DEFC, original_data::str_0060DEF8, entry, original_data::str_0060DEF0);
            *::dk::scenario_paths.name = '\0';
            shell_progress.progress_only = 1;
            Save_WriteGame(output, 1);
            shell_progress.progress_only = 0;
            shell_suppress_escape = 0;
        }
        editing = 0;
        redwinSendMsg(list, 0x61, 0, 0, 0, 0);
        populate(path);
        has_selection = 0;
        clear_selection(labels);
    };
    const unsigned kind = message & 0xFFFFU;
    if (confirming) {
        if (kind == 16) {
            const auto result = shellProcDIAL(window, message, a, b, c, d);
            draw_prompt();
            return result;
        }
        if (kind == 40 || kind == 42) confirming = 0;
        if (kind == 44) {
            char yes[256]{};
            format(yes, original_data::str_0060DF6C, lookup_shell_string(original_data::str_0060DF58));
            if (static_cast<char>(a) == *yes) next = confirmation;
            confirming = 0;
        }
        return 0;
    }
    switch (kind) {
    case 1: {
        mission_previous_progress = shell_progress;
        last_key = 0xFFFFFFFFU;
        const bool bitmap = single_byte_text() != 0;
        const auto label = [window](int flags, int left, int top, const char* caption, int font) {
            return redwinInit(0x54455854U, window, flags, left, top, 0, 30, word(caption), font, 0, 0);
        };
        label(0x20, 320, 20, lookup_shell_string(original_data::str_0060DF70), 5);
        mission_save_heading = label(0x20, 320, 68, original_data::str_0060DF7C, 6);
        struct Button { int x, y, w, h, draw_x; const char* key; const char* image; };
        constexpr Button buttons[]{
            {67, 342, 150, 32, 67, original_data::str_0060DF88, original_data::str_0060DF80}, {218, 342, 150, 32, 218, original_data::str_0060DF98, original_data::str_0060DF90},
            {369, 342, 150, 32, 369, original_data::str_0060DFA8, original_data::str_0060DFA0}, {60, 382, 238, 66, 48, original_data::str_0060DFC0, original_data::str_0060DFB4},
            {298, 409, 238, 66, 286, original_data::str_0060DFE4, original_data::str_0060DFD8},
        };
        unsigned action = 229;
        for (const auto& button : buttons) {
            shellButtonGraphic(window, button.x, button.y, button.w, button.h, action++, lookup_shell_string(button.key),
                button.image, button.draw_x, button.y);
        }
        const int center = shell_layout[130], description = shell_layout[128];
        label(0, 78, bitmap ? 116 : 120, lookup_shell_string(bitmap ? original_data::str_0060DFF8 : original_data::str_0060E00C), 6);
        label(0x20, center, bitmap ? 116 : 120, lookup_shell_string(bitmap ? original_data::str_0060E020 : original_data::str_0060E034), 6);
        mission_mode_label = label(0x20, center, 146, original_data::str_0060E048, 6);
        label(0x20, center, description + (bitmap ? 0 : 4), lookup_shell_string(bitmap ? original_data::str_0060E04C : original_data::str_0060E064), 6);
        mission_name_label = label(0x20, center, shell_layout[129], original_data::str_0060E07C, 6);
        *name = *filename = '\0';
        confirmation = 0;
        confirming = 0;
        list = redwinInit(0x4C424F58U, window, 0, 75, 142, 294, 200, 0, 0, 0, 0);
        populate({original_data::str_0060E080, original_data::str_0060E084, original_data::str_0060E08C, original_data::str_0060E090});
        shellSetupCubeArrows(window, nullptr, nullptr, nullptr, original_data::str_0060E094);
        editing = has_selection = 0;
        return 0;
    }
    case 16: {
        const auto result = shellProcDIAL(window, message, a, b, c, d);
        if (editing) {
            clear_box();
            EDIT_ZONE_draw(&zone);
        }
        return result;
    }
    case 43:
        editing = 0;
        [[fallthrough]];
    case 41:
        if (selected && !editing) {
            selected->flags &= ~0xCU;
            has_selection = 0;
            clear_selection({original_data::str_0060E0B8, original_data::str_0060E0BC});
        }
        if (static_cast<int>(a) < x || static_cast<int>(a) > x + width ||
            static_cast<int>(b) < y || static_cast<int>(b) > y + height) editing = 0;
        break;
    case 44:
        if (editing) {
#ifdef DARKREIGN_PORTMASTER
            if (static_cast<std::uint8_t>(b) == 1) {
                editing = 0;
                return 0;
            }
#endif
            if (static_cast<std::uint8_t>(a) == 13) save({original_data::str_0060E09C, original_data::str_0060E0A0, original_data::str_0060E0A8, original_data::str_0060E0AC}, {original_data::str_0060E0B0, original_data::str_0060E0B4});
            else if (d != last_key) {
                last_key = d;
                EDIT_ZONE_key(&zone, static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(a),
                              static_cast<unsigned>(c));
            }
        }
        break;
    case 48:
        if (editing && a != 230) return 0;
        switch (a) {
        case 103:
            next = 9;
            shell_progress = mission_previous_progress;
            return 0;
        case 229:
            editing = 0;
            if (*filename) {
                next = load_selected_save(window, filename, info);
            }
            return 0;
        case 230:
            if (editing) save({original_data::str_0060E0C0, original_data::str_0060E0C4, original_data::str_0060E0CC, original_data::str_0060E0D0}, {original_data::str_0060E0D4, original_data::str_0060E0D8});
            else {
                editing = 1;
#ifdef DARKREIGN_PORTMASTER
                char suggested[8]{};
                if (!(*filename && has_selection)) {
                    EDIT_DefaultSaveName(suggested, [](const char* candidate) {
                        char path[0x104]{};
                        Utils_MakeFN(path, ::dk::tactics_save_state.saves_directory, original_data::str_0060DEFC,
                                     original_data::str_0060DEF8, candidate, original_data::str_0060DEF0);
                        return ::_access(path, 0) == 0;
                    });
                }
                const char* initial_name = *filename && has_selection ? name : suggested;
#else
                const char* initial_name = *filename && has_selection ? name : original_data::str_0060E0DC;
#endif
                format(edit_buffer, original_data::str_0060DF38, lookup_shell_string(original_data::str_0060DF28),
                    initial_name);
                auto* suffix = edit_buffer + std::strlen(edit_buffer) - 4;
                if (!std::strcmp(suffix, original_data::str_0060DF40)) *suffix = '\0';
                minimum = static_cast<int>(std::strlen(lookup_shell_string(original_data::str_0060DF48)) + 1);
                EDIT_ZONE_init(&zone, edit_x, edit_y, shell_layout[123], 1, edit_buffer, 0xFFFF,
                    static_cast<int>(std::strlen(edit_buffer)), minimum, 239, 0);
                clear_box();
                EDIT_ZONE_draw(&zone);
            }
            return 0;
        case 231:
            editing = 0;
            if (*filename) {
#ifdef DARKREIGN_RUNTIME_DATA
                ::_unlink(filename);
#else
                ::DeleteFileA(filename);
#endif
                { std::error_code ignored; std::filesystem::remove(adv::Sidecar_Path(filename), ignored); } // Advanced: its sidecar
                redwinSendMsg(list, 0x61, 0, 0, 0, 0);
                populate({original_data::str_0060E0E0, original_data::str_0060E0E4, original_data::str_0060E0EC, original_data::str_0060E0F0});
                clear_selection({original_data::str_0060E0F4, original_data::str_0060E0F8});
            }
            return 0;
        case 232: case 233:
            editing = 0;
            confirmation = static_cast<int>(a) - 198;
            confirming = 1;
            draw_prompt();
            next = 0;
            return 0;
        }
        break;
    case 107: {
        auto* row = reinterpret_cast<REDWIN_WINDOW*>(a);
        mission_save_hover_row = row;
        if (!row) return 0;
        if (editing) {
            row->flags &= ~0xCU;
            return 0;
        }
        if (row->type != 0x54455854U) break;
        selected = row;
        *name = *filename = '\0';
        redwinSendMsg(row, 0x71, word(name), 0, 0, 0);
        Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060E104, original_data::str_0060E100, name, original_data::str_0060E0FC);
        has_selection = 1;
        editing = 0;
        if (Save_ReadShellInfo(filename, info)) clear_selection({original_data::str_0060E178, original_data::str_0060E17C});
        else {
            auto* key = mission_format_key;
            format(key, original_data::str_0060E108, mission_save_info.mission_highlight - 200);
            set_text(mission_name_label, lookup_shell_string(key));
            if (mission_save_info.progress_only) {
                format(key, original_data::str_0060E158, mission_save_info.expansion_authorized ? original_data::str_0060E124 : original_data::str_0060E13C);
            } else {
                format(key, original_data::str_0060E15C, mission_save_info.mission_selection - 200);
            }
            set_text(mission_mode_label, lookup_shell_string(key));
        }
        break;
    }
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcMissionBriefing(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    switch (message & 0xFFFFU) {
    case 1: {
        mission_briefing_title = redwinInit(0x54455854U, window, 0x20, 320,
            single_byte_text() ? 109 : 117, 0, 30, word(shell_progress.scenario_title), 6, 0, 0);
        shellButtonGraphic2(window, 70, 0, 140, 110, 219, lookup_shell_string(original_data::str_0060E18C),
            20, 90, original_data::str_0060E180, 112, 0);
        shellButtonGraphic2(window, 440, 0, 140, 110, 220, lookup_shell_string(original_data::str_0060E1AC),
            40, 90, original_data::str_0060E1A0, 482, 0);
        auto* list = redwinInit(0x53424F58U, window, 0, 110, 153, 430, 262, 0, 0, 0, 0);
        mission_briefing_list = list;
        shellBriefingParse(::dk::scenario_paths.name, 0, list, 0, 411);
        shellSetupCubeArrows(window, nullptr, original_data::str_0060E1D0, original_data::str_0060E1C4, original_data::str_0060E1B8);
        return 0;
    }
    case 0x30: {
        auto& next = window->data;
        switch (a) {
        case 101: next = 25; return 0;
        case 102: next = 26; return 0;
        case 103: next = 27; return 0;
        case 219: case 220:
            shellScenarioSet(-1, static_cast<int>(a));
            next = 32;
            return 0;
        }
        break;
    }
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcTraining(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& base = training_mission_base;
    auto& list = training_briefing_list;
    auto* buttons = training_buttons;
    const auto highlight = [&](unsigned index) { redwinSendMsg(buttons[index], 0x70, 0, 3, 3, 4); };
    const auto load_briefing = [&](int font) {
        shellBriefingLoad(::dk::scenario_paths.name);
        const auto* body = shellBriefingFind(0);
        if (!body) body = briefing();
        if (!single_byte_text() && !::dk::g_expansion_authorized) {
            shellTextParse(body, list, 0, 370);
        } else {
            char line[256]{};
            while (body) {
                *line = '\0';
                body = shellCreateLine(line, body, font, 370, 255);
                if (!body || *line == 1) break;
                redwinSendMsg(list, 0x60, word(line), font, font, font);
            }
        }
    };
    switch (message & 0xFFFFU) {
    case 1: {
        const bool first = shell_progress.screen_current == 29;
        base = first ? 200 : 202;
        if (shell_progress.mission_selection < base || shell_progress.mission_selection > base + 1) shellScenarioSet(base, -1);
        const auto left_label = first ? original_data::str_0060E1EC : original_data::str_0060E224;
        const auto right_label = first ? original_data::str_0060E208 : original_data::str_0060E244;
        buttons[0] = shellButtonGraphic(window, 110, 95, 210, 55, base, lookup_shell_string(left_label),
            first ? original_data::str_0060E1E4 : original_data::str_0060E21C, 105, 95);
        buttons[1] = shellButtonGraphic(window, 325, 95, 210, 55, base + 1, lookup_shell_string(right_label),
            first ? original_data::str_0060E200 : original_data::str_0060E23C, 322, 95);
        highlight(shell_progress.mission_selection - base);
        list = redwinInit(0x53424F58U, window, 0, 120, 158, 398, 240, 0, 0, 0, 0);
        load_briefing(0);
        shellSetupCubeArrows(window, original_data::str_0060E288, original_data::str_0060E274, original_data::str_0060E268, original_data::str_0060E25C);
        return 0;
    }
    case 0x30:
        if (a >= 100 && a <= 103) {
            constexpr RedwinWord states[]{31, 25, 26, 27};
            window->data = states[a - 100];
            return 0;
        }
        if (a >= 200 && a <= 203) {
            for (int i = 0; i < 2; ++i) redwinSendMsg(buttons[i], 0x70, 0, 2, 3, 4);
            highlight(static_cast<unsigned>(a - base));
            shellScenarioSet(static_cast<int>(a), -1);
            redwinSendMsg(list, 0x61, 0, 0, 0, 0);
            load_briefing(single_byte_text());
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcExpansionMissions(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& selected = expansion_selected_mission;
    const auto control = [](unsigned action) -> REDWIN_WINDOW*& { return expansion_mission_buttons[action - 204]; };
    switch (message & 0xFFFFU) {
    case 1: {
        expansion_mission_highlight = shell_progress.mission_highlight = 0;
        const auto label = [window](int x, int y, const char* key) {
            const auto* caption = lookup_shell_string(key);
            redwinInit(0x54455854U, window, 0x20, x, y, 0, 30, word(caption), 13, 0, 0);
        };
        label(320, 0, original_data::str_0060E694);
        label(202, 140, original_data::str_0060E6A8);
        label(202, 155, original_data::str_0060E6B8);
        label(437, 140, original_data::str_0060E6CC);
        label(437, 155, original_data::str_0060E6E0);
        const auto button = [window](int x, int y, int width, int height, RedwinWord action, const char* key) {
            const auto* caption = lookup_shell_string(key);
            auto* result = redwinInit(0x4254544EU, window, 0, x, y, width, height, action, 0, 0, 0);
            return result ? redwinInit(0x54455854U, result, 0xA3, 0, 0, width, height, word(caption), 10, 11, 12) : nullptr;
        };
        constexpr const char* keys[]{original_data::str_0060E6F0, original_data::str_0060E704, original_data::str_0060E714, original_data::str_0060E720, original_data::str_0060E728};
        constexpr RedwinWord actions[]{10, 3, 15, 4, 32};
        for (unsigned i = 0; i < 5; ++i) {
            const auto position = i < 4 ? 133 + i * 2 : 131;
            button(shell_layout[position], shell_layout[position + 1], shell_layout[0], 30, actions[i], keys[i]);
        }
        for (unsigned i = 0; i < 7; ++i) {
            const auto* key = original_data::shell_campaign_left_keys[i].data();
            control(204 + i) = i < 4 ? button(139, 190 + 20 * i, 126, 15, 204 + i, key) :
                shellButtonBlue(window, 139, 190 + 20 * i, 126, 15, 204 + i, lookup_shell_string(key));
            if (shell_progress.campaign_completion[3] <= i) break;
        }
        for (unsigned i = 0; i < 7; ++i) {
            const auto* key = original_data::shell_campaign_right_keys[i].data();
            control(211 + i) = shellButtonBlue(window, 374, 190 + 20 * i, 126, 15, 211 + i, lookup_shell_string(key));
            if (shell_progress.campaign_completion[1] <= i) break;
        }
        selected = nullptr;
        return 0;
    }
    case 0x30:
        if (a == 32) {
            if (shell_progress.mission_highlight) window->data = 19;
            return 0;
        }
        if (a >= 204 && a <= 217) {
            const bool second = a >= 211;
            shell_progress.mission_highlight = static_cast<int>(a) - (second ? 7 : 0);
            shellScenarioSet(shell_progress.mission_highlight, second ? 222 : 221);
            if (selected) selected->flags &= ~0x200U;
            selected = control(static_cast<unsigned>(a));
            selected->flags |= 0x200U;
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

std::intptr_t shellProcExpansionBriefing(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if ((message & 0xFFFFU) != 1) return shellProcDIAL(window, message, a, b, c, d);
    const bool shadow = shell_progress.campaign_selection == 222;
    if (!shadow && shell_progress.campaign_selection != 221) {
        log(1, 0x159C, original_data::str_0060E830, original_data::str_0060E858);
        return 0;
    }
    shellButtonGraphicExp(window, shadow ? 250 : 145, shadow ? 405 : 348, shadow ? 160 : 105, shadow ? 60 : 75,
        5, lookup_shell_string(shadow ? original_data::str_0060E800 : original_data::str_0060E81C), shadow ? original_data::str_0060E7F8 : original_data::str_0060E814,
        shadow ? 250 : 138, shadow ? 410 : 350);
    const auto* back = lookup_shell_string(shadow ? original_data::str_0060E80C : original_data::str_0060E828);
    const int width = shadow ? 81 : 80, height = shadow ? 40 : 65;
    auto* button = redwinInit(0x4254544EU, window, 0, shadow ? 25 : 10, shadow ? 416 : 400, width, height, 17, 0, 0, 0);
    if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, width, height, word(back), 15, 16, 17);
    auto* list = redwinInit(0x53424F58U, window, 0, shadow ? 25 : 350, shadow ? 20 : 150,
        shadow ? 275 : 255, shadow ? 340 : 295, 0, 0, 0, 0);
    expansion_briefing_list = list;
    shellBriefingLoad(::dk::scenario_paths.name);
    const auto* body = shellBriefingFind(1);
    if (!body) body = briefing();
    const int wrap = shadow ? 255 : 235;
    const int font = single_byte_text();
    if (!font && !::dk::g_expansion_authorized) {
        shellTextParse(body, list, 0, wrap);
    } else {
        char line[256]{};
        while (body) {
            *line = '\0';
            body = shellCreateLine(line, body, font, wrap, 255);
            if (!body || *line == 1) break;
            redwinSendMsg(list, 0x60, word(line), font, font, font);
        }
    }
    return 0;
}

std::intptr_t shellProcExpansionDebrief(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if ((message & 0xFFFFU) != 1) return shellProcDIAL(window, message, a, b, c, d);
    auto& list = mission_result_list;
    const bool shadow = shell_progress.campaign_selection == 222;
    if (shadow || shell_progress.campaign_selection == 221) {
        shellButtonGraphicExp(window, shadow ? 250 : 145, shadow ? 405 : 348, shadow ? 160 : 105, shadow ? 60 : 75,
            17, lookup_shell_string(shadow ? original_data::str_0060E870 : original_data::str_0060E890), shadow ? original_data::str_0060E868 : original_data::str_0060E888,
            shadow ? 250 : 138, shadow ? 410 : 350);
        const auto* label = lookup_shell_string(shadow ? original_data::str_0060E87C : original_data::str_0060E89C);
        const int width = shadow ? 81 : 80, height = shadow ? 40 : 65;
        auto* button = redwinInit(0x4254544EU, window, 0, shadow ? 25 : 10, shadow ? 416 : 400, width, height, 5, 0, 0, 0);
        if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, width, height, word(label), 15, 16, 17);
        list = redwinInit(0x53424F58U, window, 0, shadow ? 25 : 350, shadow ? 20 : 150,
            shadow ? 275 : 255, shadow ? 340 : 295, 0, 0, 0, 0);
        const int wrap = shadow ? 255 : 235;
        shellBriefingLoad(::dk::scenario_paths.name);
        const auto* body = shellBriefingFind(shell_progress.mission_won ? 2 : 3);
        if (!body) body = briefing();
        if (!single_byte_text() && !::dk::g_expansion_authorized) {
            shellTextParse(body, list, 0, wrap);
        } else {
            char line[256]{};
            while (body) {
                *line = '\0';
                body = shellCreateLine(line, body, 0, wrap, 255);
                if (!body || *line == 1) break;
                redwinSendMsg(list, 0x60, word(line), 3, 3, 3);
            }
        }
    } else {
        log(1, 0x15C2, original_data::str_0060E8A8, original_data::str_0060E8D0);
    }
    if (shell_progress.mission_won) shell_suppress_escape = 1;
    if (single_byte_text()) {
        unsigned totals[8]{};
        for (unsigned team = 1; team < 8; ++team) {
            for (unsigned i = 0; i < 8; ++i) totals[i] += shell_progress.teams[team].scores[i + 1];
        }
        constexpr unsigned order[]{0, 1, 2, 4, 6, 3, 5, 7};
        constexpr const char* keys[]{
            original_data::str_0060E8E0, original_data::str_0060E8F8, original_data::str_0060E914, original_data::str_0060E92C, original_data::str_0060E940, original_data::str_0060E958, original_data::str_0060E974, original_data::str_0060E98C,
        };
        char line[256]{};
        const auto format = &std::sprintf;
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned index = order[i];
            const auto* pattern = lookup_shell_string(keys[i]);
            format(line, pattern, shell_progress.teams[0].scores[index + 1], static_cast<int>(totals[index]));
            redwinSendMsg(list, 0x60, word(line), 0, 0, 0);
        }
    }
    return 0;
}

std::intptr_t shellProcFactionBriefing(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if ((message & 0xFFFFU) != 1) return shellProcDIAL(window, message, a, b, c, d);
    const bool shadow = shell_progress.campaign_selection == 219;
    shellButtonGraphic(window, shadow ? 250 : 145, shadow ? 405 : 348, shadow ? 160 : 105, shadow ? 60 : 75,
        5, lookup_shell_string(shadow ? original_data::str_0060E3E0 : original_data::str_0060E3FC), shadow ? original_data::str_0060E3D8 : original_data::str_0060E3F4,
        shadow ? 250 : 138, shadow ? 410 : 350);
    const auto* label = lookup_shell_string(shadow ? original_data::str_0060E3EC : original_data::str_0060E408);
    auto* button = redwinInit(0x4254544EU, window, 0, shadow ? 15 : 10, shadow ? 405 : 400,
        shadow ? 135 : 80, shadow ? 60 : 65, 9, 0, 0, 0);
    if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, shadow ? 135 : 80, shadow ? 60 : 65, word(label), 2, 3, 4);
    auto* list = redwinInit(0x53424F58U, window, 0, shadow ? 25 : 350, shadow ? 20 : 150,
        shadow ? 275 : 255, shadow ? 340 : 295, 0, 0, 0, 0);
    expansion_summary_list = list;
    const int wrap = shadow ? 255 : 235;
    const int font = single_byte_text();
    shellBriefingLoad(::dk::scenario_paths.name);
    const auto* body = shellBriefingFind(1);
    if (!body) body = briefing();
    if (!font && !::dk::g_expansion_authorized) {
        shellTextParse(body, list, 0, wrap);
    } else {
        char line[256]{};
        while (body) {
            *line = '\0';
            body = shellCreateLine(line, body, font, wrap, 255);
            if (!body || *line == 1) break;
            redwinSendMsg(list, 0x60, word(line), font, font, font);
        }
    }
    return 0;
}

std::intptr_t shellProcCampaignDebrief(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    switch (message & 0xFFFFU) {
    case 1: {
        shellScenarioSet(shell_progress.previous_mission, shell_progress.previous_campaign);
        const auto label = [window](int flags, int x, int y, int width, int height, const char* caption, int font) {
            redwinInit(0x54455854U, window, flags, x, y, width, height, word(caption), font, 0, 0);
        };
        label(0x20, 320, single_byte_text() ? 117 : 125, 0, 30, shell_progress.scenario_title, 6);
        const bool second = shell_progress.teams[0].scores[0] != 0;
        shellGraphic(window, second ? 455 : 150, 95, second ? original_data::str_0060E29C : original_data::str_0060E294);
        auto* list = redwinInit(0x53424F58U, window, 0, 121, 164, 404, 136, 0, 0, 0, 0);
        expansion_result_list = list;
        shellBriefingParse(::dk::scenario_paths.name, shell_progress.mission_won ? 2 : 3, list, 0, 384);
        if (shell_progress.mission_won) shell_suppress_escape = 1;
        constexpr const char* group_keys[]{original_data::str_0060E2A4, original_data::str_0060E2B4, original_data::str_0060E2C0, original_data::str_0060E2C8};
        for (int i = 0; i < 4; ++i) label(0x20, 157 + i * 106, 315, 105, 20, lookup_shell_string(group_keys[i]), 0);
        label(0x20, 52, 335, 104, 20, lookup_shell_string(original_data::str_0060E2D8), 0);
        for (int i = 0; i < 8; ++i) label(0x20, 157 + i * 53, 335, 52, 20,
            lookup_shell_string(original_data::debrief_column_keys[i].data()), 0);
        int maxima[8]{};
        shellCalcMaxes(maxima, 2);
        constexpr const char* sides[]{original_data::str_0060E340, original_data::str_0060E354, original_data::str_0060E36C, original_data::str_0060E360, original_data::str_0060E378, original_data::str_0060E384};
        for (unsigned row = 0; row < 2; ++row) {
            const auto& team = shell_progress.teams[row];
            const auto side = static_cast<unsigned>(team.scores[0]);
            const int y = 356 + 26 * row;
            label(0xA0, 104, y, 0, 24, side < 6 ? lookup_shell_string(sides[side]) : original_data::str_0060E394, 0);
            for (int i = 0; i < 8; ++i) {
                redwinInit(0x53544154U, window, 0, 157 + i * 53, y, 52, 24, team.scores[i + 1], 0, maxima[i], 170);
            }
        }
        shellSetupCubeArrows(window, original_data::str_0060E3C4, original_data::str_0060E3B0, original_data::str_0060E3A4, original_data::str_0060E398);
        return 0;
    }
    case 0x30:
        if (a >= 100 && a <= 103) {
            const int mission = shell_progress.mission_selection;
            constexpr RedwinWord targets[]{25, 0, 26, 27};
            window->data = a == 101 ? (mission <= 201 ? 29 : mission <= 203 ? 30 : 32) : targets[a - 100];
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

void shellCalcMaxes(std::int32_t* output, int count) {
    std::fill_n(output, 8, 0);
    for (int i = 0; i < count; ++i) {
        const auto& scores = shell_progress.teams[i].scores;
        for (std::size_t j = 0; j < 8; ++j) output[j] = (std::max)(output[j], scores[j + 1]);
    }
    for (int i = 0; i < 8; ++i) if (!output[i]) output[i] = -1;
}

std::intptr_t shellProcStats(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    if ((message & 0xFFFFU) != 1) return shellProcDIAL(window, message, a, b, c, d);
    const auto button = [window](std::size_t position, const char* label, RedwinWord action) {
        const auto* name = lookup_shell_string(label);
        auto* child = redwinInit(0x4254544EU, window, 0, shell_layout[position], shell_layout[position + 1], 160, 30, action, 0, 0, 0);
        if (child) redwinInit(0x54455854U, child, 0xA3, 0, 0, 160, 30, word(name), 10, 11, 12);
    };
    const auto mode = shell_progress.scenario_mode;
    if (::dk::g_resume_network_session) {
        button(55, original_data::str_0060DC00, 4);
    } else {
        switch (mode) {
        case 236: button(55, original_data::str_0060DC20, 11); break;
        case 237: button(55, original_data::str_0060DC08, 16); break;
        case 238: button(55, original_data::str_0060DC14, 3); break;
        }
        button(57, original_data::str_0060DC2C, 3);
    }
    const auto label = [window](int flags, int x, int y, int width, int height, const char* value) {
        redwinInit(0x54455854U, window, flags, x, y, width, height, word(value), 8, 0, 0);
    };
    label(0, 50, 58, 0, 0, lookup_shell_string(original_data::str_0060DC3C));
    label(0, 168, 58, 0, 0, lookup_shell_string(original_data::str_0060DC48));
    constexpr const char* group_keys[]{original_data::str_0060DC50, original_data::str_0060DC60, original_data::str_0060DC6C, original_data::str_0060DC74};
    for (int i = 0; i < 4; ++i) label(0x20, 271 + i * 86, 38, 78, 20, lookup_shell_string(group_keys[i]));
    constexpr const char* metric_keys[]{
        original_data::str_0060DC84, original_data::str_0060DC90, original_data::str_0060DC9C, original_data::str_0060DCA8, original_data::str_0060DCB4, original_data::str_0060DCC0, original_data::str_0060DCCC, original_data::str_0060DCD8,
    };
    for (int i = 0; i < 8; ++i) label(0x20, 271 + i * 43, 58, 35, 20, lookup_shell_string(metric_keys[i]));
    std::int32_t maxima[8]{};
    shellCalcMaxes(maxima, 8);
    constexpr const char* side_keys[]{original_data::str_0060DCFC, original_data::str_0060DD10, original_data::str_0060DD28, original_data::str_0060DD1C, original_data::str_0060DD34, original_data::str_0060DD40};
    int y = 76;
    for (unsigned i = 0; i < 8; ++i) {
        const auto& team = shell_progress.teams[i];
        if (team.flag != 1 && team.flag != 2) continue;
        const auto* name = mode == 236 || mode == 238 ? team.team_name
            : lookup_shell_string(team.flag == 1 ? original_data::str_0060DCE4 : original_data::str_0060DCF0);
        label(0x80, 50, y, 0, 34, name);
        const unsigned side = team.scores[0];
        label(0x80, 168, y, 0, 34, side < 6 ? lookup_shell_string(side_keys[side]) : original_data::str_0060DD50);
        for (int metric = 0; metric < 8; ++metric) {
            redwinInit(0x53544154U, window, 0, 271 + metric * 43, y, 35, 34, team.scores[metric + 1], 8, maxima[metric], 170);
        }
        y += 39;
    }
    return 0;
}

int Shell_Is_Fixed_Mission(const char* name) {
    char filename[0x104]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060D7AC, original_data::str_0060D7A8, name, original_data::str_0060D7A4);
    return Save_IsGameType(filename, 0);
}

int neutral_fixed_save(const char* name) {
    char filename[0x104]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060D7AC, original_data::str_0060D7A8, name, original_data::str_0060D7A4);
    // Advanced (as 0.7.1): the Single Player load list also shows instant battle saves.
    return Save_IsGameTypeAnyCampaign(filename, 0) || Save_IsGameTypeAnyCampaign(filename, 2) ||
           Save_IsGameTypeAnyCampaign(filename, 3);
}

int Shell_Is_Custom_Mission(const char* name) {
    char filename[0x104]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060D7A0, original_data::str_0060D79C, name, original_data::str_0060D798);
    return Save_IsGameType(filename, 1);
}

int Shell_Get_Side_Name(char* output, unsigned side) {
    const auto format = &std::sprintf;
    constexpr const char* names[][2]{
        {original_data::str_0060D7B0, original_data::str_0060D7C4}, {original_data::str_0060D7C8, original_data::str_0060D7D4}, {original_data::str_0060D7D8, original_data::str_0060D7E4},
        {original_data::str_0060D7E8, original_data::str_0060D7F4}, {original_data::str_0060D7F8, original_data::str_0060D804}, {original_data::str_0060D808, original_data::str_0060D818},
    };
    if (side >= 6) return format(output, original_data::str_0060D81C, side);
    const auto* label = lookup_shell_string(names[side][0]);
    return format(output, names[side][1], label);
}

void Shell_Fill_In_Scenario_Data(const char* name, const char* directory, REDWIN_WINDOW* faction,
                                           REDWIN_WINDOW* dimensions, REDWIN_WINDOW* players) {
    const auto set_label = [](REDWIN_WINDOW* window, const char* label) {
        redwinSendMsg(window, 0x70, word(label), 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU);
    };
    const auto make_path = [&](char* path, const char* source, const char* suffix) {
        Utils_MakeFN(path, ::dk::tactics_save_state.multiplayer_directory, directory, name, source, suffix);
    };
    char path[256]{};
    alignas(4) std::byte minimap[576]{};
    const auto load = [&](const char* source, const char* suffix) {
        make_path(path, source, suffix);
        Shell_MiniMap_Load(path, minimap);
        std::uint16_t version{};
        std::memcpy(&version, minimap, sizeof(version));
        return version == 1;
    };
    if (!load(name, original_data::str_0060D83C) && !load(original_data::str_0060D844, original_data::str_0060D840)) {
        set_label(dimensions, original_data::str_0060D870);
        set_label(players, original_data::str_0060D874);
        set_label(faction, original_data::str_0060D878);
        return;
    }
    int width{}, height{};
    std::int16_t count{};
    std::memcpy(&width, minimap + 4, sizeof(width));
    std::memcpy(&height, minimap + 8, sizeof(height));
    std::memcpy(&count, minimap + 0x20, sizeof(count));
    char label[256]{};
    const auto format = &std::sprintf;
    format(label, original_data::str_0060D84C, width, height);
    set_label(dimensions, label);
    format(label, original_data::str_0060D854, count - 1);
    set_label(players, label);
    const auto read_side = [&](const char* source, const char* suffix, unsigned& side) {
        make_path(path, source, suffix);
#ifdef DARKREIGN_RUNTIME_DATA
        auto* file = posix::OpenAsset(path, original_data::str_0060D820);
#else
        auto* file = std::fopen(path, original_data::str_0060D820);
#endif
        if (!file) return false;
        const auto scan = &std::fscanf;
        const auto number = &std::atoi;
        char token[256]{};
        while (!std::feof(file)) {
            scan(file, original_data::str_0060D824, token);
            char digit[2]{token[12], '\0'};
            token[12] = '\0';
            if (std::strcmp(token, original_data::str_0060D82C) == 0) {
                side = number(digit);
                return true;
            }
        }
        return false;
    };
    unsigned side{};
    if (read_side(name, original_data::str_0060D858, side) || read_side(original_data::str_0060D868, original_data::str_0060D860, side)) {
        Shell_Get_Side_Name(label, side);
        set_label(faction, label);
    }
}

std::intptr_t shellProcCustom(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& scenarios = scenario_list;
    auto& saves = scenario_save_list;
    auto& selected = scenario_selected_list;
    auto& row = scenario_selected_row;
    auto* name = scenario_file_name;
    auto* filename = scenario_file_path;
    auto* info = &scenario_save_info;
    const auto set_details = [](const std::array<const char*, 3>& labels) {
        redwinSendMsg(scenario_author, 0x70, word(labels[0]), UINT32_MAX, UINT32_MAX, UINT32_MAX);
        redwinSendMsg(scenario_description, 0x70, word(labels[1]), UINT32_MAX, UINT32_MAX, UINT32_MAX);
        redwinSendMsg(scenario_name, 0x70, word(labels[2]), UINT32_MAX, UINT32_MAX, UINT32_MAX);
    };
    const auto scenario_details = [](const char* entry) {
        Shell_Fill_In_Scenario_Data(entry, original_data::str_005B20D5, scenario_name,
            scenario_author, scenario_description);
    };
    const auto list_saves = [&](const char* suffix, const char* file, const char* subdir, const char* dir) {
        Utils_MakeFN(name, ::dk::tactics_save_state.saves_directory, dir, subdir, file, suffix);
        redwinSendMsg(saves, 0x62, word(name), 2, reinterpret_cast<RedwinWord>(Shell_Is_Custom_Mission), 0);
    };
    switch (message & 0xFFFFU) {
    case 1: {
        selected = row = nullptr;
        shell_progress.scenario_mode = 237;
        const auto label = [window](int flags, int x, int y, const char* value, int font) {
            return redwinInit(0x54455854U, window, flags, x, y, 0, 30, word(value), font, 0, 0);
        };
        label(0x20, 320, 0, lookup_shell_string(original_data::str_0060D87C), 13);
        const bool bitmap = single_byte_text() != 0;
        label(0, 62, bitmap ? 80 : 82, lookup_shell_string(bitmap ? original_data::str_0060D898 : original_data::str_0060D8AC), 13);
        label(0, 62, bitmap ? 230 : 232, lookup_shell_string(bitmap ? original_data::str_0060D8C0 : original_data::str_0060D8DC), 13);
        struct Detail { std::size_t geometry; const char* key; const char* empty; REDWIN_WINDOW** result; };
        constexpr Detail details[]{
            {44, original_data::str_0060D8F8, original_data::str_0060D900, &scenario_name},
            {47, original_data::str_0060D904, original_data::str_0060D910, &scenario_author},
            {50, original_data::str_0060D914, original_data::str_0060D92C, &scenario_description},
        };
        for (const auto& item : details) {
            const int x = shell_layout[item.geometry];
            label(0x20, x, shell_layout[item.geometry + 1], lookup_shell_string(item.key), 13);
            *item.result = label(0x20, x, shell_layout[item.geometry + 2], item.empty, 6);
        }
        const int width = shell_layout[0];
        shellButtonBlue(window, shell_layout[42], shell_layout[43], width, 30, 10, lookup_shell_string(original_data::str_0060D930));
        shellButtonBlue(window, shell_layout[40], shell_layout[41], width, 30, 5, lookup_shell_string(original_data::str_0060D944));
        shellButtonBlue(window, shell_layout[53], shell_layout[54], width, 30, 226, lookup_shell_string(original_data::str_0060D954));
        saves = redwinInit(0x4C424F58U, window, 0, 60, 253, 346, 132, 8, 0, 0, 0);
        scenarios = redwinInit(0x4C424F58U, window, 0, 60, 102, 346, 118, 8, 0, 0, 0);
        Tactics_SetScenarioDir(1);
        Utils_MakeFN(name, ::dk::tactics_save_state.scenarios_directory, original_data::str_0060D96C, original_data::str_0060D968, original_data::str_0060D964, original_data::str_0060D960);
        redwinSendMsg(scenarios, 0x62, word(name), 4, 0, 0);
        *name = '\0';
        list_saves(original_data::str_0060D970, original_data::str_0060D974, original_data::str_0060D97C, original_data::str_0060D980);
        *name = '\0';
        return 0;
    }
    case 0x30:
        if (a == 5) {
            if (selected == scenarios) {
                if (!*name) return 0;
                Tactics_SetScenarioName(name);
            } else if (selected == saves) {
                if (!*filename) return 0;
                window->data = load_selected_save(window, filename, info);
                return 0;
            }
        } else if (a == 226) {
            if (*filename && selected == saves) {
#ifdef DARKREIGN_RUNTIME_DATA
                ::_unlink(filename);
#else
                ::DeleteFileA(filename);
#endif
                { std::error_code ignored; std::filesystem::remove(adv::Sidecar_Path(filename), ignored); } // Advanced: its sidecar
                redwinSendMsg(saves, 0x61, 0, 0, 0, 0);
                list_saves(original_data::str_0060D99C, original_data::str_0060D9A0, original_data::str_0060D9A8, original_data::str_0060D9AC);
                *name = *filename = '\0';
                set_details({original_data::str_0060D9B0, original_data::str_0060D9B4, original_data::str_0060D9B8});
            }
            return 0;
        }
        break;
    case 0x6B:
        if (auto* item = reinterpret_cast<REDWIN_WINDOW*>(a)) {
            auto* parent = item->parent;
            auto* list = parent ? parent->parent : nullptr;
            if (list && (list == scenarios || list == saves) && item->type == 0x54455854U && item != row) {
                if (row) row->flags &= ~0xCU;
                row = item;
                selected = list;
                *name = '\0';
                if (list == saves) *filename = '\0';
                redwinSendMsg(item, 0x71, word(name), 0, 0, 0);
                if (list == scenarios) scenario_details(name);
                else {
                    Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060D98C, original_data::str_0060D988, name, original_data::str_0060D984);
                    if (!Save_ReadShellInfo(filename, info)) scenario_details(scenario_save_info.scenario_title);
                    else {
                        *name = *filename = '\0';
                        set_details({original_data::str_0060D990, original_data::str_0060D994, original_data::str_0060D998});
                    }
                }
            }
        }
        break;
    }
    const auto result = shellProcDIAL(window, message, a, b, c, d);
    if (message != 2 && window->data == 5 && !selected) {
        window->data = 0;
    }
    return result;
}

void Shell_Load_Save_New(int* result, const char* name) {
    if (*name == *original_data::str_0060D9BC) {
        *result = 0;
        return;
    }
    char filename[0x104]{};
    Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060D9CC, original_data::str_0060D9C8, name, original_data::str_0060D9C0);
    scenario_paths.name[0] = '\0';
    shell_progress.progress_only = 1;
    Save_WriteGame(filename, 1);
    shell_progress.progress_only = 0;
    *result = 0;
    shell_suppress_escape = 0;
}

void Shell_Load_Draw_Editing(EDIT_ZONE* zone) {
    const int x = shell_layout[86], y = shell_layout[87];
    const int width = shell_layout[88], height = shell_layout[89];
    Graph_BmpFilledBox(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, width, height, 0);
    EDIT_ZONE_draw(zone);
}

void Shell_Options_Start_Editing(int* editing, const char* name, EDIT_ZONE* zone, char* buffer, int* minimum) {
    *editing = 1;
    const auto* label = lookup_shell_string(original_data::str_0060D9D0);
    std::sprintf(buffer, original_data::str_0060D9E0, label, name);
    auto* suffix = buffer + std::strlen(buffer) - 4;
    if (std::memcmp(suffix, original_data::str_0060D9E8, 5) == 0) *suffix = '\0';
    *minimum = static_cast<int>(std::strlen(lookup_shell_string(original_data::str_0060D9F0)) + 1);
    EDIT_ZONE_init(zone, shell_layout[83], shell_layout[84], shell_layout[85], 1,
        buffer, 0xFFFF, static_cast<int>(std::strlen(buffer)), *minimum, 239, 0);
    Shell_Load_Draw_Editing(zone);
}

namespace {
// Advanced: renaming a save from the load/save dialog.
const char* rename_label() {
    const auto language = adv::GetString("Game", "Language", "en");
    if (language == "ko") return "\x8F""\x99""\x88""\xFD"" \x8A""\xC3""\x81""\xC7";
    if (language == "de") return "Umbenennen";
    if (language == "fr") return "Renommer";
    if (language == "es") return "Renombrar";
    if (language == "it") return "Rinomina";
    if (language == "pt") return "Renomear";
    return "Rename";
}
char rename_from[0x104]{};
bool renaming = false;

void rename_save(const char* new_name) {
    if (!*rename_from || !new_name || !*new_name) return;
    char target[0x104]{};
    Utils_MakeFN(target, ::dk::tactics_save_state.saves_directory, original_data::str_0060D9CC,
                 original_data::str_0060D9C8, new_name, original_data::str_0060D9C0);
    std::error_code error;
    if (std::filesystem::exists(target, error) || std::filesystem::equivalent(rename_from, target, error)) return;
    std::filesystem::rename(rename_from, target, error);
    if (!error) std::filesystem::rename(adv::Sidecar_Path(rename_from), adv::Sidecar_Path(target), error);
    *rename_from = '\0';
}
} // namespace

std::intptr_t shellProcLoad(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& list = campaign_save_list;
    auto& selected = campaign_selected_list;
    auto& editing = campaign_editing;
#ifdef DARKREIGN_PORTMASTER
    const ShellTextFocus text_focus{editing};
#endif
    auto& minimum = campaign_edit_minimum;
    auto& overwrite = campaign_overwrite;
    auto& zone = campaign_edit_zone;
    auto& last_key = campaign_last_key;
    auto* buffer = campaign_edit_buffer;
    auto* name = campaign_file_name;
    auto* filename = campaign_file_path;
    auto* info = &campaign_save_info;
    const auto set_field = [&](int field, const char* label) {
        redwinSendMsg(campaign_fields[field], 0x70, word(label), UINT32_MAX, UINT32_MAX, UINT32_MAX);
    };
    const auto clear_fields = [&](const std::array<const char*, 5>& labels) {
        *name = *filename = '\0';
        for (int i = 0; i < 5; ++i) set_field(i, labels[i]);
    };
    const auto refresh_list = [&](const std::array<const char*, 4>& path) {
        Utils_MakeFN(name, ::dk::tactics_save_state.saves_directory, path[3], path[2], path[1], path[0]);
        redwinSendMsg(list, 0x62, word(name), 2, reinterpret_cast<RedwinWord>(neutral_fixed_save), 0);
    };
    const auto reload_list = [&](const std::array<const char*, 4>& path) {
        redwinSendMsg(list, 0x61, 0, 0, 0, 0);
        refresh_list(path);
    };
    const auto write = [&] {
        Shell_Load_Save_New(&editing, buffer + minimum);
        overwrite = 0;
    };
    const auto can_save_mission = [] {
        // Single Player opens this as a load-only dialog, not an active campaign's mission menu.
        if (shell_progress.previous_screen == 10) return false;
        return campaign_mode_word() != 0;
    };
    const auto start_rename = [&] {
        std::snprintf(rename_from, sizeof(rename_from), "%s", filename);
        const auto stem = std::filesystem::path(filename).stem().string();
        Shell_Options_Start_Editing(&editing, stem.c_str(), &zone, buffer, &minimum);
        renaming = true;
    };
    switch (message & 0xFFFFU) {
    case 1: {
        selected = nullptr;
        const auto label = [window](int x, int y, const char* value, int font) {
            return redwinInit(0x54455854U, window, 0x20, x, y, 0, 30, word(value), font, 0, 0);
        };
        label(320, 0, lookup_shell_string(original_data::str_0060DA00), 13);
        label(shell_layout[71], shell_layout[72], lookup_shell_string(original_data::str_0060DA14), 13);
        label(shell_layout[73], shell_layout[74], lookup_shell_string(original_data::str_0060DA2C), 13);
        campaign_fields[3] = label(shell_layout[73], shell_layout[75], original_data::str_0060DA40, 6);
        const int x = shell_layout[76];
        label(x, shell_layout[77], lookup_shell_string(original_data::str_0060DA44), 13);
        for (int i = 0; i < 3; ++i) {
            campaign_fields[i] = label(x, shell_layout[78 + i],
                                                    original_data::browser_blank_fields[i].data(), 6);
        }
        campaign_fields[4] = label(shell_layout[81], shell_layout[82], original_data::str_0060DA68, 6);
        const auto button = [&](std::size_t pos, RedwinWord action, const char* key) {
            const int width = shell_layout[0];
            const auto* label = lookup_shell_string(key);
            auto* child = redwinInit(0x4254544EU, window, 0, shell_layout[pos], shell_layout[pos + 1], width, 30, action, 0, 0, 0);
            if (child) redwinInit(0x54455854U, child, 0xA3, 0, 0, width, 30, word(label), 10, 11, 12);
        };
        button(59, 9, original_data::str_0060DA6C);
        button(61, 5, original_data::str_0060DA80);
        button(65, 228, original_data::str_0060DA90);
        if (can_save_mission()) button(63, 227, original_data::str_0060DA9C);
        else {
            // Advanced: in the load-only dialog the Save button's place holds "Rename" (also F2).
            const int width = shell_layout[0];
            auto* child = redwinInit(0x4254544EU, window, 0, shell_layout[63], shell_layout[64], width, 30, 229, 0, 0, 0);
            if (child) redwinInit(0x54455854U, child, 0xA3, 0, 0, width, 30, word(rename_label()), 10, 11, 12);
        }
        list = redwinInit(0x4C424F58U, window, 0, shell_layout[67], shell_layout[68],
            shell_layout[69], shell_layout[70], 8, 0, 0, 0);
        refresh_list({original_data::str_0060DAAC, original_data::str_0060DAB0, original_data::str_0060DAB8, original_data::str_0060DABC});
        *name = '\0';
        editing = overwrite = 0;
        return 0;
    }
    case 0x10: {
        const auto result = shellProcDIAL(window, message, a, b, c, d);
        if (editing) Shell_Load_Draw_Editing(&zone);
        return result;
    }
    case 0x2C:
        // Advanced: F2 renames the selected save (Enter keeps the new name).
        if (!editing && static_cast<std::uint8_t>(b) == 0x3C && *filename && selected == list) {
            start_rename();
            return 0;
        }
        if (editing) {
#ifdef DARKREIGN_PORTMASTER
            if (static_cast<std::uint8_t>(b) == 1) {
                editing = 0;
                renaming = false;
                return 0;
            }
#endif
            if (static_cast<std::uint8_t>(a) == 13 && renaming) {
                rename_save(buffer + minimum);
                editing = 0;
                renaming = false;
                reload_list({original_data::str_0060DB84, original_data::str_0060DB88, original_data::str_0060DB90, original_data::str_0060DB94});
                clear_fields({original_data::str_0060DB98, original_data::str_0060DB9C, original_data::str_0060DBA0, original_data::str_0060DBA4, original_data::str_0060DBA8});
                return 0;
            }
            if (static_cast<std::uint8_t>(a) == 13) {
                write();
                reload_list({original_data::str_0060DB84, original_data::str_0060DB88, original_data::str_0060DB90, original_data::str_0060DB94});
                clear_fields({original_data::str_0060DB98, original_data::str_0060DB9C, original_data::str_0060DBA0, original_data::str_0060DBA4, original_data::str_0060DBA8});
            } else if (d != last_key) {
                last_key = d;
                return EDIT_ZONE_key(&zone, static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(a),
                                     static_cast<unsigned>(c));
            }
        }
        break;
    case 0x30:
        if (a == 5) {
            if (!selected) {
                window->data = 0;
                return 0;
            }
            if (selected != list) break;
            if (*filename) {
                window->data = load_selected_save(window, filename, info);
            }
            return 0;
        }
        if (a == 227) {
            if (!can_save_mission()) return 0;
            if (editing) {
                write();
                reload_list({original_data::str_0060DBD4, original_data::str_0060DBD8, original_data::str_0060DBE0, original_data::str_0060DBE4});
                clear_fields({original_data::str_0060DBE8, original_data::str_0060DBEC, original_data::str_0060DBF0, original_data::str_0060DBF4, original_data::str_0060DBF8});
            } else {
                renaming = false;
#ifdef DARKREIGN_PORTMASTER
                char suggested[8]{};
                if (!(*filename && overwrite)) {
                    EDIT_DefaultSaveName(suggested, [](const char* candidate) {
                        char path[0x104]{};
                        Utils_MakeFN(path, ::dk::tactics_save_state.saves_directory, original_data::str_0060D9CC,
                                     original_data::str_0060D9C8, candidate, original_data::str_0060D9C0);
                        return ::_access(path, 0) == 0;
                    });
                }
                Shell_Options_Start_Editing(&editing, *filename && overwrite ? name : suggested, &zone, buffer, &minimum);
#else
                Shell_Options_Start_Editing(&editing, *filename && overwrite ? name : original_data::str_0060DBFC, &zone, buffer, &minimum);
#endif
            }
            return 0;
        }
        if (a == 229) {
            if (!editing && *filename && selected == list) start_rename();
            return 0;
        }
        if (a == 228) {
            if (*filename && selected == list) {
#ifdef DARKREIGN_RUNTIME_DATA
                ::_unlink(filename);
#else
                ::DeleteFileA(filename);
#endif
                { std::error_code ignored; std::filesystem::remove(adv::Sidecar_Path(filename), ignored); } // Advanced: its sidecar
                reload_list({original_data::str_0060DBAC, original_data::str_0060DBB0, original_data::str_0060DBB8, original_data::str_0060DBBC});
                clear_fields({original_data::str_0060DBC0, original_data::str_0060DBC4, original_data::str_0060DBC8, original_data::str_0060DBCC, original_data::str_0060DBD0});
            }
            return 0;
        }
        break;
    case 0x6B:
        if (auto* item = reinterpret_cast<REDWIN_WINDOW*>(a)) {
            auto* parent = item->parent;
            if (!parent || !list || parent->parent != list ||
                item->type != 0x54455854U) break;
            selected = list;
            *name = *filename = '\0';
            redwinSendMsg(item, 0x71, word(name), 0, 0, 0);
            Utils_MakeFN(filename, ::dk::tactics_save_state.saves_directory, original_data::str_0060DAC8, original_data::str_0060DAC4, name, original_data::str_0060DAC0);
            // Advanced: a second click on the same save within 500 ms loads it.
            static REDWIN_WINDOW* last_item = nullptr;
            static std::uint32_t last_click = 0;
            const auto now = Timer_get_ms();
            const bool double_click = item == last_item && now - last_click <= 500;
            last_item = double_click ? nullptr : item;
            last_click = now;
            if (double_click && !editing && *filename && !Save_ReadShellInfo(filename, info)) {
                window->data = load_selected_save(window, filename, info);
                return 0;
            }
            if (Save_ReadShellInfo(filename, info)) {
                clear_fields({original_data::str_0060DB70, original_data::str_0060DB74, original_data::str_0060DB78, original_data::str_0060DB7C, original_data::str_0060DB80});
            } else if (Save_GameType() == 2 || Save_GameType() == 3) {
                // Advanced: an instant battle save - its place is "Instant Battle", no campaign progress.
                set_field(4, name);
                set_field(0, "");
                set_field(1, "");
                set_field(2, "");
                set_field(3, lookup_shell_string(original_data::str_0060D680));
            } else {
                const auto format = &std::sprintf;
                set_field(4, name);
                format(name, original_data::str_0060DACC, campaign_save_info.mission_highlight - 200);
                set_field(0, lookup_shell_string(name));
                format(name, original_data::str_0060DAE8, campaign_save_info.campaign_completion[1]);
                set_field(1, lookup_shell_string(name));
                format(name, original_data::str_0060DB00, campaign_save_info.campaign_completion[3]);
                set_field(2, lookup_shell_string(name));
                if (campaign_save_info.progress_only) {
                    format(name, original_data::str_0060DB50, campaign_save_info.expansion_authorized ? original_data::str_0060DB1C : original_data::str_0060DB34);
                } else {
                    format(name, original_data::str_0060DB54, campaign_save_info.mission_selection - 200);
                }
                set_field(3, lookup_shell_string(name));
            }
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

SHELL_ARCHIVE_NODE* MakeMenuTreeNode(const char* const* labels, int count) {
    if (count < 0 || static_cast<std::size_t>(count) > archive_capacity) return nullptr;
    auto* node = static_cast<SHELL_ARCHIVE_NODE*>(dk_calloc(1, sizeof(SHELL_ARCHIVE_NODE)));
    if (!node) return nullptr;
    node->child_count = count;
    node->kind = SHELL_ARCHIVE_NODE::Kind::menu;
    node->start = node->length = -1;
    for (int i = 0; i < count; ++i) node->labels[i] = labels[i];
    return node;
}

SHELL_ARCHIVE_NODE* MakeTextTreeNode(int start, int length, const char* contents) {
    auto* node = static_cast<SHELL_ARCHIVE_NODE*>(dk_calloc(1, sizeof(SHELL_ARCHIVE_NODE)));
    if (!node) return nullptr;
    node->child_count = 1;
    node->kind = SHELL_ARCHIVE_NODE::Kind::text;
    node->start = start;
    node->length = length;
    const auto chars = std::strlen(contents);
    node->text = dk_malloc(chars + 5U);
    if (!node->text) {
        void* allocation = node;
        dk_free(&allocation);
        return nullptr;
    }
    std::memcpy(node->text, contents, chars + 1);
    std::memset(static_cast<char*>(node->text) + chars, 0, 4);
    return node;
}

SHELL_ARCHIVE_NODE* LinkTree(SHELL_ARCHIVE_NODE* root, SHELL_ARCHIVE_NODE* child, const char* path) {
    if (!root) return child;
    const auto length = static_cast<int>(std::strlen(path));
    auto* parent = root;
    const auto number = &std::atoi;
    for (int i = 2; i < length; i += 2) {
        char pair[]{path[i], path[i + 1], '\0'};
        const int index = number(pair);
        if (i >= length - 2) {
            node_child(parent, index) = child;
            child->parent = parent;
            break;
        }
        parent = node_child(parent, index);
    }
    return root;
}

SHELL_ARCHIVE_NODE* ParseArchive() {
    char path[0x104]{};
    std::sprintf(
        path, original_data::str_0060E4AC, ::dk::tactics_save_state.data_directory, original_data::str_0060E4A0);
#ifdef DARKREIGN_RUNTIME_DATA
    auto* file = posix::OpenAsset(path, original_data::str_0060E4B8);
#else
    auto* file = std::fopen(path, original_data::str_0060E4B8);
#endif
    if (!file) return nullptr;
    void* storage = dk_malloc(0x7A120);
    auto* body = static_cast<char*>(storage);
    char section[32]{};
    auto* row = archive_row_text;
    const char* labels[32]{};
    section[0] = *original_data::str_0060E4BC;
    body[0] = *original_data::str_0060E4C0;
    row[0] = *original_data::str_0060E4C4;
    SHELL_ARCHIVE_NODE* root{};
    enum class Record { body = 1, menu = 2, none = 3 };
    Record record = Record::none;
    int index{}, labels_count{};
    long start{};
    bool reading_section = false;
    const auto get = &std::fgetc;
    const auto position = &std::ftell;
#ifdef _WIN32
    const auto duplicate = &::_mbsdup;
#else
    const auto duplicate = [](const unsigned char* text) {
        return reinterpret_cast<unsigned char*>(dk_strdup(reinterpret_cast<const char*>(text)));
    };
#endif
    while (!std::feof(file)) {
        const auto first = static_cast<std::uint8_t>(get(file));
        std::uint8_t second{};
        if (!single_byte_text() && first > 0x7F && (first < 0xA0 || first > 0xDF)) second = static_cast<std::uint8_t>(get(file));
        if (std::feof(file) || first == '[') {
            if (first == '[' && !std::feof(file)) reading_section = true;
            const auto end = position(file);
            if (record == Record::body) {
                body[index] = '\0';
                root = LinkTree(root, MakeTextTreeNode(start, static_cast<int>(static_cast<unsigned long>(end) - start + 1UL), body), section);
            } else if (record == Record::menu) {
                root = LinkTree(root, MakeMenuTreeNode(labels, labels_count), section);
            }
            index = 0;
        } else if (first == '\n') {
            if (record == Record::body) body[index] = ' ';
            else if (record == Record::menu) {
                row[index] = '\0';
                if (*row) {
                    labels[labels_count++] = reinterpret_cast<const char*>(
                        duplicate(reinterpret_cast<const unsigned char*>(row)));
                    row[0] = *original_data::str_0060E4C8;
                    index = 0;
                }
            }
        } else if (first == ']') {
            reading_section = false;
            const auto suffix = section[index - 1];
            if (suffix == 'M') {
                labels_count = 0;
                record = Record::menu;
            } else if (suffix == 'T') {
                record = Record::body;
                start = position(file);
            } else {
                record = Record::none;
            }
            section[index - 1] = '\0';
            index = 0;
        } else {
            char* target = reading_section ? section : record == Record::body ? body : record == Record::menu ? row : nullptr;
            if (target) {
                target[index++] = static_cast<char>(first);
                if (second) target[index++] = static_cast<char>(second);
            }
        }
    }
    std::fclose(file);
    dk_free(&storage);
    return root;
}

void DisplayArchClear() {
    auto* rows = archive_rows;
    for (unsigned i = 0; i < 20; ++i) {
        if (rows[i]) {
            redwinSendMsg(rows[i], 2, 0, 0, 0, 0);
            rows[i] = nullptr;
        }
    }
}

SHELL_ARCHIVE_NODE* DisplayArch(REDWIN_WINDOW* window, SHELL_ARCHIVE_NODE* node) {
    if (!node) return nullptr;
    auto* rows = archive_rows;
    switch (node->kind) {
    case SHELL_ARCHIVE_NODE::Kind::text: {
        DisplayArchClear();
        auto* list = redwinInit(0x53424F58U, window, 0, shell_layout[113], shell_layout[114],
            shell_layout[115], shell_layout[116], 0, 0, 0, 0);
        archive_list = rows[0] = list;
        shellTextParse(static_cast<const char*>(node->text), list, 0, 400);
        break;
    }
    case SHELL_ARCHIVE_NODE::Kind::menu: {
        int count = node->child_count;
        if (archive_root() && archive_root()->child_count && node_child(archive_root(), archive_root()->child_count - 1) == node) {
            count = (std::min)(count, static_cast<int>(static_cast<unsigned>(shell_progress.mission_unlocked) - 203U));
            if (!count) return node->parent;
        }
        DisplayArchClear();
        if (count > 0) {
            const int y = 215 - count * 10;
            for (int i = 0; i < count; ++i) {
                const auto* label = node->labels[i];
                auto* button = redwinInit(0x4254544EU, window, 0, 220, y + i * 20, 200, 20, 40 + i, 0, 0, 0);
                if (button) redwinInit(0x54455854U, button, 0xA3, 0, 0, 200, 20, word(label), 2, 3, 4);
                rows[i] = button;
            }
        }
        break;
    }
    }
    return node;
}

std::intptr_t shellProcArchive(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& node = archive_selected_node;
    switch (message & 0xFFFFU) {
    case 1: {
        const auto* title = lookup_shell_string(original_data::str_0060E4D0);
        redwinInit(0x54455854U, window, 0x20, 320, 15, 0, 30, word(title), 5, 0, 0);
        shellSetupCubeArrows(window, nullptr, nullptr, original_data::str_0060E4DC, nullptr);
        const auto* back = lookup_shell_string(original_data::str_0060E4E4);
        shellButtonBlue(window, shell_layout[117], shell_layout[118], shell_layout[119],
            shell_layout[120], 38, back);
        if (archive_root()) {
            std::fill_n(archive_rows, std::size(archive_rows), nullptr);
            node = archive_root();
            node = DisplayArch(window, node);
        } else {
            node = nullptr;
        }
        return 0;
    }
    case 0x30:
        if (a == 38) {
            if (node) {
                if (auto* parent = node->parent) node = parent;
                node = DisplayArch(window, node);
            }
            return 0;
        }
        if (a >= 40 && a <= 55) {
            if (node) {
                node = node_child(node, static_cast<int>(a - 40));
                node = DisplayArch(window, node);
            }
            return 0;
        }
        if (a == 102) {
            window->data = 9;
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

int shellNextCharPrintable(const char* input) {
    if (static_cast<unsigned char>(*input) < ' ') return 0;
    return *input != '\\' || input[1] == 's' || input[1] == 't' || input[1] == '\\';
}

int shellNextCharNotEnd(const char* input) {
    if (static_cast<unsigned char>(*input) <= 1) return 0;
    return *input != '\\' || input[1] < '0' || input[1] > '9';
}

void shellTextParse(const char* input, REDWIN_WINDOW* list, int, int width) {
    if (single_byte_text()) {
        char line[256]{};
        while (input) {
            *line = '\0';
            input = shellCreateLine(line, input, 0, width, 255);
            if (!input || *line == 1) break;
            redwinSendMsg(list, 0x60, word(line), 0, 0, 0);
        }
        return;
    }
    const auto not_end = [](const char* p) {
        return static_cast<std::uint8_t>(p[0]) > 1 && (p[0] != '\\' || p[1] < '0' || p[1] > '9');
    };
    const auto printable = [](const char* p) {
        return static_cast<std::uint8_t>(p[0]) >= 32 && (p[0] != '\\' || p[1] == 's' || p[1] == 't' || p[1] == '\\');
    };
    std::uint8_t paragraph[20000]{};
    std::uint8_t line[1000]{};
    while (not_end(input)) {
        bool first_break = true;
        while (not_end(input) && !printable(input)) {
            if (*input++ != '\\') continue;
            if (*input++ == 'n') {
                if (first_break) first_break = false;
                else redwinSendMsg(list, 0x60, word(original_data::str_0060E4CC), 0, 0, 0);
            }
        }
        if (!not_end(input)) continue;
        auto* out = paragraph;
        do {
            auto ch = static_cast<std::uint8_t>(*input++);
            std::uint8_t second{};
            if (ch > 0x7F && (ch < 0xA0 || ch > 0xDF)) second = static_cast<std::uint8_t>(*input++);
            if (ch < 32) continue;
            if (ch == '\\') {
                ch = static_cast<std::uint8_t>(*input++);
                if (ch == '\\') *out++ = ch;
                else if (ch == 's' || ch == 't') *out++ = ' ';
            } else {
                *out++ = ch;
                if (second) *out++ = second;
            }
        } while (printable(input) && not_end(input));
        *out = 0;
        const auto* row = paragraph;
        while (*row >= 32) {
            Font_MakeRowWidth(0, &row, line, 1000, width, nullptr);
            redwinSendMsg(list, 0x60, word(line), 0, 0, 0);
        }
    }
}

void Shell_Load_A_Credits_File(const char* name, void** buffer) {
    load_credits(name, buffer);
}

void Shell_Load_Credits() {
    std::fill_n(credits(), 4, nullptr);
    constexpr const char* filenames[]{original_data::str_0060E638, original_data::str_0060E644, original_data::str_0060E654, original_data::str_0060E664};
    for (int i = 0; i < 4; ++i) Shell_Load_A_Credits_File(filenames[i], credits() + i);
}

void Shell_Trash_Credits() {
    for (const int i : {0, 2, 1, 3}) if (credits()[i]) dk_free(credits() + i);
}

namespace {

int credits_font(char command, int current) {
    switch (command) {
    case 'N': case 'n': return shell_layout[2];
    case 'S': case 's': return shell_layout[3];
    case 'T': case 't': return shell_layout[1];
    default: return current;
    }
}

const void* credits_bitmap_font(int font) {
    return &shell_fonts[font];
}

} // namespace

int Shell_Make_One_Line(const char** input, char* output, int* width, const void** bitmap, int* font) {
    auto* cursor = *input;
    auto ch = static_cast<std::uint8_t>(*cursor++);
    *width = 0;
    if (ch == '~') {
        const char command = *cursor++;
        if (command == 'N' || command == 'n' || command == 'S' || command == 's' || command == 'T' || command == 't') {
            *font = credits_font(command, 0);
            *bitmap = credits_bitmap_font(*font);
        }
        ch = static_cast<std::uint8_t>(*cursor++);
    }
    int length = 0;
    while (ch && ch != '\n' && length < 254) {
        output[length++] = static_cast<char>(ch);
        *width += pixl_dimension(*bitmap, 0xC + ch * 2);
        ch = static_cast<std::uint8_t>(*cursor++);
    }
    output[length] = '\0';
    *input = cursor;
    return ch != 0;
}

int Shell_Make_One_Line_J(const char** input, char* output, int* width, int* font) {
    auto* cursor = *input;
    auto ch = static_cast<std::uint8_t>(*cursor++);
    *width = 0;
    if (ch == '~') {
        const char command = *cursor++;
        if (command == 'N' || command == 'n' || command == 'S' || command == 's' || command == 'T' || command == 't') {
            *font = credits_font(command, 0);
        }
        ch = static_cast<std::uint8_t>(*cursor++);
    }
    int length = 0;
    while (ch && ch != '\n' && length < 254) {
        char glyph[]{static_cast<char>(ch), '\0', '\0'};
        output[length++] = glyph[0];
        if (ch > 0x7F && (ch < 0xA0 || ch > 0xDF)) {
            glyph[1] = *cursor++;
            output[length++] = glyph[1];
        }
        *width += Font_Width(glyph, *font);
        ch = static_cast<std::uint8_t>(*cursor++);
    }
    output[length] = '\0';
    *input = cursor;
    return ch != 0;
}

int Shell_Display_Credits(const GRAPH_CLIP_RECT* clip, int y) {
    const bool bitmap_text = single_byte_text() != 0;
    int font = shell_layout[1];
    const void* bitmap = bitmap_text ? credits_bitmap_font(font) : nullptr;
    char line[256]{};
    const auto draw = [&](const char* source, int baseline, int center) {
        if (!source) return baseline;
        int more;
        do {
            int width{};
            more = bitmap_text ? Shell_Make_One_Line(&source, line, &width, &bitmap, &font)
                               : Shell_Make_One_Line_J(&source, line, &width, &font);
            redwinFontDrawClip(font, center - width / 2, baseline, line, clip);
            baseline += bitmap_text ? pixl_dimension(bitmap, 0xA) : Font_Height(font);
        } while (more);
        return baseline;
    };
    const int center = clip->x + clip->width / 2;
    if (shell_credits_mode) return draw(static_cast<const char*>(credits()[3]), y, center) - y;
    if (!credits()[0]) return -1;
    const char* columns[]{static_cast<const char*>(credits()[1]), static_cast<const char*>(credits()[2])};
    const int centers[]{shell_layout[99], shell_layout[98]};
    int baselines[]{y, y};
    while (columns[0] || columns[1]) {
        for (unsigned i = 0; i < 2; ++i) {
            if (!columns[i]) continue;
            int width{};
            const int more = bitmap_text ? Shell_Make_One_Line(&columns[i], line, &width, &bitmap, &font)
                                         : Shell_Make_One_Line_J(&columns[i], line, &width, &font);
            redwinFontDrawClip(font, centers[i] - width / 2, baselines[i], line, clip);
            baselines[i] += bitmap_text ? pixl_dimension(bitmap, 0xA) : Font_Height(font);
            if (!more) columns[i] = nullptr;
        }
    }
    return draw(static_cast<const char*>(credits()[0]), (std::max)(baselines[0], baselines[1]), center) - y;
}

std::intptr_t Shell_Proc_Credits(REDWIN_WINDOW* window, unsigned message, RedwinWord a, RedwinWord b, RedwinWord c, RedwinWord d) {
    auto& clip = credits_clip;
    auto& y = credits_scroll_y;
    auto& speed = credits_scroll_speed;
    auto& delay = credits_scroll_delay;
    auto& height = credits_height;
    auto* sound = &shell_themes[2];
    switch (message & 0xFFFFU) {
    case 1: {
        const auto* title = lookup_shell_string(original_data::str_0060E674);
        credits_title = redwinInit(0x54455854U, window, 0x20, 320, 0, 0, 30, word(title), 13, 0, 0);
        const auto* back = lookup_shell_string(original_data::str_0060E680);
        auto* button = redwinInit(0x4254544EU, window, 0, shell_layout[90], shell_layout[91], 160, 30, 3, 0, 0, 0);
        credits_controls[0] = button
            ? redwinInit(0x54455854U, button, 0xA3, 0, 0, 160, 30, word(back), 10, 11, 12)
            : nullptr;
        speed = 1;
        const auto arrow = [&](unsigned index, std::size_t position, RedwinWord action, REDWIN_WINDOW*& result) {
            const auto* picture = chunkFind(shell_chunks()[index], 0x5049584CU);
            if (!picture) return;
            const int x = shell_layout[position], top = shell_layout[position + 1];
            auto* control = redwinInit(0x4254544EU, window, 0, x, top, shell_layout[96], shell_layout[97], action, 0, 0, 0);
            result = control;
            redwinSendMsg(control, 0x11, word(picture), 0xFFFFFFFFU, 0xFFFFFFFFU, 0);
            redwinSendMsg(control, 0x12, x, top, pixl_dimension(picture, 0xC), pixl_dimension(picture, 0xE));
        };
        arrow(6, 94, 104, credits_controls[1]);
        arrow(7, 92, 105, credits_controls[2]);
        Sound_Effect(sound, -1);
        clip = {100, 110, 470, 230};
        y = 110;
        delay = 75;
        return 0;
    }
    case 2:
        Sound_StopEffect(sound);
        break;
    case 3:
        if (delay > 0) --delay;
        else {
            y -= speed;
            if (height > -1) {
                if (y < -height) y = 350;
                else if (y > 350) y = 1 - height;
            }
        }
        for (auto* control : credits_controls) {
            redwinProcBTTN(control, message, a, b, c, d);
        }
        return 0;
    case 0x10:
        shellProcDIAL(window, message, a, b, c, d);
        height = Shell_Display_Credits(&clip, y);
        return 0;
    case 0x30:
        if (a == 104) {
            if (delay > 0) delay = 0;
            else if (speed < shell_layout[100]) ++speed;
            return 0;
        }
        if (a == 105) {
            if (speed > -shell_layout[100]) --speed;
            return 0;
        }
        break;
    }
    return shellProcDIAL(window, message, a, b, c, d);
}

void shellCubeRotate() {
    const int current = shell_progress.screen_current, previous = shell_progress.previous_screen;
    if (previous == 24) {
        shellSmackPlay(original_data::str_0060E9A8);
        return;
    }
    const char* movie{};
    if (previous == 26) movie = original_data::str_0060E9B0;
    else if (previous == 27) movie = original_data::str_0060E9B8;
    else if (previous == 7) {
        movie = current == 25 ? original_data::str_0060E9C0 : current == 29 ? original_data::str_0060E9CC :
            current == 30 ? original_data::str_0060E9D4 : original_data::str_0060E9DC;
    } else if (current == 26) movie = original_data::str_0060E9E4;
    else if (current == 27) movie = original_data::str_0060E9EC;
    else if (current == 33 && previous == 25) movie = original_data::str_0060E9F4;
    else if (current == 25 && previous == 33) movie = original_data::str_0060EA04;
    else if (current == 25 && previous == 32) movie = original_data::str_0060EA0C;
    else if (current == 32 && previous == 25) movie = original_data::str_0060EA18;
    else movie = previous < current ? original_data::str_0060EA24 : original_data::str_0060EA2C;
    shellSmackPlay(movie);
    if (!Tactics_WindowCloseRequested()) shellSmackPlay(original_data::str_0060EA34);
}

void DestroyArchive(SHELL_ARCHIVE_NODE* node) {
    if (!node) return;
    if (node->text) dk_free(&node->text);
    for (int i = 0; i < node->child_count; ++i) DestroyArchive(node->children[i]);
    void* allocation = node;
    dk_free(&allocation);
}

void shellStartup() {
    standalone_startup_stage("shellStartup");
    log(0x1000, 0x164E, original_data::str_0060EA3C, original_data::str_0060EA64);
    if (!single_byte_text()) {
        for (int i = 0; i < 18; ++i) {
            const auto* fallback = original_data::shell_font_defaults[i].data();
            const auto* value = MLString_KeyLookupPtrDef(fallback + 4, 1, fallback);
            Font_SetColour(i, static_cast<std::uint8_t>(*value));
        }
    }
    Video_Set_Brightness_Level(::dk::tactics_run_options.brightness);
    char filename[0x104]{};
    const auto* root = ::dk::tactics_save_state.data_directory;
    Utils_MakeFN(filename, root, original_data::str_0060EBEC, original_data::str_0060EBE8, original_data::str_0060EBE4, original_data::str_0060EBE0);
    Sound_ClearSfxKnowledge();
    PackMan_AddConfig(filename, original_data::str_0060EBF4);
    for (unsigned i = 0; i < std::size(shell_themes); ++i) {
        auto* effect = &shell_themes[i];
        Sound_InitEffect(effect, original_data::shell_theme_names[i].data(), 90);
        Sound_SetEffectLooping(effect, 0);
    }
    Shell_Load_Credits();
    for (unsigned i = 0; i < 14; ++i) Sound_InitEffect(&shell_effects()[i], original_data::shell_labels[i], 90);
    Utils_MakeFN(filename, root, original_data::str_0060EC38, original_data::str_0060EC34, original_data::str_0060EC2C, original_data::str_0060EC24);
    chunkStartup(filename);
    redwinStartup();
    if (redsmkStartup() == 0) standalone_startup_stage("Smacker movie class initialized");
    if (single_byte_text()) {
        constexpr const char* default_fonts[]{original_data::str_0060EC40, original_data::str_0060EC48, original_data::str_0060EC50, original_data::str_0060EC58, original_data::str_0060EC60,
            original_data::str_0060EC68, original_data::str_0060EC70, original_data::str_0060EC78, original_data::str_0060EC80, original_data::str_0060EC8C, original_data::str_0060EC98, original_data::str_0060ECA4,
            original_data::str_0060ECB0, original_data::str_0060ECBC, original_data::str_0060ECC8, original_data::str_0060ECD4, original_data::str_0060ECE0, original_data::str_0060ECEC};
        const bool use_configured_fonts = shell_layout_loaded != 0;
        for (int i = 0; i < 18; ++i) {
            redwinFontInit(i, use_configured_fonts
#ifdef DARKREIGN_RUNTIME_DATA
                && configured_fonts[i][0]
#endif
                ? configured_fonts[i] : default_fonts[i]);
        }
    }
    redwinClassInit(0x4449414CU, shellProcDIAL);
    redwinClassInit(0x504F5050U, shellProcPOPP);
    redwinClassInit(0x53544154U, shellProcSTAT);
    constexpr const char* chunks[]{original_data::str_0060ECF8, original_data::str_0060ED00, original_data::str_0060ED08, original_data::str_0060ED14,
        original_data::str_0060ED20, original_data::str_0060ED28, original_data::str_0060ED30, original_data::str_0060ED38};
    for (unsigned i = 0; i < 8; ++i) shell_chunks()[i] = chunkLoad(chunks[i], 0x2E464C54U, shell_chunks()[i]);
    archive_root() = ParseArchive();
    standalone_startup_stage("ParseArchive returned");
    if (single_byte_text()) {
        Font_Init(0x3C00);
        Utils_MakeFN(filename, root, original_data::str_0060ED54, original_data::str_0060ED50, original_data::str_0060ED44, original_data::str_0060ED40);
        if (!Font_Open(filename, 0)) log(1, 0x16E4, original_data::str_0060ED5C, original_data::str_0060ED84, filename);
    }
    Cursor_SetCursor(55);
}

void shellShutdown() {
    Video_ClearShellBackdrop();
    Sound_StopEffect(&shell_themes[1]);
    Sound_StopEffect(&shell_themes[0]);
    const auto release = [](void*& allocation) {
        if (allocation) dk_free(&allocation);
        allocation = nullptr;
    };
    for (const int i : {5, 4, 3, 2, 1, 0, 6, 7}) release(shell_chunks()[i]);
    release(dialog_image);
    for (int i = 0; i < 14; ++i) redwinFontKill(i);
    Shell_Trash_Credits();
    redsmkShutdown();
    redwinShutdown();
    chunkShutdown();
    DestroyArchive(archive_root());
    Sound_ClearEffect(&shell_themes[1]);
    Sound_ClearEffect(&shell_themes[0]);
    Sound_ClearEffect(&shell_themes[2]);
    for (auto& effect : shell_effects()) Sound_ClearEffect(&effect);
    if (single_byte_text()) Font_Shutdown();
}

void shellPlayIntro(const char* name) {
    char filename[0x104]{};
    const int length = std::snprintf(filename, sizeof(filename), "%s\\movies\\%s.smk", ::dk::tactics_save_state.data_directory, name);
    if (length < 0 || static_cast<std::size_t>(length) >= sizeof(filename)) return;
#ifdef DARKREIGN_RUNTIME_DATA
    const auto path = posix::ResolveAssetPath(filename, false);
    std::error_code error;
    if (std::filesystem::is_regular_file(path, error)) redsmkPlayIntro(path.c_str());
#else
    const auto attributes = GetFileAttributesA(filename);
    if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        redsmkPlayIntro(filename);
    }
#endif
}

void shellCDInit() {
    CD_GetCDDrives();
    if (!CD_SelectVolume(original_data::str_0060EE14)) {
        log(0x200, 0x17C3, original_data::str_0060EE1C, original_data::str_0060EE44);
    } else {
        log_file() = original_data::str_0060EE74;
        log_line() = 0x17C9;
        const auto drive = static_cast<unsigned char>(CD_CDDriveLetter());
        tlog(0x200, original_data::str_0060EE9C, drive);
    }
}

void shellRun() {
    standalone_startup_stage("shellRun");
    auto& configured = shell_configured;
    auto& previous = shell_progress.previous_screen;
    auto& launch = ::dk::g_video_state;
    auto& instant_action = ::dk::g_instant_action;
    auto& suppress_escape = shell_suppress_escape;
    auto& credits_mode = shell_credits_mode;
    auto* main_music = &shell_themes[0];
    auto* campaign_music = &shell_themes[1];
    if (!configured) {
        Shell_Configure();
        configured = 1;
    }
    shellStartup();
    shell_progress.progress_only = 0;
    if (!screen_reset()) {
        shell_progress.scenario_mode = 234;
        if (!screen_dirty()) {
            shell_progress.screen_current = shell_progress.screen_next = 1;
            screen_dirty() = 1;
        } else {
            shell_progress.screen_current = shell_progress.screen_next = 3;
        }
        previous = 3;
        screen_reset() = 1;
    }
    const auto rotate = shellCubeRotate;
    const auto dialog = [](const char* art, RedwinProc proc, RedwinWord action = 0, RedwinWord delay = 0) {
        return redwinInit(0x4449414CU, nullptr, 0, 0, 0, 640, 480,
            word(art), reinterpret_cast<RedwinWord>(proc), action, delay);
    };
    const auto movie = [](const char* source, bool suffix) {
        char name[0x104]{};
        Utils_MakeFN(name, ::dk::tactics_save_state.data_directory, original_data::str_0060D574, original_data::str_0060D570, source, suffix ? original_data::str_0060D568 : nullptr);
        redsmkPlayMovie(name, 0, 0);
    };
    while (true) {
        if (shell_progress.screen_next != 5 || !::dk::g_check_game_cd || Tactics_CDOk()) {
            previous = shell_progress.screen_current;
            shell_progress.screen_current = shell_progress.screen_next;
            shell_progress.screen_next = 0;
        }
        REDWIN_WINDOW* window{};
        switch (shell_progress.screen_current) {
        case 1:
            // This is the optional startup greeting, not the Replay Intro action.
            shellPlayIntro(shell_progress.expansion_authorized ? "rshello" : "hello");
            shell_progress.screen_next = 3;
            break;
        case 2: {
            Sound_StopEffect(main_music);
            Sound_StopEffect(campaign_music);
            shellPlayIntro(Tactics_ExpansionEditionSelected() ? "rsintro" : "intro");
            shell_progress.screen_next = 3;
            break;
        }
        case 3:
            standalone_startup_stage("Main Menu dispatch");
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
            Sound_MusicEffect(main_music, -1);
            window = dialog(original_data::str_0060EF00, shellProcMain);
            redwinPaletteRestoreTemp();
            break;
        case 5:
            Sound_StopEffect(main_music);
            redwinPaletteRestoreTemp();
            Sound_StopEffect(campaign_music);
            shell_progress.screen_next = 7;
            shell_progress.mission_won = 0;
            launch = 2;
            shellShutdown();
            return;
        case 6:
#ifdef DARKREIGN_PORTMASTER
            shell_progress.screen_next = 3;
            launch = handheld_options_video_state;
            shellShutdown();
            return;
#else
            instant_action = 0;
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
            launch = 5;
            shell_progress.screen_next = 3;
            shellShutdown();
            return;
#endif
        case 7: {
            if (shell_progress.scenario_mode != 235) {
                shell_progress.screen_next = 23;
                break;
            }
            const int completed = shell_progress.previous_mission;
            const int campaign = shell_progress.campaign_selection;
            const auto special = static_cast<std::uint16_t>(campaign_mode_word());
            if (!special && completed == 216) {
                if (shell_progress.mission_won) {
                    window = dialog(original_data::str_0060EEB8, shellProcDelay, 37, 1);
                    break;
                }
                shell_progress.previous_mission = 0;
                window = dialog(original_data::str_0060EEC0, shellProcDelay, 25, 1);
            } else if (shell_progress.mission_won && shell_progress.expansion_authorized && completed == 210 && (campaign == 221 || campaign == 222)) {
                window = dialog(campaign == 222 ? original_data::str_0060EEC8 : original_data::str_0060EED0, shellProcDelay, campaign == 222 ? 22 : 21, 1);
                break;
            } else if (completed >= 200 && completed <= 203) {
                shell_progress.previous_mission = 0;
                window = dialog(completed < 202 ? original_data::str_0060EED8 : original_data::str_0060EEE0, shellProcDelay, completed < 202 ? 29 : 30, 1);
            } else if (special) {
                if (campaign == 221 || campaign == 222) {
                    window = dialog(campaign == 221 ? original_data::str_0060EEE8 : original_data::str_0060EEF0, shellProcDelay, 20, 1);
                }
            } else {
                window = dialog(original_data::str_0060EEF8, shellProcDelay, 33, 1);
            }
            Sound_MusicEffect(campaign_music, -1);
            break;
        }
        case 8:
            Sound_StopEffect(campaign_music);
            shell_progress.mission_won = 0;
            shell_progress.screen_next = launch = 7;
            shellShutdown();
            return;
        case 10:
            instant_action = 0;
            window = dialog(original_data::str_0060EF08, shellProcSingle);
            break;
        case 11: case 12:
            shell_progress.scenario_mode = shell_progress.screen_current == 11 ? 236 : 238;
            shell_progress.mission_won = 0;
            shell_progress.screen_next = 7;
            instant_action = shell_progress.screen_current == 12;
            launch = 1;
            shellShutdown();
            return;
        case 13:
            shell_progress.screen_next = 3;
            break;
        case kOptionsScreen:
            window = dialog(original_data::str_0060EF08, shellProcOptions);
            redwinPaletteRestoreTemp();
            break;
        case 14:
            window = dialog(original_data::str_0060EF10, Shell_Proc_Credits);
            redwinPaletteRestoreTemp();
            break;
        case 15:
            window = dialog(original_data::str_0060EF18, shellProcLoad);
            break;
        case 16:
            Tactics_SelectCampaignRules(Tactics_ExpansionEditionSelected());
            instant_action = 0;
            shell_progress.scenario_mode = 237;
            window = dialog(original_data::str_0060EF24, shellProcCustom);
            break;
        case 17:
            redwinPaletteRestoreTemp();
            window = dialog(original_data::str_0060F018, shellProcExpansionMissions);
            break;
        case 18: case 24: {
            const bool expansion = shell_progress.screen_current == 18;
            Tactics_SelectCampaignRules(expansion);
            Sound_StopEffect(main_music);
            redwinPaletteRestoreTemp();
            shellPlayIntro(expansion ? original_data::str_0060F004 : original_data::str_0060EF38);
            shell_progress.scenario_mode = 235;
            shellScenarioSet(204, 219);
            std::fill_n(shell_progress.campaign_completion, 4, std::uint16_t{});
            suppress_escape = 0;
            shell_progress.mission_highlight = shell_progress.mission_unlocked = 204;
            if (expansion && ::dk::g_expansion_authorized && shell_layout[102] == 0x6376F) {
                shell_progress.campaign_completion[1] = shell_progress.campaign_completion[3] = 7;
            }
            shell_progress.previous_mission = shell_progress.previous_campaign = 0;
            window = dialog(expansion ? original_data::str_0060F00C : original_data::str_0060EF40, shellProcDelay, expansion ? 17 : 25, expansion ? 0 : 1);
            Sound_MusicEffect(campaign_music, -1);
            break;
        }
        case 19: case 20: {
            redwinPaletteRestoreTemp();
            const int campaign = shell_progress.campaign_selection;
            if (campaign == 221 || campaign == 222) {
                const bool first = shell_progress.screen_current == 19;
                const auto art = first ? (campaign == 221 ? original_data::str_0060F024 : original_data::str_0060F02C)
                    : (campaign == 221 ? original_data::str_0060F034 : original_data::str_0060F03C);
                window = dialog(art, first ? shellProcExpansionBriefing : shellProcExpansionDebrief);
            }
            break;
        }
        case 21: case 22: case 37:
            shellPlayIntro(shell_progress.screen_current == 21 ? original_data::str_0060EFEC : shell_progress.screen_current == 22 ? original_data::str_0060EFF8 : original_data::str_0060EFE4);
            shell_progress.screen_next = 14;
            credits_mode = shell_progress.screen_current != 37;
            break;
        case 23:
            Sound_MusicEffect(main_music, -1);
            window = dialog(original_data::str_0060EF2C, shellProcStats);
            break;
        case 25: case 26: case 27: case 28: case 29: case 30: {
            constexpr const char* artwork[]{original_data::str_0060EF48, original_data::str_0060EF54, original_data::str_0060EF5C, original_data::str_0060EF64, original_data::str_0060EF94, original_data::str_0060EFA0};
            constexpr RedwinProc callbacks[]{shellProcMissions, shellProcMissionOptions, shellProcArchive,
                shellProcMissionBriefing, shellProcTraining, shellProcTraining};
            rotate();
            const auto index = shell_progress.screen_current - 25;
            window = dialog(artwork[index], callbacks[index]);
            break;
        }
        case 31:
            rotate();
            window = dialog(original_data::str_0060EFAC, shellProcDelay, 5, 1);
            break;
        case 32:
            rotate();
            if (shell_progress.campaign_selection == 220) {
                movie(original_data::str_0060EF6C, true);
                window = dialog(original_data::str_0060EF74, shellProcFactionBriefing);
            } else {
                movie(original_data::str_0060EF7C, true);
                window = dialog(original_data::str_0060EF84, shellProcFactionBriefing);
            }
            break;
        case 33:
            rotate();
            window = dialog(original_data::str_0060EF8C, shellProcCampaignDebrief);
            break;
        case 34: case 35: {
            const bool first = shell_progress.screen_current == 34;
            shellSmackPlay(first ? original_data::str_0060EFB4 : original_data::str_0060EFC8);
            Sound_StopEffect(campaign_music);
            window = dialog(first ? original_data::str_0060EFC0 : original_data::str_0060EFD4, shellProcDelay, first ? 3 : 4, 1);
            break;
        }
        case 36:
            Sound_StopEffect(campaign_music);
            shellPlayIntro(original_data::str_0060EFDC);
            shell_progress.screen_next = 5;
            break;
        default:
            launch = 6;
            shell_progress.screen_next = 3;
            shellShutdown();
            return;
        }
        if (window) {
            shell_progress.screen_next = redwinDialogRun(window);
            redwinSendMsg(window, 2, 0, 0, 0, 0);
#ifdef DARKREIGN_PORTMASTER
            Input_SetTextFocus(false);
#endif
        }
        if (shell_progress.screen_next == 9) shell_progress.screen_next = previous;
    }
}

void shellReset() {
    screen_reset() = 0;
}

void shellSaveStatistics() {
    shell_progress.previous_mission = shell_progress.mission_selection;
    shell_progress.previous_campaign = shell_progress.campaign_selection;
    std::size_t index = 0;
    for (auto& statistics : shell_progress.teams) {
        const auto& team = teams()[index++];
        statistics.flag = static_cast<std::uint32_t>(team.controller);
        const int scores[]{team.side, team.resources_collected[0], team.resources_collected[1],
            std::bit_cast<int>(team.units_created), std::bit_cast<int>(team.buildings_completed),
            std::bit_cast<int>(team.unit_losses), std::bit_cast<int>(team.building_losses),
            std::bit_cast<int>(team.unit_kills), std::bit_cast<int>(team.building_kills)};
        std::ranges::copy(scores, statistics.scores);
        std::ranges::fill(statistics.team_name, '\0');
        std::ranges::copy(team.player_name, statistics.team_name);
    }
}

void shellSaveWin(int won) {
    shell_progress.mission_won = won != 0;
    if (won && shell_progress.scenario_mode == 0xEB) {
        const int mission = shell_progress.mission_selection;
        const auto shift = (static_cast<unsigned>(mission) + 0x34U) & 31U;
        switch (shell_progress.campaign_selection) {
        case 0xDB: shell_progress.campaign_completion[0] |= static_cast<std::uint16_t>(1U << shift); break;
        case 0xDC: shell_progress.campaign_completion[2] |= static_cast<std::uint16_t>(1U << shift); break;
        case 0xDE: shell_progress.campaign_completion[1] = static_cast<std::uint16_t>((std::max)(mission - 0xCB, int(shell_progress.campaign_completion[1]))); break;
        case 0xDD: shell_progress.campaign_completion[3] = static_cast<std::uint16_t>((std::max)(mission - 0xCB, int(shell_progress.campaign_completion[3]))); break;
        }
        if (mission == shell_progress.mission_unlocked && mission < 0xD8) ++shell_progress.mission_unlocked;
    }
    shell_progress.mission_highlight = (std::min)(shell_progress.mission_unlocked, 0xD7);
}

void shellNextDebriefInstant() {
    set_debrief(0xEE);
}

void shellNextDebriefMulti() {
    set_debrief(0xEC);
}

void shellNextMainMenu() {
    screen_dirty() = 1;
    screen_reset() = 0;
}

} // namespace dk
