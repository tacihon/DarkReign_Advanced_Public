#include "font.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#endif
#include "debug.h"
#include "error.h"
#include "tlog.h"

#include "backbuf.h"
#include "graph.h"
#include "mlstring.h"
#include "utils.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "dk_platform_posix.h"
#endif
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace dk {
namespace {

inline int& latin_mode() noexcept { return ::dk::g_latin_fonts; }
auto& japanese_font() noexcept { return japanese_font_state; }
using LockCharacters = std::uint8_t[200][2];
LockCharacters lock_characters_storage[2]{};
inline auto& lock_characters() noexcept { return lock_characters_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& font_clip() noexcept {
    static auto value = std::bit_cast<GRAPH_CLIP_RECT>(original_data::font_clip_rect);
    return value;
}
#else
GRAPH_CLIP_RECT font_clip_storage = std::bit_cast<GRAPH_CLIP_RECT>(original_data::font_clip_rect);
inline auto& font_clip() noexcept { return font_clip_storage; }
#endif
TILE_BITMAP digi_font_storage{};
inline auto& digi_font() noexcept { return digi_font_storage; }
std::uint32_t print_capacity_storage{};
inline auto& print_capacity() noexcept { return print_capacity_storage; }
std::uint8_t* print_buffer_storage{};
inline auto& print_buffer() noexcept { return print_buffer_storage; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }
inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }
inline auto& font_dirty() noexcept { return ::dk::map_dirty_grid; }



template<class... Args>
void error(int level, int line, const char* file, const char* message, Args... args) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(level, message, args...);
}

void assertion(bool result, int line, const char* file, const char* condition) {
    if (!result) {
        ::dk::Debug_Assert(line, file, condition);
    }
}

void buffer_too_small(int line, const char* file, const char* message) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(1, message);
}

constexpr bool valid_slot(int index) {
    return index >= 0 && index <= 20;
}

constexpr bool double_byte(std::uint8_t lead) {
    return lead > 0x7F && (lead < 0xA0 || lead > 0xDF);
}

bool is_locked(const LockCharacters& entries, std::uint8_t lead, std::uint8_t trail) {
    for (const auto* entry = entries; (*entry)[0]; ++entry) {
        if ((*entry)[0] == lead && (*entry)[1] == trail) return true;
    }
    return false;
}

void init_locks(int index, const char* key) {
    const auto* source = reinterpret_cast<const std::uint8_t*>(MLString_KeyLookupPtrDef(key, 1, original_data::str_005DEF5C));
    auto* entry = lock_characters()[index];
    for (int i = 0; i < 199 && *source; ++i, ++entry) {
        const auto lead = *source++;
        (*entry)[0] = lead;
        (*entry)[1] = double_byte(lead) ? *source++ : 0;
    }
    (*entry)[0] = 0;
}

std::uint16_t shift_jis_double(std::uint8_t lead, std::uint8_t trail) {
    constexpr std::uint8_t leads[]{
        0x81, 0x82, 0x83, 0x84, 0x87, 0x88, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E, 0x8F, 0x90,
        0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F,
        0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xEC, 0xED, 0xEE, 0xEF,
        0xFA, 0xFB, 0xFC,
    };
    if (trail >= 0x40) {
        for (unsigned i = 0; i < sizeof(leads); ++i) {
            if (leads[i] == lead) return static_cast<std::uint16_t>(i * 0xC0 + trail + 0xB0);
        }
    }
    return '?';
}

std::uint16_t shift_jis_single(std::uint8_t byte) {
    return !byte || (byte >= 0x20 && byte <= 0x7E) || (byte >= 0xA1 && byte <= 0xDF) ? byte : '?';
}

std::uint16_t read_shift_jis(const std::uint8_t*& string) {
    const auto first = *string++;
    return double_byte(first) ? Font_MakeShiftJIS_Double(first, *string++) : shift_jis_single(first);
}

int japanese_width(std::uint16_t glyph) {
    // The native width paths index by the full decoded word; only JXPrint filters it.
    const auto address = reinterpret_cast<std::uintptr_t>(japanese_font().widths) + glyph;
    const int width = *reinterpret_cast<const std::uint8_t*>(address);
    return width + 1 + (width > 7);
}

int japanese_string_width(const char* string, int index, unsigned count) {
    if (!valid_slot(index) || !japanese_font().pixels) return 0;
    int width = 0;
    const auto* cursor = reinterpret_cast<const std::uint8_t*>(string);
    while (const auto glyph = read_shift_jis(cursor)) {
        if (!count) continue;
        --count;
        width += japanese_width(glyph);
    }
    return width;
}

int string_width(const char* string, int index, unsigned count) {
    if (!latin_mode()) return japanese_string_width(string, index, count);
    if (!valid_slot(index)) return 0;
    const auto font = read_font_slot(index);
    if (!font.pixels) return 0;
    const auto* cursor = reinterpret_cast<const std::uint8_t*>(string);
    int width = 0;
    while (*cursor && count != 0) {
        width += font.widths[*cursor++];
        --count;
    }
    return width;
}

std::uint8_t bit_mask(std::uint32_t bit) {
    return static_cast<std::uint8_t>(0x80U >> bit);
}

void translate_bits(std::uint8_t* dest, std::uint32_t dest_pitch,
                    const std::uint8_t* source, std::uint32_t source_pitch,
                    std::uint32_t height, std::uint32_t left, std::uint32_t width,
                    std::uint8_t color) {
    assertion(width != 0, 0x367, original_data::str_005DEEEC, original_data::str_005DEEE0);
    do {
        const auto* byte = source + (left >> 3);
        std::uint32_t bit = left & 7;
        auto flags = *byte++;
        auto* pixel = dest;
        auto remaining = width;
        do {
            *pixel++ = (flags & bit_mask(bit)) ? color : 0;
            bit = (bit + 1) & 7;
            if (!bit) flags = *byte++;
        } while (--remaining);
        dest += dest_pitch;
        source += source_pitch;
    } while (--height);
}

void open_japanese(const char* path) {
    if (!Font_LoadFNJ(&japanese_font(), path)) error(0, 0x2EA, original_data::str_005DEE94, original_data::str_005DEEB8, path);
}

void init_japanese() {
    print_capacity() = 0x5000;
    print_buffer() = static_cast<std::uint8_t*>(dk_malloc(0x5000));
    if (!print_buffer()) error(3, 0x46C, original_data::str_005DEFCC, original_data::str_005DEFF0);
    for (auto& font : latin_fonts) font.color = 0;
    japanese_font().pixels = nullptr;

    char path[260]{};
    const char* root = ::dk::tactics_save_state.media_directory;
    Utils_MakeFN(path, root, original_data::str_005DF010, original_data::str_005DF00C, original_data::str_005DF004, original_data::str_005DEFFC);
    open_japanese(path);
    Utils_MakeFN(path, root, original_data::str_005DF02C, original_data::str_005DF028, original_data::str_005DF01C, original_data::str_005DF014);
    Font_LoadDigi(path);
    init_locks(0, original_data::str_005DF030);
    init_locks(1, original_data::str_005DF044);
}

} // namespace

int Font_LeftLockChar(std::uint8_t lead, std::uint8_t trail) {
    return is_locked(lock_characters()[0], lead, trail);
}

int Font_RightLockChar(const std::uint8_t* string) {
    return *string && is_locked(lock_characters()[1], *string, double_byte(*string) ? string[1] : 0);
}

void Font_LoadDigi(const char* path) {
    int width = 0;
    int height = 0;
    if (!Graph_LoadPCXSize(path, &width, &height)) error(0, 0x80, original_data::str_005DEBC0, original_data::str_005DEBE4, path);
    if (!Graph_BmpCreate(&digi_font(), width, height, nullptr)) error(0, 0x86, original_data::str_005DEBF4, original_data::str_005DEC18, path);
    if (!Graph_LoadPCXBitmap(path, &digi_font())) error(0, 0x8C, original_data::str_005DEC28, original_data::str_005DEC4C, path);
}

void Font_FreeDigi() {
    Graph_BmpDispose(&digi_font());
}

void Font_PrintDigi(int x, int y, const char* string) {
    if (!*string) return;
    const auto width = static_cast<unsigned>(std::strlen(string)) * 10U;
    const auto bytes = width * digi_font().height;
    if (bytes >= print_capacity()) {
        buffer_too_small(0xAC, original_data::str_005DEC5C, original_data::str_005DEC80);
        return;
    }
    std::memset(print_buffer(), 0, bytes);
    TILE_BITMAP bitmap{};
    Graph_BmpCreate(&bitmap, width, digi_font().height, print_buffer());
    for (unsigned i = 0; *string && i + 10 <= width; i += 10) {
        const int glyph = static_cast<std::uint8_t>(*string++);
        Graph_BmpCopy(&bitmap, nullptr, nullptr, i, 0, &digi_font(), glyph * 11 - 244, 0, 10, digi_font().height);
    }
    const auto* table = ::dk::palette_remaps;
    Graph_BmpOverlayXlate(Backbuf_GetBackbuffer(), nullptr, nullptr, x, y, &bitmap, 0, 0, width, bitmap.height, table);
}

std::uint16_t Font_MakeShiftJIS_Double(std::uint8_t lead, std::uint8_t trail) {
    return shift_jis_double(lead, trail);
}

std::uint16_t Font_MakeShiftJIS_Single(std::uint8_t byte) {
    return shift_jis_single(byte);
}

std::uint16_t Font_GetShiftJIS(const std::uint8_t** string) {
    return read_shift_jis(*string);
}

void Font_MakeRowWidth(int, const std::uint8_t** source, std::uint8_t* row,
                                  int capacity, int maximum_width, int* width) {
    assertion(source != nullptr, 0x179, original_data::str_005DECB0, original_data::str_005DECA8);
    assertion(*source != nullptr, 0x17A, original_data::str_005DECDC, original_data::str_005DECD4);
    assertion(row != nullptr, 0x17B, original_data::str_005DED08, original_data::str_005DED00);
    assertion(capacity > 10, 0x17C, original_data::str_005DED40, original_data::str_005DED2C);
    assertion(maximum_width >= 16, 0x17D, original_data::str_005DED78, original_data::str_005DED64);

    const auto* scan = *source;
    const auto* copied = scan;
    int measured = 0;
    int accepted_width = 0;
    for (;;) {
        const auto* start = scan;
        const auto lead = *scan++;
        const auto trail = double_byte(lead) ? *scan++ : std::uint8_t{0};
        bool finish = false;
        bool copy = false;
        if (!lead) {
            scan = start;
            copy = finish = true;
        } else {
            const auto glyph = double_byte(lead) ? Font_MakeShiftJIS_Double(lead, trail) : shift_jis_single(lead);
            const int next = measured + japanese_width(glyph);
            if (next > maximum_width) {
                scan = start;
                copy = accepted_width == 0;
                finish = true;
            } else {
                measured = next;
                copy = !is_locked(lock_characters()[0], lead, trail) &&
                       !(*scan && is_locked(lock_characters()[1], *scan, double_byte(*scan) ? scan[1] : 0));
            }
        }
        if (copy) {
            accepted_width = measured;
            while (copied != scan && capacity > 2) {
                *row++ = *copied++;
                --capacity;
            }
        }
        if (finish) break;
    }
    row[0] = row[1] = 0;
    *source = copied;
    if (width) *width = accepted_width;
}

void Font_SpaceFNJ(JAPANESE_FONT* font, std::uint16_t glyph) {
    int left = static_cast<int>(font->width - 1);
    int right = 0;
    bool nonempty = false;
    if (font->height) {
        auto* row = font->pixels + glyph * font->pitch * font->height;
        for (std::uint32_t y = 0; y < font->height; ++y, row += font->pitch) {
            std::uint32_t byte = 0;
            bool row_nonempty = false;
            do {
                row_nonempty = row[byte] != 0;
            } while (!row_nonempty && ++byte < font->pitch);
            if (!row_nonempty) continue;
            nonempty = true;

            int first = 0;
            while (!(row[static_cast<unsigned>(first) >> 3] & bit_mask(static_cast<unsigned>(first) & 7))) {
                if (font->width - static_cast<unsigned>(++first) == 1) break;
            }

            auto* last_byte = row + font->pitch - 1;
            std::uint32_t last_bit = 7 - (font->width - 1) % 7;
            int last = static_cast<int>(font->width - 1);
            do {
                if (*last_byte & bit_mask(last_bit)) break;
                --last;
                if (!last_bit) {
                    last_bit = 7;
                    --last_byte;
                } else {
                    --last_bit;
                }
            } while (last);
            left = std::min(left, first);
            right = std::max(right, last);
        }
    }

    auto& glyph_left = font->left[glyph];
    auto& glyph_width = font->widths[glyph];
    if (!nonempty || right < left) {
        glyph_left = 0;
        glyph_width = 6;
        return;
    }
    glyph_left = static_cast<std::uint8_t>(left);
    glyph_width = static_cast<std::uint8_t>(right - left + 1);
    assertion(glyph_width != 0, 0x267, original_data::str_005DEDF4, original_data::str_005DEDD8);
    assertion(static_cast<unsigned>(glyph_left) + glyph_width <= font->width, 0x268, original_data::str_005DEE6C, original_data::str_005DEE18);
}

int Font_LoadFNJ(JAPANESE_FONT* font, const char* path) {
    auto* file = std::fopen(path, original_data::str_005DEE90);
    if (!file) return 0;
    struct Header {
        std::uint8_t prefix[8];
        std::uint32_t pitch, width, height, glyph_count;
    } header{};
    static_assert(sizeof(Header) == 0x18);
    if (std::fread(&header, sizeof(header), 1, file) != 1) {
        std::fclose(file);
        return 0;
    }
    // The native signature branch compares the same byte to mutually exclusive values.
    font->pitch = header.pitch;
    font->width = header.width;
    font->height = header.height;
    font->glyph_count = header.glyph_count;
    const std::uint32_t glyph_bytes = font->pitch * font->height;
    font->pixels = static_cast<std::uint8_t*>(dk_malloc(glyph_bytes * font->glyph_count));
    const auto fail = [&] {
        dk_free(reinterpret_cast<void**>(&font->pixels));
        std::fclose(file);
        return 0;
    };
    if (std::fread(font->pixels, glyph_bytes, 0xF0, file) != 0xF0) return fail();
    if (font->glyph_count == 0x22C0) {
        if (std::fseek(file, static_cast<long>(glyph_bytes << 4), 1) != 0) return fail();
        font->glyph_count = 0x22B0;
    }
    if (std::fread(font->pixels + glyph_bytes * 0xF0, glyph_bytes, 0x21C0, file) != 0x21C0) return fail();
    for (std::uint16_t glyph = 0; glyph < font->glyph_count; ++glyph) Font_SpaceFNJ(font, glyph);
    std::fclose(file);
    return 1;
}

int Font_OpenJ(const char* path) {
    open_japanese(path);
    return 1;
}

int Font_WidthChar(int, std::uint8_t lead, std::uint8_t trail) {
    return japanese_width(double_byte(lead) ? Font_MakeShiftJIS_Double(lead, trail) : shift_jis_single(lead));
}

int Font_JWidthN(const char* string, int index, int count) {
    return japanese_string_width(string, index, count);
}

int Font_JWidth(const char* string, int index) {
    return japanese_string_width(string, index, std::numeric_limits<int>::max());
}

void _Cgraph_bmptranslatebits(std::uint8_t* dest, std::uint32_t dest_pitch,
                                        const std::uint8_t* source, std::uint32_t source_pitch,
                                        std::uint32_t height, std::uint32_t left,
                                        std::uint32_t width, std::uint8_t color) {
    translate_bits(dest, dest_pitch, source, source_pitch, height, left, width, color);
}

namespace {
#include "adv_kograd.inc"

// Advanced (Korean pack, which uses the double-byte text mode): the glyphs get
// the stock font's orange vertical gradient and a one-pixel dark shadow.
void korean_glyph_style(std::uint8_t* pixels, int pitch, int width, int height) {
    if (!pixels || width < 2 || height < 2) return;
    for (int row = 0; row < height && row < 14; ++row) {
        auto* line = pixels + row * pitch;
        for (int column = 0; column < width; ++column) line[column] = kKoreanGradient[row][line[column]];
    }
    constexpr std::uint8_t shadow = 16; // near-black in the shell, in-game and multiplayer palettes
    for (int row = height - 1; row >= 1; --row) {
        auto* line = pixels + row * pitch;
        const auto* above = line - pitch;
        for (int column = width - 1; column >= 1; --column)
            if (!line[column] && above[column - 1]) line[column] = shadow;
    }
}
} // namespace

void Font_JXPrint(int x, int y, const char* string, int width_limit, int index,
                             const std::uint8_t* colors, const GRAPH_CLIP_RECT* clip, TILE_BITMAP* dest) {
    if (!clip) clip = &font_clip();
    if (!dest) dest = Backbuf_GetBackbuffer();
    const auto& font = japanese_font();
    if (!valid_slot(index) || !font.pixels || !*string || dest->height < y) return;

    const auto width = static_cast<std::uint32_t>(string_width(string, index, std::numeric_limits<int>::max()));
    const auto bytes = width * font.height;
    if (bytes >= print_capacity()) {
        buffer_too_small(0x3B9, original_data::str_005DEF10, original_data::str_005DEF34);
        return;
    }
    std::memset(print_buffer(), 0, bytes);
    TILE_BITMAP buffer{};
    Graph_BmpCreate(&buffer, width, font.height, print_buffer());
    const int stop = static_cast<int>(width_limit ? std::min(static_cast<unsigned>(width_limit), width) : width);
    auto* cursor = reinterpret_cast<const std::uint8_t*>(string);
    int position = 0;
    for (;;) {
        auto glyph = *cursor == '\t' ? static_cast<std::uint16_t>(*cursor++) : read_shift_jis(cursor);
        if (!glyph) break;
        if (glyph >= 0x22B0) glyph = '?';
        if (glyph == '\t') {
            position += 60 - position % 60;
            continue;
        }
        const auto glyph_width = font.widths[glyph];
        const int gap = glyph_width > 7;
        const int next = position + gap + glyph_width + 1;
        if (next > stop) break;
        translate_bits(buffer.pixels + position + gap, buffer.width,
                       font.pixels + glyph * font.pitch * font.height, font.pitch,
                       font.height, font.left[glyph], glyph_width, font_slot_color(index));
        position = next;
    }
    if (!latin_mode()) korean_glyph_style(buffer.pixels, static_cast<int>(width), static_cast<int>(width), static_cast<int>(font.height));
    if (colors) Graph_BmpOverlayXlate(dest, clip, font_dirty(), x, y, &buffer, 0, 0, width, font.height, colors);
}

void Font_LockCharacterInit(int index, const char* key) {
    init_locks(index, key);
}

void Font_SetColour(int index, std::uint8_t color) {
    const auto report = &::dk::Debug_Assert;
    if (index < 0) report(0x455, original_data::str_005DEF70, original_data::str_005DEF60);
    if (index >= 20) report(0x456, original_data::str_005DEFA8, original_data::str_005DEF94);
    latin_fonts[index].color = color;
}

int Font_JInit() {
    init_japanese();
    return 1;
}

void Font_ModuleInit() {
    latin_mode() = 1;
    char path[260]{};
    Utils_MakeFN(path, ::dk::tactics_save_state.media_directory, original_data::str_005DF070, original_data::str_005DF06C,
                 original_data::str_005DF064, original_data::str_005DF05C);
    if (::_access(path, 0) != -1) {
        latin_mode() = 0;
        init_japanese();
    }
}

void Font_ModuleShutdown() {
    if (latin_mode()) return;
    Graph_BmpDispose(&digi_font());
    if (japanese_font().pixels) dk_free(reinterpret_cast<void**>(&japanese_font().pixels));
    dk_free(reinterpret_cast<void**>(&print_buffer()));
}

void Font_DisableJapaneseFontPalette() {
#ifdef _WIN32
    const auto module = LoadLibraryA(original_data::str_005DF074);
    if (!module) return;
    const auto address = GetProcAddress(module, original_data::str_005DF084);
    if (address) std::bit_cast<BOOL (WINAPI*)(HWND, BOOL)>(address)(nullptr, FALSE);
    FreeLibrary(module);
#endif
}

int Font_Init(std::uint32_t bytes) {
    if (latin_mode()) {
        print_capacity() = bytes;
        print_buffer() = static_cast<std::uint8_t*>(dk_malloc(bytes));
        if (!print_buffer()) error(3, 0x4DD, original_data::str_005DF094, original_data::str_005DF0B8);
        for (auto& font : latin_fonts) font.pixels = nullptr;
    }
    return 1;
}

void Font_Shutdown() {
    if (!latin_mode()) return;
    for (int i = 0; i < 20; ++i) Font_Close(i);
    dk_free(reinterpret_cast<void**>(&print_buffer()));
}

int Font_Open(const char* path, int index) {
    if (index < 0 || index >= 20) {
        ::dk::Debug_Assert(
            0x50D, original_data::str_005DF0E8, original_data::str_005DF0C4);
    }
    if (!latin_mode()) return 1;
    auto& font = latin_fonts[index];
    if (!Graph_LoadPCXSize(path, &font.width, &font.height)) error(0, 0x517, original_data::str_005DF10C, original_data::str_005DF130, path);
    font.pixels = static_cast<std::uint8_t*>(dk_malloc(static_cast<unsigned>(font.width) * font.height));
    if (!font.pixels) error(3, 0x51C, original_data::str_005DF140, original_data::str_005DF164);
    TILE_BITMAP bitmap{};
    Graph_BmpCreate(&bitmap, font.width, font.height, font.pixels);
    Graph_LoadPCXBitmap(path, &bitmap);
    const auto separator = font.pixels[0];
    font.offsets[0] = 1;
    int index_width = 0;
    for (int col = 1, glyph = 0; col < font.width && glyph < 256; ++col) {
        if (font.pixels[col] == separator) {
            font.widths[glyph++] = static_cast<std::uint8_t>(index_width);
            if (glyph < 256) font.offsets[glyph] = static_cast<std::int16_t>(col + 1);
            index_width = 0;
        } else ++index_width;
    }
    return 1;
}

void Font_Close(int index) {
    if (!latin_mode() || !valid_slot(index)) return;
    if (latin_fonts[index].pixels) {
        dk_free(reinterpret_cast<void**>(&latin_fonts[index].pixels));
    }
}

int Font_Width(const char* string, int index) {
    return string_width(string, index, std::numeric_limits<int>::max());
}

int Font_WidthN(const char* string, int index, int count) {
    return string_width(string, index, count);
}

void Font_XPrint(int x, int y, const char* string, int width_limit, int index,
                            const std::uint8_t* colors, const GRAPH_CLIP_RECT* clip, TILE_BITMAP* dest) {
    if (!latin_mode()) {
        Font_JXPrint(x, y, string, width_limit, index, colors, clip, dest);
        return;
    }
    if (!clip) clip = &font_clip();
    if (!dest) dest = Backbuf_GetBackbuffer();
    if (!valid_slot(index) || !*string) return;
    const auto font = read_font_slot(index);
    if (!font.pixels) return;
    const int width = string_width(string, index, std::numeric_limits<int>::max());
    const auto bytes = static_cast<unsigned>(width) * font.height;
    if (static_cast<int>(bytes) >= static_cast<int>(print_capacity())) {
        buffer_too_small(0x5B8, original_data::str_005DF1B4, original_data::str_005DF1D8);
        return;
    }
    std::memset(print_buffer(), 0, bytes);
    TILE_BITMAP sheet{};
    TILE_BITMAP buffer{};
    Graph_BmpCreate(&sheet, font.width, font.height, font.pixels);
    Graph_BmpCreate(&buffer, width, font.height, print_buffer());
    const int stop = width_limit ? std::min(width_limit, width) : width;
    int position = 0;
    for (auto* glyph = reinterpret_cast<const std::uint8_t*>(string); *glyph; ++glyph) {
        const int glyph_width = font.widths[*glyph];
        if (position + glyph_width > stop) break;
        Graph_BmpCopy(&buffer, nullptr, nullptr, position, 0, &sheet, font.offsets[*glyph], 0, glyph_width, font.height - 1);
        position += glyph_width;
    }
    if (colors) Graph_BmpOverlayXlate(dest, clip, font_dirty(), x, y, &buffer, 0, 0, width, font.height, colors);
}

int Font_Height(int index) {
    if (!valid_slot(index)) return 0;
    if (latin_mode()) {
        const auto font = read_font_slot(index);
        return font.pixels ? font.height : 0;
    }
    return japanese_font().pixels ? static_cast<int>(japanese_font().height) : 0;
}

int Font_SetClip(int x, int y, int width, int height) {
    font_clip() = {x, y, width, height};
    return 1;
}

} // namespace dk
