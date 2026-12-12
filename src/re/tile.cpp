#include "tile.h"
#include "dk_globals.h"
#include "dk_data.h"
#include "debug.h"
#include "error.h"

#include "blend.h"
#include "dk_numeric.h"
#include "packman.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dk {
namespace {

const std::int32_t* tile_pack_class_storage{};
inline auto& tile_pack_class() noexcept { return tile_pack_class_storage; }
std::int32_t tile_count_storage{};
inline auto& tile_count() noexcept { return tile_count_storage; }
#ifdef DARKREIGN_RUNTIME_DATA
inline auto& animation_delay() noexcept {
    static std::int32_t value = original_data::animation_delay_initial;
    return value;
}
inline auto& animations_on_screen() noexcept {
    static std::int32_t value = original_data::animations_on_screen_initial;
    return value;
}
#else
std::int32_t animation_delay_storage = original_data::animation_delay_initial;
inline auto& animation_delay() noexcept { return animation_delay_storage; }
std::int32_t animations_on_screen_storage = original_data::animations_on_screen_initial;
inline auto& animations_on_screen() noexcept { return animations_on_screen_storage; }
#endif
std::uint8_t* mask_pixmaps_storage[4]{};
inline auto& mask_pixmaps() noexcept { return mask_pixmaps_storage; }
std::uint8_t texture_avg_colors_storage[128]{};
inline auto& texture_avg_colors() noexcept { return texture_avg_colors_storage; }
std::uint8_t mask_avg_colors_storage[64]{};
inline auto& mask_avg_colors() noexcept { return mask_avg_colors_storage; }
inline auto& texture_pixmaps() noexcept { return tile_texture_pixmaps; }
std::uint8_t* blank_pixmaps_storage[64]{};
inline auto& blank_pixmaps() noexcept { return blank_pixmaps_storage; }
std::uint8_t* mixed_blank_pixmaps_storage[256]{};
inline auto& mixed_blank_pixmaps() noexcept { return mixed_blank_pixmaps_storage; }
std::uint8_t* blend_masks_storage[256]{};
inline auto& blend_masks() noexcept { return blend_masks_storage; }
std::uint32_t mask_weights_storage[64]{};
inline auto& mask_weights() noexcept { return mask_weights_storage; }
auto& palette_red() noexcept { return radar_components.red; }
auto& palette_green() noexcept { return radar_components.green; }
auto& palette_blue() noexcept { return radar_components.blue; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }



void free_pixmap(std::uint8_t*& slot) {
    if (slot) {
        dk_free(reinterpret_cast<void**>(&slot));
        slot = nullptr;
    }
}

void allocate_pixmap(std::uint8_t*& slot, std::uint32_t count, const char* file,
                     int line, const char* message) {
    slot = static_cast<std::uint8_t*>(dk_malloc(count));
    if (!slot) {
        error_file() = file;
        error_line() = line;
        ::dk::_error(3, message);
    }
}

} // namespace

void Tile_SetPackClass(const std::int32_t* pack_class) {
    if (!pack_class) ::dk::Debug_Assert(0x78, original_data::str_005C9B4C, original_data::str_005C9B44);
    tile_pack_class() = pack_class;
}

void Tile_TextureMipmap(std::uint8_t* output, const std::uint8_t* input, unsigned level) {
    const auto step = 1U << (level & 31U);
    const auto count = step * step;
    for (unsigned y = 0; y < 24; y += step) {
        for (unsigned x = 0; x < 24; x += step) {
            std::uint32_t r = 0, g = 0, b = 0;
            for (unsigned dy = 0; dy < step; ++dy) {
                for (unsigned dx = 0; dx < step; ++dx) {
                    const auto pixel = input[(y + dy) * 24U + x + dx];
                    r += palette_red()[pixel];
                    g += palette_green()[pixel];
                    b += palette_blue()[pixel];
                }
            }
            *output++ = rgb555_palette_indices[(r / count * 32U + g / count) * 32U + b / count];
        }
    }
}

void Tile_MaskMipmap(std::uint8_t* output, const std::uint8_t* input, unsigned level) {
    const auto step = 1U << (level & 31U);
    const auto side = 24U >> (level & 31U);
    const auto plane = side * side;
    const auto weight = static_cast<float>(step * step) * 31.0F;
    for (unsigned y = 0; y < 24; y += step) {
        for (unsigned x = 0; x < 24; x += step) {
            float weights[4];
            for (unsigned i = 0; i < 4; ++i) {
                std::uint32_t sum = 0;
                for (unsigned dy = 0; dy < step; ++dy) {
                    for (unsigned dx = 0; dx < step; ++dx) {
                        sum += input[i * 576U + (y + dy) * 24U + x + dx];
                    }
                }
                weights[i] = static_cast<float>(static_cast<double>(sum) / weight);
            }
            const double total = ((static_cast<double>(weights[1]) + weights[2]) + weights[3]) + weights[0];
            const double reciprocal = 1.0 / total;
            int samples[4], sum = 0;
            for (unsigned i = 0; i < 4; ++i) {
                const float normalized = static_cast<float>(weights[i] * reciprocal);
                samples[i] = std::clamp(ftol_low_word(std::floor(static_cast<double>(normalized) * 63.0 + 0.5)), 0, 63);
                sum += samples[i];
            }
            while (sum > 63) {
                --*std::max_element(samples, samples + 4);
                --sum;
            }
            while (sum < 63) {
                ++*std::min_element(samples, samples + 4);
                ++sum;
            }
            for (unsigned i = 0; i < 4; ++i) output[i * plane] = static_cast<std::uint8_t>(samples[i]);
            ++output;
        }
    }
}

void Tile_SetupMipmaps() {
    for (unsigned level = 1; level <= 3; ++level) {
        const auto side = 24U >> level;
        const auto count = side * side;
        for (unsigned texture = 0; texture < 16; ++texture) {
            for (unsigned variant = 0; variant < 8; ++variant) {
                const auto index = variant * 16U + texture;
                auto& slot = texture_pixmaps()[level * 128U + index];
                allocate_pixmap(slot, count, original_data::str_005C9B70, 0x11D, original_data::str_005C9B94);
                Tile_TextureMipmap(slot, texture_pixmaps()[index], level);
            }
        }
        for (unsigned index = 0; index < 64; ++index) {
            auto& slot = mixed_blank_pixmaps()[level * 64U + index];
            allocate_pixmap(slot, count, original_data::str_005C9BA4, 0x129, original_data::str_005C9BC8);
            Tile_TextureMipmap(slot, mixed_blank_pixmaps()[index], level);
        }
        for (unsigned index = 0; index < 64; ++index) {
            auto& slot = blend_masks()[level * 64U + index];
            allocate_pixmap(slot, count * 4U, original_data::str_005C9BD8, 0x135, original_data::str_005C9BFC);
            Tile_MaskMipmap(slot, blend_masks()[index], level);
        }
    }
}

std::int32_t Tile_Init(const char* filename) {
    std::ranges::fill(texture_pixmaps(), nullptr);
    std::ranges::fill(mixed_blank_pixmaps(), nullptr);
    std::ranges::fill(blend_masks(), nullptr);
    std::ranges::fill(mask_pixmaps(), nullptr);
    if (!*filename) return 1;

    auto* file = PackMan_OpenFile(filename, tile_pack_class());
    const auto report = [filename](int severity, const char* source, int line, const char* message) {
        error_file() = source;
        error_line() = line;
        ::dk::_error(severity, message, filename);
    };
    if (!file) report(0, original_data::str_005C9C08, 0x151, original_data::str_005C9C2C);
    char magic[4]{};
    PackMan_ReadFile(magic, sizeof magic, file);
    if (std::memcmp(magic, original_data::str_005C9C4C, sizeof magic)) report(4, original_data::str_005C9C54, 0x157, original_data::str_005C9C78);
    std::uint32_t pixels = 0;
    PackMan_ReadFile(&pixels, sizeof pixels, file);
    if (pixels != 576U) {
        report(4, original_data::str_005C9D80, 0x1A6, original_data::str_005C9DA4);
    } else {
        for (unsigned texture = 0; texture < 16; ++texture) {
            for (unsigned variant = 0; variant < 8; ++variant) {
                const auto index = variant * 16U + texture;
                auto& slot = texture_pixmaps()[index];
                allocate_pixmap(slot, 576, original_data::str_005C9C9C, 0x168, original_data::str_005C9CC0);
                PackMan_ReadFile(&texture_avg_colors()[index], 1, file);
                PackMan_ReadFile(slot, 576, file);
            }
        }
        for (unsigned frame = 0; frame < 8; ++frame) {
            for (unsigned variant = 0; variant < 8; ++variant) {
                auto& slot = blank_pixmaps()[variant * 8U + frame];
                allocate_pixmap(slot, 576, original_data::str_005C9CC8, 0x174, original_data::str_005C9CEC);
                PackMan_ReadFile(slot, 576, file);
            }
        }
        for (unsigned index = 0; index < 64; ++index) {
            auto& slot = mixed_blank_pixmaps()[index];
            allocate_pixmap(slot, 576, original_data::str_005C9CF4, 0x17F, original_data::str_005C9D18);
            PackMan_ReadFile(&mask_avg_colors()[index], 1, file);
            PackMan_ReadFile(slot, 576, file);
        }
        for (unsigned index = 0; index < 64; ++index) {
            auto& slot = blend_masks()[index];
            allocate_pixmap(slot, 2304, original_data::str_005C9D24, 0x18C, original_data::str_005C9D48);
            PackMan_ReadFile(&mask_weights()[index], 4, file);
            PackMan_ReadFile(slot, 2304, file);
        }
        Tile_SetupMipmaps();
        for (auto& slot : mask_pixmaps()) {
            allocate_pixmap(slot, 576, original_data::str_005C9D50, 0x19A, original_data::str_005C9D74);
            PackMan_ReadFile(slot, 576, file);
        }
        PackMan_ReadFile(&animation_delay(), 4, file);
        PackMan_ReadFile(&animations_on_screen(), 4, file);
    }
    PackMan_CloseFile(file);
    return 1;
}

void Tile_Done() {
    for (std::uintptr_t mip = 0; mip < 4; ++mip) {
        for (std::uintptr_t texture = 0; texture < 16; ++texture) {
            for (std::uintptr_t variant = 0; variant < 8; ++variant) {
                free_pixmap(texture_pixmaps()[mip * 128 + variant * 16 + texture]);
            }
        }
        for (std::uintptr_t mask = 0; mask < 8; ++mask) {
            for (std::uintptr_t variant = 0; variant < 8; ++variant) {
                free_pixmap(blank_pixmaps()[variant * 8 + mask]);
            }
        }
        for (std::uintptr_t i = 0; i < 64; ++i) {
            free_pixmap(mixed_blank_pixmaps()[mip * 64 + i]);
        }
        for (std::uintptr_t i = 0; i < 64; ++i) {
            free_pixmap(blend_masks()[mip * 64 + i]);
        }
    }
    // The final native loop starts at row zero after the preceding count reaches zero.
    for (std::uintptr_t i = 0; i < 8; ++i) free_pixmap(blank_pixmaps()[i]);
    for (auto& mask : mask_pixmaps()) free_pixmap(mask);
}

std::uint32_t Tile_Pixmap(TILE_BITMAP* bitmap, std::uint32_t mip, std::uint32_t id) {
    const auto assertion = &::dk::Debug_Assert;
    if (bitmap->width != 24) assertion(0x201, original_data::str_005C9DE8, original_data::str_005C9DCC);
    if (bitmap->height != 24) assertion(0x202, original_data::str_005C9E28, original_data::str_005C9E0C);

    const auto variant = (id >> 18U) & 7U;
    const auto mask_variant = (id >> 16U) & 3U;
    const auto base = (variant + mip * 8U) * 16U;
    std::uint32_t textures[4];
    const std::uint8_t* pixels[4];
    std::uint32_t zero_mask = 0;
    for (unsigned i = 0; i < 4; ++i) {
        textures[i] = (id >> (i * 4U)) & 15U;
        pixels[i] = texture_pixmaps()[base + textures[i]];
        if (!textures[i]) zero_mask |= 1U << i;
    }
    if (textures[0] == textures[1] && textures[0] == textures[2] && textures[0] == textures[3]) {
        const auto* source = textures[0] ? texture_pixmaps()[variant * 16U + textures[0]] :
            blank_pixmaps()[variant * 8U + ((id >> 21U) & 7U)];
        std::memcpy(bitmap->pixels, source, 24U * 24U);
        return 4;
    }
    if (zero_mask && zero_mask != 15U) {
        const auto* blank = mixed_blank_pixmaps()[mip * 64U + (variant & 3U) * 16U + zero_mask];
        for (unsigned i = 0; i < 4; ++i) {
            if (zero_mask & (1U << i)) pixels[i] = blank;
        }
    }
    if (mip <= 3) {
        constexpr TileBlend blends[]{Blend_BlendTile4, Blend_BlendTile4Mipmap1,
                                     Blend_BlendTile4Mipmap2, Blend_BlendTile4Mipmap3};
        const auto* masks = blend_masks()[(mask_variant + mip * 4U) * 16U + zero_mask];
        blends[mip](bitmap->pixels, masks, pixels[0], pixels[1], pixels[2], pixels[3]);
    }
    return mip;
}

std::uint32_t Tile_AvgColor(std::uint32_t id) {
    const auto variant = (id >> 18U) & 7U;
    const auto mask_variant = (id >> 16U) & 3U;
    std::uint32_t colors[4];
    std::uint32_t zero_mask = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const auto texture = (id >> (i * 4U)) & 15U;
        colors[i] = texture_avg_colors()[variant * 16U + texture];
        if (!texture) zero_mask |= 1U << i;
    }
    if (zero_mask && zero_mask != 15U) {
        const auto replacement = mask_avg_colors()[(variant & 3U) * 16U + zero_mask];
        for (unsigned i = 0; i < 4; ++i) {
            if (zero_mask & (1U << i)) colors[i] = replacement;
        }
    }
    const auto* weights = reinterpret_cast<const std::uint8_t*>(&mask_weights()[mask_variant * 16U + zero_mask]);
    return Blend_AvgColor(weights, colors[0], colors[1], colors[2], colors[3]);
}

std::int32_t Tile_AnimationDelay() {
    return animation_delay();
}

std::int32_t Tile_AnimationsOnScreen() {
    return animations_on_screen();
}

std::int32_t Tile_NrTiles() {
    return tile_count();
}

std::int32_t Tile_Get(std::int32_t id) {
    return id;
}

std::int32_t Tile_Id(std::int32_t tile) {
    return tile;
}

const std::uint8_t* Tile_MaskPixmap(std::int32_t level) {
    if (level < 0 || level >= 4) {
        ::dk::Debug_Assert(0x299, original_data::str_005C9E78, original_data::str_005C9E4C);
    }
    return static_cast<const std::uint8_t*>(mask_pixmaps()[level]);
}

} // namespace dk
