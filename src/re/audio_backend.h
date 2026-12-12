#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace dk::audio {

// Raised from the stock 8-channel limit to prevent voice stealing in large battles.
inline constexpr int voice_count = 32;
inline constexpr std::size_t max_wave_bytes = 1024 * 1024;

enum class Category : std::uint8_t { sfx = 0, voice = 1, music = 2 };

// Game-thread API. The engine owns the voice selection and raw asset cache;
// each channel retains its own decoded chunk until stopped or reaped.
void set_asset_root(const std::filesystem::path& root);
bool open(bool enable_music);
void close() noexcept;
const char* last_error() noexcept;
const char* driver_name() noexcept;
std::uint32_t milliseconds() noexcept;

// plays=0 repeats forever, plays=1 plays once.
bool start_voice(int channel, const void* wav, std::size_t size,
                 int plays, int volume, int pan, Category category = Category::sfx);
bool voice_playing(int channel) noexcept;
void stop_voice(int channel) noexcept;
void set_effects_volume(int level) noexcept;
int effects_volume() noexcept;
void set_voice_volume(int level) noexcept;
int voice_volume() noexcept;

// Numbered slots, not a dense playlist. The highest ID is distinct from
// the number of existing Ogg files. Missing explicit IDs never play another.
unsigned last_track() noexcept;
bool has_track(unsigned track) noexcept;
unsigned next_track(unsigned current, unsigned minimum) noexcept;
bool start_music(unsigned track);
bool music_playing() noexcept;
double music_position() noexcept;
unsigned music_seconds_remaining() noexcept;
void stop_music() noexcept;
void set_music_volume(int level) noexcept;
int music_volume() noexcept;

// Single game-thread producer, consumed on the existing mixer output. Begin
// pauses music; end discards queued audio and restores only that paused track.
bool begin_movie_audio(int rate, int channels, int bits);
bool queue_movie_audio(const void* pcm, std::size_t bytes);
bool finish_movie_audio();
bool movie_audio_pending() noexcept;
void end_movie_audio() noexcept;

// Diagnostics for tests: whether any voice is audible, and a view of the final
// mixed output (interleaved float samples) on the audio thread.
bool any_voice_playing() noexcept;
using OutputObserver = void (*)(void* context, const float* pcm, int samples, int channels);
bool set_output_observer(OutputObserver observer, void* context) noexcept;

} // namespace dk::audio
