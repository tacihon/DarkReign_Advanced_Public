#include "tfunit.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cstdlib>
#include "error.h"
#include "tlog.h"

#include "dk_numeric.h"
#include "damage.h"
#include "effects.h"
#include "expl.h"
#include "gamemsg.h"
#include "hlthexpl.h"
#include "mlstring.h"
#include "mp_teams.h"
#include "parts.h"
#include "sound.h"
#include "sprite.h"
#include "str.h"
#include "weapon.h"
#include "textfile.h"
#include "tfparse.h"
#include "unitinit.h"
#include "unitmisc.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk {

static void re_log_unit_parse_failure(const TextfileParser& parser) noexcept {
    char message[320]{};
    std::snprintf(message, sizeof(message), "Unit definition parse failed: %s:%u\n", parser.filename, parser.line);
    OutputDebugStringA(message);
}
namespace {

inline auto& parser_error_file() noexcept { return ::dk::g_parser_error_file; }
inline auto& parser_error_line() noexcept { return ::dk::g_parser_error_line; }
inline const char*& unit_parse_error_file() noexcept { return ::dk::g_error_file; }
inline int& unit_parse_error_line() noexcept { return ::dk::g_error_line; }
inline const char*& unit_parse_log_file() noexcept { return ::dk::g_trace_file; }
inline int& unit_parse_log_line() noexcept { return ::dk::g_trace_line; }
inline int& expansion_enabled() noexcept { return ::dk::g_active_expansion_rules; }

bool token_is(const char* token, const char* address, std::size_t bytes) {
    return std::memcmp(token, address, bytes) == 0;
}

template<class... Args>
void part_log(int line, const char* file, const char* format, Args... args) {
    unit_parse_log_file() = file;
    unit_parse_log_line() = line;
    ::dk::tlog(1, format, args...);
}

template<class... Args>
#ifdef DARKREIGN_RUNTIME_DATA
[[noreturn]]
#endif
void part_error(int line, const char* file, const char* format, Args... args) {
    unit_parse_error_file() = file;
    unit_parse_error_line() = line;
    ::dk::_error(2, format, args...);
}

template<class... Args>
void syntax(TextfileParser* parser, int line, const char* file, const char* format, Args... args) {
    parser_error_file() = file;
    parser_error_line() = line;
    _tferr(parser, format, args...);
}

int parse_decimal(const char* value) {
    const auto convert = &std::atoi;
    return convert(value);
}

struct ParseFailure {
    int line;
    const char* file;
    const char* format;
};

int add_word(int a, int b) {
    return std::bit_cast<int>(unsigned(a) + unsigned(b));
}

struct UnitDefinition {
    TextfileParser* parser;
    UNIT_TYPE& type;
    char values[6][64]{};
    char* arguments[6]{values[0], values[1], values[2], values[3], values[4], values[5]};

    void special() { type.special_flags |= 1U; }

    bool numbers(int* out, int count, ParseFailure fail) {
        if (Textfile_ParseIntegers(parser, out, count)) return true;
        part_error(fail.line, fail.file, fail.format);
    }
    bool number(int& value, ParseFailure fail) { return numbers(&value, 1, fail); }
    bool strings(int count, ParseFailure fail) {
        if (Textfile_ParseStrings(parser, arguments, count, 64)) return true;
        part_error(fail.line, fail.file, fail.format);
    }
    bool argument(char* out, int size, ParseFailure fail) {
        if (Textfile_ParseString(parser, out, size)) return true;
        part_error(fail.line, fail.file, fail.format);
    }
    bool empty() { return Textfile_GetArgumentBegin(parser) && Textfile_GetArgumentEnd(parser); }
    bool unknown(const char* token, ParseFailure fail) {
        part_log(fail.line, fail.file, fail.format, token);
        Textfile_ErrorLocation(parser);
        return false;
    }

    bool image(bool shadow) {
        char path[64]{};
        if (!argument(path, sizeof(path), shadow ? ParseFailure{0x146, original_data::str_005F0004, original_data::str_005F0028}
                                                : ParseFailure{0x132, original_data::str_005EFF34, original_data::str_005EFF58})) return false;
        auto& filename = shadow ? type.shadow_filename : type.menu_filename;
        auto*& sprite = shadow ? type.shadow_sprite : type.menu_sprite;
        if (*filename) {
            syntax(parser, shadow ? 0x148 : 0x134, shadow ? original_data::str_005F0038 : original_data::str_005EFF68,
                   shadow ? original_data::str_005F005C : original_data::str_005EFF8C, type.name, type.description);
        } else {
            strmcpy(filename, path, 13);
            sprite = reinterpret_cast<SPRITE*>(Textfile_SearchLoadSprite(filename));
            if (!sprite) {
                syntax(parser, shadow ? 0x14D : 0x139, shadow ? original_data::str_005F008C : original_data::str_005EFFB8,
                       shadow ? original_data::str_005F00B0 : original_data::str_005EFFDC);
            }
        }
        if (sprite->alternate_pack) special();
        return true;
    }

    bool routes() {
        if (!Textfile_GetBlockBegin(parser)) return false;
        char token[64]{};
        for (auto& route : type.transport_routes) {
            if (!Textfile_PeekNextToken(parser, token, sizeof(token))) continue;
            if (std::strcmp(token, "}") == 0) break;
            ++type.transport_count;
            if (!strings(3, {0x20A, original_data::str_005F0848, original_data::str_005F086C})) return false;
            std::memcpy(route.source, values[0], std::strlen(values[0]) + 1);
            std::memcpy(route.destination, values[1], std::strlen(values[1]) + 1);
            route.parameter = parse_decimal(values[2]);
        }
        return Textfile_GetBlockEnd(parser) != 0;
    }

    bool gated(const char* command, ParseFailure failure) {
        if (expansion_enabled()) return true;
        syntax(parser, failure.line, failure.file, failure.format, command);
        return false;
    }

    enum class Block { emp, terraform, rundown, group };
    bool block(Block kind) {
        if (!Textfile_GetBlockBegin(parser)) return false;
        struct Property {
            const char* name;
            int UNIT_TYPE::*member;
            ParseFailure failure;
            unsigned flag;
        };
        static constexpr Property emp[] = {
            {"SetAnimSection", &UNIT_TYPE::emp_animation, {0x25D, original_data::str_005F0B54, original_data::str_005F0B78}, 0},
            {"SetBlastDelay", &UNIT_TYPE::emp_power, {0x260, original_data::str_005F0B9C, original_data::str_005F0BC0}, 0},
            {"SetDisableTime", &UNIT_TYPE::emp_ticks, {0x263, original_data::str_005F0BE4, original_data::str_005F0C08}, 0},
            {"SetRefireDelay", &UNIT_TYPE::emp_cooldown, {0x266, original_data::str_005F0C2C, original_data::str_005F0C50}, 0},
            {"SetRange", &UNIT_TYPE::emp_radius, {0x269, original_data::str_005F0C70, original_data::str_005F0C94}, 0},
        };
        static constexpr Property terraform[] = {
            {"SetAnimSection", &UNIT_TYPE::terraform_anim, {0x29C, original_data::str_005F0E78, original_data::str_005F0E9C}, 0},
            {"SetRadius", &UNIT_TYPE::terraform_radius, {0x29F, original_data::str_005F0EBC, original_data::str_005F0EE0}, 0},
            {"SetTile", &UNIT_TYPE::terraform_texture, {0x2A2, original_data::str_005F0EFC, original_data::str_005F0F20}, 0},
        };
        static constexpr Property rundown[] = {
            {"SetAttack", &UNIT_TYPE::crush_strength, {0x32D, original_data::str_005F1368, original_data::str_005F138C}, 0},
            {"SetDefence", &UNIT_TYPE::crush_resistance, {0x330, original_data::str_005F13AC, original_data::str_005F13D0}, 0},
        };
        static constexpr Property group[] = {
            {"ProcessEvery", &UNIT_TYPE::group_interval, {0x35B, original_data::str_005F15DC, original_data::str_005F1600}, 0},
            {"MaskGiven", &UNIT_TYPE::influence_mask, {0x35E, original_data::str_005F1620, original_data::str_005F1644}, 0x20000U},
            {"RadiusGiven", &UNIT_TYPE::influence_range, {0x363, original_data::str_005F1664, original_data::str_005F1688}, 0},
            {"LOSMaskRequired", &UNIT_TYPE::los_mask_required, {0x366, original_data::str_005F16AC, original_data::str_005F16D0}, 0x40000U},
            {"LOSMaskRequiredAlly", &UNIT_TYPE::ally_los_mask_required, {0x36B, original_data::str_005F16F8, original_data::str_005F171C}, 0x40000U},
            {"LOSMaskLasts", &UNIT_TYPE::los_mask_duration, {0x370, original_data::str_005F1740, original_data::str_005F1764}, 0},
            {"ControlMaskRequired", &UNIT_TYPE::control_mask_required, {0x373, original_data::str_005F178C, original_data::str_005F17B0}, 0x80000U},
            {"ControlMaskRequiredAlly", &UNIT_TYPE::ally_control_mask_required, {0x378, original_data::str_005F17DC, original_data::str_005F1800}, 0x80000U},
            {"ControlMaskTakenByAlly", &UNIT_TYPE::ally_control_mask_taken, {0x37D, original_data::str_005F182C, original_data::str_005F1850}, 0x100000U},
            {"ControlMaskTakenByNeutral", &UNIT_TYPE::neutral_control_mask_taken, {0x382, original_data::str_005F1880, original_data::str_005F18A4}, 0x100000U},
            {"ControlMaskTakenByEnemy", &UNIT_TYPE::enemy_control_mask_taken, {0x387, original_data::str_005F18D0, original_data::str_005F18F4}, 0x100000U},
            {"ControlMaskLasts", &UNIT_TYPE::control_mask_duration, {0x38C, original_data::str_005F191C, original_data::str_005F1940}, 0},
            {"RetrainingTime", &UNIT_TYPE::retraining_time, {0x38F, original_data::str_005F1964, original_data::str_005F1988}, 0},
            {"UncontrolledProvokedBehaviour", &UNIT_TYPE::provoked_behavior, {0x397, original_data::str_005F19BC, original_data::str_005F19E0}, 0x200000U},
            {"UncontrolledProvokedRadius", &UNIT_TYPE::provoked_radius, {0x39B, original_data::str_005F1A10, original_data::str_005F1A34}, 0},
        };
        const auto find = [](const auto& properties, const char* name) -> const Property* {
            for (const auto& property : properties) {
                if (std::strcmp(property.name, name) == 0) return &property;
            }
            return nullptr;
        };
        char token[64]{};
        while (Textfile_NextToken(parser, token, sizeof(token)) && std::strcmp(token, "}") != 0) {
            const auto* property = kind == Block::emp ? find(emp, token) : kind == Block::terraform ? find(terraform, token)
                                 : kind == Block::rundown ? find(rundown, token) : find(group, token);
            if (property) {
                auto& value = type.*property->member;
                if (!number(value, property->failure)) return false;
                if (value || property->member == &UNIT_TYPE::provoked_behavior) type.flags |= property->flag;
            } else if (kind != Block::group && std::strcmp(token, kind == Block::rundown ? "SetSquishSound" : "SetSound") == 0) {
                const auto fail = kind == Block::emp ? ParseFailure{0x26C, original_data::str_005F0CB4, original_data::str_005F0CD8}
                                : kind == Block::terraform ? ParseFailure{0x2A5, original_data::str_005F0F40, original_data::str_005F0F64}
                                : ParseFailure{0x333, original_data::str_005F13F4, original_data::str_005F1418};
                if (!argument(values[0], 64, fail)) return false;
                Sound_InitEffect(kind == Block::emp ? &type.emp_sound : kind == Block::terraform ? &type.terraform_sound : &type.crush_sound,
                                 values[0], 80);
            } else if ((kind == Block::emp || kind == Block::terraform) && std::strcmp(token, "SetExplosion") == 0) {
                const bool emp_block = kind == Block::emp;
                if (!argument(values[0], 64, emp_block ? ParseFailure{0x270, original_data::str_005F0CF8, original_data::str_005F0D1C}
                                                         : ParseFailure{0x2A9, original_data::str_005F0F84, original_data::str_005F0FA8})) return false;
                auto*& info = emp_block ? type.emp_explosion : type.terraform_explosion;
                info = Expl_FindType(values[0]);
                if (!info) {
                    part_log(emp_block ? 0x273 : 0x2AC, emp_block ? original_data::str_005F0D2C : original_data::str_005F0FB8,
                             emp_block ? original_data::str_005F0D50 : original_data::str_005F0FDC, values[0]);
                    return false;
                }
            } else if (kind == Block::group && std::strcmp(token, "Wander") == 0) {
                int priorities[5]{};
                if (!numbers(priorities, 5, {0x39E, original_data::str_005F1A50, original_data::str_005F1A74})) return false;
                std::ranges::copy(priorities, type.wander_priorities);
            } else {
                const auto fail = kind == Block::emp ? ParseFailure{0x278, original_data::str_005F0D7C, original_data::str_005F0DA0}
                                : kind == Block::terraform ? ParseFailure{0x2B1, original_data::str_005F1008, original_data::str_005F102C}
                                : kind == Block::rundown ? ParseFailure{0x337, original_data::str_005F1428, original_data::str_005F144C}
                                : ParseFailure{0x3A6, original_data::str_005F1A88, original_data::str_005F1AAC};
                return unknown(token, fail);
            }
        }
        if (kind == Block::emp) type.emp_cooldown = add_word(type.emp_cooldown, add_word(type.emp_power, type.emp_ticks));
        return true;
    }
};

} // namespace

int Textfile_LoadUnitTypes(const char* filename, int packed) {
    auto* parser = Textfile_Open(filename, packed);
    if (!parser) return 0;
    char token[64]{};
    while (Textfile_NextToken(parser, token, sizeof(token))) {
        if (std::memcmp(token, original_data::str_005EFDA0, 15) != 0) {
            Textfile_ExpectationError(parser, original_data::str_005EFDFC, token);
        } else if (!Textfile_ParseUnitType(parser)) {
            re_log_unit_parse_failure(*parser);
            parser_error_file() = original_data::str_005EFDB0;
            parser_error_line() = 0xC2;
            ::dk::_tferr(parser, original_data::str_005EFDD4);
        }
    }
    Textfile_Close(parser);
    return 1;
}

int Textfile_ParseUnitType(TextfileParser* parser) {
    char token[64]{};
    if (!Textfile_ParseString(parser, token, sizeof(token))) return 0;
    auto* type = Units_FindType(token);
    if (type) {
        unit_parse_log_file() = original_data::str_005EFE0C;
        unit_parse_log_line() = 0x105;
        ::dk::tlog(4, original_data::str_005EFE30, token);
        MP_Teams_Remove_Equivalent_Units(type);
        Units_FreeUnitType(type);
        Units_InitType(type);
    } else {
        type = Units_NewType();
        if (!type) return 0;
    }
    UnitDefinition read{parser, *type};
    strmcpy(type->name, token, sizeof(type->name));
    if (!Textfile_GetBlockBegin(parser)) return 0;
    int starting_count{};
    int equivalent_count{};
    char equivalents[6][64]{};
    const float angle_scale = original_data::unit_angle_scale;
    while (Textfile_NextToken(parser, token, sizeof(token))) {
        if (std::strcmp(token, "}") == 0) {
            auto* shadow = type->shadow_sprite;
            if (shadow && type->part_count >= 1) {
                auto* body = type->part_types[0]->sprite;
                if (body && !Sprite_CompareGeometry(shadow, body) && Sprite_Frames(shadow) != 1) {
                    syntax(parser, 0x123, original_data::str_005EFE4C, original_data::str_005EFE70, type->name);
                }
            }
            break;
        }
        const auto is = [&](const char* name) { return std::strcmp(token, name) == 0; };
        const auto number = [&](int& value, ParseFailure fail) { return read.number(value, fail); };
        int data[5]{};
        const auto numbers = [&](int count, ParseFailure fail) { return read.numbers(data, count, fail); };
        if (is("SetDescription")) {
            char key[80]{};
            if (!read.argument(key, sizeof(key), {0x12C, original_data::str_005EFEF0, original_data::str_005EFF14})) return 0;
            MLString_KeyLookup(key, type->description, sizeof(type->description), 1);
        } else if (is("SetMenuImage") || is("SetShadowImage")) {
            if (!read.image(is("SetShadowImage"))) return 0;
        } else if (is("SetSelectSounds") || is("SetResponseSounds")) {
            const bool select = is("SetSelectSounds");
            auto& count = select ? type->select_sound_count : type->response_sound_count;
            auto& sounds = select ? type->select_sounds : type->response_sounds;
            count = Textfile_ParseStrings(parser, read.arguments, 4, 64);
            for (int i = 0; i < count; ++i) {
                Sound_InitEffect(&sounds[i], read.values[i], 80);
            }
        } else if (is("SetMsgConstruct") || is("SetMsgCharged")) {
            const bool construct = is("SetMsgConstruct");
            const auto fail = construct ? ParseFailure{0x16A, original_data::str_005F00FC, original_data::str_005F0120}
                                        : ParseFailure{0x173, original_data::str_005F0140, original_data::str_005F0164};
            char message[260]{};
            if (!read.argument(message, sizeof(message), fail)) return 0;
            (construct ? type->construct_message : type->charged_message) = GameMsg_SymToData(message);
        } else if (is("SetCommandPointLoad")) {
            if (!number(type->command_point_load, {0x179, original_data::str_005F0188, original_data::str_005F01AC})) return 0;
        } else if (is("SetSide")) {
            if (!numbers(1, {0x17D, original_data::str_005F01C8, original_data::str_005F01EC})) return 0;
            type->side = static_cast<std::uint8_t>(data[0]);
        } else if (is("SetDefaultUnit")) {
            if (!numbers(1, {0x183, original_data::str_005F0210, original_data::str_005F0234})) return 0;
            starting_count = data[0];
        } else if (is("SetEquivalentUnit")) {
            if (equivalent_count >= 6) {
                syntax(parser, 0x18D, original_data::str_005F0290, original_data::str_005F02B4);
            } else if (!read.argument(equivalents[equivalent_count++], 64, {0x18A, original_data::str_005F025C, original_data::str_005F0280})) {
                return 0;
            }
        } else if (is("SetCost")) {
            if (!numbers(2, {0x192, original_data::str_005F02DC, original_data::str_005F0300})) return 0;
            type->material_cost = static_cast<std::uint16_t>(data[0]);
            type->production_time = static_cast<std::uint16_t>(data[1]);
        } else if (is("SetStealTime")) {
            if (!numbers(1, {0x198, original_data::str_005F0324, original_data::str_005F0348})) return 0;
            type->steal_time = (std::max)(0, data[0]);
        } else if (is("UseEffects")) {
            auto& effects_name = type->effects_name;
            if (!read.argument(effects_name, sizeof(effects_name), {0x19D, original_data::str_005F0368, original_data::str_005F038C})) return 0;
            auto*& effects = type->movement_effects;
            effects = Effects_FindSymbol(effects_name);
            if (!effects) syntax(parser, 0x1A0, original_data::str_005F039C, original_data::str_005F03C0, effects_name);
        } else if (is("SetMoveMode")) {
            if (!read.argument(read.values[0], 64, {0x1A8, original_data::str_005F03E8, original_data::str_005F040C})) return 0;
            constexpr const char* modes[] = {"Fly", "Hover", "Fixed", "Ground", "Tunnel"};
            int mode = 0;
            while (mode < 5 && std::strcmp(modes[mode], read.values[0]) != 0) ++mode;
            if (mode == 5) syntax(parser, 0x1B4, original_data::str_005F0440, original_data::str_005F0464);
            else type->default_category = mode;
            type->map_level = Units_GetMapLevel(type->default_category);
        } else if (is("SetDefaultAttackMode")) {
            if (!read.argument(read.values[0], 64, {0x1BF, original_data::str_005F04C4, original_data::str_005F04E8})) return 0;
            if (std::strcmp(read.values[0], "Fire") == 0) type->default_attack_mode = 0;
            else if (std::strcmp(read.values[0], "FireNoMove") == 0) type->default_attack_mode = 1;
            else syntax(parser, 0x1C5, original_data::str_005F050C, original_data::str_005F0530);
        } else if (is("SetRequirements")) {
            if (!Textfile_ParseSetRequirements(parser, 1, &type->prerequisite_id, type->makers,
                    type->prerequisites, &type->equivalence_id, &type->tech_level)) return 0;
        } else if (is("SetStrength")) {
            if (!number(type->max_hp, {0x1D1, original_data::str_005F0580, original_data::str_005F05A4})) return 0;
        } else if (is("SetSelfHeal")) {
            if (!read.gated(original_data::str_005F05E8, {0x1D5, original_data::str_005F05C4, original_data::str_005F05F4})) continue;
            if (!type->max_hp) syntax(parser, 0x1DA, original_data::str_005F0644, original_data::str_005F0680, original_data::str_005F0674, original_data::str_005F0668);
            if (!numbers(2, {0x1DC, original_data::str_005F0698, original_data::str_005F06BC})) return 0;
            read.special();
            type->self_heal_interval = data[0];
            type->self_heal_amount = static_cast<float>(static_cast<double>(type->max_hp) / data[1]);
            type->flags |= 0x1000000U;
        } else if (is("SetPhysics")) {
            if (!numbers(2, {0x1E4, original_data::str_005F06DC, original_data::str_005F0700})) return 0;
            type->mass = static_cast<std::uint8_t>(data[0]);
            type->speed = static_cast<std::uint8_t>(data[1]);
        } else if (is("SetHitSize")) {
            if (!numbers(1, {0x1EA, original_data::str_005F0720, original_data::str_005F0744})) return 0;
            type->damage_inset = static_cast<std::uint8_t>(data[0]);
        } else if (is("SetSeeingRange")) {
            if (!numbers(1, {0x1EF, original_data::str_005F0768, original_data::str_005F078C})) return 0;
            type->sight = static_cast<std::uint8_t>(data[0]);
        } else if (is("SetVulnerability")) {
            if (!read.strings(2, {0x1F4, original_data::str_005F07B4, original_data::str_005F07D8})) return 0;
            type->defense = static_cast<std::int8_t>(Damage_StringToDefense(read.values[0]));
            type->damage_scale = parse_decimal(read.values[1]);
        } else if (is("SetCarry")) {
            if (!numbers(2, {0x1FA, original_data::str_005F07F4, original_data::str_005F0818})) return 0;
            type->hold_slots = static_cast<std::uint8_t>(data[0]);
            type->hold_mass = static_cast<std::uint8_t>(data[1]);
        } else if (is("SetBuildingSrcAndDst")) {
            if (!read.routes()) return 0;
        } else if (is("SetResourceTransport")) {
            const int count = Textfile_ParseIntegers(parser, data, 4);
            if (count != 4) {
                syntax(parser, 0x218, original_data::str_005F0894, original_data::str_005F08B8);
                return 0;
            }
            if (data[0] < 0 || data[0] >= 5) return 0;
            std::copy_n(data + 1, 3, type->resource_transport[data[0]]);
        } else if (is("SetTransportLoadAnimation") || is("SetTransportUnLoadAnimation")) {
            const bool load = is("SetTransportLoadAnimation");
            const auto fail = load ? ParseFailure{0x220, original_data::str_005F08F0, original_data::str_005F0914}
                                   : ParseFailure{0x22F, original_data::str_005F0990, original_data::str_005F09B4};
            if (!numbers(2, fail)) return 0;
            (load ? type->load_angle : type->unload_angle) =
                (ftol_low_word(static_cast<double>(data[0]) * angle_scale) & 0xFF0000) >> 16;
            (load ? type->load_animation : type->unload_animation) = data[1];
        } else if (is("SetIdleAnimation")) {
            if (!numbers(4, {0x226, original_data::str_005F093C, original_data::str_005F0960})) return 0;
            type->flags |= 0x40000000U;
            type->idle_delay_min = (std::max)(1, (std::min)(data[0], data[1]));
            type->idle_delay_max = (std::max)(1, (std::max)(data[0], data[1]));
            type->idle_animation_min = (std::min)(data[2], data[3]);
            type->idle_animation_max = (std::max)(data[2], data[3]);
        } else if (is("IsHuman") || is("IsSequentialFire") || is("NoEdit") || is("CanBlend") ||
                   is("CanBoomerang") || is("CanBoost") || is("CanBeMorphedInto") || is("NoAutoTarget")) {
            if (!read.empty()) return 0;
            if (is("IsHuman")) type->flags |= 0x400U;
            else if (is("IsSequentialFire")) {
                read.special();
                type->flags |= 0x800U;
            } else if (is("NoEdit")) type->flags |= 0x80000000U;
            else if (is("CanBlend")) type->flags |= 0x4000U;
            else if (is("CanBoomerang")) type->flags |= 0x1000U;
            else if (is("CanBoost")) type->flags |= 0x200U;
            else if (is("CanBeMorphedInto")) type->flags |= 8U;
            else type->flags |= 0x10000000U;
        } else if (is("CanPowerSpike")) {
            if (!read.gated(original_data::str_005F0A18, {0x240, original_data::str_005F09F4, original_data::str_005F0A28})) continue;
            if (!numbers(4, {0x243, original_data::str_005F0A7C, original_data::str_005F0AA0})) return 0;
            read.special();
            type->flags |= 0x20U;
            type->spike_arm_ticks = data[0];
            type->spike_duration = data[1];
            type->spike_animation = data[2];
            type->spike_cooldown = data[3];
        } else if (is("CanEMPPulse")) {
            if (!read.gated(original_data::str_005F0AE4, {0x24D, original_data::str_005F0AC0, original_data::str_005F0AF0})) continue;
            read.special();
            type->flags |= 0x40U;
            if (!read.block(UnitDefinition::Block::emp)) return 0;
        } else if (is("CanTerraform")) {
            if (!read.gated(original_data::str_005F0E00, {0x28C, original_data::str_005F0DDC, original_data::str_005F0E10})) continue;
            read.special();
            type->flags |= 0x800000U;
            if (!read.block(UnitDefinition::Block::terraform)) return 0;
        } else if (is("IsDecoyOf")) {
            if (!read.strings(2, {0x2C1, original_data::str_005F106C, original_data::str_005F1090})) return 0;
            strcpy_s(type->decoy_name, read.values[0]);
            type->decoy_mode = 1;
            type->decoy_duration = parse_decimal(read.values[1]);
        } else if (is("CanGrab")) {
            if (!read.strings(2, {0x2CF, original_data::str_005F10B4, original_data::str_005F10D8})) return 0;
            type->flags |= 1U;
            strcpy_s(type->grab_name, read.values[0]);
            type->grab_ticks = parse_decimal(read.values[1]);
        } else if (is("CanSpy") || is("CanSabotage")) {
            const bool spy = is("CanSpy");
            if (!numbers(3, spy ? ParseFailure{0x2D6, original_data::str_005F10F0, original_data::str_005F1114}
                                : ParseFailure{0x2DE, original_data::str_005F1134, original_data::str_005F1158})) return 0;
            type->flags |= spy ? 0x10U : 0x80U;
            if (spy) {
                type->spy_min_delay = data[0];
                type->spy_max_delay = data[1];
                type->spy_cooldown = data[2];
            } else {
                type->sabotage_ticks = data[0];
                type->sabotage_chance = data[1];
                type->sabotage_animation = data[2];
            }
        } else if (is("CanAlternate") || is("CanVeteran")) {
            const bool veteran = is("CanVeteran");
            const auto fail = veteran ? ParseFailure{0x2F8, original_data::str_005F11D8, original_data::str_005F11FC}
                                      : ParseFailure{0x2F1, original_data::str_005F1198, original_data::str_005F11BC};
            if (!read.strings(veteran ? 3 : 2, fail)) return 0;
            type->flags |= veteran ? 0x8000U : 0x2000U;
            auto& name = veteran ? type->veteran_name : type->alternate_name;
            strcpy_s(name, read.values[0]);
            (veteran ? type->veteran_threshold : type->alternate_delay) = parse_decimal(read.values[1]);
            if (veteran) type->veteran_delay = parse_decimal(read.values[2]);
        } else if (is("CanPhase")) {
            if (!read.strings(4, {0x300, original_data::str_005F1218, original_data::str_005F123C})) return 0;
            type->flags |= 0x20000000U;
            type->phase_min_health = parse_decimal(read.values[0]);
            type->garrison_damage_scale = static_cast<unsigned>(parse_decimal(read.values[1]));
            strcpy_s(type->phase_building_name, read.values[2]);
            type->phase_animation = parse_decimal(read.values[3]);
        } else if (is("CanMorphIntoOverlay") || is("CanMorphIntoUnit")) {
            const bool overlay = is("CanMorphIntoOverlay");
            const auto fail = overlay ? ParseFailure{0x309, original_data::str_005F1260, original_data::str_005F1284}
                                      : ParseFailure{0x30F, original_data::str_005F12A8, original_data::str_005F12CC};
            if (!read.strings(2, fail)) return 0;
            type->flags |= overlay ? 2U : 4U;
            (overlay ? type->overlay_morph_explosion : type->unit_morph_explosion) = Expl_FindType(read.values[0]);
            (overlay ? type->overlay_morph_ticks : type->unit_morph_ticks) = parse_decimal(read.values[1]);
        } else if (is("ChargeWeapon")) {
            type->flags |= 0x400000U;
            if (!number(type->weapon_charge_time, {0x31A, original_data::str_005F1300, original_data::str_005F1324})) return 0;
            type->weapon_charge_time = std::bit_cast<int>(unsigned(type->weapon_charge_time) * 100U);
        } else if (is("SetRundownInfo")) {
            if (!read.block(UnitDefinition::Block::rundown)) return 0;
        } else if (is("SetTactAI")) {
            if (!read.gated(original_data::str_005F14A8, {0x340, original_data::str_005F1484, original_data::str_005F14B4})) continue;
            read.special();
            if (!numbers(3, {0x344, original_data::str_005F1504, original_data::str_005F1528})) return 0;
            type->tactical_ai[0] = data[0];
            type->tactical_ai[1] = data[1] == -1 ? -1 : std::bit_cast<int>(2U - unsigned(data[1]));
            type->tactical_ai[2] = data[2];
        } else if (is("SetGroup")) {
            if (!read.gated(original_data::str_005F156C, {0x34C, original_data::str_005F1548, original_data::str_005F1578})) continue;
            read.special();
            if (!read.block(UnitDefinition::Block::group)) return 0;
        } else if (is("AddPart")) {
            const auto index = type->part_count;
            if (index >= 3) {
                part_log(0x3B1, original_data::str_005F1ADC, "Too many parts in unit %s", type->description);
                Textfile_ErrorLocation(parser);
                return 0;
            }
            type->part_types[index] = Textfile_ParsePartType(parser, type);
            if (!type->part_types[type->part_count]) return 0;
            ++type->part_count;
        } else {
            return read.unknown(token, {0x3BC, original_data::str_005F1B1C, original_data::str_005F1B40});
        }
    }
    const int valid = Units_IsValidType(type);
    if (valid && starting_count > 0) MP_Teams_Add_Starting_Unit_Type(type->side, type, starting_count);
    MP_Teams_Add_Equivalent_Units(type, equivalents, equivalent_count);
    return valid;
}

PART_TYPE* Textfile_ParsePartType(TextfileParser* parser, UNIT_TYPE* unit) {
    auto* part = Parts_NewPartType();
    if (!part || !Textfile_GetBlockBegin(parser)) return nullptr;
    auto& record = *part;
    const float angle_scale = original_data::unit_angle_scale;
    char token[64]{}, values[3][64]{}, filename[260]{};
    char* arguments[]{values[0], values[1], values[2]};
    while (Textfile_NextToken(parser, token, sizeof(token))) {
        if (token_is(token, original_data::str_005F1B6C, 2)) break;
        if (token_is(token, original_data::str_005F1B70, 16)) {
            float speed{};
            if (!Textfile_ParseFloats(parser, &speed, 1)) return nullptr;
            record.rotation_speed = ftol_low_word(static_cast<double>(speed) * angle_scale) & 0xFFFFFF;
        } else if (token_is(token, original_data::str_005F1B80, 17)) {
            int limit{};
            if (!Textfile_ParseIntegers(parser, &limit, 1)) {
                part_error(0x40D, original_data::str_005F1B94, original_data::str_005F1BB8);
            }
            record.rotation_limit = ftol_low_word(static_cast<double>(limit) * angle_scale) & 0xFFFFFF;
        } else if (token_is(token, original_data::str_005F1BCC, 13)) {
            if (!Textfile_ParseIntegers(parser, &record.scan_delay, 1)) {
                part_error(0x413, original_data::str_005F1BDC, original_data::str_005F1C00);
            }
        } else if (token_is(token, original_data::str_005F1C14, 9)) {
            if (!Textfile_ParseString(parser, filename, sizeof(filename))) {
                part_error(0x419, original_data::str_005F1C20, original_data::str_005F1C44);
            }
            if (record.name[0]) {
                part_log(0x41B, original_data::str_005F1C54, original_data::str_005F1C78, unit->name, unit->description);
            } else {
                strmcpy(record.name, filename, 13);
                record.sprite = reinterpret_cast<SPRITE*>(Textfile_SearchLoadSprite(record.name));
                if (!record.sprite) {
                    parser_error_file() = original_data::str_005F1CA8;
                    parser_error_line() = 0x420;
                    ::dk::_tferr(parser, original_data::str_005F1CCC);
                }
            }
            if (record.sprite->alternate_pack) unit->special_flags |= 1U;
        } else if (token_is(token, original_data::str_005F1CE4, 17)) {
            if (!Textfile_ParseIntegers(parser, &record.base_animation, 1)) {
                part_error(0x42C, original_data::str_005F1CF8, original_data::str_005F1D1C);
            }
        } else if (token_is(token, original_data::str_005F1D30, 21)) {
            if (!Textfile_ParseIntegers(parser, &record.stop_animation, 1)) {
                part_error(0x431, original_data::str_005F1D48, original_data::str_005F1D6C);
            }
        } else if (token_is(token, original_data::str_005F1D80, 24)) {
            if (!Textfile_ParseIntegers(parser, &record.firing_animation, 1)) {
                part_error(0x436, original_data::str_005F1D98, original_data::str_005F1DBC);
            }
        } else if (token_is(token, original_data::str_005F1DD0, 19)) {
            if (!Textfile_ParseStrings(parser, arguments, 3, 64)) {
                part_error(0x43D, original_data::str_005F1DE4, original_data::str_005F1E08);
            }
            auto* explosion = Expl_FindType(values[1]);
            if (!explosion) {
                part_log(0x441, original_data::str_005F1E18, original_data::str_005F1E3C, values[1]);
                return nullptr;
            }
            const int above = values[2][0] == 'A' || values[2][0] == 'a';
            if (!Healthexpl_Add(&record.health_explosions, parse_decimal(values[0]), above, explosion)) return nullptr;
        } else if (token_is(token, original_data::str_005F1E5C, 10)) {
            if (!Textfile_ParseStrings(parser, arguments, 3, 64)) {
                part_error(0x44E, original_data::str_005F1E68, original_data::str_005F1E8C);
            }
            const auto fail = [&](int line, const char* file, const char* message) {
                part_log(line, file, message);
                Textfile_ErrorLocation(parser);
            };
            if (unit->decoy_mode == 1) {
                fail(0x451, original_data::str_005F1E9C, original_data::str_005F1EC0);
                return nullptr;
            }
            auto* weapon = Weapon_FindType(values[0]);
            // The original publishes the lookup result before validating the weapon.
            if (record.weapon_count < 4) record.weapons[record.weapon_count].type = weapon;
            if (!weapon) {
                part_log(0x457, original_data::str_005F1EF4, original_data::str_005F1F18, values[0]);
                Textfile_ErrorLocation(parser);
                return nullptr;
            }
            if (weapon->kind == 4) {
                if (unit->flags & 0x10000U) {
                    fail(0x460, original_data::str_005F1F40, original_data::str_005F1F64);
                    return nullptr;
                }
                unit->flags |= 0x10000U;
                unit->special_weapon = weapon;
                if (record.weapon_count < 4) record.weapons[record.weapon_count].type = nullptr;
            } else {
                if (record.weapon_count >= 4) {
                    fail(0x46A, original_data::str_005F1F8C, original_data::str_005F1FB0);
                    return nullptr;
                }
                const int first = parse_decimal(values[1]);
                const int second = parse_decimal(values[2]);
                record.weapons[record.weapon_count++] = {weapon, first, second};
            }
        } else {
            part_log(0x477, original_data::str_005F1FCC, original_data::str_005F1FF0, token);
            Textfile_ErrorLocation(parser);
            return nullptr;
        }
    }
    return Parts_IsValidType(part) ? part : nullptr;
}

void Textfile_ReloadUnitSprites(UnitSpriteProgress progress) {
    const auto count = Units_UnitTypeCount();
    for (int index = 0; index < count; ++index) {
        const auto& type = *Units_GetTypePtr(index);
        Textfile_ReloadSprite(reinterpret_cast<TextfileSprite*>(type.menu_sprite));
        if (type.shadow_sprite) Textfile_ReloadSprite(reinterpret_cast<TextfileSprite*>(type.shadow_sprite));
        if (progress) progress(original_data::str_005F201C);
    }
    Parts_ReloadPartSprites(progress);
}

} // namespace dk
