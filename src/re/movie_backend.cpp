#include "movie_backend.h"

#include <SDL3/SDL.h>
#include <smacker.h>

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include "dk_platform_posix.h"
#endif

namespace dk::movie {
namespace {

static_assert(CHAR_MIN < 0, "libsmacker's char status ABI must be signed");

constexpr unsigned max_frames = 20000;
constexpr unsigned max_chunk = 8u * 1024 * 1024;
constexpr unsigned max_audio = 256u * 1024;
constexpr unsigned max_tree = 4u * 1024 * 1024;
constexpr long max_file = 512L * 1024 * 1024;

unsigned read32(const unsigned char* p) {
    return unsigned(p[0]) | unsigned(p[1]) << 8 | unsigned(p[2]) << 16 | unsigned(p[3]) << 24;
}

struct Header {
    unsigned width{}, height{}, frames{};
    bool ring{};
};

std::FILE* duplicate(std::FILE* source) {
    const int fd = _dup(_fileno(source));
    if (fd < 0) return nullptr;
    auto* result = _fdopen(fd, "rb");
    if (!result) _close(fd);
    return result;
}

bool preflight(std::FILE* file, Header& header, std::string& error) {
    error = "Invalid or out-of-bounds SMK header";
    if (std::fseek(file, 0, SEEK_END)) return false;
    const auto file_size = std::ftell(file);
    if (file_size < 104 || file_size > max_file || std::fseek(file, 0, SEEK_SET)) return false;
    std::array<unsigned char, 104> raw{};
    if (std::fread(raw.data(), 1, raw.size(), file) != raw.size() ||
        (std::memcmp(raw.data(), "SMK2", 4) && std::memcmp(raw.data(), "SMK4", 4))) return false;

    const auto at = [&](unsigned offset) { return read32(raw.data() + offset); };
    header.width = at(4);
    header.height = at(8);
    header.frames = at(12);
    const auto timing = at(16), flags = at(20), tree = at(52);
    if (!header.width || header.width > 2048 || header.width % 4 ||
        !header.height || header.height > 2048 || header.height % 4 ||
        !header.frames || header.frames > max_frames || !tree || tree > max_tree ||
        (timing > 1000 && timing < UINT32_MAX - 99999) || flags > 7 || (flags & 6) == 6)
        return false;
    header.ring = (flags & 1) != 0;
    for (unsigned n = 0; n < 7; ++n) {
        if ((at(72 + 4 * n) & 0x40000000) &&
            (!at(24 + 4 * n) || at(24 + 4 * n) > max_audio)) return false;
    }
    for (unsigned offset = 56; offset <= 68; offset += 4)
        if (at(offset) > max_tree) return false;

    const auto stored = header.frames + header.ring;
    std::vector<unsigned> sizes(stored);
    std::vector<unsigned char> kinds(stored);
    std::array<unsigned char, 4> word{};
    for (auto& n : sizes) {
        if (std::fread(word.data(), 1, 4, file) != 4) return false;
        n = read32(word.data()) & ~3u;
        if (!n || n > max_chunk) return false;
    }
    if (std::fread(kinds.data(), 1, stored, file) != stored) return false;
    auto offset = std::ftell(file);
    if (offset < 0 || offset > file_size || tree > static_cast<unsigned long>(file_size - offset))
        return false;
    offset += tree;

    // Validate only outer records, not payloads. This bounds all seeks and
    // rejects e.g. the GOG SEGUE zero tail before displaying a partial movie.
    for (unsigned frame = 0; frame < stored; ++frame) {
        auto remaining = sizes[frame];
        if (remaining > static_cast<unsigned long>(file_size - offset)) {
            error = "frame " + std::to_string(frame) + ": chunk exceeds SMK file extent";
            return false;
        }
        auto position = offset;
        offset += remaining;
        if (kinds[frame] & 1) {
            if (std::fseek(file, position, SEEK_SET) || std::fread(word.data(), 1, 1, file) != 1)
                return false;
            const auto size = 4u * word[0];
            if (!size || size > remaining) {
                error = "frame " + std::to_string(frame) + ": palette record length out of bounds";
                return false;
            }
            position += size;
            remaining -= size;
        }
        for (unsigned track = 0; track < 7; ++track) {
            if (!(kinds[frame] & (2u << track))) continue;
            unsigned size = 0;
            if (remaining >= 4) {
                if (std::fseek(file, position, SEEK_SET) || std::fread(word.data(), 1, 4, file) != 4)
                    return false;
                size = read32(word.data());
            }
            if (size < 4 || size > remaining) {
                error = "frame " + std::to_string(frame) + ": audio[" + std::to_string(track) +
                        "] record length " + std::to_string(size) + " out of bounds (remaining " +
                        std::to_string(remaining) + ")";
                return false;
            }
            position += size;
            remaining -= size;
        }
    }
    return std::fseek(file, 0, SEEK_SET) == 0;
}

} // namespace

bool blit(Frame frame, void* destination, int width, int height, int pitch,
          int x, int y, int scale, int y_scale) noexcept {
    if (!destination || !frame.indices || frame.width <= 0 || frame.height <= 0 ||
        width <= 0 || height <= 0 || pitch < width || pitch > 8192 || height > 8192 ||
        frame.width > 2048 || frame.height > 2048 ||
        (scale != 1 && scale != 2) || (y_scale != 1 && y_scale != 2)) return false;
    const auto left = std::max<std::int64_t>(0, x);
    const auto top = std::max<std::int64_t>(0, y);
    const auto right = std::min<std::int64_t>(width, std::int64_t{x} + frame.width * scale);
    const auto bottom = std::min<std::int64_t>(height, std::int64_t{y} + frame.height * y_scale);
    if (left >= right || top >= bottom) return true;
    auto* bytes = static_cast<std::uint8_t*>(destination);
    for (auto row = top; row < bottom; ++row) {
        const auto* src = frame.indices + (row - y) / y_scale * frame.width;
        auto* dst = bytes + row * pitch;
        if (scale == 1) std::memcpy(dst + left, src + left - x, static_cast<std::size_t>(right - left));
        else for (auto col = left; col < right; ++col) dst[col] = src[(col - x) / scale];
    }
    return true;
}

Movie::~Movie() {
    if (decoder_) smk_close(decoder_);
    if (source_) std::fclose(source_);
}

bool Movie::open_decoder() {
    if (decoder_) smk_close(decoder_);
    decoder_ = nullptr;
    valid_ = false;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> stream(duplicate(source_), &std::fclose);
    if (!stream || std::fseek(stream.get(), 0, SEEK_SET)) {
        error_ = "Could not rewind the owned SMK stream";
        return false;
    }
    // libsmacker closes the FILE on open failure as well as on successful destruction.
    decoder_ = smk_open_filepointer(stream.release(), SMK_MODE_DISK);
    if (!decoder_) {
        error_ = "libsmacker rejected stream";
        return false;
    }
    return true;
}

bool Movie::open(std::FILE* file, bool audio) {
    std::unique_ptr<std::FILE, decltype(&std::fclose)> owner(file, &std::fclose);
    if (!file || source_) {
        error_ = "Invalid or already opened SMK stream";
        return false;
    }
    Header header;
    if (!preflight(file, header, error_)) return false;
    source_ = owner.release();
    if (!open_decoder()) return false;
    unsigned long w{}, h{}, n{}, rates[7]{};
    double time{};
    unsigned char y{}, mask{}, channels[7]{}, bits[7]{};
    if (smk_info_all(decoder_, nullptr, &n, &time) ||
        smk_info_video(decoder_, &w, &h, &y) ||
        smk_info_audio(decoder_, &mask, channels, bits, rates) ||
        w != header.width || h != header.height || n != header.frames ||
        !std::isfinite(time) || time < 1000 || time > 1000000 ||
        (y != SMK_FLAG_Y_NONE && y != SMK_FLAG_Y_DOUBLE)) {
        error_ = "Invalid SMK decoder metadata or unsupported interlace";
        return false;
    }
    width_ = static_cast<int>(w);
    height_ = static_cast<int>(h);
    y_scale_ = y == SMK_FLAG_Y_DOUBLE ? 2 : 1;
    frame_us_ = static_cast<std::int64_t>(time);
    frames_ = static_cast<unsigned>(n);
    ring_ = header.ring;
    enabled_ = SMK_VIDEO_TRACK;
    if (audio && mask) {
        if (std::popcount(static_cast<unsigned>(mask)) != 1) {
            error_ = "SMK with more than one audio track is not supported";
            return false;
        }
        track_ = std::countr_zero(static_cast<unsigned>(mask));
        if (rates[track_] < 1000 || rates[track_] > 192000 ||
            (channels[track_] != 1 && channels[track_] != 2) ||
            (bits[track_] != 8 && bits[track_] != 16)) {
            error_ = "Unsupported SMK PCM track format";
            return false;
        }
        rate_ = static_cast<int>(rates[track_]);
        channels_ = channels[track_];
        bits_ = bits[track_];
        enabled_ |= mask;
    }
    if (smk_enable_all(decoder_, enabled_)) {
        error_ = "libsmacker could not enable tracks";
        return false;
    }
    error_.clear();
    return step(true);
}

bool Movie::step(bool first) {
    if (!decoder_ || !frames_) return false;
    const auto index = first ? 0u : index_ + 1;
    const int status = first ? smk_first(decoder_) : smk_next(decoder_);
    const auto last = index + 1 == frames_ && (!ring_ || first);
    unsigned long current{};
    valid_ = status == (last ? SMK_LAST : SMK_MORE) &&
             !smk_info_all(decoder_, &current, nullptr, nullptr) && current == index &&
             smk_get_video(decoder_) && smk_get_palette(decoder_);
    if (!valid_) {
        error_ = "libsmacker refused frame " + std::to_string(index) +
                 " (status " + std::to_string(status) + ")";
        return false;
    }
    index_ = index;
    if (first) started_ms_ = SDL_GetTicks();
    return true;
}

bool Movie::frame_elapsed() const noexcept {
    return (SDL_GetTicks() - started_ms_) * 1000 >=
           static_cast<std::uint64_t>(frame_us_) * (index_ + 1);
}

bool Movie::rewind() {
    if (!frames_ || !source_ || !open_decoder()) return false;
    // smk_first alone retains the previous indexed frame and palette. A new
    // decode state is needed for files whose first frame has partial deltas.
    if (smk_enable_all(decoder_, enabled_)) {
        error_ = "libsmacker could not re-enable tracks";
        return false;
    }
    return step(true);
}

Movie::Step Movie::advance() {
    if (!valid_) return Step::error;
    if (index_ + 1 == frames_) return Step::end;
    return step(false) ? Step::frame : Step::error;
}

Frame Movie::frame() const noexcept {
    if (!valid_) return {};
    Frame result{smk_get_video(decoder_), smk_get_palette(decoder_), width_, height_};
    if (track_ >= 0) {
        const auto track = static_cast<unsigned char>(track_);
        result.pcm = smk_get_audio(decoder_, track);
        result.pcm_bytes = smk_get_audio_size(decoder_, track);
    }
    return result;
}

} // namespace dk::movie
