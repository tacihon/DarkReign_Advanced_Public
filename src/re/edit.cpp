#include "edit.h"

#include "backbuf.h"
#include "dk_globals.h"
#include "font.h"
#include "graph.h"
#include "mlstring.h"

#include <cstring>

namespace dk {
namespace {



bool contains(const char* set, std::uint8_t byte) {
    while (*set) {
        if (static_cast<std::uint8_t>(*set++) == byte) return true;
    }
    return false;
}

struct CharacterSets {
    const char *digits, *space, *period, *punctuation, *hexadecimal;
    const char *lowercase, *uppercase, *word_break, *backslash, *colon;
};
CharacterSets character_sets{};

void initialize(EDIT_BUFFER& edit, char* text, std::uint16_t flags, int maximum, int cursor, int minimum) {
    edit.text = text;
    if ((flags & 0x3000) == 0x3000) flags &= 0xCFFF;
    edit.flags = flags;
    edit.maximum = maximum;
    edit.cursor = cursor;
    edit.minimum = minimum;
    edit.length = static_cast<int>(std::strlen(text));
}

void align(EDIT_ZONE& zone, int width) {
    switch (zone.alignment) {
        case 1: zone.text_x = zone.x; break;
        case 2: zone.text_x = zone.x - width + zone.width; break;
        case 4: zone.text_x = (zone.width >> 1) - (width >> 1) + zone.x; break;
    }
}

} // namespace

void EDIT_multilang() {
    constexpr struct { const char* fallback; const char* key; const char* CharacterSets::* target; } strings[] = {
        {original_data::str_005E6C24, original_data::str_005E6C30, &CharacterSets::digits},
        {original_data::str_005E6C3C, original_data::str_005E6C40, &CharacterSets::space},
        {original_data::str_005E6C4C, original_data::str_005E6C50, &CharacterSets::period},
        {original_data::str_005E6C58, original_data::str_005E6C78, &CharacterSets::punctuation},
        {original_data::str_005E6C84, original_data::str_005E6C94, &CharacterSets::hexadecimal},
        {original_data::str_005E6C9C, original_data::str_005E6CB8, &CharacterSets::lowercase},
        {original_data::str_005E6CC4, original_data::str_005E6CE0, &CharacterSets::uppercase},
        {original_data::str_005E6CEC, original_data::str_005E6CF4, &CharacterSets::word_break},
        {original_data::str_005E6D00, original_data::str_005E6D04, &CharacterSets::backslash},
        {original_data::str_005E6D10, original_data::str_005E6D14, &CharacterSets::colon},
    };
    for (const auto& s : strings)
        character_sets.*s.target = MLString_KeyLookupPtrDef(s.key, 1, s.fallback);
}

void EDIT_init(EDIT_BUFFER* edit, char* text, std::uint16_t flags, int maximum, int cursor, int minimum) {
    initialize(*edit, text, flags, maximum, cursor, minimum);
}

int EDIT_key(EDIT_BUFFER* edit, int key, std::uint8_t byte, unsigned modifiers) {
    const bool control = (modifiers & 4U) != 0;
    switch (key) {
        case 1: return 2;
        case 0x1C: case 0x9C: return 1;
        case 0xE:
            if (control) {
                while (edit->cursor > edit->minimum) EDIT_key(edit, key, byte, 0);
            } else if (edit->cursor > edit->minimum) {
                auto* source = edit->text + edit->cursor;
                if (source[-1]) {
                    do { source[-1] = *source; } while (*source++);
                }
                --edit->length;
                --edit->cursor;
            }
            return 0;
        case 0x47: case 0xC7: edit->cursor = edit->minimum; return 0;
        case 0x4B: case 0xCB:
            if (edit->cursor > edit->minimum) {
                do {
                    --edit->cursor;
                    if (!control || contains(character_sets.word_break, edit->text[edit->cursor - 1])) break;
                } while (edit->cursor > edit->minimum);
            }
            return 0;
        case 0x4D: case 0xCD:
            if (edit->cursor < edit->length) {
                const int end = edit->length;
                do {
                    ++edit->cursor;
                    if (!control || contains(character_sets.word_break, edit->text[edit->cursor])) break;
                } while (edit->cursor < end);
            }
            return 0;
        case 0x4F: case 0xCF: edit->cursor = edit->length; return 0;
        case 0x53: case 0xD3:
            if (control) {
                edit->text[edit->cursor] = 0;
                edit->length = edit->cursor;
            } else if (edit->cursor < edit->length) {
                --edit->length;
                for (auto* pos = edit->text + edit->cursor; *pos; ++pos) *pos = pos[1];
            }
            return 0;
        default: break;
    }
    if (!byte) return 0;
    if (edit->length == edit->maximum) return 4;
    bool accepted = false;
    if (edit->flags & 1) {
        if (contains(character_sets.lowercase, byte)) accepted = true;
        if (contains(character_sets.uppercase, byte)) accepted = true;
    }
    const char* const sets[] = {
        character_sets.digits, character_sets.space, character_sets.period, character_sets.punctuation,
        character_sets.hexadecimal, character_sets.backslash, character_sets.colon,
    };
    for (unsigned i = 0; i < 7; ++i) {
        if ((edit->flags & (2U << i)) && contains(sets[i], byte)) accepted = true;
    }
    if (!accepted) return 8;
    if ((edit->flags & 0x1000) && contains(character_sets.lowercase, byte)) byte = static_cast<std::uint8_t>(byte - 0x20);
    if ((edit->flags & 0x2000) && contains(character_sets.uppercase, byte)) byte = static_cast<std::uint8_t>(byte + 0x20);
    int i = edit->length;
    for (; i >= edit->cursor; --i) edit->text[i + 1] = edit->text[i];
    edit->text[i + 1] = static_cast<char>(byte);
    ++edit->length;
    ++edit->cursor;
    return 0;
}

int EDIT_in(const char* set, std::uint8_t byte) {
    return contains(set, byte) ? 1 : 0;
}

void EDIT_ZONE_init(EDIT_ZONE* zone, int x, int y, int width, std::uint8_t alignment, char* text,
                              std::uint16_t flags, int cursor, int minimum, int maximum, int font) {
    initialize(zone->edit, text, flags, maximum + 1, cursor, minimum);
    zone->x = x;
    zone->y = y;
    zone->width = width;
    zone->alignment = alignment;
    zone->font = font;
    align(*zone, Font_Width(text, font));
}

int EDIT_ZONE_key(EDIT_ZONE* zone, int key, std::uint8_t byte, unsigned modifiers) {
    const int result = EDIT_key(&zone->edit, key, byte, modifiers);
    if (result == 1 || result == 2 || result == 4 || result == 8) return result;
    if (result != 0) return 0;
    const int width = Font_Width(zone->edit.text, zone->font);
    if (width > zone->width) {
        EDIT_key(&zone->edit, 0xE, 0, 0);
        return 4;
    }
    align(*zone, width);
    return 0;
}

void EDIT_ZONE_draw(EDIT_ZONE* zone) {
    Font_XPrint(zone->text_x, zone->y, zone->edit.text, 0, zone->font, ::dk::palette_remaps,
                nullptr, nullptr);
    auto* cursor = zone->edit.text + zone->edit.cursor;
    const char saved = *cursor;
    *cursor = 0;
    const int x = zone->text_x + Font_Width(zone->edit.text, zone->font) - 1;
    *cursor = saved;
    const int y = zone->y;
    const int color = original_data::text_edit_color;
    const int height = Font_Height(zone->font);
    auto* dirty = map_dirty_grid;
    auto* back = Backbuf_GetBackbuffer();
    Graph_BmpLine(back, nullptr, dirty, x, y, x, y + height - 2, color);
}

#ifdef DARKREIGN_RUNTIME_DATA
bool EDIT_DefaultSaveName(char (&name)[8], bool (*exists)(const char*)) {
    if (name[0]) return true;
    for (int number = 1; number <= 99; ++number) {
        const char candidate[] = {'S', 'A', 'V', 'E', '_', static_cast<char>('0' + number / 10),
                                  static_cast<char>('0' + number % 10), '\0'};
        if (!exists(candidate)) {
            std::memcpy(name, candidate, sizeof name);
            return true;
        }
    }
    return false;
}
#endif

} // namespace dk
