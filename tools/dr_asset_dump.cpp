// dr_asset_dump.cpp
// Dark Reign Advanced Renewal — Way A Native C++20 Graphic Asset Extractor
//
// Extracts all graphic assets from a Dark Reign (v1.4 + Expansion) `dark/`
// directory into PNG images + structured JSON metadata + pixel-exact team
// color masks (`_team.png`), ready for HD upscaling and future OpenGL 4.5
// runtime override loading.
//
// Verified directly against src/re/:
//   - pack.cpp         (.FTG BOTG archive directory & entry layout)
//   - sprite.cpp       (SPRITE v0x210 header, caps 0/1/2, frames/rotations/hotspots)
//   - graph_blit.cpp   (RLE pixels + 0x80 team-color remap flag, shadow, light)
//   - tile.cpp         (.TIL 24x24 textures, blanks, mixed blanks, 4-plane blend masks)
//   - palstuff.cpp     (.PAL v0x102 6-bit VGA palette & radar palette)
//   - shell_chunks.cpp (.RLI/.RLD LZIII decompression & sub-chunk iteration)
//   - shell_redwin.cpp (PIXL 12-byte header + u16 width/height + 8-bit pixels)
//   - graph.cpp        (.PCX RLE decoder + 256-color palette)
//   - bmp.cpp          (.BMP 8-bit/24-bit decoder)

#include "dk_data.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------
// Utility helpers
// ---------------------------------------------------------------------------

std::size_t BoundedStrLen(const char* s, std::size_t max_len) {
    std::size_t len = 0;
    while (len < max_len && s[len] != '\0') ++len;
    return len;
}

std::string ToLower(std::string_view input) {
    std::string out(input.size(), '\0');
    for (std::size_t i = 0; i < input.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(input[i])));
    }
    return out;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string SanitizeFilename(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '\0') break;
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-' || c == '.') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty()) out = "unnamed";
    return out;
}

std::string StripExtension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos) return std::string(name);
    return std::string(name.substr(0, dot));
}

std::string JsonEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        const unsigned char uc = static_cast<unsigned char>(c);
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (uc < 0x20U) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(uc));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

std::string PathToPosixString(const fs::path& p) {
    std::string s = p.generic_string();
    return s;
}

bool ReadFileBytes(const fs::path& path, std::vector<std::uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto end_pos = in.tellg();
    if (end_pos < 0) return false;
    const auto size = static_cast<std::size_t>(end_pos);
    out.resize(size);
    in.seekg(0, std::ios::beg);
    if (size > 0 && !in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size))) {
        return false;
    }
    return true;
}

bool WriteTextFile(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

std::uint16_t ReadU16(const std::uint8_t* p) {
    std::uint16_t v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

std::uint32_t ReadU32(const std::uint8_t* p) {
    std::uint32_t v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

std::int32_t ReadI32(const std::uint8_t* p) {
    std::int32_t v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

std::uint8_t Vga6To8(std::uint8_t v6) {
    const std::uint8_t clamped = static_cast<std::uint8_t>(v6 & 0x3FU);
    return static_cast<std::uint8_t>((clamped << 2U) | (clamped >> 4U));
}

// ---------------------------------------------------------------------------
// Self-contained Lossless RGBA8 PNG writer (RFC 1950/1951 stored blocks)
// Zero external dependencies; compiles cleanly under MSVC /W4 /WX.
// ---------------------------------------------------------------------------

class PngWriter {
public:
    static bool SaveRgba(const fs::path& path, int width, int height, const std::uint8_t* rgba) {
        if (width <= 0 || height <= 0 || !rgba) return false;

        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);

        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4U;
        const std::size_t raw_size = static_cast<std::size_t>(height) * (row_bytes + 1U);
        std::vector<std::uint8_t> raw(raw_size);
        for (int y = 0; y < height; ++y) {
            const std::size_t dst_off = static_cast<std::size_t>(y) * (row_bytes + 1U);
            raw[dst_off] = 0U; // Filter type 0 (None)
            std::memcpy(raw.data() + dst_off + 1U,
                        rgba + static_cast<std::size_t>(y) * row_bytes,
                        row_bytes);
        }

        // Build zlib stream using stored (uncompressed) DEFLATE blocks.
        std::vector<std::uint8_t> zstream;
        const std::size_t block_count = (raw_size + 65534U) / 65535U;
        zstream.reserve(raw_size + block_count * 5U + 8U);
        zstream.push_back(0x78U); // CMF: deflate, 32K window
        zstream.push_back(0x01U); // FLG: no dict, check bits

        std::size_t pos = 0;
        while (true) {
            const std::size_t remaining = raw_size - pos;
            const std::uint16_t block_len = static_cast<std::uint16_t>(
                std::min<std::size_t>(remaining, 65535U));
            const std::uint8_t bfinal = (pos + block_len == raw_size) ? 1U : 0U;
            zstream.push_back(bfinal);
            const std::uint16_t nlen = static_cast<std::uint16_t>(~block_len);
            zstream.push_back(static_cast<std::uint8_t>(block_len & 0xFFU));
            zstream.push_back(static_cast<std::uint8_t>((block_len >> 8U) & 0xFFU));
            zstream.push_back(static_cast<std::uint8_t>(nlen & 0xFFU));
            zstream.push_back(static_cast<std::uint8_t>((nlen >> 8U) & 0xFFU));
            zstream.insert(zstream.end(),
                           raw.begin() + static_cast<std::ptrdiff_t>(pos),
                           raw.begin() + static_cast<std::ptrdiff_t>(pos + block_len));
            pos += block_len;
            if (bfinal != 0U) break;
        }

        const std::uint32_t adler = Adler32(raw.data(), raw.size());
        AppendBe32(zstream, adler);

        std::vector<std::uint8_t> png;
        png.reserve(zstream.size() + 128U);
        static constexpr std::uint8_t kSig[8]{137U, 80U, 78U, 71U, 13U, 10U, 26U, 10U};
        png.insert(png.end(), std::begin(kSig), std::end(kSig));

        std::vector<std::uint8_t> ihdr;
        ihdr.reserve(13);
        AppendBe32(ihdr, static_cast<std::uint32_t>(width));
        AppendBe32(ihdr, static_cast<std::uint32_t>(height));
        ihdr.push_back(8U); // bit depth
        ihdr.push_back(6U); // color type RGBA
        ihdr.push_back(0U); // compression
        ihdr.push_back(0U); // filter
        ihdr.push_back(0U); // interlace
        AppendChunk(png, "IHDR", ihdr.data(), ihdr.size());
        AppendChunk(png, "IDAT", zstream.data(), zstream.size());
        AppendChunk(png, "IEND", nullptr, 0U);

        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        return static_cast<bool>(out);
    }

private:
    static void AppendBe32(std::vector<std::uint8_t>& dst, std::uint32_t v) {
        dst.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
        dst.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
        dst.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
        dst.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    }

    static std::uint32_t Crc32(const std::uint8_t* data, std::size_t len, std::uint32_t seed = 0U) {
        static const auto table = []() {
            std::array<std::uint32_t, 256> t{};
            for (std::uint32_t n = 0; n < 256U; ++n) {
                std::uint32_t c = n;
                for (int k = 0; k < 8; ++k) {
                    c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
                }
                t[n] = c;
            }
            return t;
        }();
        std::uint32_t c = seed ^ 0xFFFFFFFFU;
        for (std::size_t i = 0; i < len; ++i) {
            c = table[(c ^ data[i]) & 0xFFU] ^ (c >> 8U);
        }
        return c ^ 0xFFFFFFFFU;
    }

    static std::uint32_t Adler32(const std::uint8_t* data, std::size_t len) {
        std::uint32_t s1 = 1U;
        std::uint32_t s2 = 0U;
        for (std::size_t i = 0; i < len; ++i) {
            s1 += data[i];
            if (s1 >= 65521U) s1 -= 65521U;
            s2 += s1;
            if (s2 >= 65521U) s2 -= 65521U;
        }
        return (s2 << 16U) | s1;
    }

    static void AppendChunk(std::vector<std::uint8_t>& png, const char tag[4],
                            const std::uint8_t* data, std::size_t len) {
        AppendBe32(png, static_cast<std::uint32_t>(len));
        const std::size_t tag_pos = png.size();
        png.insert(png.end(), tag, tag + 4);
        if (data && len > 0) {
            png.insert(png.end(), data, data + len);
        }
        const std::uint32_t crc = Crc32(png.data() + tag_pos, 4U + len);
        AppendBe32(png, crc);
    }
};

// ---------------------------------------------------------------------------
// Palette structures & .PAL (Palstuff v0x102) loader
// ---------------------------------------------------------------------------

struct Palette256 {
    std::array<std::array<std::uint8_t, 3>, 256> rgb8{};
    std::array<std::array<std::uint8_t, 3>, 256> vga6{};
    std::string source_name;
    bool valid = false;
};

Palette256 MakeGrayscalePalette() {
    Palette256 pal;
    pal.source_name = "builtin_grayscale";
    pal.valid = true;
    for (std::size_t i = 0; i < 256U; ++i) {
        const auto v = static_cast<std::uint8_t>(i);
        pal.rgb8[i] = {v, v, v};
        pal.vga6[i] = {static_cast<std::uint8_t>(v >> 2U),
                       static_cast<std::uint8_t>(v >> 2U),
                       static_cast<std::uint8_t>(v >> 2U)};
    }
    return pal;
}

bool LoadPalstuffFile(const fs::path& path, Palette256& out) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(path, bytes)) return false;
    // Header: 4-byte signature + 4-byte version (0x102) + 3*256 palette_components
    if (bytes.size() < 8U + 768U) return false;
    if (std::memcmp(bytes.data(), dk::original_data::str_005C2EF8, 4) != 0) return false;
    const std::int32_t version = ReadI32(bytes.data() + 4);
    if (version != 0x102) return false;

    const std::uint8_t* r = bytes.data() + 8;
    const std::uint8_t* g = r + 256;
    const std::uint8_t* b = g + 256;
    for (std::size_t i = 0; i < 256U; ++i) {
        out.vga6[i] = {r[i], g[i], b[i]};
        out.rgb8[i] = {Vga6To8(r[i]), Vga6To8(g[i]), Vga6To8(b[i])};
    }
    out.source_name = PathToPosixString(path.filename());
    out.valid = true;
    return true;
}

bool SavePaletteSwatchAndJson(const fs::path& png_path, const fs::path& json_path, const Palette256& pal) {
    std::vector<std::uint8_t> rgba(16U * 16U * 4U, 255U);
    for (std::size_t i = 0; i < 256U; ++i) {
        rgba[i * 4U + 0U] = pal.rgb8[i][0];
        rgba[i * 4U + 1U] = pal.rgb8[i][1];
        rgba[i * 4U + 2U] = pal.rgb8[i][2];
        rgba[i * 4U + 3U] = 255U;
    }
    const bool ok_png = PngWriter::SaveRgba(png_path, 16, 16, rgba.data());

    std::ostringstream js;
    js << "{\n";
    js << "  \"source\": \"" << JsonEscape(pal.source_name) << "\",\n";
    js << "  \"team_palette_rows\": [";
    for (std::size_t i = 0; i < 8U; ++i) {
        if (i) js << ", ";
        js << static_cast<int>(dk::original_data::team_palette_rows[i]);
    }
    js << "],\n";
    js << "  \"colors_rgb8\": [\n";
    for (std::size_t i = 0; i < 256U; ++i) {
        js << "    [" << static_cast<int>(pal.rgb8[i][0]) << ", "
           << static_cast<int>(pal.rgb8[i][1]) << ", "
           << static_cast<int>(pal.rgb8[i][2]) << "]"
           << (i + 1U < 256U ? "," : "") << "\n";
    }
    js << "  ]\n}\n";
    return ok_png && WriteTextFile(json_path, js.str());
}

// ---------------------------------------------------------------------------
// .FTG (BOTG) Packfile enumeration — matches src/re/pack.cpp
// ---------------------------------------------------------------------------

#pragma pack(push, 1)
struct DiskPackHeader {
    std::uint32_t magic;
    std::uint32_t directory;
    std::uint32_t count;
};

struct DiskPackEntry {
    char name[0x1C];
    std::int32_t offset;
    std::uint32_t size;
};
#pragma pack(pop)

static_assert(sizeof(DiskPackHeader) == 0x0C);
static_assert(sizeof(DiskPackEntry) == 0x24);

struct LoadedPack {
    std::vector<std::uint8_t> bytes;
    std::vector<DiskPackEntry> entries;
    fs::path path;
};

bool LoadPackFile(const fs::path& path, LoadedPack& out) {
    if (!ReadFileBytes(path, out.bytes)) return false;
    if (out.bytes.size() < sizeof(DiskPackHeader)) return false;

    DiskPackHeader hdr{};
    std::memcpy(&hdr, out.bytes.data(), sizeof(hdr));
    if (hdr.magic != dk::original_data::pack_magic_initial) return false;

    const std::size_t dir_off = static_cast<std::size_t>(hdr.directory);
    const std::size_t dir_bytes = static_cast<std::size_t>(hdr.count) * sizeof(DiskPackEntry);
    if (dir_off > out.bytes.size() || dir_bytes > out.bytes.size() - dir_off) return false;

    out.entries.resize(hdr.count);
    if (hdr.count > 0) {
        std::memcpy(out.entries.data(), out.bytes.data() + dir_off, dir_bytes);
    }
    out.path = path;
    return true;
}

// ---------------------------------------------------------------------------
// SPRITE v0x210 decoder — matches src/re/sprite.cpp & src/re/graph_blit.cpp
// ---------------------------------------------------------------------------

#pragma pack(push, 1)
struct DiskSpriteSection {
    std::int32_t x;
    std::int32_t y;
    std::int32_t scale;
    std::int32_t hotspot_count;
};

struct DiskSpriteImage {
    std::uint32_t pixel_offset;
    std::uint32_t hotspot_offset;
};

struct DiskSpriteHotspot {
    std::uint8_t x;
    std::uint8_t y;
    std::uint8_t kind;
};
#pragma pack(pop)

static_assert(sizeof(DiskSpriteSection) == 16);
static_assert(sizeof(DiskSpriteImage) == 8);
static_assert(sizeof(DiskSpriteHotspot) == 3);

struct SpriteExportResult {
    std::string source_pack;
    std::string entry_name;
    std::string png_rel_path;
    std::string team_png_rel_path;
    std::string json_rel_path;
    int caps = 0;
    int width = 0;
    int height = 0;
    int frames = 0;
    int rotations = 0;
    int unique_images = 0;
    bool has_team_mask = false;
};

bool DecodeAndExportSprite(const std::uint8_t* data, std::size_t size,
                           const std::string& source_pack_rel,
                           const std::string& entry_name,
                           const Palette256& pal,
                           const fs::path& out_dir,
                           const fs::path& export_root,
                           SpriteExportResult& summary) {
    if (size < 32U) return false;

    int caps = -1;
    if (std::memcmp(data, dk::original_data::str_005CECAC, 4) == 0) caps = 0;
    else if (std::memcmp(data, dk::original_data::str_005CECB4, 4) == 0) caps = 1;
    else if (std::memcmp(data, dk::original_data::str_005CECBC, 4) == 0) caps = 2;
    else return false;

    const std::int32_t version = ReadI32(data + 4);
    if (version != 0x210) return false;

    std::size_t cursor = 8;
    const auto read_i32 = [&](std::int32_t& dst) -> bool {
        if (cursor + 4U > size) return false;
        dst = ReadI32(data + cursor);
        cursor += 4U;
        return true;
    };

    std::int32_t frames = 0, rotations = 0, width = 0, height = 0, unique_images = 0, sections = 0;
    if (!read_i32(frames) || !read_i32(rotations) || !read_i32(width) ||
        !read_i32(height) || !read_i32(unique_images) || !read_i32(sections)) {
        return false;
    }
    if (frames <= 0 || rotations <= 0 || width <= 0 || height <= 0 ||
        unique_images <= 0 || sections < 0) {
        return false;
    }

    const auto read_vec = [&]<typename T>(std::vector<T>& vec, std::size_t count) -> bool {
        const std::size_t bytes = count * sizeof(T);
        if (bytes > size - cursor) return false;
        vec.resize(count);
        if (bytes > 0) std::memcpy(vec.data(), data + cursor, bytes);
        cursor += bytes;
        return true;
    };

    std::vector<std::uint32_t> image_indices;
    std::vector<DiskSpriteSection> section_data;
    std::vector<std::uint32_t> frame_geometry;
    std::vector<DiskSpriteImage> image_data;
    if (!read_vec(image_indices, static_cast<std::size_t>(frames) * static_cast<std::size_t>(rotations))) return false;
    if (!read_vec(section_data, static_cast<std::size_t>(sections))) return false;
    if (!read_vec(frame_geometry, static_cast<std::size_t>(frames))) return false;
    if (!read_vec(image_data, static_cast<std::size_t>(unique_images))) return false;

    std::int32_t pixel_bytes = 0;
    if (!read_i32(pixel_bytes) || pixel_bytes <= 0) return false;
    if (static_cast<std::size_t>(pixel_bytes) > size - cursor) return false;
    const std::uint8_t* pixels = data + cursor;
    const std::size_t pixels_size = static_cast<std::size_t>(pixel_bytes);
    cursor += pixels_size;

    std::int32_t hotspot_count = 0;
    if (!read_i32(hotspot_count) || hotspot_count < 0) return false;
    std::vector<DiskSpriteHotspot> hotspot_data;
    if (!read_vec(hotspot_data, static_cast<std::size_t>(hotspot_count))) return false;

    // Pack all unique images into a clean grid sheet (cols x rows of width x height).
    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(unique_images)))));
    const int rows = (unique_images + cols - 1) / cols;
    const int sheet_w = cols * width;
    const int sheet_h = rows * height;

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(sheet_w) * static_cast<std::size_t>(sheet_h) * 4U, 0U);
    std::vector<std::uint8_t> team_mask(rgba.size(), 0U);
    bool any_team_pixel = false;

    for (int img_idx = 0; img_idx < unique_images; ++img_idx) {
        const std::size_t src_off = image_data[static_cast<std::size_t>(img_idx)].pixel_offset;
        if (src_off >= pixels_size) continue;

        const std::uint8_t* src = pixels + src_off;
        const std::uint8_t* src_end = pixels + pixels_size;
        const int cell_x = (img_idx % cols) * width;
        const int cell_y = (img_idx / cols) * height;

        for (int y = 0; y < height; ++y) {
            int col = 0;
            while (col < width && src < src_end) {
                std::uint8_t count = *src++;
                if (caps != 2) {
                    col += count;
                    if (col >= width) break;
                    if (src >= src_end) break;
                    count = *src++;
                }

                bool remap = false;
                if (caps == 0) {
                    remap = (count & 0x80U) != 0U;
                    count = static_cast<std::uint8_t>(count & 0x7FU);
                }

                std::uint8_t light_val = 0;
                if (caps == 2) {
                    if (src >= src_end) break;
                    light_val = *src++;
                }

                if (caps == 0) {
                    for (int k = 0; k < static_cast<int>(count) && src < src_end; ++k) {
                        const std::uint8_t idx = *src++;
                        const int px = col + k;
                        if (px < width) {
                            const std::size_t dst = (static_cast<std::size_t>(cell_y + y) *
                                                     static_cast<std::size_t>(sheet_w) +
                                                     static_cast<std::size_t>(cell_x + px)) * 4U;
                            rgba[dst + 0U] = pal.rgb8[idx][0];
                            rgba[dst + 1U] = pal.rgb8[idx][1];
                            rgba[dst + 2U] = pal.rgb8[idx][2];
                            rgba[dst + 3U] = 255U;
                            if (remap) {
                                any_team_pixel = true;
                                team_mask[dst + 0U] = 255U;
                                team_mask[dst + 1U] = 255U;
                                team_mask[dst + 2U] = 255U;
                                team_mask[dst + 3U] = 255U;
                            }
                        }
                    }
                } else if (caps == 1) {
                    // Shadow run: translucent black shadow mask
                    for (int k = 0; k < static_cast<int>(count); ++k) {
                        const int px = col + k;
                        if (px < width) {
                            const std::size_t dst = (static_cast<std::size_t>(cell_y + y) *
                                                     static_cast<std::size_t>(sheet_w) +
                                                     static_cast<std::size_t>(cell_x + px)) * 4U;
                            rgba[dst + 0U] = 0U;
                            rgba[dst + 1U] = 0U;
                            rgba[dst + 2U] = 0U;
                            rgba[dst + 3U] = 160U;
                        }
                    }
                } else if (caps == 2 && light_val != 0U) {
                    // Light run: additive light intensity (store raw level * 4 in alpha)
                    const std::uint8_t alpha = static_cast<std::uint8_t>(
                        std::min<int>(255, static_cast<int>(light_val) * 4));
                    for (int k = 0; k < static_cast<int>(count); ++k) {
                        const int px = col + k;
                        if (px < width) {
                            const std::size_t dst = (static_cast<std::size_t>(cell_y + y) *
                                                     static_cast<std::size_t>(sheet_w) +
                                                     static_cast<std::size_t>(cell_x + px)) * 4U;
                            rgba[dst + 0U] = 255U;
                            rgba[dst + 1U] = 255U;
                            rgba[dst + 2U] = 255U;
                            rgba[dst + 3U] = alpha;
                        }
                    }
                }
                col += count;
            }
        }
    }

    const std::string base = SanitizeFilename(StripExtension(entry_name));
    const fs::path png_path = out_dir / (base + ".png");
    const fs::path team_path = out_dir / (base + "_team.png");
    const fs::path json_path = out_dir / (base + ".json");

    if (!PngWriter::SaveRgba(png_path, sheet_w, sheet_h, rgba.data())) return false;
    if (any_team_pixel) {
        if (!PngWriter::SaveRgba(team_path, sheet_w, sheet_h, team_mask.data())) return false;
    }

    const char* encoding_name = (caps == 0) ? "pixels" : (caps == 1 ? "shadow" : "light");

    // Determine hotspot count per unique image from frame_geometry -> section_data
    std::vector<int> img_hotspot_counts(static_cast<std::size_t>(unique_images), 0);
    for (int f = 0; f < frames; ++f) {
        const std::uint32_t sec_idx = frame_geometry[static_cast<std::size_t>(f)];
        const int hc = (sec_idx < static_cast<std::uint32_t>(sections))
            ? section_data[sec_idx].hotspot_count : 0;
        for (int r = 0; r < rotations; ++r) {
            const std::uint32_t idx = image_indices[static_cast<std::size_t>(f) *
                                                    static_cast<std::size_t>(rotations) +
                                                    static_cast<std::size_t>(r)];
            if (idx < static_cast<std::uint32_t>(unique_images)) {
                img_hotspot_counts[idx] = std::max(img_hotspot_counts[idx], hc);
            }
        }
    }

    std::ostringstream js;
    js << "{\n";
    js << "  \"schema\": \"dr_sprite_v1\",\n";
    js << "  \"source_pack\": \"" << JsonEscape(source_pack_rel) << "\",\n";
    js << "  \"entry_name\": \"" << JsonEscape(entry_name) << "\",\n";
    js << "  \"caps\": " << caps << ",\n";
    js << "  \"encoding\": \"" << encoding_name << "\",\n";
    js << "  \"version\": 528,\n";
    js << "  \"width\": " << width << ",\n";
    js << "  \"height\": " << height << ",\n";
    js << "  \"frames\": " << frames << ",\n";
    js << "  \"rotations\": " << rotations << ",\n";
    js << "  \"unique_images\": " << unique_images << ",\n";
    js << "  \"sections\": " << sections << ",\n";
    js << "  \"has_team_mask\": " << (any_team_pixel ? "true" : "false") << ",\n";
    js << "  \"palette_source\": \"" << JsonEscape(pal.source_name) << "\",\n";
    js << "  \"sheet\": {\n";
    js << "    \"image\": \"" << JsonEscape(base + ".png") << "\",\n";
    if (any_team_pixel) {
        js << "    \"team_mask\": \"" << JsonEscape(base + "_team.png") << "\",\n";
    }
    js << "    \"cols\": " << cols << ",\n";
    js << "    \"rows\": " << rows << ",\n";
    js << "    \"cell_w\": " << width << ",\n";
    js << "    \"cell_h\": " << height << ",\n";
    js << "    \"sheet_w\": " << sheet_w << ",\n";
    js << "    \"sheet_h\": " << sheet_h << "\n";
    js << "  },\n";

    js << "  \"section_data\": [\n";
    for (std::size_t i = 0; i < section_data.size(); ++i) {
        const auto& s = section_data[i];
        js << "    {\"x\": " << s.x << ", \"y\": " << s.y
           << ", \"scale\": " << s.scale << ", \"hotspot_count\": " << s.hotspot_count << "}"
           << (i + 1U < section_data.size() ? "," : "") << "\n";
    }
    js << "  ],\n";

    js << "  \"frame_geometry\": [";
    for (std::size_t i = 0; i < frame_geometry.size(); ++i) {
        if (i) js << ", ";
        js << frame_geometry[i];
    }
    js << "],\n";

    js << "  \"image_indices\": [";
    for (std::size_t i = 0; i < image_indices.size(); ++i) {
        if (i) js << ", ";
        js << image_indices[i];
    }
    js << "],\n";

    js << "  \"image_hotspots\": [\n";
    for (int img_idx = 0; img_idx < unique_images; ++img_idx) {
        const std::uint32_t base_off = image_data[static_cast<std::size_t>(img_idx)].hotspot_offset;
        const int hc = img_hotspot_counts[static_cast<std::size_t>(img_idx)];
        js << "    [";
        for (int h = 0; h < hc; ++h) {
            const std::size_t idx = static_cast<std::size_t>(base_off) + static_cast<std::size_t>(h);
            if (idx < hotspot_data.size()) {
                if (h) js << ", ";
                js << "{\"x\": " << static_cast<int>(hotspot_data[idx].x)
                   << ", \"y\": " << static_cast<int>(hotspot_data[idx].y)
                   << ", \"kind\": " << static_cast<int>(hotspot_data[idx].kind) << "}";
            }
        }
        js << "]" << (img_idx + 1 < unique_images ? "," : "") << "\n";
    }
    js << "  ]\n";
    js << "}\n";

    if (!WriteTextFile(json_path, js.str())) return false;

    summary.source_pack = source_pack_rel;
    summary.entry_name = entry_name;
    summary.png_rel_path = PathToPosixString(fs::relative(png_path, export_root));
    summary.team_png_rel_path = any_team_pixel ? PathToPosixString(fs::relative(team_path, export_root)) : "";
    summary.json_rel_path = PathToPosixString(fs::relative(json_path, export_root));
    summary.caps = caps;
    summary.width = width;
    summary.height = height;
    summary.frames = frames;
    summary.rotations = rotations;
    summary.unique_images = unique_images;
    summary.has_team_mask = any_team_pixel;
    return true;
}

// ---------------------------------------------------------------------------
// .TIL Terrain tileset decoder — matches src/re/tile.cpp
// ---------------------------------------------------------------------------

bool ExportTerrainTil(const fs::path& til_path, const Palette256& pal,
                      const fs::path& out_dir, const std::string& terrain_name) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(til_path, bytes)) return false;
    if (bytes.size() < 8U) return false;
    if (std::memcmp(bytes.data(), dk::original_data::str_005C9C4C, 4) != 0) return false;
    const std::uint32_t pixels_per_tile = ReadU32(bytes.data() + 4);
    if (pixels_per_tile != 576U) return false;

    std::size_t cursor = 8U;
    const auto read_bytes = [&](void* dst, std::size_t count) -> bool {
        if (count > bytes.size() - cursor) return false;
        std::memcpy(dst, bytes.data() + cursor, count);
        cursor += count;
        return true;
    };

    // 1. 16 textures x 8 variants (index = variant * 16 + texture)
    std::array<std::uint8_t, 128> tex_avg{};
    std::vector<std::uint8_t> tex_rgba(384U * 192U * 4U, 255U);
    std::array<std::uint8_t, 576> tile_buf{};

    for (unsigned texture = 0; texture < 16U; ++texture) {
        for (unsigned variant = 0; variant < 8U; ++variant) {
            const unsigned index = variant * 16U + texture;
            if (!read_bytes(&tex_avg[index], 1U) || !read_bytes(tile_buf.data(), 576U)) return false;
            const unsigned ox = texture * 24U;
            const unsigned oy = variant * 24U;
            for (unsigned y = 0; y < 24U; ++y) {
                for (unsigned x = 0; x < 24U; ++x) {
                    const std::uint8_t pi = tile_buf[y * 24U + x];
                    const std::size_t dst = ((oy + y) * 384U + (ox + x)) * 4U;
                    tex_rgba[dst + 0U] = pal.rgb8[pi][0];
                    tex_rgba[dst + 1U] = pal.rgb8[pi][1];
                    tex_rgba[dst + 2U] = pal.rgb8[pi][2];
                    tex_rgba[dst + 3U] = 255U;
                }
            }
        }
    }

    // 2. 8 frames x 8 variants blank_pixmaps
    std::vector<std::uint8_t> blank_rgba(192U * 192U * 4U, 255U);
    for (unsigned frame = 0; frame < 8U; ++frame) {
        for (unsigned variant = 0; variant < 8U; ++variant) {
            if (!read_bytes(tile_buf.data(), 576U)) return false;
            const unsigned ox = frame * 24U;
            const unsigned oy = variant * 24U;
            for (unsigned y = 0; y < 24U; ++y) {
                for (unsigned x = 0; x < 24U; ++x) {
                    const std::uint8_t pi = tile_buf[y * 24U + x];
                    const std::size_t dst = ((oy + y) * 192U + (ox + x)) * 4U;
                    blank_rgba[dst + 0U] = pal.rgb8[pi][0];
                    blank_rgba[dst + 1U] = pal.rgb8[pi][1];
                    blank_rgba[dst + 2U] = pal.rgb8[pi][2];
                    blank_rgba[dst + 3U] = 255U;
                }
            }
        }
    }

    // 3. 64 mixed_blank_pixmaps
    std::array<std::uint8_t, 64> mixed_avg{};
    std::vector<std::uint8_t> mixed_rgba(384U * 96U * 4U, 255U);
    for (unsigned i = 0; i < 64U; ++i) {
        if (!read_bytes(&mixed_avg[i], 1U) || !read_bytes(tile_buf.data(), 576U)) return false;
        const unsigned ox = (i % 16U) * 24U;
        const unsigned oy = (i / 16U) * 24U;
        for (unsigned y = 0; y < 24U; ++y) {
            for (unsigned x = 0; x < 24U; ++x) {
                const std::uint8_t pi = tile_buf[y * 24U + x];
                const std::size_t dst = ((oy + y) * 384U + (ox + x)) * 4U;
                mixed_rgba[dst + 0U] = pal.rgb8[pi][0];
                mixed_rgba[dst + 1U] = pal.rgb8[pi][1];
                mixed_rgba[dst + 2U] = pal.rgb8[pi][2];
                mixed_rgba[dst + 3U] = 255U;
            }
        }
    }

    // 4. 64 blend_masks (4 planes of 24x24, weights 0..31 -> packed into RGBA)
    std::array<std::uint32_t, 64> mask_weights{};
    std::vector<std::uint8_t> blend_rgba(384U * 96U * 4U, 0U);
    std::array<std::uint8_t, 2304> blend_buf{};
    for (unsigned i = 0; i < 64U; ++i) {
        if (!read_bytes(&mask_weights[i], 4U) || !read_bytes(blend_buf.data(), 2304U)) return false;
        const unsigned ox = (i % 16U) * 24U;
        const unsigned oy = (i / 16U) * 24U;
        for (unsigned y = 0; y < 24U; ++y) {
            for (unsigned x = 0; x < 24U; ++x) {
                const std::size_t dst = ((oy + y) * 384U + (ox + x)) * 4U;
                for (unsigned p = 0; p < 4U; ++p) {
                    const unsigned w = blend_buf[p * 576U + y * 24U + x];
                    blend_rgba[dst + p] = static_cast<std::uint8_t>(std::min<unsigned>(255U, w * 8U));
                }
            }
        }
    }

    // 5. 4 mask_pixmaps (24x24 each)
    std::vector<std::uint8_t> masks_rgba(96U * 24U * 4U, 255U);
    for (unsigned m = 0; m < 4U; ++m) {
        if (!read_bytes(tile_buf.data(), 576U)) return false;
        const unsigned ox = m * 24U;
        for (unsigned y = 0; y < 24U; ++y) {
            for (unsigned x = 0; x < 24U; ++x) {
                const std::uint8_t v = tile_buf[y * 24U + x];
                const std::size_t dst = (y * 96U + (ox + x)) * 4U;
                masks_rgba[dst + 0U] = v;
                masks_rgba[dst + 1U] = v;
                masks_rgba[dst + 2U] = v;
                masks_rgba[dst + 3U] = 255U;
            }
        }
    }

    std::int32_t anim_delay = 0;
    std::int32_t anims_on_screen = 0;
    read_bytes(&anim_delay, 4U);
    read_bytes(&anims_on_screen, 4U);

    if (!PngWriter::SaveRgba(out_dir / "textures_sheet.png", 384, 192, tex_rgba.data())) return false;
    if (!PngWriter::SaveRgba(out_dir / "blanks_sheet.png", 192, 192, blank_rgba.data())) return false;
    if (!PngWriter::SaveRgba(out_dir / "mixed_blanks_sheet.png", 384, 96, mixed_rgba.data())) return false;
    if (!PngWriter::SaveRgba(out_dir / "blend_masks_sheet.png", 384, 96, blend_rgba.data())) return false;
    if (!PngWriter::SaveRgba(out_dir / "mask_pixmaps_sheet.png", 96, 24, masks_rgba.data())) return false;

    std::ostringstream js;
    js << "{\n";
    js << "  \"schema\": \"dr_terrain_v1\",\n";
    js << "  \"terrain\": \"" << JsonEscape(terrain_name) << "\",\n";
    js << "  \"source_til\": \"" << JsonEscape(til_path.filename().string()) << "\",\n";
    js << "  \"palette_source\": \"" << JsonEscape(pal.source_name) << "\",\n";
    js << "  \"tile_size\": 24,\n";
    js << "  \"textures_grid\": {\"cols\": 16, \"rows\": 8, \"file\": \"textures_sheet.png\"},\n";
    js << "  \"blanks_grid\": {\"cols\": 8, \"rows\": 8, \"file\": \"blanks_sheet.png\"},\n";
    js << "  \"mixed_blanks_grid\": {\"cols\": 16, \"rows\": 4, \"file\": \"mixed_blanks_sheet.png\"},\n";
    js << "  \"blend_masks_grid\": {\"cols\": 16, \"rows\": 4, \"file\": \"blend_masks_sheet.png\"},\n";
    js << "  \"mask_pixmaps_grid\": {\"cols\": 4, \"rows\": 1, \"file\": \"mask_pixmaps_sheet.png\"},\n";
    js << "  \"animation_delay\": " << anim_delay << ",\n";
    js << "  \"animations_on_screen\": " << anims_on_screen << ",\n";
    js << "  \"texture_avg_colors\": [";
    for (std::size_t i = 0; i < tex_avg.size(); ++i) {
        if (i) js << ", ";
        js << static_cast<int>(tex_avg[i]);
    }
    js << "],\n";
    js << "  \"mask_avg_colors\": [";
    for (std::size_t i = 0; i < mixed_avg.size(); ++i) {
        if (i) js << ", ";
        js << static_cast<int>(mixed_avg[i]);
    }
    js << "],\n";
    js << "  \"mask_weights\": [";
    for (std::size_t i = 0; i < mask_weights.size(); ++i) {
        if (i) js << ", ";
        js << mask_weights[i];
    }
    js << "]\n";
    js << "}\n";

    return WriteTextFile(out_dir / "terrain_meta.json", js.str());
}

// ---------------------------------------------------------------------------
// SHELL.RLI / SHELL.RLD chunk extractor — matches src/re/shell_chunks.cpp & shell_redwin.cpp
// ---------------------------------------------------------------------------

#pragma pack(push, 1)
struct DiskShellChunkIndex {
    char name[12];
    std::uint32_t type;
    std::uint32_t reserved;
    std::uint32_t offset;
    std::uint32_t packed_size;
    std::uint32_t size;
};
#pragma pack(pop)
static_assert(sizeof(DiskShellChunkIndex) == 0x20);

std::string FourCCToString(std::uint32_t tag) {
    char s[5]{
        static_cast<char>(tag & 0xFFU),
        static_cast<char>((tag >> 8U) & 0xFFU),
        static_cast<char>((tag >> 16U) & 0xFFU),
        static_cast<char>((tag >> 24U) & 0xFFU),
        '\0'
    };
    for (int i = 0; i < 4; ++i) {
        if (!std::isprint(static_cast<unsigned char>(s[i]))) s[i] = '?';
    }
    return std::string(s);
}

bool DecompressLziii(const std::uint8_t* src, std::size_t packed_len,
                     std::uint8_t* dst, std::size_t out_cap, std::size_t& out_written) {
    const std::uint8_t* end = src + packed_len;
    std::uint8_t* out = dst;
    std::uint8_t* out_end = dst + out_cap;
    unsigned control = 1U;
    while (src < end) {
        if (control == 1U) {
            control = static_cast<unsigned>(*src++) | 0x100U;
            if (src > end) return false;
        }
        if ((control & 1U) != 0U) {
            if (src >= end || out >= out_end) return false;
            *out++ = *src++;
        } else {
            if (src + 2 > end) return false;
            const unsigned low = *src++;
            const unsigned high = *src++;
            const std::int32_t offset = std::bit_cast<std::int32_t>(
                0xFFFFF000U | ((high & 0x0FU) << 8U) | low);
            const std::ptrdiff_t cur_pos = out - dst;
            if (cur_pos + offset < 0) return false;
            const std::uint8_t* prior = out + offset;
            const unsigned count = 3U + (high >> 4U);
            if (out + count > out_end) return false;
            for (unsigned i = 0; i < count; ++i) {
                *out++ = *prior++;
            }
        }
        control >>= 1U;
    }
    out_written = static_cast<std::size_t>(out - dst);
    return true;
}

bool TryExtractPaletteFromFlt(const std::vector<std::uint8_t>& container, Palette256& out, const std::string& label) {
    if (container.size() < 8U) return false;
    const std::uint32_t total_size = ReadU32(container.data() + 4);
    const std::size_t end = std::min<std::size_t>(container.size(), total_size);
    std::size_t pos = 8U;
    while (pos + 8U <= end) {
        const std::uint32_t tag = ReadU32(container.data() + pos);
        const std::uint32_t sz = ReadU32(container.data() + pos + 4);
        if (sz < 8U || pos + sz > end) break;

        // Check for common palette sub-chunks (PALT / CMAP / CLUT / PLTE) or exact 768-byte payload
        const std::uint32_t payload_sz = sz - 8U;
        const bool looks_like_pal =
            (tag == 0x50414C54U || tag == 0x434D4150U || tag == 0x504C5445U ||
             tag == 0x434C5554U || tag == 0x50414C20U ||
             payload_sz == 768U || payload_sz == 772U || payload_sz == 776U);
        if (looks_like_pal && payload_sz >= 768U) {
            const std::uint8_t* rgb = container.data() + pos + sz - 768U;
            std::uint8_t max_val = 0U;
            for (std::size_t i = 0; i < 768U; ++i) max_val = std::max(max_val, rgb[i]);
            const bool is_vga6 = (max_val <= 63U);
            for (std::size_t i = 0; i < 256U; ++i) {
                const std::uint8_t r = rgb[i * 3U + 0U];
                const std::uint8_t g = rgb[i * 3U + 1U];
                const std::uint8_t b = rgb[i * 3U + 2U];
                if (is_vga6) {
                    out.vga6[i] = {r, g, b};
                    out.rgb8[i] = {Vga6To8(r), Vga6To8(g), Vga6To8(b)};
                } else {
                    out.rgb8[i] = {r, g, b};
                    out.vga6[i] = {static_cast<std::uint8_t>(r >> 2U),
                                   static_cast<std::uint8_t>(g >> 2U),
                                   static_cast<std::uint8_t>(b >> 2U)};
                }
            }
            out.source_name = label + ":" + FourCCToString(tag);
            out.valid = true;
            return true;
        }
        pos += sz;
    }
    return false;
}

int ExportShellChunks(const fs::path& rli_path, const Palette256& fallback_pal,
                      const fs::path& out_dir, const fs::path& export_root) {
    fs::path rld_path = rli_path;
    {
        std::string s = rld_path.string();
        if (s.empty()) return 0;
        s.back() = (s.back() == 'I') ? 'D' : 'd';
        rld_path = fs::path(s);
    }

    std::vector<std::uint8_t> idx_bytes;
    std::vector<std::uint8_t> dat_bytes;
    if (!ReadFileBytes(rli_path, idx_bytes) || !ReadFileBytes(rld_path, dat_bytes)) {
        std::cerr << "[WARN] Could not open shell chunk files: " << rli_path << "\n";
        return 0;
    }
    if (idx_bytes.size() < 12U) return 0;

    const std::uint32_t count = ReadU32(idx_bytes.data() + 8);
    if (12U + static_cast<std::size_t>(count) * sizeof(DiskShellChunkIndex) > idx_bytes.size()) {
        return 0;
    }

    struct DecompressedEntry {
        std::string name;
        std::uint32_t type = 0;
        std::vector<std::uint8_t> data;
        Palette256 embedded_pal;
    };
    std::vector<DecompressedEntry> items;
    items.reserve(count);

    Palette256 default_shell_pal = fallback_pal;

    // Pass 1: decompress and collect any embedded shell palettes
    for (std::uint32_t i = 0; i < count; ++i) {
        DiskShellChunkIndex rec{};
        std::memcpy(&rec, idx_bytes.data() + 12U + static_cast<std::size_t>(i) * sizeof(rec), sizeof(rec));
        if (static_cast<std::size_t>(rec.offset) + static_cast<std::size_t>(rec.packed_size) > dat_bytes.size()) {
            continue;
        }
        if (rec.size == 0U || rec.size > 64U * 1024U * 1024U) continue;

        DecompressedEntry item;
        item.name = std::string(rec.name, BoundedStrLen(rec.name, sizeof(rec.name)));
        item.type = rec.type;
        item.data.resize(rec.size);
        std::size_t written = 0;
        if (!DecompressLziii(dat_bytes.data() + rec.offset, rec.packed_size,
                             item.data.data(), item.data.size(), written)) {
            continue;
        }
        item.data.resize(written);
        if (TryExtractPaletteFromFlt(item.data, item.embedded_pal, item.name)) {
            if (!default_shell_pal.valid || EqualsIgnoreCase(default_shell_pal.source_name, fallback_pal.source_name)) {
                default_shell_pal = item.embedded_pal;
            }
        }
        items.push_back(std::move(item));
    }

    // Pass 2: extract every PIXL sub-chunk (0x5049584C)
    std::ostringstream meta;
    meta << "{\n  \"schema\": \"dr_shell_ui_v1\",\n  \"source\": \""
         << JsonEscape(rli_path.filename().string()) << "\",\n  \"entries\": [\n";

    int exported = 0;
    bool first_json = true;

    for (const auto& item : items) {
        if (item.data.size() < 8U) continue;
        const std::uint32_t total_size = ReadU32(item.data.data() + 4);
        const std::size_t end = std::min<std::size_t>(item.data.size(), total_size);
        std::size_t pos = 8U;
        int pixl_index = 0;
        while (pos + 8U <= end) {
            const std::uint32_t tag = ReadU32(item.data.data() + pos);
            const std::uint32_t sz = ReadU32(item.data.data() + pos + 4);
            if (sz < 8U || pos + sz > end) break;

            if (tag == 0x5049584CU && sz >= 16U) { // PIXL
                const std::uint16_t w = ReadU16(item.data.data() + pos + 12U);
                const std::uint16_t h = ReadU16(item.data.data() + pos + 14U);
                const std::size_t need = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
                if (w > 0 && h > 0 && 16U + need <= sz) {
                    const Palette256& pal = item.embedded_pal.valid ? item.embedded_pal : default_shell_pal;
                    const std::uint8_t* pix = item.data.data() + pos + 16U;
                    std::vector<std::uint8_t> rgba(need * 4U, 255U);
                    for (std::size_t k = 0; k < need; ++k) {
                        const std::uint8_t c = pix[k];
                        rgba[k * 4U + 0U] = pal.rgb8[c][0];
                        rgba[k * 4U + 1U] = pal.rgb8[c][1];
                        rgba[k * 4U + 2U] = pal.rgb8[c][2];
                        rgba[k * 4U + 3U] = 255U;
                    }
                    const std::string fname = SanitizeFilename(item.name) +
                        (pixl_index > 0 ? ("_" + std::to_string(pixl_index)) : "") + ".png";
                    const fs::path png_path = out_dir / fname;
                    if (PngWriter::SaveRgba(png_path, w, h, rgba.data())) {
                        if (!first_json) meta << ",\n";
                        first_json = false;
                        meta << "    {\"chunk\": \"" << JsonEscape(item.name)
                             << "\", \"type\": \"" << JsonEscape(FourCCToString(item.type))
                             << "\", \"file\": \"" << JsonEscape(PathToPosixString(fs::relative(png_path, export_root)))
                             << "\", \"width\": " << w << ", \"height\": " << h
                             << ", \"palette\": \"" << JsonEscape(pal.source_name) << "\"}";
                        ++exported;
                    }
                    ++pixl_index;
                }
            }
            pos += sz;
        }
    }

    meta << "\n  ]\n}\n";
    WriteTextFile(out_dir / "ui_shell_meta.json", meta.str());
    return exported;
}

// ---------------------------------------------------------------------------
// PCX & BMP loose image decoders — matches src/re/graph.cpp & src/re/bmp.cpp
// ---------------------------------------------------------------------------

struct LooseImageInfo {
    std::string source_rel;
    std::string output_rel;
    std::string format;
    int width = 0;
    int height = 0;
    int depth = 0;
};

bool DecodeAndExportPcx(const fs::path& src_path, const Palette256& fallback_pal,
                        const fs::path& dst_png, int& out_w, int& out_h) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(src_path, bytes) || bytes.size() < 128U) return false;
    if (bytes[0] != 0x0AU) return false;

    const int xmin = static_cast<int>(ReadU16(bytes.data() + 4));
    const int ymin = static_cast<int>(ReadU16(bytes.data() + 6));
    const int xmax = static_cast<int>(ReadU16(bytes.data() + 8));
    const int ymax = static_cast<int>(ReadU16(bytes.data() + 10));
    const int width = xmax - xmin + 1;
    const int height = ymax - ymin + 1;
    const int bpp = bytes[3];
    const int planes = bytes[65];
    const int bpl = static_cast<int>(ReadU16(bytes.data() + 66));
    if (width <= 0 || height <= 0 || bpl <= 0) return false;

    // 256-color 8-bit single-plane PCX (standard in Dark Reign)
    if (bpp == 8 && planes == 1) {
        Palette256 pal = fallback_pal;
        std::size_t data_end = bytes.size();
        if (bytes.size() >= 128U + 769U && bytes[bytes.size() - 769U] == 0x0CU) {
            const std::uint8_t* p = bytes.data() + bytes.size() - 768U;
            for (std::size_t i = 0; i < 256U; ++i) {
                pal.rgb8[i] = {p[i * 3U + 0U], p[i * 3U + 1U], p[i * 3U + 2U]};
            }
            data_end = bytes.size() - 769U;
        }

        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U, 255U);
        std::size_t src = 128U;
        std::vector<std::uint8_t> scan(static_cast<std::size_t>(bpl), 0U);
        for (int y = 0; y < height; ++y) {
            int col = 0;
            while (col < bpl && src < data_end) {
                const std::uint8_t code = bytes[src++];
                int count = 1;
                std::uint8_t color = code;
                if ((code & 0xC0U) == 0xC0U) {
                    count = code & 0x3FU;
                    if (src >= data_end) break;
                    color = bytes[src++];
                }
                for (int k = 0; k < count && col < bpl; ++k, ++col) {
                    scan[static_cast<std::size_t>(col)] = color;
                }
            }
            for (int x = 0; x < width; ++x) {
                const std::uint8_t c = scan[static_cast<std::size_t>(x)];
                const std::size_t dst = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                         static_cast<std::size_t>(x)) * 4U;
                rgba[dst + 0U] = pal.rgb8[c][0];
                rgba[dst + 1U] = pal.rgb8[c][1];
                rgba[dst + 2U] = pal.rgb8[c][2];
                rgba[dst + 3U] = 255U;
            }
        }
        out_w = width;
        out_h = height;
        return PngWriter::SaveRgba(dst_png, width, height, rgba.data());
    }

    // 24-bit 3-plane PCX fallback
    if (bpp == 8 && planes == 3) {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U, 255U);
        std::size_t src = 128U;
        const std::size_t scan_total = static_cast<std::size_t>(bpl) * 3U;
        std::vector<std::uint8_t> scan(scan_total, 0U);
        for (int y = 0; y < height; ++y) {
            std::size_t col = 0;
            while (col < scan_total && src < bytes.size()) {
                const std::uint8_t code = bytes[src++];
                int count = 1;
                std::uint8_t val = code;
                if ((code & 0xC0U) == 0xC0U) {
                    count = code & 0x3FU;
                    if (src >= bytes.size()) break;
                    val = bytes[src++];
                }
                for (int k = 0; k < count && col < scan_total; ++k, ++col) {
                    scan[col] = val;
                }
            }
            for (int x = 0; x < width; ++x) {
                const std::size_t dst = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                         static_cast<std::size_t>(x)) * 4U;
                rgba[dst + 0U] = scan[static_cast<std::size_t>(x)];
                rgba[dst + 1U] = scan[static_cast<std::size_t>(bpl + x)];
                rgba[dst + 2U] = scan[static_cast<std::size_t>(2 * bpl + x)];
                rgba[dst + 3U] = 255U;
            }
        }
        out_w = width;
        out_h = height;
        return PngWriter::SaveRgba(dst_png, width, height, rgba.data());
    }

    return false;
}

bool DecodeAndExportBmp(const fs::path& src_path, const fs::path& dst_png,
                        int& out_w, int& out_h, int& out_depth) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(src_path, bytes) || bytes.size() < 26U) return false;
    if (ReadU16(bytes.data()) != 0x4D42U) return false;

    const std::uint32_t pixel_offset = ReadU32(bytes.data() + 10);
    const std::uint32_t header_size = ReadU32(bytes.data() + 14);
    int width = 0, height = 0, depth = 0;
    bool top_down = false;
    std::size_t palette_off = 14U + header_size;
    int palette_entry_size = 4;

    if (header_size == 12U) {
        width = static_cast<int>(ReadU16(bytes.data() + 18));
        height = static_cast<int>(ReadU16(bytes.data() + 20));
        depth = static_cast<int>(ReadU16(bytes.data() + 24));
        palette_entry_size = 3;
    } else if (bytes.size() >= 54U) {
        width = ReadI32(bytes.data() + 18);
        height = ReadI32(bytes.data() + 22);
        depth = static_cast<int>(ReadU16(bytes.data() + 28));
        const std::uint32_t compression = ReadU32(bytes.data() + 30);
        if (compression != 0U) return false;
        if (height < 0) {
            top_down = true;
            height = -height;
        }
    } else {
        return false;
    }

    if (width <= 0 || height <= 0 || (depth != 8 && depth != 24 && depth != 32)) return false;

    Palette256 pal = MakeGrayscalePalette();
    if (depth == 8) {
        const std::size_t avail_entries =
            (pixel_offset > palette_off)
            ? std::min<std::size_t>(256U, (pixel_offset - palette_off) / static_cast<std::size_t>(palette_entry_size))
            : 0U;
        for (std::size_t i = 0; i < avail_entries; ++i) {
            const std::size_t off = palette_off + i * static_cast<std::size_t>(palette_entry_size);
            if (off + 3U <= bytes.size()) {
                pal.rgb8[i] = {bytes[off + 2U], bytes[off + 1U], bytes[off + 0U]};
            }
        }
    }

    const std::size_t bpp_bytes = static_cast<std::size_t>(depth / 8);
    const std::size_t row_bytes = static_cast<std::size_t>(width) * bpp_bytes;
    const std::size_t pitch = (row_bytes + 3U) & ~std::size_t{3U};
    if (static_cast<std::size_t>(pixel_offset) + pitch * static_cast<std::size_t>(height) > bytes.size()) {
        return false;
    }

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U, 255U);
    for (int y = 0; y < height; ++y) {
        const int src_y = top_down ? y : (height - 1 - y);
        const std::uint8_t* row = bytes.data() + pixel_offset + static_cast<std::size_t>(src_y) * pitch;
        for (int x = 0; x < width; ++x) {
            const std::size_t dst = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                     static_cast<std::size_t>(x)) * 4U;
            if (depth == 8) {
                const std::uint8_t idx = row[x];
                rgba[dst + 0U] = pal.rgb8[idx][0];
                rgba[dst + 1U] = pal.rgb8[idx][1];
                rgba[dst + 2U] = pal.rgb8[idx][2];
                rgba[dst + 3U] = 255U;
            } else if (depth == 24) {
                rgba[dst + 0U] = row[x * 3 + 2];
                rgba[dst + 1U] = row[x * 3 + 1];
                rgba[dst + 2U] = row[x * 3 + 0];
                rgba[dst + 3U] = 255U;
            } else {
                rgba[dst + 0U] = row[x * 4 + 2];
                rgba[dst + 1U] = row[x * 4 + 1];
                rgba[dst + 2U] = row[x * 4 + 0];
                rgba[dst + 3U] = row[x * 4 + 3];
            }
        }
    }

    out_w = width;
    out_h = height;
    out_depth = depth;
    return PngWriter::SaveRgba(dst_png, width, height, rgba.data());
}

void PrintUsage(const char* exe) {
    std::cout << "Dark Reign Graphic Asset Extractor (Way A — C++20)\n"
              << "Usage:\n"
              << "  " << exe << " --dark-dir <path-to-dark> --out <export-dir> [options]\n\n"
              << "Options:\n"
              << "  --palette <path.pal>  Override default palette for global sprites.ftg\n"
              << "  --include-editor      Also export graphics/EDITOR and INTFACE/MAPEDIT\n"
              << "  --include-scenarios   Also export scenario/*/tactics.PCX previews\n";
}

} // namespace

int main(int argc, char** argv) {
    fs::path dark_dir;
    fs::path out_dir;
    fs::path custom_pal_path;
    bool include_editor = true;
    bool include_scenarios = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--dark-dir" && i + 1 < argc) {
            dark_dir = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (arg == "--palette" && i + 1 < argc) {
            custom_pal_path = argv[++i];
        } else if (arg == "--no-editor") {
            include_editor = false;
        } else if (arg == "--include-editor") {
            include_editor = true;
        } else if (arg == "--include-scenarios") {
            include_scenarios = true;
        } else if (arg == "--help" || arg == "-h") {
            PrintUsage(argv[0]);
            return 0;
        }
    }

    if (dark_dir.empty() || out_dir.empty()) {
        PrintUsage(argv[0]);
        return 1;
    }

    if (!fs::exists(dark_dir)) {
        std::cerr << "[ERROR] --dark-dir does not exist: " << dark_dir << "\n";
        return 1;
    }

    std::error_code ec;
    fs::create_directories(out_dir, ec);

    const fs::path graphics_dir = dark_dir / "graphics";
    const fs::path shell_dir = dark_dir / "shell";

    // -----------------------------------------------------------------------
    // 1. Discover & load all terrain palettes (.PAL) and export terrains (.TIL)
    // -----------------------------------------------------------------------
    std::map<std::string, Palette256> terrain_palettes;
    Palette256 default_pal = MakeGrayscalePalette();
    int terrain_count = 0;

    if (!custom_pal_path.empty()) {
        if (!LoadPalstuffFile(custom_pal_path, default_pal)) {
            std::cerr << "[WARN] Failed to load custom palette: " << custom_pal_path << "\n";
        }
    }

    if (fs::exists(graphics_dir)) {
        for (const auto& dir_entry : fs::directory_iterator(graphics_dir)) {
            if (!dir_entry.is_directory()) continue;
            const std::string folder_lower = ToLower(dir_entry.path().filename().string());
            if (folder_lower == "intface" || folder_lower == "editor") continue;

            fs::path pal_file;
            fs::path til_file;
            for (const auto& f : fs::directory_iterator(dir_entry.path())) {
                if (!f.is_regular_file()) continue;
                const std::string ext = ToLower(f.path().extension().string());
                if (ext == ".pal") pal_file = f.path();
                else if (ext == ".til") til_file = f.path();
            }

            if (!pal_file.empty()) {
                Palette256 pal;
                if (LoadPalstuffFile(pal_file, pal)) {
                    terrain_palettes[folder_lower] = pal;
                    if (custom_pal_path.empty() &&
                        (folder_lower == "barren" || EqualsIgnoreCase(default_pal.source_name, "builtin_grayscale"))) {
                        default_pal = pal;
                    }
                    const fs::path terrain_out = out_dir / "terrains" / folder_lower;
                    SavePaletteSwatchAndJson(terrain_out / "palette.png", terrain_out / "palette.json", pal);

                    if (!til_file.empty()) {
                        if (ExportTerrainTil(til_file, pal, terrain_out, folder_lower)) {
                            ++terrain_count;
                            std::cout << "[TERRAIN] Exported " << folder_lower << " (" << til_file.filename().string() << ")\n";
                        } else {
                            std::cerr << "[WARN] Failed to export terrain TIL: " << til_file << "\n";
                        }
                    }
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // 2. Export all sprite .FTG packs (global + expansion + terrain-specific)
    // -----------------------------------------------------------------------
    std::vector<SpriteExportResult> sprite_results;
    int team_mask_count = 0;

    if (fs::exists(graphics_dir)) {
        for (const auto& entry : fs::recursive_directory_iterator(graphics_dir)) {
            if (!entry.is_regular_file()) continue;
            if (ToLower(entry.path().extension().string()) != ".ftg") continue;

            const std::string fname_lower = ToLower(entry.path().filename().string());
            if (fname_lower.find("sound") != std::string::npos) continue;

            LoadedPack pack;
            if (!LoadPackFile(entry.path(), pack)) {
                std::cerr << "[WARN] Skipping invalid/non-BOTG pack: " << entry.path() << "\n";
                continue;
            }

            const fs::path rel_pack = fs::relative(entry.path(), dark_dir);
            const fs::path parent_rel = fs::relative(entry.path().parent_path(), graphics_dir);
            std::string sub_bucket;
            const Palette256* chosen_pal = &default_pal;

            if (parent_rel == "." || parent_rel.empty()) {
                sub_bucket = (fname_lower.find("ex") != std::string::npos) ? "expansion" : "base";
            } else {
                const std::string terrain_key = ToLower(parent_rel.begin()->string());
                sub_bucket = "terrain_" + terrain_key +
                    ((fname_lower.find("ex") != std::string::npos) ? "_ex" : "");
                if (const auto it = terrain_palettes.find(terrain_key); it != terrain_palettes.end()) {
                    chosen_pal = &it->second;
                }
            }

            const fs::path pack_out_dir = out_dir / "sprites" / sub_bucket;
            int exported_in_pack = 0;
            for (const auto& rec : pack.entries) {
                const std::string rec_name(rec.name, BoundedStrLen(rec.name, sizeof(rec.name)));
                if (rec.offset < 0 || static_cast<std::size_t>(rec.offset) + rec.size > pack.bytes.size()) {
                    continue;
                }
                SpriteExportResult res;
                if (DecodeAndExportSprite(pack.bytes.data() + rec.offset, rec.size,
                                          PathToPosixString(rel_pack), rec_name,
                                          *chosen_pal, pack_out_dir, out_dir, res)) {
                    if (res.has_team_mask) ++team_mask_count;
                    sprite_results.push_back(std::move(res));
                    ++exported_in_pack;
                }
            }
            std::cout << "[SPRITES] " << PathToPosixString(rel_pack) << " -> "
                      << exported_in_pack << " / " << pack.entries.size() << " sprites\n";
        }
    }

    // -----------------------------------------------------------------------
    // 3. Export Shell UI chunks (SHELL.RLI / SHELL.RLD)
    // -----------------------------------------------------------------------
    int shell_pixl_count = 0;
    if (fs::exists(shell_dir)) {
        for (const auto& entry : fs::directory_iterator(shell_dir)) {
            if (!entry.is_regular_file()) continue;
            if (ToLower(entry.path().extension().string()) == ".rli") {
                shell_pixl_count += ExportShellChunks(entry.path(), default_pal, out_dir / "ui" / "shell", out_dir);
            }
        }
        std::cout << "[SHELL] Exported " << shell_pixl_count << " PIXL images from .RLI/.RLD\n";
    }

    // -----------------------------------------------------------------------
    // 4. Export loose PCX / BMP UI, loading screens, fonts, editor graphics
    // -----------------------------------------------------------------------
    std::vector<LooseImageInfo> loose_images;

    const auto scan_loose = [&](const fs::path& root_scan, const fs::path& out_base) {
        if (!fs::exists(root_scan)) return;
        for (const auto& entry : fs::recursive_directory_iterator(root_scan)) {
            if (!entry.is_regular_file()) continue;
            const std::string ext = ToLower(entry.path().extension().string());
            if (ext != ".pcx" && ext != ".bmp") continue;

            const fs::path rel = fs::relative(entry.path(), root_scan);
            const std::string rel_lower = ToLower(PathToPosixString(rel));
            if (!include_editor &&
                (rel_lower.find("editor/") == 0 || rel_lower.find("mapedit/") != std::string::npos)) {
                continue;
            }

            fs::path dst_png = out_base / rel;
            dst_png.replace_extension(".png");

            int w = 0, h = 0, depth = 8;
            bool ok = false;
            if (ext == ".pcx") {
                ok = DecodeAndExportPcx(entry.path(), default_pal, dst_png, w, h);
            } else {
                ok = DecodeAndExportBmp(entry.path(), dst_png, w, h, depth);
            }
            if (ok) {
                loose_images.push_back({
                    PathToPosixString(fs::relative(entry.path(), dark_dir)),
                    PathToPosixString(fs::relative(dst_png, out_dir)),
                    ext.substr(1), w, h, depth
                });
            }
        }
    };

    scan_loose(graphics_dir, out_dir / "ui" / "graphics");
    scan_loose(shell_dir, out_dir / "ui" / "shell_loose");
    if (include_scenarios) {
        scan_loose(dark_dir / "scenario", out_dir / "ui" / "scenarios");
    }
    std::cout << "[LOOSE UI] Exported " << loose_images.size() << " PCX/BMP files\n";

    {
        std::ostringstream js;
        js << "{\n  \"schema\": \"dr_loose_ui_v1\",\n  \"images\": [\n";
        for (std::size_t i = 0; i < loose_images.size(); ++i) {
            const auto& img = loose_images[i];
            js << "    {\"source\": \"" << JsonEscape(img.source_rel)
               << "\", \"file\": \"" << JsonEscape(img.output_rel)
               << "\", \"format\": \"" << img.format
               << "\", \"width\": " << img.width
               << ", \"height\": " << img.height
               << ", \"depth\": " << img.depth << "}"
               << (i + 1U < loose_images.size() ? "," : "") << "\n";
        }
        js << "  ]\n}\n";
        WriteTextFile(out_dir / "ui" / "ui_loose_meta.json", js.str());
    }

    // -----------------------------------------------------------------------
    // 5. Write master manifest.json for batch upscaling & future HD override
    // -----------------------------------------------------------------------
    {
        std::ostringstream mf;
        mf << "{\n";
        mf << "  \"schema\": \"dr_asset_manifest_v1\",\n";
        mf << "  \"default_palette\": \"" << JsonEscape(default_pal.source_name) << "\",\n";
        mf << "  \"counts\": {\n";
        mf << "    \"terrains\": " << terrain_count << ",\n";
        mf << "    \"sprites\": " << sprite_results.size() << ",\n";
        mf << "    \"team_masks\": " << team_mask_count << ",\n";
        mf << "    \"shell_pixl\": " << shell_pixl_count << ",\n";
        mf << "    \"loose_ui\": " << loose_images.size() << "\n";
        mf << "  },\n";
        mf << "  \"sprites\": [\n";
        for (std::size_t i = 0; i < sprite_results.size(); ++i) {
            const auto& s = sprite_results[i];
            mf << "    {\"pack\": \"" << JsonEscape(s.source_pack)
               << "\", \"entry\": \"" << JsonEscape(s.entry_name)
               << "\", \"caps\": " << s.caps
               << ", \"png\": \"" << JsonEscape(s.png_rel_path)
               << "\", \"team_mask\": \"" << JsonEscape(s.team_png_rel_path)
               << "\", \"meta\": \"" << JsonEscape(s.json_rel_path) << "\"}"
               << (i + 1U < sprite_results.size() ? "," : "") << "\n";
        }
        mf << "  ]\n";
        mf << "}\n";
        WriteTextFile(out_dir / "manifest.json", mf.str());
    }

    std::cout << "\n[DONE] Export complete -> " << out_dir << "\n"
              << "  Terrains   : " << terrain_count << "\n"
              << "  Sprites    : " << sprite_results.size() << " (team masks: " << team_mask_count << ")\n"
              << "  Shell PIXL : " << shell_pixl_count << "\n"
              << "  Loose UI   : " << loose_images.size() << "\n";
    return 0;
}
