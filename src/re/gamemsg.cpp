#include "gamemsg.h"
#include "dk_data.h"
#include <cstdio>
#include "blip.h"
#include "debug.h"
#include "display.h"
#include "error.h"
#include "igievnt.h"
#include "mlstring.h"
#include "sound.h"
#include "str.h"
#include "timer.h"
#include "tlog.h"
#include "utils.h"

#include "dk_globals.h"
#include "tfparse.h"

#include <bit>
#include <cstdarg>

namespace dk {

namespace {

RESERVED_VOICE message_voice_storage{};
inline auto& message_voice() noexcept { return message_voice_storage; }
inline const char*& message_log_file() noexcept { return ::dk::g_trace_file; }
inline int& message_log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& message_error_file() noexcept { return ::dk::g_error_file; }
inline int& message_error_line() noexcept { return ::dk::g_error_line; }
inline int& use_expansion_messages() noexcept { return ::dk::g_active_expansion_rules; }



bool matches(const char* lhs, const char* rhs) {
    while (*lhs == *rhs) {
        if (!*lhs) return true;
        ++lhs;
        ++rhs;
    }
    return false;
}

void assert_native(bool condition, int line, const char* file, const char* expression) {
    if (!condition) ::dk::Debug_Assert(line, file, expression);
}

template<class... Args>
void log_native(int level, int line, const char* file, const char* format, Args... args) {
    message_log_file() = file;
    message_log_line() = line;
    ::dk::tlog(level, format, args...);
}

template<class... Args>
int error_native(int level, int line, const char* file, const char* format, Args... args) {
    message_error_file() = file;
    message_error_line() = line;
    ::dk::_error(level, format, args...);
}

void free_sfx(SOUND_EFFECT_NODE* node) {
    while (node) {
        void* allocation = node;
        node = node->next;
        dk_free(&allocation);
    }
}

void free_messages() {
    auto* msg = game_message_head();
    game_message_head() = nullptr;
    while (msg) {
        void* allocation = msg;
        auto* next = msg->next;
        free_sfx(msg->sounds);
        dk_free(&allocation);
        msg = next;
    }
}

GAME_MSG* allocate_message() {
    auto* msg = static_cast<GAME_MSG*>(dk_malloc(sizeof(GAME_MSG)));
    if (!msg) return nullptr;
    // Native initializes only the first byte of each string, not the padding.
    msg->name[0] = '\0';
    msg->type = 0;
    msg->sounds = nullptr;
    msg->queue_sounds = 0;
    msg->sound_type = 0;
    msg->force_string = 0;
    msg->blip = nullptr;
    msg->text[0] = '\0';
    msg->type_time = 0;
    msg->last_trigger = 0;
    msg->next = game_message_head();
    game_message_head() = msg;
    return msg;
}

SOUND_EFFECT_NODE* allocate_sfx() {
    auto* node = static_cast<SOUND_EFFECT_NODE*>(dk_malloc(sizeof(SOUND_EFFECT_NODE)));
    if (node) {
        ::dk::Sound_ClearEffect(&node->effect);
        node->next = nullptr;
    }
    return node;
}

GAME_MSG* create_message(const char* symbol) {
    assert_native(symbol != nullptr, 0x97, original_data::str_005E1BF4, original_data::str_005E1BEC);
    if (!*symbol) {
        log_native(1, 0x9B, original_data::str_005E1C18, original_data::str_005E1C3C);
        return nullptr;
    }
    auto* msg = allocate_message();
    if (!msg) {
        log_native(1, 0xA1, original_data::str_005E1C5C, original_data::str_005E1C80);
        return nullptr;
    }
    assert_native(symbol != nullptr, 0xA6, original_data::str_005E1CA0, original_data::str_005E1C98);
    ::dk::strmcpy(
        msg->name, symbol, sizeof(msg->name));
    return msg;
}

void set_is_sfx(GAME_MSG* msg, int enabled) {
    assert_native(msg != nullptr, 0xB0, original_data::str_005E1CC8, original_data::str_005E1CC4);
    msg->sound_type = enabled != 0;
}

void set_sfx_type(GAME_MSG* msg, int type) {
    assert_native(msg != nullptr, 0xB9, original_data::str_005E1CF0, original_data::str_005E1CEC);
    assert_native(type >= 0 && type < 3, 0xBA, original_data::str_005E1D34, original_data::str_005E1D14);
    msg->sound_type = type;
}

void set_queue(GAME_MSG* msg, std::uint8_t enabled) {
    assert_native(msg != nullptr, 0xC4, original_data::str_005E1D5C, original_data::str_005E1D58);
    msg->queue_sounds = enabled;
}

void set_type(GAME_MSG* msg, int type) {
    assert_native(msg != nullptr, 0xCE, original_data::str_005E1D84, original_data::str_005E1D80);
    assert_native(type >= 0, 0xCF, original_data::str_005E1DB4, original_data::str_005E1DA8);
    assert_native(type < 3, 0xD0, original_data::str_005E1DEC, original_data::str_005E1DD8);
    msg->type = type;
}

void set_type_time(GAME_MSG* msg, int time) {
    msg->type_time = time > 0 ? static_cast<std::uint32_t>(time) : 0U;
}

int get_ml_string(GAME_MSG* msg) {
    return ::dk::MLString_KeyLookup(msg->name, msg->text, sizeof(msg->text), 1);
}

int add_sound_effect(GAME_MSG* msg, const char* filename) {
    assert_native(msg != nullptr, 0xF7, original_data::str_005E1E14, original_data::str_005E1E10);
    assert_native(filename != nullptr, 0xF8, original_data::str_005E1E40, original_data::str_005E1E38);
    if (!*filename) return 0;
    auto* node = allocate_sfx();
    if (!node) return 0;
    ::dk::Sound_InitEffect(&node->effect, filename, 0x50);
    if (auto* tail = msg->sounds) {
        set_queue(msg, 1);
        while (tail->next) tail = tail->next;
        tail->next = node;
    } else {
        msg->sounds = node;
    }
    return 1;
}

int parse_command_file(TextfileParser* parser) {
    char token[0x40]{};
    while (::dk::Textfile_NextToken(parser, token, sizeof(token))) {
        if (matches(token, original_data::str_005E23C4)) break;
        if (!matches(token, original_data::str_005E23C8)) {
            log_native(1, 0x1DE, original_data::str_005E2408, original_data::str_005E242C, token, parser->filename);
            ::dk::Textfile_ErrorLocation(parser);
            return 0;
        }
        if (!::dk::Textfile_ParseString(parser, token, sizeof(token))) {
            return error_native(2, 0x1D8, original_data::str_005E23D4, original_data::str_005E23F8);
        }
        if (!GameMsg_ParseCreateMsg(parser, token)) return 0;
    }
    return 1;
}

void load_definitions(char* path, const char* root, const char* name,
                      int parse_line, const char* parse_file, const char* parse_format,
                      bool required) {
    ::dk::Utils_MakeFN(path, root, nullptr, nullptr, name, nullptr);
    auto* parser = ::dk::Textfile_Open(path, 0);
    if (parser) {
        if (!parse_command_file(parser)) error_native(2, parse_line, parse_file, parse_format, path);
        ::dk::Textfile_Close(parser);
    } else if (required) {
        error_native(0, 0x312, original_data::str_005E2520, original_data::str_005E2544, path);
    }
}

void format_message(char* buffer, const char* format, std::va_list args) {
    // Pinned PE IAT: MSVCRT!vsprintf, with no size argument.
    const auto formatter = &std::vsprintf;
    formatter(buffer, format, args);
}

} // namespace

void GameMsg_FreeSfxList(SOUND_EFFECT_NODE* node) {
    free_sfx(node);
}

void GameMsg_FreeAllMessages() {
    free_messages();
}

GAME_MSG* GameMsg_AllocateNewMsg() {
    return allocate_message();
}

SOUND_EFFECT_NODE* GameMsg_AllocateNewSfx() {
    return allocate_sfx();
}

GAME_MSG* GameMsg_CreateNew(const char* symbol) {
    return create_message(symbol);
}

void GameMsg_SetIsSfx(GAME_MSG* msg, int enabled) {
    set_is_sfx(msg, enabled);
}

void GameMsg_SetSfxType(GAME_MSG* msg, int type) {
    set_sfx_type(msg, type);
}

void GameMsg_SetQueueSounds(GAME_MSG* msg, std::uint8_t enabled) {
    set_queue(msg, enabled);
}

void GameMsg_SetType(GAME_MSG* msg, int type) {
    set_type(msg, type);
}

void GameMsg_SetForceString(GAME_MSG* msg, std::uint8_t enabled) { msg->force_string = enabled; }

void GameMsg_SetTypeTime(GAME_MSG* msg, int time) {
    set_type_time(msg, time);
}

int GameMsg_GetMLString(GAME_MSG* msg) {
    return get_ml_string(msg);
}

int GameMsg_AddSoundEffect(GAME_MSG* msg, const char* filename) {
    return add_sound_effect(msg, filename);
}

int GameMsg_ParseCreateBlip(TextfileParser* parser, GAME_MSG* msg, int form) {
    assert_native(msg != nullptr, 0x122, original_data::str_005E1E68, original_data::str_005E1E64);
    auto* blip = ::dk::Blip_AddNewType(form);
    msg->blip = blip;
    if (!blip) {
        log_native(2, 0x127, original_data::str_005E1E8C, original_data::str_005E1EB0, form, msg->name);
        return 0;
    }
    if (!::dk::Textfile_GetBlockBegin(parser)) return 0;
    char token[0x40]{};
    while (::dk::Textfile_NextToken(parser, token, sizeof(token))) {
        blip = msg->blip;
        if (blip->kind != 0) return error_native(2, 0x155, original_data::str_005E2048, original_data::str_005E206C, blip->kind, msg->name);
        if (matches(token, original_data::str_005E1EDC)) break;
        if (matches(token, original_data::str_005E1EE0)) {
            int rgb[3];
            if (!::dk::Textfile_ParseIntegers(parser, rgb, 3)) {
                return error_native(2, 0x136, original_data::str_005E1EEC, original_data::str_005E1F10);
            }
            ::dk::Blip_FormCircleColor(
                msg->blip, rgb[0], rgb[1], rgb[2]);
        } else if (matches(token, original_data::str_005E1F24)) {
            int life;
            if (!::dk::Textfile_ParseIntegers(parser, &life, 1)) {
                return error_native(2, 0x13F, original_data::str_005E1F30, original_data::str_005E1F54);
            }
            ::dk::Blip_FormCircleLife(msg->blip, life);
        } else if (matches(token, original_data::str_005E1F68)) {
            int speed;
            if (!::dk::Textfile_ParseIntegers(parser, &speed, 1)) {
                return error_native(2, 0x144, original_data::str_005E1F74, original_data::str_005E1F98);
            }
            ::dk::Blip_FormCircleSpeed(msg->blip, speed);
        } else if (matches(token, original_data::str_005E1FAC)) {
            int repeats;
            if (!::dk::Textfile_ParseIntegers(parser, &repeats, 1)) {
                return error_native(2, 0x149, original_data::str_005E1FBC, original_data::str_005E1FE0);
            }
            ::dk::Blip_FormCircleRepeats(msg->blip, repeats);
        } else {
            return error_native(2, 0x14D, original_data::str_005E1FF4, original_data::str_005E2018, token, msg->name);
        }
    }
    return 1;
}

int GameMsg_ParseCreateMsg(TextfileParser* parser, const char* symbol) {
    auto* msg = create_message(symbol);
    if (!msg) {
        log_native(1, 0x169, original_data::str_005E2088, original_data::str_005E20AC, symbol);
        return 0;
    }
    if (!::dk::Textfile_GetBlockBegin(parser)) return 0;
    char token[0x40]{}, value[0x40]{};
    while (::dk::Textfile_NextToken(parser, token, sizeof(token))) {
        if (matches(token, original_data::str_005E20D0)) break;
        if (matches(token, original_data::str_005E20D4)) {
            if (!::dk::Textfile_ParseString(parser, value, sizeof(value))) {
                return error_native(2, 0x176, original_data::str_005E20E0, original_data::str_005E2104);
            }
            if (!add_sound_effect(msg, value)) {
                log_native(2, 0x178, original_data::str_005E2114, original_data::str_005E2138, value, msg->name);
            }
        } else if (matches(token, original_data::str_005E2150)) {
            if (!::dk::Textfile_GetArgumentBegin(parser) || !::dk::Textfile_GetArgumentEnd(parser)) return 0;
            set_is_sfx(msg, 1);
        } else if (matches(token, original_data::str_005E2158)) {
            if (!::dk::Textfile_ParseString(parser, value, sizeof(value))) {
                return error_native(2, 0x184, original_data::str_005E2164, original_data::str_005E2188);
            }
            if (matches(value, original_data::str_005E2198)) {
                set_sfx_type(msg, 0);
            } else if (matches(value, original_data::str_005E21A0)) {
                set_sfx_type(msg, 1);
            } else if (matches(value, original_data::str_005E21A4)) {
                set_sfx_type(msg, 2);
            } else {
                log_native(1, 0x18F, original_data::str_005E21B0, original_data::str_005E21D4);
                ::dk::Textfile_ErrorLocation(parser);
                return 0;
            }
        } else if (matches(token, original_data::str_005E2208)) {
            if (!::dk::Textfile_GetArgumentBegin(parser) || !::dk::Textfile_GetArgumentEnd(parser)) return 0;
            set_queue(msg, 1);
        } else if (matches(token, original_data::str_005E2214)) {
            int seconds;
            if (!::dk::Textfile_ParseIntegers(parser, &seconds, 1)) {
                return error_native(2, 0x19C, original_data::str_005E2224, original_data::str_005E2248);
            }
            set_type(msg, 1);
            set_type_time(msg, std::bit_cast<int>(static_cast<std::uint32_t>(seconds) * 1000U));
        } else if (matches(token, original_data::str_005E225C)) {
            int seconds;
            if (!::dk::Textfile_ParseIntegers(parser, &seconds, 1)) {
                return error_native(2, 0x1A2, original_data::str_005E226C, original_data::str_005E2290);
            }
            set_type(msg, 2);
            set_type_time(msg, std::bit_cast<int>(static_cast<std::uint32_t>(seconds) * 1000U));
        } else if (matches(token, original_data::str_005E22A4)) {
            int force;
            if (!::dk::Textfile_ParseIntegers(parser, &force, 1)) {
                return error_native(2, 0x1A8, original_data::str_005E22B0, original_data::str_005E22D4);
            }
            get_ml_string(msg);
            msg->force_string = force != 0;
        } else if (matches(token, original_data::str_005E22E8)) {
            if (!::dk::Textfile_ParseString(parser, value, sizeof(value))) {
                return error_native(2, 0x1B0, original_data::str_005E22F4, original_data::str_005E2318);
            }
            if (!matches(value, original_data::str_005E2328)) {
                log_native(1, 0x1B7, original_data::str_005E2330, original_data::str_005E2354);
                ::dk::Textfile_ErrorLocation(parser);
                return 0;
            }
            if (!GameMsg_ParseCreateBlip(parser, msg, 0)) return 0;
        } else {
            log_native(1, 0x1BF, original_data::str_005E2378, original_data::str_005E239C, token, symbol);
            ::dk::Textfile_ErrorLocation(parser);
            return 0;
        }
    }
    return 1;
}

int GameMsg_ParseCommandFile(TextfileParser* parser) {
    return parse_command_file(parser);
}

int GameMsg_TriggerGameMsg(GAME_MSG* msg, const char* override_text, int x, int y) {
    assert_native(msg != nullptr, 0x1F6, original_data::str_005E244C, original_data::str_005E2448);
    const int type = msg->type;
    if (type == 1 || type == 2) {
        const int deadline = std::bit_cast<int>(msg->type_time + msg->last_trigger);
        if (deadline > std::bit_cast<int>(::dk::Timer_get_ms())) {
            if (type == 2) msg->last_trigger = ::dk::Timer_get_ms();
            return 0;
        }
    }
    const char* display = override_text;
    if (!display && (msg->force_string || !msg->sounds ||
                     !::dk::Sound_DigitalOn()) && msg->text[0]) {
        display = msg->text;
    }
    bool triggered = false;
    if (display) {
        triggered = true;
        ::dk::Display_GameMessage(display);
    }
    if (auto* node = msg->sounds) {
        switch (msg->sound_type) {
        case 0:
            if (msg->queue_sounds) {
                do {
                    ::dk::Sound_QueueReserved(
                        &message_voice(), &node->effect);
                    node = node->next;
                } while (node);
            } else {
                ::dk::Sound_PlayReserved(
                    &message_voice(), &node->effect);
            }
            triggered = true;
            break;
        case 1:
            ::dk::Sound_VoiceEffect(&node->effect, -1);
            triggered = true;
            break;
        case 2:
            if (x != -1 && y != -1) {
                ::dk::IGI_PlayEffectAtLocation(
                    &node->effect, x, y, -1);
                triggered = true;
            }
            break;
        }
    }
    if (triggered && msg->blip && x > 0 && y > 0) {
        ::dk::Blip_NewInstance(msg->blip, x, y);
    }
    msg->last_trigger = ::dk::Timer_get_ms();
    return triggered;
}

GAME_MSG* GameMsg_SymToData(const char* symbol) {
    assert_native(symbol != nullptr, 0x27E, original_data::str_005E2478, original_data::str_005E2470);
    for (auto* msg = game_message_head(); msg; msg = msg->next) {
        if (matches(symbol, msg->name)) return msg;
    }
    log_native(2, 0x28B, original_data::str_005E249C, original_data::str_005E24C0, symbol);
    return nullptr;
}

int GameMsg_TriggerStd(GAME_MSG* msg) {
    return msg ? GameMsg_TriggerGameMsg(msg, nullptr, -1, -1) : 0;
}

int GameMsg_TriggerVar(GAME_MSG* msg, ...) {
    if (!msg || !msg->text[0]) return 0;
    char buffer[0x800];
    std::va_list args;
    va_start(args, msg);
    format_message(buffer, msg->text, args);
    va_end(args);
    return GameMsg_TriggerGameMsg(msg, buffer, -1, -1);
}

int GameMsg_TriggerStdXY(GAME_MSG* msg, int x, int y) {
    return msg ? GameMsg_TriggerGameMsg(msg, nullptr, x, y) : 0;
}

int GameMsg_TriggerVarXY(GAME_MSG* msg, int x, int y, ...) {
    if (!msg || !msg->text[0]) return 0;
    char buffer[0x800];
    std::va_list args;
    va_start(args, y);
    format_message(buffer, msg->text, args);
    va_end(args);
    return GameMsg_TriggerGameMsg(msg, buffer, x, y);
}

int GameMsg_Update() {
    return ::dk::Sound_UpdateReserved(&message_voice());
}

void GameMsg_Close() {
    ::dk::Sound_ReleaseReserved(&message_voice());
    free_messages();
}

int GameMsg_Init() {
    return ::dk::Sound_GetReserved(&message_voice());
}

void GameMsg_LoadDefinitionFiles() {
    char path[0x104];
    load_definitions(path, tactics_save_state.messages_directory, original_data::str_005E24DC, 0x30B,
        original_data::str_005E24E8, original_data::str_005E250C, true);
    if (use_expansion_messages()) {
        load_definitions(path, tactics_save_state.messages_directory, original_data::str_005E255C, 0x31E,
            original_data::str_005E256C, original_data::str_005E2590, false);
    }
    load_definitions(path, ::dk::scenario_paths.directory, original_data::str_005E25A4,
        0x32A, original_data::str_005E25B0, original_data::str_005E25D4, false);
}

} // namespace dk
