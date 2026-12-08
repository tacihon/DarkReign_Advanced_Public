#include "adv_help.h"

#include "adv_settings.h"
#include "backbuf.h"
#include "dk_globals.h"
#include "font.h"
#include "graph.h"
#include "video.h"

#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace dk::adv {
namespace {

struct HelpLine {
    const char* key;  // nullptr: a heading
    const char* text;
};

struct OrderTip {
    int zone;
    const char* text; // first line is the title; '\n' separates lines
};

#include "adv_help_text.inc"

struct Language {
    const char* code;
    std::span<const HelpLine> help;
    std::span<const OrderTip> tips;
};

constexpr Language kLanguages[]{
    {"en", kHelp_en, kTips_en}, {"de", kHelp_de, kTips_de}, {"fr", kHelp_fr, kTips_fr},
    {"es", kHelp_es, kTips_es}, {"it", kHelp_it, kTips_it}, {"pt", kHelp_pt, kTips_pt},
    {"ko", kHelp_ko, kTips_ko},
};

bool open = false;
std::string language;

const Language& current() {
    if (language.empty()) language = GetString("Game", "Language", "en");
    for (const auto& entry : kLanguages)
        if (language == entry.code) return entry;
    return kLanguages[0];
}

const std::uint8_t* colors(int offset) { return ::dk::palette_remaps + offset; }

// Splits `text` into pieces no wider than `width` pixels, at spaces.
std::vector<std::string> wrap(const char* text, int width) {
    std::vector<std::string> lines;
    std::string line, word;
    const auto fits = [width](const std::string& candidate) { return Font_Width(candidate.c_str(), 1) <= width; };
    const auto push_word = [&] {
        if (word.empty()) return;
        const std::string candidate = line.empty() ? word : line + ' ' + word;
        if (!line.empty() && !fits(candidate)) {
            lines.push_back(line);
            line = word;
        } else line = candidate;
        word.clear();
    };
    for (const char* p = text;; ++p) {
        if (*p == ' ' || *p == '\n' || *p == '\0') {
            const bool leading_space = *p == ' ' && word.empty() && line.empty();
            if (leading_space) line += ' ';
            push_word();
            if (*p == '\n') {
                lines.push_back(line);
                line.clear();
            }
            if (*p == '\0') break;
        } else word += *p;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// Palette index -> a darker colour of the current palette (rebuilt when the palette changes).
const std::uint8_t* darken_table() {
    static std::uint8_t table[256]{};
    static std::uint32_t palette_sum = 1;
    std::uint8_t palette[768];
    Graph_PaletteGet(palette, 0, 256);
    std::uint32_t sum = 0;
    for (const auto value : palette) sum = sum * 31U + value;
    if (sum == palette_sum) return table;
    palette_sum = sum;
    for (int i = 0; i < 256; ++i) {
        const int r = palette[i * 3] * 30 / 100, g = palette[i * 3 + 1] * 30 / 100, b = palette[i * 3 + 2] * 32 / 100;
        int best = 0, best_distance = 1 << 30;
        for (int j = 0; j < 256; ++j) {
            const int dr = palette[j * 3] - r, dg = palette[j * 3 + 1] - g, db = palette[j * 3 + 2] - b;
            const int distance = dr * dr * 3 + dg * dg * 4 + db * db * 2;
            if (distance < best_distance) {
                best_distance = distance;
                best = j;
            }
        }
        table[i] = static_cast<std::uint8_t>(best);
    }
    return table;
}

// A see-through dark panel: what is behind it shows through, darkened.
void frame(int x, int y, int w, int h) {
    auto* screen = Backbuf_GetBackbuffer();
    if (!screen || !screen->pixels) return;
    const auto* dark = darken_table();
    for (int row = (y < 0 ? 0 : y); row < y + h && row < screen->height; ++row) {
        auto* line = screen->pixels + row * screen->width;
        for (int column = (x < 0 ? 0 : x); column < x + w && column < screen->width; ++column) line[column] = dark[line[column]];
    }
    Graph_BmpHollowBox(screen, nullptr, nullptr, x, y, w, h, 93);
    Graph_BmpHollowBox(screen, nullptr, nullptr, x + 2, y + 2, w - 4, h - 4, 7);
}

} // namespace

bool Help_IsOpen() { return open; }
void Help_SetOpen(bool value) { open = value; }
void Help_SetLanguage(const char* code) { language = code ? code : ""; }

void Help_Draw() {
    if (!open) return;
    const int width = Video_OffScreenXSize(), height = Video_OffScreenYSize();
    const int x0 = width / 20, y0 = height / 20, w = width - 2 * x0, h = height - 2 * y0;
    frame(x0, y0, w, h);
    const int line_height = Font_Height(1) + 3;
    const char* title = "Dark Reign Advanced Renewal 0.2   F1 / Esc";
    Font_XPrint(x0 + (w - Font_Width(title, 1)) / 2, y0 + 8, title, 0, 1, colors(0x300), nullptr, nullptr);
    const int column_width = (w - 48) / 2;
    const int key_width = column_width * 2 / 5;
    const int top = y0 + 8 + 2 * line_height, bottom = y0 + h - 10;
    int column = 0, y = top;
    const auto next_line = [&](int lines_needed) {
        if (y + lines_needed * line_height > bottom && column == 0) {
            column = 1;
            y = top;
        }
    };
    for (const auto& line : current().help) {
        if (!line.key) {
            next_line(2);
            const int hx = x0 + 16 + column * (column_width + 16);
            if (y != top) y += line_height / 2;
            Font_XPrint(hx, y, line.text, 0, 1, colors(0x300), nullptr, nullptr);
            y += line_height;
            continue;
        }
        const auto lines = wrap(line.text, column_width - key_width - 8);
        next_line(static_cast<int>(lines.size()));
        const int lx = x0 + 16 + column * (column_width + 16);
        Font_XPrint(lx, y, line.key, 0, 1, colors(0x200), nullptr, nullptr);
        for (const auto& piece : lines) {
            Font_XPrint(lx + key_width, y, piece.c_str(), 0, 1, ::dk::palette_remaps, nullptr, nullptr);
            y += line_height;
        }
    }
}

void Help_DrawOrderTip(int zone, int left, int top, int, int) {
    const OrderTip* tip = nullptr;
    for (const auto& entry : current().tips)
        if (entry.zone == zone) tip = &entry;
    if (!tip) return;
    constexpr int box_width = 300;
    const auto lines = wrap(tip->text, box_width - 16);
    const int line_height = Font_Height(1) + 2;
    const int box_height = static_cast<int>(lines.size()) * line_height + 12;
    // Keep the tip over the battle view: the panels are not redrawn every frame.
    const int view_right = Video_OffScreenXSize() - 192;
    int x = (left < view_right ? left : view_right) - box_width - 8;
    if (x < 4) x = 4;
    int y = top - 32;
    if (y + box_height > Video_OffScreenYSize() - 4) y = Video_OffScreenYSize() - 4 - box_height;
    if (y < 34) y = 34;
    frame(x, y, box_width, box_height);
    int ly = y + 6;
    bool first = true;
    for (const auto& piece : lines) {
        Font_XPrint(x + 8, ly, piece.c_str(), 0, 1, first ? colors(0x300) : ::dk::palette_remaps, nullptr, nullptr);
        first = false;
        ly += line_height;
    }
}

} // namespace dk::adv
