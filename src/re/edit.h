#pragma once

#include <cstdint>

namespace dk {

struct EDIT_BUFFER {
    char* text;
    std::uint16_t flags;
    std::uint8_t reserved[2];
    int maximum, cursor, minimum, length;
};

struct EDIT_ZONE {
    int x, y, width, text_x;
    std::uint8_t alignment;
    std::uint8_t reserved[11];
    EDIT_BUFFER edit;
    int font;
};

void EDIT_multilang();
void EDIT_init(EDIT_BUFFER* edit, char* text, std::uint16_t flags, int maximum, int cursor, int minimum);
int EDIT_key(EDIT_BUFFER* edit, int key, std::uint8_t byte, unsigned modifiers);
int EDIT_in(const char* set, std::uint8_t byte);
void EDIT_ZONE_init(EDIT_ZONE* zone, int x, int y, int width, std::uint8_t alignment, char* text,
                              std::uint16_t flags, int cursor, int minimum, int maximum, int font);
int EDIT_ZONE_key(EDIT_ZONE* zone, int key, std::uint8_t byte, unsigned modifiers);
void EDIT_ZONE_draw(EDIT_ZONE* zone);

#ifdef DARKREIGN_RUNTIME_DATA
bool EDIT_DefaultSaveName(char (&name)[8], bool (*exists)(const char*));
#endif

} // namespace dk
