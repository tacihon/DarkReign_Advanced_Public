#include "bmp.h"
#include "dk_data.h"
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif


#include <bit>
#include <cstring>

namespace dk {
namespace {

#pragma pack(push, 1)
struct BitmapHeader {
    std::uint16_t signature;
    std::uint32_t file_size;
    std::uint32_t reserved;
    std::uint32_t pixel_offset;
    std::uint32_t header_size;
    std::int32_t width;
    std::int32_t height;
    std::uint16_t planes;
    std::uint16_t depth;
    std::uint32_t compression;
    std::uint32_t image_size;
    std::uint32_t horizontal_resolution;
    std::uint32_t vertical_resolution;
    std::uint32_t colors_used;
    std::uint32_t important_colors;
};
#pragma pack(pop)
static_assert(sizeof(BitmapHeader) == 54);
static_assert(offsetof(BitmapHeader, pixel_offset) == 10);
static_assert(offsetof(BitmapHeader, width) == 18);
static_assert(offsetof(BitmapHeader, depth) == 28);

using PaletteStorage = std::uint8_t[4];
PaletteStorage disk_palette_storage[256]{};
inline auto& disk_palette() noexcept { return disk_palette_storage; }

void swap_channels(std::uint8_t* dest, const std::uint8_t* source, unsigned size) {
    for (unsigned i = 0; i < size; i += 3) {
        dest[i] = source[i + 2];
        dest[i + 1] = source[i + 1];
        dest[i + 2] = source[i];
    }
}

void release_pixels(std::uint8_t** pixels) {
    if (pixels && *pixels) {
        dk_free(reinterpret_cast<void**>(pixels));
        *pixels = nullptr;
    }
}


} // namespace

unsigned BMP_Read(const char* filename, std::uint8_t** pixels, std::uint8_t** palette,
                             int* width, int* height, int* depth) {
#ifdef DARKREIGN_RUNTIME_DATA
    auto* stream = posix::OpenAsset(filename, original_data::str_005E6D20);
#else
    auto* stream = std::fopen(filename, original_data::str_005E6D20);
#endif
    if (!stream) return 1;
    const auto read = &std::fread;
    const auto close = &std::fclose;
    const auto seek = &std::fseek;
    BitmapHeader header;
    if (read(&header, sizeof(header), 1, stream) != 1) {
        close(stream);
        return 1;
    }
    if (header.signature != 0x4D42) {
        close(stream);
        return 2;
    }
    if (header.header_size == 12) {
        *width = static_cast<std::uint16_t>(header.width);
        *height = static_cast<std::uint32_t>(header.width) >> 16U;
        *depth = static_cast<std::uint32_t>(header.height) >> 16U;
        seek(stream, 26, 0);
    } else {
        *width = header.width;
        *height = header.height;
        *depth = header.depth;
        if (header.compression) {
            close(stream);
            return 3;
        }
    }
    if (*depth != 8 && *depth != 24) {
        close(stream);
        return 3;
    }
    const auto row_bytes = static_cast<unsigned>(*width) * (*depth == 8 ? 1U : 3U);
    const auto pitch = (row_bytes + 3U) & ~3U;
    void* allocation = dk_malloc(pitch);
    if (!allocation) {
        close(stream);
        return 1;
    }
    auto* row = static_cast<std::uint8_t*>(allocation);
    unsigned status = 0;
    if (palette) {
        if (*depth == 8) {
            read(disk_palette(), sizeof(disk_palette()), 1, stream);
            *palette = static_cast<std::uint8_t*>(dk_malloc(768));
            if (*palette) {
                for (unsigned i = 0; i < 256; ++i) swap_channels(*palette + i * 3, disk_palette()[i], 3);
            } else status = 1;
        } else *palette = nullptr;
    }
    if (!status && pixels) {
        *pixels = static_cast<std::uint8_t*>(dk_malloc(row_bytes * static_cast<unsigned>(*height)));
        if (*pixels) {
            seek(stream, std::bit_cast<std::int32_t>(header.pixel_offset), 0);
            for (int y = *height - 1; y >= 0; --y) {
                if (read(row, pitch, 1, stream) != 1) {
                    status = 1;
                    break;
                }
                auto* dest = *pixels + static_cast<unsigned>(y) * row_bytes;
                if (*depth == 8) std::memcpy(dest, row, row_bytes);
                else swap_channels(dest, row, row_bytes);
            }
        } else status = 1;
        if (status) {
            close(stream);
            dk_free(&allocation);
            release_pixels(palette);
            release_pixels(pixels);
            return status;
        }
    }
    close(stream);
    dk_free(&allocation);
    return status;
}

unsigned BMP_Write(const char* filename, const std::uint8_t* pixels, const std::uint8_t* palette,
                              int width, int height, int depth) {
    if (depth != 8 && depth != 24) return 3;
    auto* stream = std::fopen(filename, original_data::str_005E6D28);
    if (!stream) return 1;
    const auto write = &std::fwrite;
    const auto close = &std::fclose;
    const auto unlink = &::_unlink;
    const auto fail = [&] {
        close(stream);
        unlink(filename);
        return 1U;
    };
    const auto row_bytes = static_cast<unsigned>(width) * (depth == 8 ? 1U : 3U);
    const auto image_bytes = row_bytes * static_cast<unsigned>(height);
    const unsigned offset = depth == 8 ? 1078 : 54;
    // The original leaves reserved header and palette bytes unwritten.
    const BitmapHeader header{0x4D42, offset + image_bytes, 0, offset, 40, width, height, 1,
                              static_cast<std::uint16_t>(depth), 0, image_bytes, 0, 0, 0, 0};
    if (write(&header, sizeof(header), 1, stream) != 1) return fail();
    if (depth == 8) {
        PaletteStorage entries[256]{};
        if (palette) {
            for (unsigned i = 0; i < 256; ++i) swap_channels(entries[i], palette + i * 3, 3);
        }
        if (write(entries, sizeof(entries), 1, stream) != 1) return fail();
    }
    const auto pitch = (row_bytes + 3U) & ~3U;
    void* allocation = dk_malloc(pitch);
    if (!allocation) return fail();
    auto* row = static_cast<std::uint8_t*>(allocation);
    std::memset(row, 0, pitch);
    for (int y = height - 1; y >= 0; --y) {
        if (pixels) {
            const auto* source = pixels + static_cast<unsigned>(y) * row_bytes;
            if (depth == 8) std::memcpy(row, source, row_bytes);
            else swap_channels(row, source, row_bytes);
        }
        if (write(row, pitch, 1, stream) != 1) {
            const auto status = fail();
            dk_free(&allocation);
            return status;
        }
    }
    close(stream);
    dk_free(&allocation);
    return 0;
}

} // namespace dk
